// viewer.h: 画像確認用の HTTP サーバー。 ブラウザで http://192.168.4.1/ (AP) を開く。
//   /            ページ (画像を自動更新 + ピント指標)
//   /frame.bmp   最新フレーム (?z=1 でコントラスト強調、 夜空向け)
//   /status      JSON
#pragma once
#include "sdkconfig.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "timesync.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include "esp_log.h"
#include "page_html.h"   // 画面 (tools/page.html から tools/gen_page.py で作る)
#include "trkmap_html.h"  // 星図 (航跡) の HTML のひな形 (tools/trkmap.html から作る)
#include "starmap.h"

static uint8_t *view_buf;                 // 最新フレームの複製 (PSRAM)
static uint32_t view_w, view_h;
static SemaphoreHandle_t view_mu;
static volatile uint32_t view_seq;
static double view_sharp, view_mean, view_sigma, view_exp_ms;
static int view_max, view_stars;
static volatile int view_solve_req;       // 1: ソルブ動作, 0: 画像表示のみ (/mode で切り替え)
static const float *view_star_tab; static uint32_t view_nstar;   // 辞書の星表 (星図の出力用。 main が辞書を開いたあとにセット)
static volatile int view_dict_ok;         // 辞書が開けたか
static volatile int view_sol_status = -1; // 直近のソルブ結果 (1 = 解けた, -1 = 未実行)
static double view_ra, view_dec, view_roll, view_rmse, view_solve_ms;
// /param で実行中に変える設定 (main ループが拾う)
static volatile int view_gain_req = -1;        // ゲイン (-1: 未設定。 main が起動時に初期値を入れる)
static volatile double view_sigma_det = 8.0;   // 星数カウント・自動露出の検出しきい値 [σ] (ソルバー内部の段は別)
static volatile double view_exp_fix_ms = 0;    // >0: 露出を固定 [ms]。 0: 自動
static volatile int view_off_clear_req = 0;    // 1: 照準のずれを解除 (main が処理)
static volatile int view_sync_mode_req = -1;   // 0/1: Sync のデバイス側反映を切り替える要求 (-1: なし)
#ifdef CONFIG_EF_PIPELINE
static volatile int view_pipe_req = 1;         // 1: ソルブを CPU1 で並列に実行 (/param?p=0|1)
#else
static volatile int view_pipe_req = 0;
#endif
static volatile double view_fps, view_solve_fps;   // 実測レート (撮像 / ソルブ)
// ソルブの段 (検出σ, 使う星の数) の選び方。 /param?m=0..4&ss=σ&sn=星数 (ss, sn はモード 4 の単段だけに使う)
//   0: σ8/50 → σ5/50 → σ5/100 (既定)   1: σ5/50 だけ   2: σ8/50 だけ   3: σ8/50 → σ5/50   4: ss, sn の 1 段だけ
#ifdef CONFIG_EF_STEP_MODE
static volatile int view_step_mode = CONFIG_EF_STEP_MODE;
#else
static volatile int view_step_mode = 0;
#endif
// 露出の方針 (/param?a=0|1): 0 固定 (既定の露出、 解けないときだけ延長), 1 星の数で短縮 (上限は既定の露出)
#ifdef CONFIG_EF_AE_MODE
static volatile int view_ae_mode = CONFIG_EF_AE_MODE;
#else
static volatile int view_ae_mode = 0;
#endif
// 1 フレームあたりの検出+ソルブの時間予算 [ms]。 /param?to=100..3000 (夜に、 解ける割合を見て決める)
static volatile int view_solve_tmo_ms = CONFIG_EF_SOLVE_TIMEOUT_MS;
static volatile int view_cfg_reset_req = 0;   // 1: 保存した設定を消して、 既定に戻す (/param?rst=1、 main が処理)
// 昼間の照準合わせ: 画像の点 (処理後画像のピクセル) をタップして、 望遠鏡の向きとして記録する (/aim?x=&y=)。 main が処理
static volatile int view_aim_req = 0;
static volatile double view_aim_px, view_aim_py;
static volatile double view_aim_x = -1, view_aim_y = -1;   // 今の照準の画像上の位置 (-1: 未設定)。 ブラウザが十字を描く
static volatile int view_age_ms = -1;     // 最後に解けてからの経過 [ms] (-1: まだ解けていない / ソルブ停止中)
static volatile double view_step_sigma = 5.0;
static volatile int view_step_n = 50;

