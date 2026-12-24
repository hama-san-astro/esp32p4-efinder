// efinder_p4: OV9281 → 自動露出 → 星検出 → plate solve → LX200 (SkySafari)。  ※実機未確認の雛形
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "solver_part3.h"
#include "solver_part4.h"
#include "star_detect.h"
#define PL_DISTORTION_K0 (atof(CONFIG_EF_DIST_K0))   /* レンズの歪みの見積り (menuconfig)。 実機の k のログを見て設定する */
#include "pipeline.h"
#include "autoexp.h"
#include "exp_policy.h"
#include "pipe.h"
#include "cam.h"
#include "net.h"
#include "boresight.h"
#include "track.h"
#include "target.h"
#include "viewer.h"
#include "settings.h"
#include "sdlog.h"
#include "summary.h"

static const char *TAG = "efinder";
static double clk(void) { return esp_timer_get_time() * 1e-6; }

// 辞書: "dict" パーティションを mmap (または PSRAM にコピー) して database_t にする
static database_t DB;
static int dict_open(void) {
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "dict");
    if (!part) { ESP_LOGE(TAG, "partition 'dict' なし"); return -1; }
    uint8_t hdr[T3DB_HEADER_SIZE];
    if (esp_partition_read(part, 0, hdr, sizeof hdr) != ESP_OK) return -2;
    const t3db_header_t *H = (const t3db_header_t *)hdr;
    if (memcmp(H->magic, "T3DB", 4) != 0) { ESP_LOGE(TAG, "辞書が書き込まれていない"); return -3; }
    size_t total = H->total_size;
#if CONFIG_EF_DICT_IN_PSRAM
    uint32_t *copy = heap_caps_aligned_alloc(4, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!copy || esp_partition_read(part, 0, copy, total) != ESP_OK) return -4;
    return t3db_view(copy, total, &DB);
#else
    const void *mp; esp_partition_mmap_handle_t mh;
    if (esp_partition_mmap(part, 0, (total + 0xFFFF) & ~(size_t)0xFFFF, ESP_PARTITION_MMAP_DATA, &mp, &mh) != ESP_OK) return -5;
    return t3db_view(mp, total, &DB);
#endif
}

// 画像中央の正方形 (一辺 = 高さ/2) の平均画素値 (自動露出の「背景が明るすぎないか」の判定用)
static double center_mean(const uint8_t *img, int w, int h) {
    int s = h / 2, x0 = (w - s) / 2, y0 = (h - s) / 2; uint64_t sum = 0;
    for (int y = 0; y < s; y += 2) for (int x = 0; x < s; x += 2) sum += img[(size_t)(y0 + y) * w + x0 + x];
    return (double)sum / ((double)((s + 1) / 2) * ((s + 1) / 2));
}

// 明るさ判定 (bg) は、 EF_BIN2=2 の 2 倍の画素値を 1 と同じ尺度に戻して扱う (しきい値 100/150 や 黒レベル 16 はそのまま使える)
#if CONFIG_EF_BIN2 == 2
#define BG_SCALE 2.0
#else
#define BG_SCALE 1.0
#endif
static double bg_mean(const uint8_t *img, int w, int h) { return center_mean(img, w, h) / BG_SCALE; }
// 画像全体の平均と標準偏差 (レンズを塞いだ暗フレームで、 ノイズ σ を測る用)
static void img_stats(const uint8_t *img, int w, int h, double *mean, double *sd) {
    uint64_t s = 0, s2 = 0; size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) { unsigned v = img[i]; s += v; s2 += (uint64_t)v * v; }
    double m = (double)s / n; *mean = m; *sd = sqrt((double)s2 / n - m * m);
}

static sd_star_t *g_stars; static sd_hot_t *g_hot;
// σ=8 で検出した星の数 (自動露出用。ソルブ側の段に左右されない値)
static int count_stars(const uint8_t *img, int w, int h, double noise) {
    sd_stats_t st; memset(&st, 0, sizeof st);
    return sd_detect(img, w, h, noise, view_sigma_det, g_stars, 64, g_hot, 256, &st);
}

