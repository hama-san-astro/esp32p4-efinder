#pragma once
/* solver_part3.h : 二項分布・パターン探索ループ・精密化 → plate_solve()
 * cedar-solve (master 607e3f8) の solve_from_centroids を、次の条件で移植したもの:
 *   - distortion=None (歪曲の推定なし) の経路のみ
 *   - return_* / target_* 系は未実装
 *   - 関数内で static バッファを使う (再入不可) */
#include <stdio.h>
#include <stdlib.h>
#include "solver_part2.h"

enum { MATCH_FOUND = 1, NO_MATCH = 2, TIMEOUT = 3, CANCELLED = 4, TOO_FEW = 5 };

typedef double (*clock_fn)(void);          /* 秒を返す。ESP32なら esp_timer_get_time()*1e-6 */

typedef struct {
    double   fov_estimate_deg;             /* 水平FOVの概算。<=0 なら未指定 */
    double   fov_max_error_deg;            /* <=0 なら未指定 */
    double   match_radius;                 /* 既定 0.01 (画像幅に対する割合) */
    double   match_threshold;              /* 既定 1e-5 */
    double   timeout_ms;                   /* <=0 ならタイムアウトなし */
    clock_fn clock;                        /* timeout_ms>0 のとき必須 */
    double   match_max_error;              /* 辺比の許容誤差。cedar-solveの既定は 0.002 (<=0 なら辞書の値) */
    double   distortion;                   /* 歪みの見積り k (画像幅/2 の位置での量。負=樽型, 正=糸巻き型)。 0 なら補正なし */
    int      estimate_distortion;          /* 1: 一致した星から FOV と歪み k を最小二乗で求める (cedar-solve の distortion!=None 相当) */
} solve_params_t;

typedef struct {
    int    status;
    double ra, dec, roll, fov;             /* 度 */
    double distortion;                     /* estimate_distortion=1 のとき、 推定した k */
    double rmse, p90e, maxe;               /* 秒角 */
    int    matches;
    double prob;                           /* 誤同定確率 (パターン数で補正済み) */
    double R[3][3];
    int    patterns_evaluated, keys_searched;
    int    probe_overflows;                /* MAX_PROBE を超えて検索を諦めた回数 (0であるべき) */
    int    nearby_overflows;               /* MAX_NEARBY 超過で候補を捨てた回数 (0であるべき) */
    double near_ms;                        /* 近傍星の探索にかかった時間の合計 (ms)。 clock 指定時のみ */
    int    near_calls;                     /* その呼び出し回数 */
    double dict_us_sum;                    /* 辞書引き (get_all_patterns) を 256 回に 1 回だけ測った時間の合計 (us) */
    int    dict_samples;                   /* その測った回数 */
    double t_edge, t_keys, t_hash, t_clk;  /* 辺の計算 / キー表の作成 (qsort 込み) / ハッシュ位置 1 個 / 時計 2 回分の空打ち、 の合計 (us) */
    int    n_pat_s, n_hash_s, n_clk_s;     /* それぞれ測った回数 */
} solve_result_t;

#define MAX_CENT   160
#define MAX_KEYS   64
#ifndef MAX_NEARBY
#define MAX_NEARBY 4096
#endif
#define D2R(x) ((x) * M_PI / 180.0)
#define R2D(x) ((x) * 180.0 / M_PI)

/* scipy.stats.binom.cdf(k, n, p) : P(X<=k), X~Bin(n,p) */
static double binom_cdf(int k, int n, double p) {
    if (k < 0) return 0.0;
    if (k >= n) return 1.0;
    if (p <= 0.0) return 1.0;
    if (p >= 1.0) return 0.0;
    double lp = log(p), lq = log1p(-p), lnf = lgamma(n + 1.0), sum = 0.0;
    for (int i = 0; i <= k; i++)
        sum += exp(lnf - lgamma(i + 1.0) - lgamma(n - i + 1.0) + i * lp + (n - i) * lq);
    return sum > 1.0 ? 1.0 : sum;
}