// main ループから、 撮像のたびに呼ぶ。
static void view_update(const uint8_t *img, uint32_t w, uint32_t h, double exp_s, int stars) {
    if (!view_buf || !view_mu) return;
    // ピント指標: 中央 1/2 領域の横方向の勾配二乗平均 (大きいほどシャープ)
    // 整数で集計する (P4 の FPU は単精度なので、 double の足し算を 6 万回繰り返すと 100 ms 近くかかる)
    uint64_t gs = 0, sum = 0, sum2 = 0; long n = 0; int mx = 0;
    for (uint32_t y = h / 4; y < h * 3 / 4; y++) {
        const uint8_t *p = img + (size_t)y * w;
        for (uint32_t x = w / 4; x + 1 < w * 3 / 4; x++) {
            int d = (int)p[x + 1] - (int)p[x];
            gs += (uint32_t)(d * d); sum += p[x]; sum2 += (uint32_t)p[x] * p[x]; n++;
            if (p[x] > mx) mx = p[x];
        }
    }
    double mean = (double)sum / n, var = (double)sum2 / n - mean * mean;
    xSemaphoreTake(view_mu, portMAX_DELAY);
    memcpy(view_buf, img, (size_t)w * h);
    view_w = w; view_h = h; view_sharp = (double)gs / n; view_mean = mean; view_sigma = var > 0 ? sqrt(var) : 0;
    view_max = mx; view_exp_ms = exp_s * 1e3; view_stars = stars; view_seq++;
    xSemaphoreGive(view_mu);
}

static esp_err_t view_h_root(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, page, sizeof page - 1);
}

static esp_err_t view_h_status(httpd_req_t *req) {
    char b[1100];
    double bsx, bsy; bs_deg(&bsx, &bsy);
    xSemaphoreTake(view_mu, portMAX_DELAY);
    int n = snprintf(b, sizeof b, "{\"seq\":%u,\"exp_ms\":%.2f,\"sharp\":%.2f,\"mean\":%.2f,\"sigma\":%.3f,\"max\":%d,\"stars\":%d,"
                     "\"mode\":%d,\"dict\":%d,\"sol\":%d,\"ra\":%.4f,\"dec\":%.4f,\"roll\":%.2f,\"rmse\":%.2f,\"solve_ms\":%.0f,"
                     "\"gain\":%d,\"det_sigma\":%.1f,\"exp_fix\":%.1f,\"off\":%d,\"off_x\":%.4f,\"off_y\":%.4f,\"sync_apply\":%d,\"pipe\":%d,\"fps\":%.1f,\"sfps\":%.1f,\"sm\":%d,\"ss\":%.1f,\"sn\":%d,\"ae\":%d,\"to\":%d,\"age\":%d,\"stale\":%d,\"ax\":%.1f,\"ay\":%.1f,\"aw\":%u,\"ah\":%u}",
                     (unsigned)view_seq, view_exp_ms, view_sharp, view_mean, view_sigma, view_max, view_stars,
                     (int)view_solve_req, (int)view_dict_ok, (int)view_sol_status, view_ra, view_dec, view_roll, view_rmse, view_solve_ms,
                     (int)view_gain_req, (double)view_sigma_det, (double)view_exp_fix_ms, (int)bs_active, bsx, bsy, (int)bs_enable, (int)view_pipe_req, (double)view_fps, (double)view_solve_fps, (int)view_step_mode, (double)view_step_sigma, (int)view_step_n, (int)view_ae_mode, (int)view_solve_tmo_ms, (int)view_age_ms, (int)CONFIG_EF_STALE_MS, (double)view_aim_x, (double)view_aim_y, (unsigned)view_w, (unsigned)view_h);
    xSemaphoreGive(view_mu);
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b, n);
}