static double g_exp_applied;   // 直近にカメラへ設定した露出 [s]
static double grab_with_exposure(double e_s) {   // 実際の露出 [s] を返す。 露出を変えたときだけ、 数枚捨てる
    int changed = 0;
    if (g_exp_applied <= 0.0 || fabs(e_s - g_exp_applied) > 0.15 * g_exp_applied) {   // 15% 以内の変化は据え置く (暗い空では露出はほぼ変わらない)
        g_exp_applied = cam_set_exposure_s(e_s);
        changed = 1;
    }
    cam_grab(changed ? CONFIG_EF_SKIP_FRAMES : 0);
    return g_exp_applied;
}

// 背景が明るすぎるとき (昼間・薄明・月明かり) は露出を伸ばさない。 星の数だけで決めると、 昼に 0.6 秒まで伸びて真っ白になる。
static double bg_guard(double e, double next, double bg) {
    if (bg >= 150.0) { double m = e * 0.7; return next < m ? next : m; }
    if (bg >= 100.0) return next < e ? next : e;
    return next;
}

static double calibrate(ae_t *ae, double e, int steps) {   // 星の数から基準露出を決める
    for (int i = 0; i < steps; i++) {
        e = grab_with_exposure(e);
        int n = count_stars(cam_img8, cam_w, cam_h, sd_estimate_noise(cam_img8, cam_w, cam_h));
        double e2 = bg_guard(e, ae_calibrate_step(ae, n, e), bg_mean(cam_img8, cam_w, cam_h));
        ESP_LOGI(TAG, "校正 %d: 露出 %.1f ms で星 %d → %.1f ms", i, e * 1e3, n, e2 * 1e3);
        e = e2;
    }
    ae_set_baseline(ae, e);
    return e;
}

// ---- ソルブの並列化: 撮像 = CPU0 のメインループ、 ソルブ = CPU1 のタスク ----
// 星検出の作業領域 (sd_detect / pl_solve_image の static) は 1 か所でしか使えないので、 検出とソルブは必ずこのタスクだけが行う
// (メインが検出するのは、 pipe_wait_idle() のあと = このタスクが止まっているとき)。
typedef struct { const uint8_t *img; unsigned frame; double e, bg; } sjob_t;
typedef struct { unsigned seq; int status; int n8; double e, bg, noise; } sres_t;
static sjob_t g_job;
static sres_t g_res;                       // 直近のジョブの結果 (seq が増えたら新しい)
static pipe_buf_t g_pb;
static TaskHandle_t g_pipe_task;
static SemaphoreHandle_t g_sol_mu;         // g_last_* と照準のずれ (bs_*) を守る
static double g_fov_est, g_fov_err;
static double g_last_ra, g_last_dec, g_last_roll; static int64_t g_last_us;   // 直近の解 (光軸)。 Sync でずれを決めるのに使う
static int g_fails;
static volatile int g_pub_valid;           // LX200 に有効な位置を出しているか (最後に解けてから EF_STALE_MS を超えたら 0 にする)
static volatile int g_n_last;              // 直近の星の数 (表示用)
static volatile unsigned g_solved;         // ソルブしたフレーム数

// 昼間の照準合わせ: 処理後画像の点 (px, py) を、 望遠鏡の向きとして記録する。
//   ソルバーの座標の取り方 (compute_vectors) と同じ: u = (cx - x)*s, w = (cy - y)*s,  s = 2*tan(fov/2)/幅
//   ずれ (u, w) はカメラに固定された量なので、 星が見えない昼間でも決められる。 歪曲は無視 (視野の中心付近では、 影響は小さい)
static void aim_scale(double *s) { *s = 2.0 * tan(g_fov_est * M_PI / 360.0) / (double)cam_w; }
static void aim_apply(double px, double py) {
    double s; aim_scale(&s);
    double u = ((double)cam_w / 2.0 - px) * s, w = ((double)cam_h / 2.0 - py) * s;
    xSemaphoreTake(g_sol_mu, portMAX_DELAY);
    bs_u = u; bs_w = w; bs_active = 1; bs_save();
    xSemaphoreGive(g_sol_mu);
    bs_enable = 1; bs_save_enable();   // 決めたずれを使うには、 デバイス側の反映が必要
    double dx, dy; bs_deg(&dx, &dy);
    ESP_LOGI(TAG, "照準を決めた: 画像の (%.1f, %.1f) → 光軸からのずれ x=%.3f° y=%.3f° (視野 %.2f° で計算。 Sync のデバイス側反映は ON にした)", px, py, dx, dy, g_fov_est);
}

