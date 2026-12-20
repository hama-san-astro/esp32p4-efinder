/*
 * pipeline.h -- 画像 → 星検出 → plate_solve を、リトライ付きで 1 回にまとめる。
 *
 *   pl_solve_image(): 段 (σ, 使う星の数) を順に試し、最初に解けた時点で返す。
 *   - ノイズ推定は 1 回だけ。
 *   - 前の段と「使う星の集合」が同じなら、解き直さない (時間の無駄なので飛ばす)。
 *   - 全体の時間予算 (total_timeout_ms) を超えたら打ち切る。残り時間を plate_solve に渡す。
 *
 * 前提: solver_part3.h と star_detect.h を先に include しておく。
 */
#ifndef PIPELINE_H
#define PIPELINE_H

typedef struct { double sigma; int max_stars; } pl_step_t;

typedef struct {
    int    status;          /* MATCH_FOUND / NO_MATCH / TIMEOUT / TOO_FEW */
    solve_result_t sol;     /* status==MATCH_FOUND のとき有効 */
    int    step;            /* 解けた段 (0 始まり)。解けなければ -1 */
    int    n_stars;         /* 最後に試した段で solver に渡した星の数 */
    int    solves_run;      /* 実際に plate_solve を呼んだ回数 */
    int    rejected;        /* RMSE が大きすぎて不採用にした解の数 (偽の解の疑い) */
    double noise;
    double ms_detect, ms_solve;
} pl_result_t;

/* 既定の段: σ=8 で 50 個 → σ=5 で 50 個 → σ=5 で 100 個 */
static const pl_step_t PL_DEFAULT_STEPS[3] = { {8.0, 50}, {5.0, 50}, {5.0, 100} };

#ifndef PL_MAX_RMSE_PX
#define PL_MAX_RMSE_PX 2.0         /* 受理条件: 一致した星の残差 RMSE がこの画素数以下 (真の解は 0.6 画素以下) */
#endif
#ifndef PL_ESTIMATE_DIST
#define PL_ESTIMATE_DIST 1         /* 1: 一致した星から FOV と歪み k を推定する (実機のレンズの歪み対策) */
#endif
#ifndef PL_DISTORTION_K0
#define PL_DISTORTION_K0 0.0       /* レンズの歪みの既知の見積り (実機で測ったら入れる)。 0 なら補正なしから探索 */
#endif
#ifndef PL_MAX_STARS
#define PL_MAX_STARS 128           /* solver に渡せる星の上限 (solver_part3.h の MAX_CENT 以下) */
#endif

static sd_star_t pl_st[SD_MAX_STARS_INT];
static double    pl_cent[PL_MAX_STARS][2];
static double    pl_prev[PL_MAX_STARS][2];

static int pl_solve_image(const database_t *db, const uint8_t *img, int w, int h,
                          double fov_est, double fov_err,
                          const pl_step_t *steps, int nsteps,
                          double total_timeout_ms, clock_fn clk, pl_result_t *out) {
    memset(out, 0, sizeof *out);
    out->step = -1; out->status = TOO_FEW;
    double t_start = clk();
    out->noise = sd_estimate_noise(img, w, h);
    out->ms_detect = (clk() - t_start) * 1000.0;
    int prev_n = -1;

    for (int s = 0; s < nsteps; s++) {
        double t0 = clk();
        int want = steps[s].max_stars < PL_MAX_STARS ? steps[s].max_stars : PL_MAX_STARS;
        int n = sd_detect(img, w, h, out->noise, steps[s].sigma, pl_st, want, NULL, 0, NULL);
        out->ms_detect += (clk() - t0) * 1000.0;
        for (int i = 0; i < n; i++) { pl_cent[i][0] = pl_st[i].y; pl_cent[i][1] = pl_st[i].x; }  /* (y, x) */
        out->n_stars = n;
        if (n < 4) { out->status = TOO_FEW; continue; }
        if (n == prev_n && memcmp(pl_cent, pl_prev, (size_t)n * sizeof pl_cent[0]) == 0) continue;  /* 同じ星集合 */
        memcpy(pl_prev, pl_cent, (size_t)n * sizeof pl_cent[0]); prev_n = n;

        double remain = total_timeout_ms - (clk() - t_start) * 1000.0;
        if (remain <= 0.0) { out->status = TIMEOUT; return out->status; }
        solve_params_t P = { fov_est, fov_err, 0.01, 1e-5, remain, clk, 0.002, PL_DISTORTION_K0, PL_ESTIMATE_DIST };
        double t1 = clk();
        plate_solve(db, (const double (*)[2])pl_cent, n, h, w, &P, &out->sol);
        out->ms_solve += (clk() - t1) * 1000.0;
        out->solves_run++;
        out->status = out->sol.status;
        if (out->status == MATCH_FOUND) {
            double px = out->sol.fov * 3600.0 / (double)w;           /* 1 画素 = 何秒角 */
            if (out->sol.rmse > PL_MAX_RMSE_PX * px) { out->rejected++; out->status = NO_MATCH; continue; }
            out->step = s; return out->status;
        }
        if (out->status == TIMEOUT) return out->status;
    }
    return out->status;
}

#endif /* PIPELINE_H */