static esp_err_t view_h_bmp(httpd_req_t *req) {
    char q[48]; int z = 0, sc = 1;
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        char v[8];
        if (httpd_query_key_value(q, "z", v, sizeof v) == ESP_OK) z = atoi(v);
        if (httpd_query_key_value(q, "s", v, sizeof v) == ESP_OK) sc = atoi(v);
    }
    if (sc != 2) sc = 1;
    if (!view_w) { httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no frame"); return ESP_OK; }
    size_t npx;
    uint8_t *tmp = heap_caps_malloc((size_t)view_w * view_h, MALLOC_CAP_SPIRAM);
    if (!tmp) { httpd_resp_send_500(req); return ESP_FAIL; }
    xSemaphoreTake(view_mu, portMAX_DELAY);
    uint32_t w = view_w, h = view_h; npx = (size_t)w * h;
    memcpy(tmp, view_buf, npx); double mean = view_mean, sg = view_sigma;
    xSemaphoreGive(view_mu);
    uint8_t lut[256];
    for (int i = 0; i < 256; i++) {
        double v = i;
        if (z) { double k = 12.0 * (sg < 0.5 ? 0.5 : sg); v = (i - mean) * 255.0 / k + 24; }   // 平均付近を暗く、 平均+12σ で白
        lut[i] = v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
    }
    uint32_t ow = w / sc, oh = h / sc;   // 出力サイズ (s=2 は縦横 1/2 に間引く: 送信量 1/4)
    ow &= ~3u;                           // BMP の行は 4 バイト単位
    uint8_t hd[54 + 1024] = {0};
    uint32_t off = 54 + 1024, sz = off + ow * oh;
    hd[0] = 'B'; hd[1] = 'M'; memcpy(hd + 2, &sz, 4); memcpy(hd + 10, &off, 4);
    uint32_t v40 = 40; memcpy(hd + 14, &v40, 4);
    int32_t bw = (int32_t)ow, bh = -(int32_t)oh; memcpy(hd + 18, &bw, 4); memcpy(hd + 22, &bh, 4);   // 負の高さ = 上から下
    uint16_t pl = 1, bpp = 8; memcpy(hd + 26, &pl, 2); memcpy(hd + 28, &bpp, 2);
    uint32_t nc = 256; memcpy(hd + 46, &nc, 4);
    for (int i = 0; i < 256; i++) { hd[54 + i * 4] = hd[55 + i * 4] = hd[56 + i * 4] = (uint8_t)i; }
    httpd_resp_set_type(req, "image/bmp");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    esp_err_t r = httpd_resp_send_chunk(req, (const char *)hd, sizeof hd);
    uint8_t row[1280];   // w <= 1280
    for (uint32_t y = 0; y < oh && r == ESP_OK; y++) {
        const uint8_t *p = tmp + (size_t)(y * sc) * w;
        for (uint32_t x = 0; x < ow; x++) row[x] = lut[p[x * sc]];
        r = httpd_resp_send_chunk(req, (const char *)row, ow);
    }
    if (r == ESP_OK) httpd_resp_send_chunk(req, NULL, 0);
    free(tmp);
    return r;
}

static esp_err_t view_h_mode(httpd_req_t *req) {
    char q[32], m[8] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) httpd_query_key_value(q, "m", m, sizeof m);
    if (!strcmp(m, "solve")) { if (view_dict_ok) view_solve_req = 1; }
    else if (!strcmp(m, "view")) view_solve_req = 0;
    httpd_resp_set_hdr(req, "Connection", "close");
    ESP_LOGI("view", "mode request: %s (solve_req=%d dict=%d)", m, (int)view_solve_req, (int)view_dict_ok);
    return httpd_resp_send(req, "ok", 2);
}