static void pipe_wait_idle(void) { while (pipe_busy(&g_pb)) { esp_task_wdt_reset(); vTaskDelay(1); } }

// ソルブの段 (σ, 使う星の数) を、 ブラウザの選択 (view_step_mode) から作る。 返り値は段の数
static int steps_select(pl_step_t *s) {
    int m = view_step_mode;
    switch (m) {
    case 1:  s[0] = (pl_step_t){5.0, 50}; return 1;
    case 2:  s[0] = (pl_step_t){8.0, 50}; return 1;
    case 3:  s[0] = (pl_step_t){8.0, 50}; s[1] = (pl_step_t){5.0, 50}; return 2;
    case 4:  s[0] = (pl_step_t){view_step_sigma, view_step_n}; return 1;
    default: memcpy(s, PL_DEFAULT_STEPS, 3 * sizeof(pl_step_t)); return 3;
    }
}

static void solve_job(const sjob_t *j) {
    int n8 = 0;
#if CONFIG_EF_EXP_DEFAULT_MS == 0
    n8 = count_stars(j->img, cam_w, cam_h, sd_estimate_noise(j->img, cam_w, cam_h));   // 従来の自動露出用 (σ8 の星数)
#endif
    pl_step_t steps[3]; int ns = steps_select(steps);   // ブラウザで選んだソルブの段
    pl_result_t r;
    pl_solve_image(&DB, j->img, cam_w, cam_h, g_fov_est, g_fov_err, steps, ns, (double)view_solve_tmo_ms, clk, &r);
#if CONFIG_EF_EXP_DEFAULT_MS > 0
    n8 = r.n_stars;                        // ソルブで使った星の数 (検出の二重実行をやめた)
#endif
    g_n_last = n8;
    double pra = r.sol.ra, pdec = r.sol.dec;   // 照準 = 光軸 + Sync で決めたずれ
    xSemaphoreTake(g_sol_mu, portMAX_DELAY);
    if (r.status == MATCH_FOUND) { g_last_ra = r.sol.ra; g_last_dec = r.sol.dec; g_last_roll = r.sol.roll; g_last_us = esp_timer_get_time(); fld_ra = r.sol.ra; fld_dec = r.sol.dec; fld_roll = r.sol.roll; g_pub_valid = 1; bs_apply(r.sol.ra, r.sol.dec, r.sol.roll, &pra, &pdec);
        double sc; aim_scale(&sc); tgt_compute(r.sol.ra, r.sol.dec, r.sol.roll, sc, (double)cam_w / 2.0, (double)cam_h / 2.0); }   // 目標までの「押す向き」
    xSemaphoreGive(g_sol_mu);
    view_sol_status = (r.status == MATCH_FOUND) ? 1 : 0;
    view_ra = pra; view_dec = pdec; view_roll = r.sol.roll; view_rmse = r.sol.rmse; view_solve_ms = r.ms_solve;
    if (r.status == MATCH_FOUND) { g_fails = 0; net_publish(pra, pdec, 1); }
    else if (++g_fails >= 3) { if (g_pub_valid) sm_inval(); g_pub_valid = 0; view_tgt_ok = 0; net_publish(net_lx.ra_deg, net_lx.dec_deg, 0); }
    ESP_LOGI(TAG, "#%u core%d exp=%.1fms bg=%.0f stars=%d status=%d RA=%.4f Dec=%.4f roll=%.2f rmse=%.2f\" k=%.4f fov=%.3f | detect=%.0f solve=%.0f ms (近傍探索 %.1f ms x%d, 辞書引き 平均 %.1f us x%d 回, 組 %d) step=%d runs=%d rej=%d mode=%d stack_free=%u",
             j->frame, (int)xPortGetCoreID(), j->e * 1e3, j->bg, n8, r.status, r.sol.ra, r.sol.dec, r.sol.roll, r.sol.rmse, r.sol.distortion, r.sol.fov, r.ms_detect, r.ms_solve, r.sol.near_ms, r.sol.near_calls, r.sol.dict_samples ? r.sol.dict_us_sum / r.sol.dict_samples : 0.0, r.sol.keys_searched, r.sol.patterns_evaluated, r.step, r.solves_run, r.rejected, (int)view_step_mode, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    if (r.sol.n_pat_s > 0 && r.sol.keys_searched > 2000) {   // 重い失敗のときだけ、 辞書以外の時間の内訳を出す (時計 2 回分は、 測定の空打ち。 辺・キー表・ハッシュの値から引く目安)
        double nc = r.sol.n_clk_s ? r.sol.t_clk / r.sol.n_clk_s : 0.0;
        ESP_LOGI(TAG, "  内訳: 辺 %.1f us, キー表 %.1f us (x%d 組), ハッシュ位置 %.2f us (x%d 個), 時計の空打ち %.2f us",
                 r.sol.t_edge / r.sol.n_pat_s, r.sol.t_keys / r.sol.n_pat_s, r.sol.n_pat_s,
                 r.sol.n_hash_s ? r.sol.t_hash / r.sol.n_hash_s : 0.0, r.sol.n_hash_s, nc);
    }
    sm_add(n8, r.status, j->e, j->bg, r.ms_solve, r.sol.ra, r.sol.dec);
    g_solved++;
    g_res.status = r.status; g_res.n8 = n8; g_res.e = j->e; g_res.bg = j->bg; g_res.noise = r.noise;
    __atomic_store_n(&g_res.seq, g_res.seq + 1, __ATOMIC_RELEASE);   // 結果を書き終えてから seq を見せる
}

static void pipe_task(void *arg) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        sjob_t j = g_job;
        solve_job(&j);
        pipe_done(&g_pb);
    }
}


