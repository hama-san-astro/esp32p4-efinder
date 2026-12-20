/*
 * star_detect.h -- 星検出 (C ポート)
 *
 * CedarDetect (https://github.com/smroid/cedar-detect) の get_stars_from_image() を
 * binning=1 の場合について C に移植したもの。
 *
 *   Copyright (c) 2025-2026 Steven Rosenthal smr@dt3.org  (CedarDetect, 原著作物)
 *   This is a derivative work of CedarDetect, which is licensed under the
 *   Functional Source License, Version 1.1, MIT Future License (FSL-1.1-MIT).
 *   The same terms apply to this file. See LICENSE-cedar-detect.md.
 *   "Cedar" and "Cedar Detect" are trademarks of Steven Rosenthal.
 *
 * 入力:  8bit グレースケール画像 (行優先, stride = width)
 * 出力:  星の重心 (画像の左上角が (0,0)、左上画素の中心が (0.5,0.5))、明るい順
 *
 * 原版との違い (結果は同じになるよう作ってある):
 *   - 候補の連結は union-find で行う (原版は blob のベクタを譲渡する)。
 *     重心計算に使うのは blob の外接矩形だけなので、結果は同じ。
 *   - 動的メモリ確保なし。上限を超えた分は捨てて、sd_stats_t に回数を記録する。
 *   - binning (2,4,8) は未対応。
 *
 * 単位: 画素値は uint8_t、重心などは double (候補数が少ないので負荷は小さい)。
 */
#ifndef STAR_DETECT_H
#define STAR_DETECT_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef SD_MAX_CAND
#define SD_MAX_CAND 2048      /* 1D 走査で見つかる候補の上限 */
#endif
#ifndef SD_MAX_STARS_INT
#define SD_MAX_STARS_INT 512  /* ソート前に保持する星の上限 */
#endif

typedef struct {
    double  x, y;             /* 重心。左上画素の中心が (0.5, 0.5) */
    uint8_t peak;             /* 領域内の最大画素値 (背景を引かない) */
    double  brightness;       /* 背景を引いた合計値 */
    uint16_t num_saturated;   /* 255 の画素数 */
    int     seq;              /* 内部用 (同値ソートの安定化) */
} sd_star_t;

typedef struct { uint16_t x, y; uint8_t replacement; } sd_hot_t;

typedef struct {
    int n_candidates;         /* ホットピクセル除外後の候補数 */
    int n_blobs;
    int n_hot_total;          /* 検出したホットピクセル総数 (配列に入りきらなくても数える) */
    int cand_overflow;        /* SD_MAX_CAND 超過で捨てた候補数 (0 であるべき) */
    int star_overflow;        /* SD_MAX_STARS_INT 超過で捨てた星の数 */
} sd_stats_t;

/* ------------------------------------------------------------------------- */
/* ノイズ推定                                                                 */
/* ------------------------------------------------------------------------- */

typedef struct { double mean, stddev; } sd_hstats_t;

static sd_hstats_t sd_stats_for_histogram(const uint32_t *h) {
    sd_hstats_t r = {0.0, 0.0};
    uint32_t count = 0, first = 0;
    for (int i = 0; i < 256; i++) { count += h[i]; first += h[i] * (uint32_t)i; }
    if (count == 0) return r;
    double mean = (double)first / (double)count, second = 0.0;
    for (int i = 0; i < 256; i++) second += (double)h[i] * ((double)i - mean) * ((double)i - mean);
    r.mean = mean; r.stddev = sqrt(second / (double)count);
    return r;
}

static void sd_trim_histogram(uint32_t *h, uint32_t keep) {
    uint32_t count = 0;
    for (int i = 0; i < 256; i++) {
        uint32_t b = h[i];
        if (count + b > keep) h[i] -= count + b - keep;
        count += h[i];
    }
}

static void sd_remove_stars_from_histogram(uint32_t *h, double sigma) {
    uint32_t n = 0;
    for (int i = 0; i < 256; i++) n += h[i];
    uint32_t copy[256];
    memcpy(copy, h, sizeof copy);
    sd_trim_histogram(copy, n * 9 / 10);
    sd_hstats_t s = sd_stats_for_histogram(copy);
    double cut = s.mean + sigma * (s.stddev > 1.0 ? s.stddev : 1.0);
    size_t cutoff = (size_t)cut;
    for (size_t i = 0; i < 256; i++) if (i >= cutoff) h[i] = 0;
}

/* 画像内の 15 か所 (幅 cut_size の横 1 行) から、星を除いた標準偏差を求め、
 * 一番暗い所の値を返す。 */