// POST /track/clear: 本体の航跡ログを全部消す。 ソルブ中は 409 (消去でフレームが止まるため)。 実行は主ループの trk_poll
static esp_err_t view_h_trkclear(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Connection", "close"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (view_solve_req) { httpd_resp_set_status(req, "409 Conflict"); return httpd_resp_send(req, "busy", 4); }
    trk_clear_req = 1;
    ESP_LOGI("view", "航跡ログの消去を依頼された");
    return httpd_resp_send(req, "ok", 2);
}

static esp_err_t view_h_param(httpd_req_t *req) {   // /param?g=ゲイン&s=σ&e=露出ms (省略した項目は変えない)
    char q[64], t[16];
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "g", t, sizeof t) == ESP_OK) { int g = atoi(t); if (g < 0) g = 0; if (g > 94) g = 94; view_gain_req = g; }
        if (httpd_query_key_value(q, "s", t, sizeof t) == ESP_OK) { double s = atof(t); if (s < 3) s = 3; if (s > 20) s = 20; view_sigma_det = s; }
        if (httpd_query_key_value(q, "e", t, sizeof t) == ESP_OK) { double e = atof(t); if (e < 0) e = 0; if (e > 596) e = 596; view_exp_fix_ms = e; }
        if (httpd_query_key_value(q, "p", t, sizeof t) == ESP_OK) view_pipe_req = atoi(t) ? 1 : 0;
        if (httpd_query_key_value(q, "m", t, sizeof t) == ESP_OK) { int m = atoi(t); if (m < 0) m = 0; if (m > 4) m = 4; view_step_mode = m; }
        if (httpd_query_key_value(q, "rst", t, sizeof t) == ESP_OK && atoi(t)) view_cfg_reset_req = 1;
        if (httpd_query_key_value(q, "a", t, sizeof t) == ESP_OK) view_ae_mode = atoi(t) ? 1 : 0;
        if (httpd_query_key_value(q, "to", t, sizeof t) == ESP_OK) { int v = atoi(t); if (v < 100) v = 100; if (v > 3000) v = 3000; view_solve_tmo_ms = v; }
        if (httpd_query_key_value(q, "ss", t, sizeof t) == ESP_OK) { double v = atof(t); if (v < 3) v = 3; if (v > 20) v = 20; view_step_sigma = v; }
        if (httpd_query_key_value(q, "sn", t, sizeof t) == ESP_OK) { int v = atoi(t); if (v < 10) v = 10; if (v > 100) v = 100; view_step_n = v; }
    }
    ESP_LOGI("view", "param: gain=%d sigma=%.1f exp_fix=%.1f ms pipe=%d steps=%d(σ%.1f/%d) 打ち切り=%d ms", (int)view_gain_req, (double)view_sigma_det, (double)view_exp_fix_ms, (int)view_pipe_req, (int)view_step_mode, (double)view_step_sigma, (int)view_step_n, (int)view_solve_tmo_ms);
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, "ok", 2);
}

static esp_err_t view_h_aim(httpd_req_t *req) {   // /aim?x=320&y=180 : 画像のこの点を、 望遠鏡の向きにする
    char q[48], t[16];
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK
        && httpd_query_key_value(q, "x", t, sizeof t) == ESP_OK) {
        double x = atof(t), y = -1;
        if (httpd_query_key_value(q, "y", t, sizeof t) == ESP_OK) y = atof(t);
        if (x >= 0 && x < (double)view_w && y >= 0 && y < (double)view_h) { view_aim_px = x; view_aim_py = y; view_aim_req = 1; }
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, "ok", 2);
}

