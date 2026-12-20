/*
 * autoexp.h -- 自動露出 (CedarServer の detect_engine.rs / calibrator.rs の運用モードを C に移植)
 *
 *   Copyright (c) 2024-2026 Steven Rosenthal smr@dt3.org (CedarServer, 原著作物)
 *   Derived from CedarServer, licensed under FSL-1.1-MIT. See LICENSE-cedar-detect.md.
 *
 * 考え方: 検出した星の数 (移動平均) を目標 (既定 20) に合わせる。
 *   星の数 ∝ 露出時間 と見なし、補正は半分だけ効かせる (移動平均の遅れによる行き過ぎ防止)。
 * 使い方:
 *   ae_init(&ae, 0.1);                                  // 初期露出 100 ms
 *   // 校正 (任意): 1 枚撮る → e = ae_calibrate_step(&ae, n_stars, exp) を 2 回繰り返す → ae_set_baseline(&ae, e)
 *   // 運用: 毎フレーム  next_exp = ae_next(&ae, n_stars, exp, mean_bg, noise, sigma, accurate);
 *   //   mean_bg: 画像中央の正方形 (一辺 = 高さ/2) の平均画素値。noise: sd_estimate_noise()
 */
#ifndef AUTOEXP_H
#define AUTOEXP_H
#include <math.h>

typedef struct {
    double goal;           /* 目標の星の数 */
    double alpha;          /* 移動平均の重み (新しい値の) と補正の効かせ方 */
    double min_s, max_s;   /* 露出時間の上下限 [s] */
    double initial_s;      /* 初期露出 */
    double baseline_s;     /* 校正で決めた基準露出 (have_baseline のとき有効) */
    int    have_baseline;
    double ema; int ema_valid;
    double good_s; int have_good;   /* 「星の数がちょうど良かった」露出 (フォールバック用) */
    int    low_run, lost_limit;     /* 星 4 個未満が続いたフレーム数 / これを超えたら校正のやり直しを要求 (追加機能) */
} ae_t;

static void ae_init(ae_t *a, double initial_s) {
    a->goal = 20.0; a->alpha = 0.5; a->min_s = 1e-5; a->max_s = 1.0;
    a->initial_s = initial_s; a->baseline_s = initial_s; a->have_baseline = 0;
    a->ema = 0.0; a->ema_valid = 0; a->good_s = 0.0; a->have_good = 0;
    a->low_run = 0; a->lost_limit = 8;
}
/* 星が長く見えない (スルー中ではなく、露出が合っていない) と判断したら 1。呼び出し側で校正をやり直す。 */
static int ae_needs_recal(const ae_t *a) { return a->low_run >= a->lost_limit; }
static void ae_set_baseline(ae_t *a, double s) { a->baseline_s = s; a->have_baseline = 1; a->ema_valid = 0; a->have_good = 0; }

/* これより背景が明るいと、露出を延ばしても (検出できる程度に暗い星が) 飽和してしまい意味がない。 */
static double ae_brightness_limit(double sigma, double noise) { return 255.0 - sigma * noise; }

/* 校正の 1 ステップ: 露出 ÷ (星数/目標)。2 回繰り返して baseline にする。 */
static double ae_calibrate_step(const ae_t *a, int n_stars, double exp_s) {
    double frac = (n_stars > 1 ? n_stars : 1) / a->goal;
    double e = exp_s / frac;
    return e > a->max_s ? a->max_s : (e < a->min_s ? a->min_s : e);
}

static double ae_clamp(const ae_t *a, double e) { return e < a->min_s ? a->min_s : (e > a->max_s ? a->max_s : e); }

/* 1 フレーム処理して、次の露出 [s] を返す。 */
static double ae_next(ae_t *a, int n_stars, double prev_s, double mean_bg, double noise, double sigma, int accurate) {
    double base = a->have_baseline ? a->baseline_s : a->initial_s;
    double fallback = a->have_good ? a->good_s : base;      /* 戻り先: 「良かった」露出 > 校正した基準 (無ければ初期値) */
    double next = prev_s;
    if (n_stars < 4) a->low_run++; else a->low_run = 0;
    if (n_stars < 4) {                       /* 望遠鏡が動いている最中など: 平均は更新せず、既知の良い露出に戻す */
        next = fallback;
    } else if (accurate) {
        a->ema = a->ema_valid ? a->alpha * n_stars + (1.0 - a->alpha) * a->ema : (double)n_stars;
        a->ema_valid = 1;
        if (a->ema < 4.0) {
            next = fallback;
        } else {
            double frac = a->ema / a->goal;
            if (frac < 1.0 && mean_bg > ae_brightness_limit(sigma, noise)) {
                next = fallback;
            } else if (frac < 0.8 || frac > 1.6) {
                next = prev_s / pow(frac, a->alpha);
                if (a->have_baseline) {
                    if (next < base / 8.0) next = base / 8.0;
                    if (next > base * 8.0) next = base * 8.0;
                }
            } else {
                a->good_s = prev_s; a->have_good = 1;
            }
        }
    }
    return ae_clamp(a, next);
}
#endif