static double sd_estimate_noise(const uint8_t *img, int w, int h) {
    uint32_t W = (uint32_t)w, H = (uint32_t)h;
    uint32_t cut = W / 4 < 50 ? W / 4 : 50;
    double best_mean = 0, best_std = 0; int have = 0;
    for (uint32_t vert = 1; vert <= 5; vert++) {
        uint32_t y = H * vert / 6;
        for (uint32_t horiz = 1; horiz <= 3; horiz++) {
            uint32_t x = W * horiz / 4 - cut / 2;
            uint32_t hist[256] = {0};
            for (uint32_t i = 0; i < cut; i++) hist[img[(size_t)y * W + x + i]]++;
            sd_remove_stars_from_histogram(hist, 8.0);
            sd_hstats_t s = sd_stats_for_histogram(hist);
            if (!have || s.mean < best_mean) { best_mean = s.mean; best_std = s.stddev; have = 1; }
        }
    }
    return best_std;
}

/* ------------------------------------------------------------------------- */
/* 1D ゲート                                                                  */
/* ------------------------------------------------------------------------- */

static int sd_gate_1d(const uint8_t *g, int sn2, int sn3) {
    int lb = g[0], lm = g[1], l = g[2], c = g[3], r = g[4], rm = g[5], rb = g[6];
    if (c + c - (lb + rb) < sn2) return 0;
    if (l > c || c < r) return 0;
    if (lm >= c || c <= rm) return 0;
    if (l == c && lm > r) return 0;
    if (c == r && l <= rm) return 0;
    int bd = lb - rb; if (bd < 0) bd = -bd;
    if (bd > sn3) return 0;
    return 1;
}

static int sd_f2i16(double v) { return v >= 32767.0 ? 32767 : (v <= -32768.0 ? -32768 : (int)v); }

/* ------------------------------------------------------------------------- */
/* ホットピクセル判定                                                         */
/* ------------------------------------------------------------------------- */

enum { SD_DARK = 0, SD_BRIGHT = 1, SD_HOT = 2 };

static int sd_classify_pixel(const uint8_t *ga, const uint8_t *g, const uint8_t *gb,
                             int sn2, int min_neighbor_excess_8, uint8_t *val) {
    int lb = g[0], c = g[3], rb = g[6];
    int est_bg_2 = lb + rb;
    if (c + c - est_bg_2 < sn2) { *val = g[3]; return SD_DARK; }
    int lm = g[1], l = g[2], r = g[4], rm = g[5];
    int u = ga[3], d = gb[3];
    int bg_c4 = est_bg_2 + lm + rm;
    int bg_a4 = ga[0] + ga[1] + ga[5] + ga[6];
    int bg_b4 = gb[0] + gb[1] + gb[5] + gb[6];
    int n4 = (4 * l - bg_c4) + (4 * r - bg_c4) + (4 * u - bg_a4) + (4 * d - bg_b4);
    int c4 = 4 * c - bg_c4;
    int th8 = c4 > min_neighbor_excess_8 ? c4 : min_neighbor_excess_8;
    if (2 * n4 <= th8) { *val = (uint8_t)((l + r + u + d) / 4); return SD_HOT; }
    *val = g[3];
    return SD_BRIGHT;
}

/* ------------------------------------------------------------------------- */
/* 2D ゲート・明るさ・重心                                                    */
/* ------------------------------------------------------------------------- */

typedef struct { int l, t, w, h; } sd_rect_t;       /* l,t: 左上、w,h: 幅・高さ */
#define RIGHT(r)  ((r).l + (r).w - 1)
#define BOTTOM(r) ((r).t + (r).h - 1)

typedef struct { int sum, cnt, mn, mx; } sd_acc_t;

/* 矩形の外周 (1 画素幅) を走査して合計・個数・最小・最大を求める。 */
static sd_acc_t sd_perimeter(const uint8_t *img, int W, sd_rect_t r, int skip_corners) {
    sd_acc_t a = {0, 0, 255, 0};
    int right = RIGHT(r), bottom = BOTTOM(r);
#define SD_ADD(X, Y) do { \
        if (!(skip_corners && ((X) == r.l || (X) == right) && ((Y) == r.t || (Y) == bottom))) { \
            int p_ = img[(size_t)(Y) * W + (X)]; \
            a.sum += p_; a.cnt++; if (p_ < a.mn) a.mn = p_; if (p_ > a.mx) a.mx = p_; } } while (0)
    for (int x = r.l; x <= right; x++) SD_ADD(x, r.t);
    if (bottom > r.t) {
        for (int y = r.t + 1; y < bottom; y++) {
            SD_ADD(r.l, y);
            if (r.w > 1) SD_ADD(right, y);
        }
        for (int x = r.l; x <= right; x++) SD_ADD(x, bottom);
    }
#undef SD_ADD
    return a;
}

static double sd_rect_mean(const uint8_t *img, int W, sd_rect_t r) {
    int sum = 0, cnt = 0;
    for (int y = r.t; y <= BOTTOM(r); y++)
        for (int x = r.l; x <= RIGHT(r); x++) { sum += img[(size_t)y * W + x]; cnt++; }
    return (double)sum / (double)cnt;
}