static esp_err_t view_h_offset(httpd_req_t *req) {   // /offset?clear=1 : SkySafari の Sync で決めた照準のずれを解除
    char q[32], t[4];
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "clear", t, sizeof t) == ESP_OK) view_off_clear_req = 1;
        if (httpd_query_key_value(q, "mode", t, sizeof t) == ESP_OK) view_sync_mode_req = atoi(t) ? 1 : 0;
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, "ok", 2);
}

static esp_err_t view_h_goto(httpd_req_t *req) {   // /goto?c=NGC&n=7331 : 目標にする。 /goto?clear=1 : 解除
    char q[64], t[16], c[12] = "", b[200]; int ok = 0, n = 0;
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "clear", t, sizeof t) == ESP_OK) { tgt_clear(); ok = 2; }
        else {
            httpd_query_key_value(q, "c", c, sizeof c);
            if (httpd_query_key_value(q, "n", t, sizeof t) == ESP_OK) {
                int cat = cat_parse(c), num = atoi(t);
                if (cat >= 0 && num > 0 && tgt_goto(cat, num, 1) == 0) ok = 1;
            }
        }
    }
    if (ok == 1) n = snprintf(b, sizeof b, "{\"ok\":1,\"name\":\"%s\",\"type\":\"%s\",\"con\":\"%s\",\"ra\":%.4f,\"dec\":%.4f,\"mag\":%.1f}", tgt_name, tgt_type, tgt_con, tgt_ra, tgt_dec, tgt_mag == 255 ? -1.0 : tgt_mag / 10.0);
    else n = snprintf(b, sizeof b, "{\"ok\":%d}", ok);
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b, n);
}

static esp_err_t view_h_tg(httpd_req_t *req) {   // /tg : 押す向きだけを返す小さな口 (ブラウザが 0.15 秒ごとに読む。 目標がないときは {"tg":0})
    char b[200]; int n;
    if (!tgt_set) n = snprintf(b, sizeof b, "{\"tg\":0}");
    else {
        int fresh = view_tgt_ok && view_sol_status == 1 && view_age_ms >= 0 && view_age_ms <= CONFIG_EF_STALE_MS;   // 解が古いときは出さない
        n = snprintf(b, sizeof b, "{\"tg\":1,\"tn\":\"%s\",\"ok\":%d,\"u\":%.2f,\"r\":%.2f,\"d\":%.2f,\"x\":%.1f,\"y\":%.1f}",
                     tgt_name, fresh, (double)view_tgt_up, (double)view_tgt_right, (double)view_tgt_dist, (double)view_tgt_px, (double)view_tgt_py);
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b, n);
}

static esp_err_t view_h_field(httpd_req_t *req) {   // /field?r=10&m=120 : 照準を中心に半径 r/10 度以内の天体を、 明るい順に (m: 等級x10 の上限。 255 = 不明も含める)
    char q[48], t[12], b[1000]; int n = 0, rad = 10, mm = 120;
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "r", t, sizeof t) == ESP_OK) rad = atoi(t);
        if (httpd_query_key_value(q, "m", t, sizeof t) == ESP_OK) mm = atoi(t);
    }
    if (rad < 1) rad = 1;
    if (rad > 80) rad = 80;
    if (mm < 0) mm = 0;
    if (mm > 255) mm = 255;
    if (view_sol_status != 1 || view_age_ms < 0 || view_age_ms > 2000) n = snprintf(b, sizeof b, "{\"ok\":0}");
    else {
        fld_hit_t h[FLD_MAX];
        int k = fld_find(fld_ra, fld_dec, fld_roll, rad / 10.0, mm, h, FLD_MAX);
        n = snprintf(b, sizeof b, "{\"ok\":1,\"l\":[");
        for (int i = 0; i < k && n < (int)sizeof b - 120; i++) {
            const cat_obj_t *o = h[i].o;
            n += snprintf(b + n, sizeof b - n, "%s{\"n\":\"%s %d\",\"t\":\"%s\",\"m\":%.1f,\"u\":%.2f,\"r\":%.2f,\"d\":%.2f}", i ? "," : "",
                          CAT_NAME[o->cat], o->num, CAT_TYPE_NAME[o->type], o->mag == 255 ? -1.0 : o->mag / 10.0, (double)h[i].up, (double)h[i].right, (double)h[i].dist);
        }
        n += snprintf(b + n, sizeof b - n, "]}");
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b, n);
}