void app_main(void) {
    sdlog_start();   // ログを SD カードにも書く (EF_SDLOG)。 以後のログがすべて対象
    g_stars = heap_caps_malloc(sizeof(sd_star_t) * SD_MAX_STARS_INT, MALLOC_CAP_SPIRAM);
    g_hot = heap_caps_malloc(sizeof(sd_hot_t) * 256, MALLOC_CAP_SPIRAM);
    int rc = dict_open();
    view_dict_ok = (rc == 0);
    if (rc == 0) { view_star_tab = DB.star_table; view_nstar = DB.n_stars; }   // 星図の出力用
    if (rc) ESP_LOGW(TAG, "dict_open rc=%d (ソルブ不可。 画像表示のみ)", rc); else ESP_LOGI(TAG, "dict OK");
#ifdef CONFIG_EF_VIEW_ONLY
    view_solve_req = 0;                       // 起動時は画像表示のみ (ブラウザの /mode で切り替え)
#else
    view_solve_req = view_dict_ok ? 1 : 0;    // 起動時からソルブ
#endif
    rc = net_start(20000); ESP_LOGI(TAG, "net_start rc=%d (0 以外でもカメラ側は続行)", rc);
    int cfg_gain = cfg_load();   // ブラウザで変えた設定 (ゲイン・露出の方針・ソルブの段・並列)。 NVS は net_start の中で初期化される
    tgt_load();  // 前回の目標 (ブラウザの /goto で決めたもの)
    bs_load();   // 照準のずれ (SkySafari の Sync で決めたもの)。 NVS は net_start の中で初期化される
    trk_init();   // 航跡ログ (PSRAM)。 NVS は net_start の中で初期化される
    rc = view_start(); ESP_LOGI(TAG, "view_start rc=%d (http://192.168.4.1/)", rc);
    rc = cam_start(); if (rc) { ESP_LOGE(TAG, "cam_start rc=%d", rc); return; }
    ESP_LOGI(TAG, "camera %ux%u RAW8 → 処理 %ux%u (EF_BIN2=%d) exposure range [%.3f, %.1f] ms gain=%d", (unsigned)cam_nw, (unsigned)cam_nh, (unsigned)cam_w, (unsigned)cam_h, CONFIG_EF_BIN2, cam_exp_min_s * 1e3, cam_exp_max_s * 1e3, CONFIG_EF_GAIN);

    ae_t ae; ae_init(&ae, CONFIG_EF_INIT_EXP_US * 1e-6);
    ae.min_s = cam_exp_min_s; ae.max_s = cam_exp_max_s;
    if (ae.max_s > 1.0) ae.max_s = 1.0;
    double e = 1e-3;   // まず昼間の明るさ合わせから。 ソルブ開始時に既定の露出 (または星で校正した露出) にする
    int prev_solve = 0, ae_prev = -1;
#if CONFIG_EF_EXP_DEFAULT_MS > 0
    exp_pol_t xp;
    {
        double dmax = cam_exp_max_s < 1.0 ? cam_exp_max_s : 1.0, d = CONFIG_EF_EXP_DEFAULT_MS * 1e-3, m = CONFIG_EF_EXP_MAX_MS * 1e-3;
        if (d > dmax) d = dmax;
        if (d < cam_exp_min_s) d = cam_exp_min_s;
        if (m > dmax) m = dmax;
        if (m > CONFIG_EF_EXP_CAP_MS * 1e-3) m = CONFIG_EF_EXP_CAP_MS * 1e-3;   // 遅れを抑えるための絶対上限
        if (d > m) d = m;
        exp_pol_init(&xp, d, m, CONFIG_EF_EXP_FAIL_FRAMES, CONFIG_EF_EXP_RETURN_FRAMES);
        { double mn = CONFIG_EF_EXP_MIN_MS * 1e-3; if (mn < cam_exp_min_s) mn = cam_exp_min_s; exp_pol_set_min(&xp, mn); }
        ESP_LOGI(TAG, "ソルブの露出: 既定 %.0f ms、 解けないときは %d 回ごとに 2 倍、 上限 %.0f ms (%d 回連続で解けたら既定に戻す)", xp.def * 1e3, CONFIG_EF_EXP_FAIL_FRAMES, xp.max * 1e3, CONFIG_EF_EXP_RETURN_FRAMES);
    }
#endif

    g_fov_est = atof(CONFIG_EF_FOV_EST); g_fov_err = atof(CONFIG_EF_FOV_ERR);
    g_sol_mu = xSemaphoreCreateMutex();
    int pipe_ok = 0;
    {   // ソルブ用のタスク (CPU1) と、 画像バッファの 2 枚目
        uint8_t *spare = heap_caps_malloc((size_t)cam_w * cam_h, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (spare && xTaskCreatePinnedToCore(pipe_task, "solve", CONFIG_EF_PIPE_STACK, NULL, 3, &g_pipe_task, 1) == pdPASS) {
            pipe_init(&g_pb, cam_img8, spare); pipe_ok = 1;
            ESP_LOGI(TAG, "並列処理: ソルブは CPU1 (スタック %d B)。 ブラウザの「並列処理」で切り替え。 現在 %s", CONFIG_EF_PIPE_STACK, view_pipe_req ? "ON" : "OFF");
        } else ESP_LOGW(TAG, "並列処理を開始できない (メモリ不足?)。 ソルブは従来どおり CPU0 で実行する");
    }
    int gain_now = CONFIG_EF_GAIN; view_gain_req = cfg_gain >= 0 ? cfg_gain : gain_now;   // 保存したゲインは、 次のループでカメラに反映される
    unsigned seen = 0, n_grab = 0, n_drop = 0, solved0 = 0; int64_t t_win = esp_timer_get_time();
    int64_t a_grab = 0, a_proc = 0, a_upd = 0; unsigned a_n = 0;   // 表示のみのときの内訳 (マイクロ秒の合計)
    esp_task_wdt_add(NULL);   // 診断用: メインループが 15 秒止まったら、 止まっている場所をバックトレースつきで出して再起動する
    for (unsigned frame = 0;; frame++) {
        esp_task_wdt_reset();
        vTaskDelay(1);   // IDLE0 (と TWDT) にCPU を渡す。 露出が安定するとカメラ待ちが無くなり、 メインが CPU0 を占有し続けるため
        int pipe_on = pipe_ok && view_pipe_req;
        if (!pipe_on && pipe_ok) pipe_wait_idle();   // 並列を切ったとき: 走っているソルブが終わるまで待つ
        if (view_gain_req >= 0 && view_gain_req != gain_now) {   // /param からのゲイン変更。 露出変更と同じく、 数フレームは古い設定のまま届く
            gain_now = view_gain_req; cam_set_ctrl(V4L2_CID_GAIN, gain_now); g_exp_applied = 0;
            ESP_LOGI(TAG, "ゲイン → %d", gain_now);
        }
        if (view_exp_fix_ms > 0) { e = view_exp_fix_ms * 1e-3; if (e < cam_exp_min_s) e = cam_exp_min_s; if (e > cam_exp_max_s) e = cam_exp_max_s; }
        if (view_cfg_reset_req) { view_cfg_reset_req = 0; cfg_reset(); }
        cfg_poll(esp_timer_get_time());
        if (view_aim_req) { view_aim_req = 0; aim_apply(view_aim_px, view_aim_py); }
        {   // ブラウザの十字: 今の照準の、 画像上の位置
            double s; aim_scale(&s);
            xSemaphoreTake(g_sol_mu, portMAX_DELAY); double u = bs_u, w = bs_w; int act = bs_active; xSemaphoreGive(g_sol_mu);
            view_aim_x = act ? (double)cam_w / 2.0 - u / s : -1.0;
            view_aim_y = act ? (double)cam_h / 2.0 - w / s : -1.0;
        }
        if (view_off_clear_req) { view_off_clear_req = 0; xSemaphoreTake(g_sol_mu, portMAX_DELAY); bs_clear(); xSemaphoreGive(g_sol_mu); ESP_LOGI(TAG, "照準のずれを解除"); }
        if (view_sync_mode_req >= 0) { bs_enable = view_sync_mode_req; view_sync_mode_req = -1; bs_save_enable(); ESP_LOGI(TAG, "Sync のデバイス側反映: %s", bs_enable ? "ON" : "OFF"); }
        if (net_sync_req) {   // SkySafari の Sync / Align: 目標との差を、 カメラ座標のずれとして覚える
            xSemaphoreTake(net_mu, portMAX_DELAY); double sra = net_sync_ra, sdec = net_sync_dec; net_sync_req = 0; xSemaphoreGive(net_mu);
            if (!bs_enable) ESP_LOGI(TAG, "Sync を受信 (デバイス側反映は OFF なので、 何もしない)");
            else {
                xSemaphoreTake(g_sol_mu, portMAX_DELAY);
                if (g_last_us && esp_timer_get_time() - g_last_us < 3000000) {
                    int sr = bs_set_from_sync(g_last_ra, g_last_dec, g_last_roll, sra, sdec);
                    if (sr == 0) { bs_save(); double dx, dy; bs_deg(&dx, &dy); ESP_LOGI(TAG, "Sync: 照準のずれ x=%.4f° y=%.4f° を保存", dx, dy); }
                    else ESP_LOGW(TAG, "Sync を無視: %s", sr == -1 ? "目標が視野の反対側" : "ずれが 10° を超える");
                } else ESP_LOGW(TAG, "Sync を無視: 直近 3 秒以内の解がない");
                xSemaphoreGive(g_sol_mu);
            }
        }
        {   // SkySafari の GoTo (:MS#): その座標を目標にする (ブラウザの /goto と同じ扱い。 押す向きの表示・ログに出る)
            static int lxg_prev; static double lxg_ra = -999, lxg_dec = -999;
            xSemaphoreTake(net_mu, portMAX_DELAY); int act = net_lx.slew_active; double gra = net_lx.slew_ra, gdec = net_lx.slew_dec; xSemaphoreGive(net_mu);
            if (act && (!lxg_prev || fabs(gra - lxg_ra) > 1e-4 || fabs(gdec - lxg_dec) > 1e-4)) { lxg_ra = gra; lxg_dec = gdec; tgt_goto_coords(gra, gdec); }
            lxg_prev = act;
        }
        int solve_mode = view_solve_req && view_dict_ok;
        {   // 古い位置を出し続けない: 最後に解けてから EF_STALE_MS を超えたら、 LX200 の位置を無効にする
            int64_t lu; xSemaphoreTake(g_sol_mu, portMAX_DELAY); lu = g_last_us; xSemaphoreGive(g_sol_mu);
            int age = (solve_mode && lu) ? (int)((esp_timer_get_time() - lu) / 1000) : -1;
            view_age_ms = age;
            {   // 航跡ログ: 10 秒ごとに、 解けている間だけ、 LX200 に返している照準点を記録する (解けていない間は欠測)
                static int64_t trk_next_us; int64_t nu = esp_timer_get_time();
                if (solve_mode && g_pub_valid && age >= 0 && age <= CONFIG_EF_STALE_MS && nu >= trk_next_us) {
                    trk_next_us = nu + TRK_PERIOD_S * 1000000LL;
                    xSemaphoreTake(net_mu, portMAX_DELAY); double tra = net_lx.ra_deg, tde = net_lx.dec_deg; xSemaphoreGive(net_mu);
                    trk_add(tra, tde, tgt_set ? 1 : 0);
                }
                trk_poll();   // 30 秒ごとにフラッシュへ追記
            }
            if (age > CONFIG_EF_STALE_MS && g_pub_valid) {
                sm_inval(); g_pub_valid = 0; net_publish(net_lx.ra_deg, net_lx.dec_deg, 0);
                ESP_LOGW(TAG, "最後に解けてから %d ms → 位置を無効にする (LX200)", age);
            }
        }
#if CONFIG_EF_EXP_DEFAULT_MS > 0
        if (view_ae_mode != ae_prev) {
            if (ae_prev >= 0) { exp_pol_reset(&xp); ESP_LOGI(TAG, "露出の方針 → %s", view_ae_mode ? "星の数で短縮" : "固定"); }
            ae_prev = view_ae_mode;
        }
#endif
        if (pipe_ok && (solve_mode != prev_solve)) pipe_wait_idle();   // モードの切り替え前に、 走っているソルブを終わらせる (検出の作業領域は 1 か所でしか使えない)
#if CONFIG_EF_EXP_DEFAULT_MS > 0
        if (solve_mode && !prev_solve) { ESP_LOGI(TAG, "ソルブ開始 → 既定の露出 %.0f ms", xp.def * 1e3); exp_pol_reset(&xp); e = xp.def; g_fails = 0; seen = g_res.seq; }
#else
        if (solve_mode && !prev_solve) { ESP_LOGI(TAG, "ソルブ開始 → 校正"); e = calibrate(&ae, ae.initial_s, 2); g_fails = 0; ae.low_run = 0; seen = g_res.seq; }
#endif
        if (!solve_mode && prev_solve) { ESP_LOGI(TAG, "表示のみに切り替え"); e = 1e-3; view_sol_status = -1; }
        prev_solve = solve_mode;
        int64_t tg0 = esp_timer_get_time();
        e = grab_with_exposure(e);
        a_grab += esp_timer_get_time() - tg0;
        n_grab++;
        double bg = bg_mean(cam_img8, cam_w, cam_h);
        if (!solve_mode) {   // ピント合わせ用: ソルブせず、 撮って表示するだけ (AE は回す)
            int64_t tp0 = esp_timer_get_time();
            int nv = count_stars(cam_img8, cam_w, cam_h, sd_estimate_noise(cam_img8, cam_w, cam_h));
            int64_t tp1 = esp_timer_get_time();
            view_update(cam_img8, cam_w, cam_h, e, nv);
            a_proc += tp1 - tp0; a_upd += esp_timer_get_time() - tp1; a_n++;
            if (frame % 10 == 0) {
                double im, isd; img_stats(cam_img8, cam_w, cam_h, &im, &isd);
                ESP_LOGI(TAG, "view #%u exp=%.1fms bg=%.0f stars=%d sharp=%.1f | 全体 平均=%.2f σ=%.3f", frame, e * 1e3, bg, nv, view_sharp, im, isd);
            }
            {   // 明るさ合わせ: 中央の平均が 110 になるように露出を直す (黒レベル 16 を引いて比例計算)
                double f = (bg >= 250) ? 0.2 : (bg <= 17 ? 4.0 : (110.0 - 16.0) / (bg - 16.0));
                if (f > 4) { f = 4; }
                if (f < 0.2) { f = 0.2; }
                e *= f;
                if (e < cam_exp_min_s) e = cam_exp_min_s;
                if (e > 0.5) e = 0.5;
            }
        } else {
            // 画像は、 ソルブの前に表示を更新する (解けない画像でソルブが長くかかっても、 表示が止まらない)。 星の数は直近のソルブのもの
            view_update(cam_img8, cam_w, cam_h, e, g_n_last);
            sjob_t jb = { cam_img8, frame, e, bg };
            sres_t rs; int have_new = 0;
            if (pipe_on) {
                // 前のフレームの結果は、 次のジョブを渡す前に取る (渡すとソルブ側が結果を書き換えるため)
                if (__atomic_load_n(&g_res.seq, __ATOMIC_ACQUIRE) != seen) { rs = g_res; seen = rs.seq; have_new = 1; }
                uint8_t *ji;
                if (pipe_try_handoff(&g_pb, &ji)) { jb.img = ji; g_job = jb; cam_img8 = g_pb.cur; xTaskNotifyGive(g_pipe_task); }
                else n_drop++;   // ソルブが前のフレームで忙しい → このフレームは捨てる
            } else {
                solve_job(&jb);
                rs = g_res; seen = rs.seq; have_new = 1;   // 直列: このフレームの結果
            }
            if (have_new) {
#if CONFIG_EF_EXP_DEFAULT_MS > 0
                {   // 固定の露出。 解けない状態が続いたときだけ延ばす。 背景が明るすぎるときの短縮は、 今までどおり
                    int ok = rs.status == MATCH_FOUND;
                    int ch = view_ae_mode ? exp_pol_adapt(&xp, ok, rs.n8, CONFIG_EF_AE_STARS_HI, CONFIG_EF_AE_STARS_LO) : exp_pol_update(&xp, ok);
                    if (ch > 0) ESP_LOGI(TAG, "露出の目標 → %.0f ms (長くする, 星 %d)", xp.target * 1e3, rs.n8);
                    else if (ch < 0) ESP_LOGI(TAG, "露出の目標 → %.0f ms (%s, 星 %d)", xp.target * 1e3, view_ae_mode ? "短くする" : "既定に戻す", rs.n8);
                    e = bg_guard(e, exp_pol_next(&xp, e), bg);
                }
#else
                double next = ae_next(&ae, rs.n8, rs.e, rs.bg, rs.noise, view_sigma_det, 1);
                if (ae_needs_recal(&ae)) { ESP_LOGW(TAG, "星が見えない状態が続く → 再校正"); if (pipe_ok) pipe_wait_idle(); next = calibrate(&ae, ae.initial_s, 4); ae.low_run = 0; }
                e = bg_guard(e, next, bg);
#endif
            }
        }
        int64_t now = esp_timer_get_time();
        if (now - t_win >= 5000000) {   // 5 秒ごとに実測レート
            double dt = (now - t_win) * 1e-6;
            view_fps = n_grab / dt; view_solve_fps = (g_solved - solved0) / dt;
            ESP_LOGI(TAG, "レート: 撮像 %.1f fps, ソルブ %.1f 回/秒 (捨てたフレーム %u), 並列=%d", view_fps, view_solve_fps, n_drop, pipe_on);
            if (a_n) ESP_LOGI(TAG, "表示のみの内訳 (1 枚あたり ms): 撮像 %.0f, 検出 %.0f, 表示の更新 %.0f / 1 周 %.0f", a_grab * 1e-3 / a_n, a_proc * 1e-3 / a_n, a_upd * 1e-3 / a_n, dt * 1e3 / n_grab);
            a_grab = a_proc = a_upd = 0; a_n = 0;
            sm_cap(n_grab, n_drop); sm_tick(now, gain_now);
            t_win = now; n_grab = 0; n_drop = 0; solved0 = g_solved;
        }
    }
}
