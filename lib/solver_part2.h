#pragma once
/* solver_part2.h : 辞書引き・近傍星・投影・照合・回転行列 (solver_part.h の続き)
 * cedar-solve (master 607e3f8) の該当関数と出力が一致することをテスト済み。 */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include "solver_part.h"

typedef struct {
    uint32_t        n_stars;
    uint32_t        n_table;          /* pattern_catalog の行数（ハッシュ表のサイズ） */
    const float    *star_table;       /* n_stars x 6 : ra, dec, x, y, z, mag */
    const uint16_t *pattern_catalog;  /* n_table x 4 : 星の番号 (全て0の行 = 空き) */
    const uint16_t *key_hash16;       /* n_table, NULL可 */
    const uint16_t *largest_edge_h;   /* n_table, float16のビット列 (ミリラジアン), NULL可 */
    int             bins;             /* pattern_bins */
    bool            linear_probe;     /* hash_table_type == linear_probe */
    uint32_t        num_patterns;     /* 辞書に登録されたパターン総数 (表のサイズとは別) */
    bool            presorted;        /* presort_patterns */
    int             verification_stars;   /* verification_stars_per_fov */
    float           pattern_max_error;
    float           min_fov_deg, max_fov_deg;
} database_t;

static float half_to_float(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1f, m = h & 0x3ff;
    float v;
    if (e == 0)       v = ldexpf((float)m, -24);
    else if (e == 31) v = m ? NAN : INFINITY;
    else              v = ldexpf((float)(m | 0x400), (int)e - 25);
    return s ? -v : v;
}

/* ---------- キー → ハッシュ → 表の位置 ---------- */
static uint64_t compute_key_hash(const int key[5], uint64_t bins) {
    uint64_t h = 0, p = 1;
    for (int i = 0; i < 5; i++) { h += (uint64_t)key[i] * p; p *= bins; }
    return h;                                   /* uint64で自然にラップ */
}
static uint64_t key_hash_to_index(uint64_t h, uint64_t size, bool linear) {
    return linear ? (h % size) : ((h * 2654435761ULL) % size);
}

/* 空き行（4要素とも0）に当たるまでプローブして、途中の行番号を全部返す */
#define MAX_PROBE 512
static int table_indices(const database_t *db, uint64_t hash_index,
                         uint32_t *out, int max_out) {
    uint64_t n = db->n_table;
    int cnt = 0;
    for (uint64_t c = 0; c < n; c++) {
        uint64_t i = db->linear_probe ? (hash_index + c) % n
                                      : (hash_index + c * c) % n;
        const uint16_t *r = &db->pattern_catalog[i * 4];
        if (!(r[0] | r[1] | r[2] | r[3])) return cnt;
        if (cnt >= max_out) return -1;
        out[cnt++] = (uint32_t)i;
    }
    return cnt;
}

typedef struct { uint32_t row; double edges[6]; double vec[4][3]; } cand_t;

/* fov_estimate / fov_max_error は「無し」のとき負の値を渡す */
static int get_all_patterns(const database_t *db, uint64_t key_hash, uint64_t hash_index,
                            double image_largest_edge, double fov_estimate,
                            double fov_max_error, cand_t *out, int max_out) {
    uint32_t inds[MAX_PROBE];
    int n = table_indices(db, hash_index, inds, MAX_PROBE);
    if (n <= 0) return n;
    int k = 0;
    for (int a = 0; a < n; a++) {
        uint32_t row = inds[a];
        if (db->key_hash16 && db->key_hash16[row] != (uint16_t)(key_hash & 0xffff)) continue;
        if (db->largest_edge_h && fov_estimate >= 0 && fov_max_error >= 0) {
            double le  = half_to_float(db->largest_edge_h[row]);
            double fov2 = le / image_largest_edge * fov_estimate / 1000.0;
            if (!(fabs(fov2 - fov_estimate) < fov_max_error)) continue;
        }
        if (k >= max_out) return -1;
        cand_t *c = &out[k++];
        c->row = row;
        for (int s = 0; s < 4; s++) {
            const float *st = &db->star_table[(size_t)db->pattern_catalog[row * 4 + s] * 6];
            for (int d = 0; d < 3; d++) c->vec[s][d] = st[2 + d];
        }
        double e[6];
        for (int m = 0; m < 6; m++) {
            const double *p = c->vec[EI[m]], *q = c->vec[EJ[m]];
            double dd = sqrt((p[0]-q[0])*(p[0]-q[0]) + (p[1]-q[1])*(p[1]-q[1])
                           + (p[2]-q[2])*(p[2]-q[2]));
            e[m] = 2.0 * asin(0.5 * dd);
        }
        for (int i = 1; i < 6; i++) {
            double x = e[i]; int j = i - 1;
            while (j >= 0 && e[j] > x) { e[j+1] = e[j]; j--; }
            e[j+1] = x;
        }
        memcpy(c->edges, e, sizeof e);
    }
    return k;
}