// 星図の出力: 星と天体の表 (形式は starmap.h)。 ブラウザが取って、 星図の HTML に埋める。 4 KB ずつ送る
static esp_err_t smap_send(httpd_req_t *req, const char *magic, uint32_t count, uint8_t *buf, size_t recsz, int kind, int lim) {
    uint8_t hd[8]; memcpy(hd, magic, 4); memcpy(hd + 4, &count, 4);
    httpd_resp_set_hdr(req, "Connection", "close"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "application/octet-stream");
    if (httpd_resp_send_chunk(req, (const char *)hd, 8) != ESP_OK) return ESP_FAIL;
    size_t fill = 0; const size_t cap = 1950 / recsz * recsz;
    if (kind == 0) {
        for (uint32_t i = 0; i < view_nstar; i++) {
            const float *s = &view_star_tab[(size_t)i * 6];
            if (!smap_star_pick(s, lim)) continue;
            smap_star_enc(s, buf + fill); fill += recsz;
            if (fill >= cap) { if (httpd_resp_send_chunk(req, (const char *)buf, fill) != ESP_OK) return ESP_FAIL; fill = 0; }
        }
    } else {
        for (size_t i = 0; i < CAT_COUNT; i++) {
            const cat_obj_t *o = &CAT_DATA[i];
            if (!smap_dso_pick(o->cat, o->type, o->mag, lim)) continue;
            smap_dso_enc(o->cat, o->type, o->num, o->ra, o->dec, o->mag, buf + fill); fill += recsz;
            if (fill >= cap) { if (httpd_resp_send_chunk(req, (const char *)buf, fill) != ESP_OK) return ESP_FAIL; fill = 0; }
        }
    }
    if (fill && httpd_resp_send_chunk(req, (const char *)buf, fill) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}
static int smap_lim(httpd_req_t *req, int def, int mx) {
    char q[24], t[12]; int m = def;
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK && httpd_query_key_value(q, "m", t, sizeof t) == ESP_OK) m = atoi(t);
    return m < -20 ? -20 : (m > mx ? mx : m);
}
static esp_err_t view_h_stars(httpd_req_t *req) {   // /stars?m=63 : 辞書の星のうち、 等級 m/10 以下 (既定 6.3 等)
    int lim = smap_lim(req, 63, 120); uint32_t n = 0; uint8_t buf[1960];
    for (uint32_t i = 0; i < view_nstar; i++) if (smap_star_pick(&view_star_tab[(size_t)i * 6], lim)) n++;
    return smap_send(req, "STR1", n, buf, SMAP_STAR_REC, 0, lim);
}
static esp_err_t view_h_dso(httpd_req_t *req) {     // /dso?m=105 : M 全部と、 NGC / IC / C のうち 10.5 等以下
    int lim = smap_lim(req, 105, 254); uint32_t n = 0; uint8_t buf[1960];
    for (size_t i = 0; i < CAT_COUNT; i++) if (smap_dso_pick(CAT_DATA[i].cat, CAT_DATA[i].type, CAT_DATA[i].mag, lim)) n++;
    return smap_send(req, "DSO1", n, buf, SMAP_DSO_REC, 1, lim);
}
static esp_err_t view_h_trkmap(httpd_req_t *req) {  // /trkmap : 星図の HTML のひな形 (データはブラウザが埋めて、 ファイルとして保存する)
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, trkmap, sizeof trkmap - 1);
}