static void sd_compute_brightness(const uint8_t *img, int W, sd_rect_t bb,
                                  double *brightness, uint16_t *nsat, uint8_t *peak) {
    sd_acc_t p = sd_perimeter(img, W, bb, 0);
    double bg = (double)p.sum / (double)p.cnt;
    double sum = 0.0; uint16_t sat = 0; uint8_t pk = 0;
    for (int y = bb.t + 1; y <= BOTTOM(bb) - 1; y++)
        for (int x = bb.l + 1; x <= RIGHT(bb) - 1; x++) {
            uint8_t v = img[(size_t)y * W + x];
            if (v == 255) sat++;
            if (v > pk) pk = v;
            sum += (double)v - bg;
        }
    *brightness = sum > 0.0 ? sum : 0.0; *nsat = sat; *peak = pk;
}

static void sd_compute_centroid(const uint8_t *img, int W, sd_rect_t bb, double noise,
                                double *cx, double *cy) {
    sd_acc_t p = sd_perimeter(img, W, bb, 0);
    double bg = (double)p.sum / (double)p.cnt;
    double th = bg + 1.0 * noise;
    double ws = 0.0, wx = 0.0, wy = 0.0;
    for (int y = bb.t; y <= BOTTOM(bb); y++)
        for (int x = bb.l; x <= RIGHT(bb); x++) {
            double wgt = (double)img[(size_t)y * W + x] - th;
            if (wgt < 0.0) wgt = 0.0;
            ws += wgt; wx += wgt * x; wy += wgt * y;
        }
    if (ws <= 0.0) {
        *cx = bb.l + (bb.w - 1) / 2.0; *cy = bb.t + (bb.h - 1) / 2.0;
        return;
    }
    *cx = wx / ws; *cy = wy / ws;
}