/* 4星の6辺 (昇順) */
static void sorted_edges(const double v[4][3], double e[6]) {
    for (int k = 0; k < 6; k++) {
        const double *a = v[EI[k]], *b = v[EJ[k]];
        double d = sqrt((a[0]-b[0])*(a[0]-b[0]) + (a[1]-b[1])*(a[1]-b[1]) + (a[2]-b[2])*(a[2]-b[2]));
        e[k] = angle_from_distance(d);
    }
    for (int i = 1; i < 6; i++) {
        double x = e[i]; int j = i - 1;
        while (j >= 0 && e[j] > x) { e[j+1] = e[j]; j--; }
        e[j+1] = x;
    }
}

/* 4星の6辺 (昇順)。 パターン探索の内側ループ用の単精度版。
 * P4 の FPU は単精度だけで、 倍精度の sqrt/asin はソフト計算 (1 回数 us)。 辺の比は許容誤差 0.002 に対して 1e-6 以下の差なので影響しない。
 * 星ベクトルの差は倍精度で取ってから float にする (近い 2 点の差で桁落ちしないため) */
static void sorted_edges_f(const double v[4][3], double e[6]) {
    float f[6];
    for (int k = 0; k < 6; k++) {
        const double *a = v[EI[k]], *b = v[EJ[k]];
        float dx = (float)(a[0] - b[0]), dy = (float)(a[1] - b[1]), dz = (float)(a[2] - b[2]);
        f[k] = 2.0f * asinf(0.5f * sqrtf(dx*dx + dy*dy + dz*dz));
    }
    for (int i = 1; i < 6; i++) {
        float x = f[i]; int j = i - 1;
        while (j >= 0 && f[j] > x) { f[j+1] = f[j]; j--; }
        f[j+1] = x;
    }
    for (int k = 0; k < 6; k++) e[k] = f[k];
}

static inline bool cand_before(const keycand_t *a, const keycand_t *b) {
    if (a->d2 != b->d2) return a->d2 < b->d2;
    for (int i = 0; i < 5; i++) if (a->key[i] != b->key[i]) return a->key[i] < b->key[i];
    return false;
}

/* 辺比の許容範囲から、探すべきキーを「測定値に近い順」に並べる (最大 2^5=32 個) */
static int make_key_list(const double ratio[5], int bins, double err, keycand_t *out) {
    int center[5], lo[5], hi[5], cur[5];
    for (int i = 0; i < 5; i++) {
        center[i] = (int)(ratio[i] * bins);
        double l = (ratio[i] - err) * bins; if (l < 0) l = 0;
        double h = (ratio[i] + err) * bins; if (h > bins) h = bins;
        lo[i] = (int)l; hi[i] = (int)h; cur[i] = lo[i];
    }
    int n = 0;
    for (;;) {
        if (n >= MAX_KEYS) return -1;
        keycand_t *c = &out[n++]; c->d2 = 0;
        for (int i = 0; i < 5; i++) { c->key[i] = cur[i]; int d = cur[i] - center[i]; c->d2 += d * d; }
        int ax = 4;
        while (ax >= 0 && ++cur[ax] > hi[ax]) { cur[ax] = lo[ax]; ax--; }
        if (ax < 0) break;
    }
    /* 並べ替え: d2 の小さい順、 同じなら key の辞書順 (cmp_cand と同じ順序)。 最大 32 個なので、 比較関数を呼ぶ qsort より挿入ソートが速い */
    for (int i = 1; i < n; i++) {
        keycand_t x = out[i]; int j = i - 1;
        while (j >= 0 && cand_before(&x, &out[j])) { out[j+1] = out[j]; j--; }
        out[j+1] = x;
    }
    return n;
}

/* 重心からの距離の昇順に並べ替える順序 (同値は元の順を保つ) */
static void order_by_radius(const double v[4][3], int order[4]) {
    double m[3] = {0, 0, 0}, r[4];
    for (int i = 0; i < 4; i++) for (int d = 0; d < 3; d++) m[d] += v[i][d] / 4.0;
    for (int i = 0; i < 4; i++) {
        double s = 0; for (int d = 0; d < 3; d++) s += (v[i][d] - m[d]) * (v[i][d] - m[d]);
        r[i] = sqrt(s); order[i] = i;
    }
    for (int i = 1; i < 4; i++) {
        int o = order[i], j = i - 1;
        while (j >= 0 && r[order[j]] > r[o]) { order[j+1] = order[j]; j--; }
        order[j+1] = o;
    }
}