static esp_err_t view_h_time(httpd_req_t *req) {   // /time?ms=<Date.now()>&off=<getTimezoneOffset()> : ブラウザの時刻で、 本機の時計を合わせる
    char q[64], t[24], b[24]; int64_t ms = 0; int off = 0, ok = 0;
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "ms", t, sizeof t) == ESP_OK) ms = strtoll(t, NULL, 10);
        if (httpd_query_key_value(q, "off", t, sizeof t) == ESP_OK) off = atoi(t);
        ok = ts_set(ms, off);
        if (ok) trk_time(ms / 1000);   // 航跡ログに、 時刻合わせを記録する
    }
    int n = snprintf(b, sizeof b, "{\"ok\":%d}", ok);
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b, n);
}

static int view_start(void) {
    view_mu = xSemaphoreCreateMutex();
    view_buf = heap_caps_malloc(1280 * 800, MALLOC_CAP_SPIRAM);
    if (!view_buf) return -1;
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 8192; c.core_id = tskNO_AFFINITY; c.lru_purge_enable = true; c.max_uri_handlers = 20;
    c.send_wait_timeout = 3; c.recv_wait_timeout = 3; c.max_open_sockets = 4;
    httpd_handle_t s;
    if (httpd_start(&s, &c) != ESP_OK) return -2;
    httpd_uri_t u1 = { .uri = "/", .method = HTTP_GET, .handler = view_h_root };
    httpd_uri_t u2 = { .uri = "/status", .method = HTTP_GET, .handler = view_h_status };
    httpd_uri_t u3 = { .uri = "/frame.bmp", .method = HTTP_GET, .handler = view_h_bmp };
    httpd_uri_t u4 = { .uri = "/mode", .method = HTTP_GET, .handler = view_h_mode };
    httpd_uri_t u5 = { .uri = "/param", .method = HTTP_GET, .handler = view_h_param };
    httpd_uri_t u6 = { .uri = "/offset", .method = HTTP_GET, .handler = view_h_offset };
    httpd_uri_t u7 = { .uri = "/aim", .method = HTTP_GET, .handler = view_h_aim };
    httpd_uri_t u8 = { .uri = "/goto", .method = HTTP_GET, .handler = view_h_goto };
    httpd_uri_t u9 = { .uri = "/tg", .method = HTTP_GET, .handler = view_h_tg };
    httpd_uri_t u10 = { .uri = "/field", .method = HTTP_GET, .handler = view_h_field };
    httpd_uri_t u11 = { .uri = "/time", .method = HTTP_GET, .handler = view_h_time };
    httpd_register_uri_handler(s, &u4); httpd_register_uri_handler(s, &u5); httpd_register_uri_handler(s, &u6); httpd_register_uri_handler(s, &u7); httpd_register_uri_handler(s, &u8); httpd_register_uri_handler(s, &u9); httpd_register_uri_handler(s, &u10); httpd_register_uri_handler(s, &u11);
    httpd_uri_t u12 = { .uri = "/track/info", .method = HTTP_GET, .handler = trk_h_info };
    httpd_uri_t u13 = { .uri = "/track", .method = HTTP_GET, .handler = trk_h_data };
    httpd_register_uri_handler(s, &u12); httpd_register_uri_handler(s, &u13);
    httpd_uri_t u14 = { .uri = "/stars", .method = HTTP_GET, .handler = view_h_stars };
    httpd_uri_t u15 = { .uri = "/dso", .method = HTTP_GET, .handler = view_h_dso };
    httpd_uri_t u16 = { .uri = "/trkmap", .method = HTTP_GET, .handler = view_h_trkmap };
    httpd_register_uri_handler(s, &u14); httpd_register_uri_handler(s, &u15); httpd_register_uri_handler(s, &u16);
    httpd_uri_t u17 = { .uri = "/track/clear", .method = HTTP_POST, .handler = view_h_trkclear };
    httpd_register_uri_handler(s, &u17);
    httpd_register_uri_handler(s, &u1); httpd_register_uri_handler(s, &u2); httpd_register_uri_handler(s, &u3);
    return 0;
}