/* ---------- 近傍のカタログ星（番号の昇順 = 明るい順） ---------- */
static int get_nearby_stars(const database_t *db, const double v[3], double radius,
                            uint32_t *out, int max_out) {
    /* 星表は float なので比較も float で行う (P4 の FPU は単精度。 double だと 2 万星 × 数十サイクルのソフト計算になる)。
     * 円の縁すれすれの星だけ判定が変わりうるが、 その星は次の投影で画像の外になる位置なので影響しない。 */
    const float vx = (float)v[0], vy = (float)v[1], vz = (float)v[2];
    const float d = (float)(2.0 * sin(radius / 2.0)), d2 = d * d;
    int cnt = 0;
    const float *s = &db->star_table[2];
    for (uint32_t i = 0; i < db->n_stars; i++, s += 6) {
        float dx = s[0] - vx;
        if (dx > d || dx < -d) continue;               /* x だけで先に足切り */
        float dy = s[1] - vy, dz = s[2] - vz;
        if (dx*dx + dy*dy + dz*dz <= d2) {
            if (cnt >= max_out) return -1;
            out[cnt++] = i;
        }
    }
    return cnt;
}

/* ---------- カメラ座標系のベクトル → 画素座標 ---------- */
static void compute_centroids(const double vec[][3], int n, int height, int width,
                              double fov_rad, double cent[][2], bool *keep) {
    double scale = -width / 2.0 / tan(fov_rad / 2.0);
    for (int i = 0; i < n; i++) {
        cent[i][0] = scale * vec[i][2] / vec[i][0] + height / 2.0;   /* y */
        cent[i][1] = scale * vec[i][1] / vec[i][0] + width  / 2.0;   /* x */
        keep[i] = cent[i][0] > 0 && cent[i][1] > 0 &&
                  cent[i][0] < height && cent[i][1] < width;
    }
}

/* ---------- 画像の星とカタログ星の1対1照合 (cedar-solve masterと同じ重複除去順) ----------
 * 戻り値: 一致数。out[k] = {画像の番号, カタログ側の番号}、画像の番号の昇順 */
#define MAX_MATCH_STARS 512
static int find_centroid_matches(const double img[][2], int n, const double cat[][2], int m,
                                 double r, int out[][2]) {
    if (n > MAX_MATCH_STARS || m > MAX_MATCH_STARS) return -1;
    int best_i[MAX_MATCH_STARS], first_j[MAX_MATCH_STARS];
    for (int j = 0; j < m; j++) best_i[j] = -1;
    for (int i = 0; i < n; i++) first_j[i] = -1;
    /* ① 各カタログ星に、半径内で番号が最小の画像星を割り当てる */
    for (int i = 0; i < n; i++)
        for (int j = 0; j < m; j++) {
            double dy = img[i][0] - cat[j][0], dx = img[i][1] - cat[j][1];
            if (best_i[j] < 0 && sqrt(dy*dy + dx*dx) < r) best_i[j] = i;
        }
    /* ② 各画像星に、①で残った中で番号が最小のカタログ星を割り当てる */
    for (int j = 0; j < m; j++)
        if (best_i[j] >= 0 && first_j[best_i[j]] < 0) first_j[best_i[j]] = j;
    int k = 0;
    for (int i = 0; i < n; i++)
        if (first_j[i] >= 0) { out[k][0] = i; out[k][1] = first_j[i]; k++; }
    return k;
}

/* ---------- 回転行列 R = U*Vt (H = U S Vt) : 極分解をニュートン法で ----------
 * H = Σ image_k * catalog_k^T。必ず double で。 */
static void mat3_cofactor(const double a[3][3], double c[3][3]) {
    c[0][0] =   a[1][1]*a[2][2] - a[1][2]*a[2][1];
    c[0][1] = -(a[1][0]*a[2][2] - a[1][2]*a[2][0]);
    c[0][2] =   a[1][0]*a[2][1] - a[1][1]*a[2][0];
    c[1][0] = -(a[0][1]*a[2][2] - a[0][2]*a[2][1]);
    c[1][1] =   a[0][0]*a[2][2] - a[0][2]*a[2][0];
    c[1][2] = -(a[0][0]*a[2][1] - a[0][1]*a[2][0]);
    c[2][0] =   a[0][1]*a[1][2] - a[0][2]*a[1][1];
    c[2][1] = -(a[0][0]*a[1][2] - a[0][2]*a[1][0]);
    c[2][2] =   a[0][0]*a[1][1] - a[0][1]*a[1][0];
}
static double mat3_fro(const double a[3][3]) {
    double s = 0; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) s += a[i][j]*a[i][j];
    return sqrt(s);
}
static bool find_rotation_matrix(const double (*img)[3], const double (*cat)[3], int n,
                                 double R[3][3]) {
    double X[3][3] = {{0}};
    for (int k = 0; k < n; k++)
        for (int a = 0; a < 3; a++) for (int b = 0; b < 3; b++) X[a][b] += img[k][a] * cat[k][b];
    for (int it = 0; it < 100; it++) {
        double C[3][3]; mat3_cofactor(X, C);
        double det = X[0][0]*C[0][0] + X[0][1]*C[0][1] + X[0][2]*C[0][2];
        if (fabs(det) < 1e-300) return false;
        double nx = mat3_fro(X), nc = mat3_fro(C) / fabs(det);
        double g = sqrt(nc / nx), diff = 0;               /* Higham のスケーリング */
        double Y[3][3];
        for (int a = 0; a < 3; a++) for (int b = 0; b < 3; b++) {
            Y[a][b] = 0.5 * (g * X[a][b] + C[a][b] / det / g);
            diff += (Y[a][b] - X[a][b]) * (Y[a][b] - X[a][b]);
        }
        memcpy(X, Y, sizeof X);
        if (sqrt(diff) < 1e-15 * 3) break;
    }
    memcpy(R, X, sizeof X);
    return true;
}