/* r_u = r_d (1 - k' r_d^2) / (1 - k),  k' = k (2/width)^2   (tetra3._undistort_centroids) */
static void undistort_centroids(const double (*c)[2], int n, int h, int w, double k, double (*out)[2]) {
    double kp = k * (2.0 / w) * (2.0 / w);
    for (int i = 0; i < n; i++) {
        double dy = c[i][0] - h / 2.0, dx = c[i][1] - w / 2.0;
        double sc = (1.0 - kp * (dy * dy + dx * dx)) / (1.0 - k);
        out[i][0] = dy * sc + h / 2.0; out[i][1] = dx * sc + w / 2.0;
    }
}

/* 画素座標(double)の部分集合 → float に丸めてから単位ベクトル化 (Pythonと同じ) */
static void vectors_of(const double (*c)[2], const int *idx, int n, int h, int w,
                       double fov, double (*out)[3]) {
    centroid_t tmp[MAX_CENT] = {{0, 0}}; vec3_t v[MAX_CENT];
    for (int i = 0; i < n; i++) {
        int k = idx ? idx[i] : i;
        tmp[i].y = (float)c[k][0]; tmp[i].x = (float)c[k][1];
    }
    compute_vectors(tmp, n, h, w, fov, v);
    for (int i = 0; i < n; i++) for (int d = 0; d < 3; d++) out[i][d] = v[i].v[d];
}