/* blob の外接矩形 (core) から 2D 判定を行い、星なら 1 を返す。 */
static int sd_gate_2d(const uint8_t *img, int W, int H, int x0, int x1, int y0, int y1,
                      double noise, double sigma, int max_size, sd_star_t *out) {
    int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
    if (cw > max_size || ch > max_size) return 0;
    if (x0 - 3 < 0 || x1 + 3 >= W || y0 - 3 < 0 || y1 + 3 >= H) return 0;

    sd_rect_t core = {x0, y0, cw, ch};
    sd_rect_t neighbors = {x0 - 1, y0 - 1, cw + 2, ch + 2};
    sd_rect_t margin = {x0 - 2, y0 - 2, cw + 4, ch + 4};
    sd_rect_t perim = {x0 - 3, y0 - 3, cw + 6, ch + 6};

    double core_mean = sd_rect_mean(img, W, core);
    if (cw >= 3 && ch >= 3) {
        sd_acc_t o = sd_perimeter(img, W, core, 0);
        double outer = (double)o.sum / (double)o.cnt;
        if (core_mean < outer) return 0;
    }
    sd_acc_t nb = sd_perimeter(img, W, neighbors, 1);
    if (core_mean < (double)nb.sum / (double)nb.cnt) return 0;
    sd_acc_t mg = sd_perimeter(img, W, margin, 0);
    if (core_mean <= (double)mg.sum / (double)mg.cnt) return 0;
    sd_acc_t pm = sd_perimeter(img, W, perim, 0);
    double bg = (double)pm.sum / (double)pm.cnt;
    if ((double)(pm.mx - pm.mn) > 1.5 * sigma * noise) return 0;
    if (core_mean - bg < sigma * noise) return 0;

    double br, cx, cy; uint16_t ns; uint8_t pk;
    sd_compute_brightness(img, W, margin, &br, &ns, &pk);
    sd_compute_centroid(img, W, margin, noise, &cx, &cy);
    out->x = cx + 0.5; out->y = cy + 0.5;
    out->peak = pk; out->brightness = br; out->num_saturated = ns;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* 本体                                                                       */
/* ------------------------------------------------------------------------- */

static int sd_star_cmp(const void *a, const void *b) {
    const sd_star_t *s = a, *t = b;
    if (s->brightness > t->brightness) return -1;
    if (s->brightness < t->brightness) return 1;
    return s->seq - t->seq;                 /* 同値は元の順 (安定ソート相当) */
}

static int16_t sd_cx[SD_MAX_CAND], sd_cy[SD_MAX_CAND], sd_par[SD_MAX_CAND];
static int16_t sd_bx0[SD_MAX_CAND], sd_bx1[SD_MAX_CAND], sd_by0[SD_MAX_CAND], sd_by1[SD_MAX_CAND];
static sd_star_t sd_tmp[SD_MAX_STARS_INT];

static int sd_find(int i) {
    while (sd_par[i] != i) { sd_par[i] = sd_par[sd_par[i]]; i = sd_par[i]; }
    return i;
}

/*
 * 星検出。戻り値は out に書いた星の数 (最大 max_out、明るい順)。
 *   noise : sd_estimate_noise() の値
 *   sigma : 検出しきい値 (ノイズの何倍か)。原版の典型値は 5〜10。
 *   hot   : ホットピクセルの出力先 (不要なら NULL / max_hot=0)
 */
static int sd_detect(const uint8_t *img, int W, int H, double noise, double sigma,
                     sd_star_t *out, int max_out, sd_hot_t *hot, int max_hot,
                     sd_stats_t *st) {
    sd_stats_t dummy; if (!st) st = &dummy;
    memset(st, 0, sizeof *st);

    if (noise < 0.2) noise = 0.2;
    int sn2 = sd_f2i16(2.0 * sigma * noise + 0.5); if (sn2 < 2) sn2 = 2;
    int sn3 = sd_f2i16(3.0 * sigma * noise + 0.5); if (sn3 < 3) sn3 = 3;
    int mne8 = sd_f2i16(8.0 * 1.5 * 2.345 * noise + 0.5);
    int max_size = W / 100;

    /* --- 1D 走査 (+ ホットピクセル除外) --- */
    int n = 0;
    for (int y = 3; y < H - 3; y++) {
        const uint8_t *row = img + (size_t)y * W;
        uint8_t row_min = 255;
        for (int i = 0; i < W; i += 64) if (row[i] < row_min) row_min = row[i];
        int thr = row_min + (int)((uint8_t)sn2 / 2); if (thr > 255) thr = 255;
        for (int x = 3; x < W - 3; x++) {
            if (row[x] < thr) continue;
            if (!sd_gate_1d(row + x - 3, sn2, sn3)) continue;
            uint8_t val;
            int t = sd_classify_pixel(row - W + x - 3, row + x - 3, row + W + x - 3, sn2, mne8, &val);
            if (t == SD_HOT) {
                if (hot && st->n_hot_total < max_hot) {
                    hot[st->n_hot_total].x = (uint16_t)x; hot[st->n_hot_total].y = (uint16_t)y;
                    hot[st->n_hot_total].replacement = val;
                }
                st->n_hot_total++;
                continue;                 /* 明るい画素が無く、ホットだけ → 候補を捨てる */
            }
            if (n >= SD_MAX_CAND) { st->cand_overflow++; continue; }
            sd_cx[n] = (int16_t)x; sd_cy[n] = (int16_t)y; n++;
        }
    }
    st->n_candidates = n;

    /* --- 候補の連結 (縦方向に隣り合う候補をまとめる) --- */
    for (int i = 0; i < n; i++) sd_par[i] = (int16_t)i;
    int rs = 0;
    for (int i = 0; i < n; i++) {
        int y = sd_cy[i];
        while (rs < i && sd_cy[rs] < y - 1) rs++;
        for (int j = rs; j < i && sd_cy[j] == y - 1; j++) {
            int dx = sd_cx[j] - sd_cx[i];
            if (dx >= -3 && dx <= 3) {
                int a = sd_find(i), b = sd_find(j);
                if (a != b) { if (a < b) sd_par[b] = (int16_t)a; else sd_par[a] = (int16_t)b; }
            }
        }
    }
    for (int i = 0; i < n; i++) { sd_bx0[i] = sd_by0[i] = 32767; sd_bx1[i] = sd_by1[i] = -1; }
    for (int i = 0; i < n; i++) {
        int r = sd_find(i);
        if (sd_cx[i] < sd_bx0[r]) sd_bx0[r] = sd_cx[i];
        if (sd_cx[i] > sd_bx1[r]) sd_bx1[r] = sd_cx[i];
        if (sd_cy[i] < sd_by0[r]) sd_by0[r] = sd_cy[i];
        if (sd_cy[i] > sd_by1[r]) sd_by1[r] = sd_cy[i];
    }

    /* --- blob ごとの 2D 判定 --- */
    int ns = 0;
    for (int i = 0; i < n; i++) {
        if (sd_find(i) != i) continue;
        st->n_blobs++;
        sd_star_t s;
        if (!sd_gate_2d(img, W, H, sd_bx0[i], sd_bx1[i], sd_by0[i], sd_by1[i],
                        noise, sigma, max_size, &s)) continue;
        if (ns >= SD_MAX_STARS_INT) { st->star_overflow++; continue; }
        s.seq = ns; sd_tmp[ns++] = s;
    }
    qsort(sd_tmp, (size_t)ns, sizeof sd_tmp[0], sd_star_cmp);
    int m = ns < max_out ? ns : max_out;
    for (int i = 0; i < m; i++) out[i] = sd_tmp[i];
    return m;
}

#endif /* STAR_DETECT_H */