static int plate_solve(const database_t *db, const double (*cent_in)[2], int n_in,
                       int height, int width, const solve_params_t *P, solve_result_t *res)
{
    static cand_t   cands[MAX_PROBE];
    static keycand_t keys[MAX_KEYS];
    static double   img_v[MAX_CENT][3];
    static uint32_t near_ids[MAX_NEARBY];
    static double   near_v[MAX_NEARBY][3], near_cam[MAX_NEARBY][3], near_c[MAX_NEARBY][2];
    static bool     near_keep[MAX_NEARBY];
    static double   kept_c[MAX_NEARBY][2], kept_v[MAX_NEARBY][3];
    static uint32_t kept_ids[MAX_NEARBY];
    static double   cent_u[MAX_CENT][2], cent_f[MAX_CENT][2];

    memset(res, 0, sizeof *res);
    double t0 = P->clock ? P->clock() : 0.0;
    const int P_SZ = 4;
    double fov_est = P->fov_estimate_deg > 0 ? D2R(P->fov_estimate_deg) : -1.0;
    double fov_initial = fov_est > 0 ? fov_est : D2R((db->max_fov_deg + db->min_fov_deg) / 2.0);
    double fov_err = P->fov_max_error_deg > 0 ? D2R(P->fov_max_error_deg) : -1.0;
    double threshold = P->match_threshold / db->num_patterns;
    double p_err = (P->match_max_error > 0 && P->match_max_error >= db->pattern_max_error)
                   ? P->match_max_error : db->pattern_max_error;
    int vs = db->verification_stars;

    if (n_in < P_SZ) { res->status = TOO_FEW; return res->status; }
    if (n_in > MAX_CENT) n_in = MAX_CENT;
    const double (*cent)[2] = cent_in;               /* 以降のパターン探索・照合は、 歪み補正済みの座標で行う */
    if (P->distortion != 0.0) { undistort_centroids(cent_in, n_in, height, width, P->distortion, cent_u); cent = (const double (*)[2])cent_u; }

    /* 密集した星を間引く ("cluster buster"): 明るい順に、採用済みの星から sep 以内なら不採用 */
    double sep = 0.6 * width / sqrt((double)vs);
    bool keep[MAX_CENT]; int pinds[MAX_CENT], npat = 0;
    for (int i = 0; i < n_in; i++) {
        bool occ = false;
        for (int j = 0; j < i && !occ; j++) {
            double dy = cent[i][0] - cent[j][0], dx = cent[i][1] - cent[j][1];
            if (keep[j] && sqrt(dy*dy + dx*dx) <= sep) occ = true;
        }
        keep[i] = !occ;
    }
    int n = n_in > vs ? vs : n_in;                   /* 検証に使う星は明るい順に vs 個まで */
    for (int i = 0; i < n_in; i++) if (keep[i] && i < n) pinds[npat++] = i;

    vectors_of(cent, NULL, n, height, width, fov_initial, img_v);

    int status = NO_MATCH;
    bfc_t it; bfc_init(&it, npat);
    int pos[P_SZ];
    while (bfc_next(&it, pos)) {
        if (P->timeout_ms > 0 && (P->clock() - t0) * 1000.0 > P->timeout_ms) { status = TIMEOUT; break; }
        int pi[P_SZ];
        for (int a = 0; a < P_SZ; a++) pi[a] = pinds[pos[a]];

        double pv[4][3], e[6];
        for (int a = 0; a < 4; a++) memcpy(pv[a], img_v[pi[a]], sizeof pv[a]);
        const int smp = P->clock && (res->patterns_evaluated & 15) == 0;      /* 16 組に 1 組だけ、 内訳の時間を測る */
        double ts0 = smp ? P->clock() : 0.0;
        sorted_edges_f(pv, e);
        double ts1 = smp ? P->clock() : 0.0;
        double img_largest = e[5], ratio[5], rmin[5], rmax[5];
        for (int i = 0; i < 5; i++) { ratio[i] = e[i] / img_largest; rmin[i] = ratio[i] - p_err; rmax[i] = ratio[i] + p_err; }
        res->patterns_evaluated++;
        double largest_dist = -1.0;                  /* FOV推定用 (必要なときだけ計算) */

        int nk = make_key_list(ratio, db->bins, p_err, keys);
        if (smp) {
            double ts2 = P->clock();
            res->t_edge += (ts1 - ts0) * 1e6; res->t_keys += (ts2 - ts1) * 1e6; res->n_pat_s++;
            double tc0 = P->clock(), tc1 = P->clock(); res->t_clk += (tc1 - tc0) * 1e6; res->n_clk_s++;
        }
        for (int kk = 0; kk < nk; kk++) {
            res->keys_searched++;
            const int hs = P->clock && (res->keys_searched & 255) == 128;       /* 256 個に 1 個だけ測る */
            double th0 = hs ? P->clock() : 0.0;
            uint64_t h = compute_key_hash(keys[kk].key, db->bins);
            uint64_t idx = key_hash_to_index(h, db->n_table, db->linear_probe);
            if (hs) { res->t_hash += (P->clock() - th0) * 1e6; res->n_hash_s++; }
            int nc;
            if (P->clock && (res->keys_searched & 255) == 0) {      /* 256 回に 1 回だけ時間を測る (毎回測ると測定自体が重い) */
                double td0 = P->clock();
                nc = get_all_patterns(db, h, idx, img_largest, fov_est, fov_err, cands, MAX_PROBE);
                res->dict_us_sum += (P->clock() - td0) * 1e6; res->dict_samples++;
            } else nc = get_all_patterns(db, h, idx, img_largest, fov_est, fov_err, cands, MAX_PROBE);
            if (nc < 0) res->probe_overflows++;
            if (nc <= 0) continue;

            for (int ci = 0; ci < nc; ci++) {
                const cand_t *cd = &cands[ci];
                bool ok = true;                       /* 辺比が許容範囲に入っているか (境界は含まない) */
                for (int i = 0; i < 5 && ok; i++) {
                    double r = cd->edges[i] / cd->edges[5];
                    ok = rmin[i] < r && rmax[i] > r;
                }
                if (!ok) continue;

                double fov;
                if (fov_est > 0) fov = cd->edges[5] / img_largest * fov_initial;
                else {
                    if (largest_dist < 0) {
                        largest_dist = 0;
                        for (int a = 0; a < 4; a++) for (int b = a + 1; b < 4; b++) {
                            double dy = cent[pi[a]][0] - cent[pi[b]][0], dx = cent[pi[a]][1] - cent[pi[b]][1];
                            double d = sqrt(dy*dy + dx*dx); if (d > largest_dist) largest_dist = d;
                        }
                    }
                    double f = largest_dist / 2 / tan(cd->edges[5] / 2);
                    fov = 2 * atan(width / 2.0 / f);
                }

                /* 画像側のパターンを、推定FOVで作り直して重心からの距離順に並べる */
                double iv[4][3], ivs[4][3], cv[4][3]; int ord[4];
                vectors_of(cent, pi, 4, height, width, fov, iv);
                order_by_radius((const double (*)[3])iv, ord);
                for (int a = 0; a < 4; a++) memcpy(ivs[a], iv[ord[a]], sizeof ivs[a]);
                for (int a = 0; a < 4; a++) memcpy(cv[a], cd->vec[a], sizeof cv[a]);
                if (!db->presorted) {
                    double tmp[4][3]; int co[4];
                    order_by_radius((const double (*)[3])cv, co);
                    for (int a = 0; a < 4; a++) memcpy(tmp[a], cv[co[a]], sizeof tmp[a]);
                    memcpy(cv, tmp, sizeof cv);
                }

                double R[3][3];
                if (!find_rotation_matrix((const double (*)[3])ivs, (const double (*)[3])cv, 4, R)) continue;
                double det = R[0][0]*(R[1][1]*R[2][2]-R[1][2]*R[2][1]) - R[0][1]*(R[1][0]*R[2][2]-R[1][2]*R[2][0])
                           + R[0][2]*(R[1][0]*R[2][1]-R[1][1]*R[2][0]);
                if (det < 0) continue;                /* 鏡像になる解は棄却 */

                /* 視野内のカタログ星を取り出し、画像に投影して照合する */
                double diag = fov * sqrt((double)width * width + (double)height * height) / width;
                double tn0 = P->clock ? P->clock() : 0.0;
                int nn = get_nearby_stars(db, R[0], diag / 2, near_ids, MAX_NEARBY);
                if (P->clock) { res->near_ms += (P->clock() - tn0) * 1000.0; res->near_calls++; }
                if (nn < 0) { res->nearby_overflows++; continue; }
                for (int s = 0; s < nn; s++) {
                    const float *st = &db->star_table[(size_t)near_ids[s] * 6 + 2];
                    for (int d = 0; d < 3; d++) near_v[s][d] = st[d];
                    for (int a = 0; a < 3; a++)
                        near_cam[s][a] = R[a][0]*near_v[s][0] + R[a][1]*near_v[s][1] + R[a][2]*near_v[s][2];
                }
                compute_centroids((const double (*)[3])near_cam, nn, height, width, fov, near_c, near_keep);
                int nk2 = 0;
                for (int s = 0; s < nn && nk2 < 2 * n; s++) if (near_keep[s]) {
                    memcpy(kept_c[nk2], near_c[s], sizeof kept_c[0]);
                    memcpy(kept_v[nk2], near_v[s], sizeof kept_v[0]);
                    kept_ids[nk2] = near_ids[s]; nk2++;
                }
                int mt[MAX_MATCH_STARS][2];
                int nm = find_centroid_matches(cent, n, (const double (*)[2])kept_c, nk2, width * P->match_radius, mt);
                if (nm < 0) continue;

                double p_single = nk2 * P->match_radius * P->match_radius;
                double prob = binom_cdf(n - (nm - 2), n, 1 - p_single);
                if (prob >= threshold) continue;

                /* 採用: 一致した全星で回転行列を計算し直す */
                static double mi_v[MAX_CENT][3], mc_v[MAX_CENT][3], fin_v[MAX_CENT][3];
                int mi_idx[MAX_CENT];
                for (int m = 0; m < nm; m++) { mi_idx[m] = mt[m][0]; memcpy(mc_v[m], kept_v[mt[m][1]], sizeof mc_v[m]); }
                vectors_of(cent, mi_idx, nm, height, width, fov, mi_v);
                if (!find_rotation_matrix((const double (*)[3])mi_v, (const double (*)[3])mc_v, nm, R)) continue;
                double ra = R2D(atan2(R[0][1], R[0][0])); ra = fmod(ra, 360.0); if (ra < 0) ra += 360.0;
                double dec = R2D(atan2(R[0][2], hypot(R[1][2], R[2][2])));
                double roll = R2D(atan2(R[1][2], R[2][2])); roll = fmod(roll, 360.0); if (roll < 0) roll += 360.0;

                /* FOV の補正 (と、 歪み k の推定) */
                const double (*cent_fin)[2] = cent;
                double kfit = 0.0; bool fitted = false;
                if (P->estimate_distortion && nm >= 3) {
                    /* 一致した星について  r = f * tan(角) + k * r^3  を最小二乗で解く
                       r: 歪んだ画像座標の中心からの距離 (幅/2 で規格化), tan: カタログ星の光軸からの角の tan */
                    double Stt = 0, Str = 0, Srr = 0, Sbt = 0, Sbr = 0;
                    for (int m = 0; m < nm; m++) {
                        double vx = 0, vy = 0, vz = 0;
                        for (int d = 0; d < 3; d++) { vx += R[0][d]*mc_v[m][d]; vy += R[1][d]*mc_v[m][d]; vz += R[2][d]*mc_v[m][d]; }
                        double t = hypot(vy, vz) / vx;
                        double dy = cent_in[mi_idx[m]][0] - height / 2.0, dx = cent_in[mi_idx[m]][1] - width / 2.0;
                        double r = hypot(dy, dx) / width * 2.0, r3 = r * r * r;
                        Stt += t*t; Str += t*r3; Srr += r3*r3; Sbt += t*r; Sbr += r*r3;
                    }
                    double det = Stt * Srr - Str * Str;
                    if (fabs(det) > 1e-18) {
                        double f = (Sbt * Srr - Str * Sbr) / det, k = (Stt * Sbr - Str * Sbt) / det;
                        if (isfinite(f) && isfinite(k) && f > 0 && fabs(k) < 0.3) {
                            f = f / (1.0 - k);
                            fov = 2.0 * atan(1.0 / f); kfit = k; fitted = true;
                            undistort_centroids(cent_in, n_in, height, width, k, cent_f);
                            cent_fin = (const double (*)[2])cent_f;
                        }
                    }
                }
                if (!fitted) {
                    /* 一致した星どうしの角度の比でFOVを補正する */
                    double sum = 0; int np_ = 0;
                    for (int a = 0; a < nm; a++) for (int b = a + 1; b < nm; b++) {
                        double d1 = 0, d2 = 0;
                        for (int d = 0; d < 3; d++) {
                            d1 += (mi_v[a][d]-mi_v[b][d])*(mi_v[a][d]-mi_v[b][d]);
                            d2 += (mc_v[a][d]-mc_v[b][d])*(mc_v[a][d]-mc_v[b][d]);
                        }
                        sum += angle_from_distance(sqrt(d2)) / angle_from_distance(sqrt(d1)); np_++;
                    }
                    fov *= sum / np_;
                }

                /* 残差: 補正後のFOVで作ったベクトルを天球に戻して、カタログ星との距離を測る */
                vectors_of(cent_fin, mi_idx, nm, height, width, fov, mi_v);
                double dist[MAX_CENT];
                for (int m = 0; m < nm; m++) {
                    for (int a = 0; a < 3; a++)
                        fin_v[m][a] = R[0][a]*mi_v[m][0] + R[1][a]*mi_v[m][1] + R[2][a]*mi_v[m][2];
                    double s2 = 0; for (int d = 0; d < 3; d++) s2 += (fin_v[m][d]-mc_v[m][d])*(fin_v[m][d]-mc_v[m][d]);
                    dist[m] = sqrt(s2);
                }
                for (int i = 1; i < nm; i++) { double x = dist[i]; int j = i - 1; while (j >= 0 && dist[j] > x) { dist[j+1] = dist[j]; j--; } dist[j+1] = x; }
                int p90 = (int)(0.9 * (nm - 1));
                double sq = 0;
                for (int m = 0; m < nm; m++) { double an = angle_from_distance(dist[m]); sq += an * an; }
                res->status = MATCH_FOUND; res->ra = ra; res->dec = dec; res->roll = roll; res->fov = R2D(fov); res->distortion = kfit;
                res->p90e = R2D(angle_from_distance(dist[p90])) * 3600.0;
                res->maxe = R2D(angle_from_distance(dist[nm - 1])) * 3600.0;
                res->rmse = R2D(sqrt(sq / nm)) * 3600.0;
                res->matches = nm; res->prob = prob * db->num_patterns;
                memcpy(res->R, R, sizeof R);
                return MATCH_FOUND;
            }
        }
    }
    res->status = status;
    return status;
}
