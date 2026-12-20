// settings.h: ブラウザで変えた設定 (ゲイン・露出の方針・ソルブの段・並列処理) を NVS に保存し、 起動時に戻す。
//   保存するのは、 設定が変わって 2 秒落ち着いたあと (フラッシュへの書き込みを減らすため)。
//   保存しないもの: 露出の固定 (/param?e=)。 戻し忘れると、 次の起動で露出が固定されたままになるため。
//   /param?rst=1 で、 保存を消して Kconfig の既定に戻す。
#pragma once
#include <stdint.h>
#include <string.h>
#include "nvs.h"
#include "esp_log.h"
#include "sdkconfig.h"

#define CFG_MAGIC 0x45464731u   // "EFG1"
typedef struct { uint32_t magic; int32_t gain, ae, step_mode, step_n, pipe; float step_sigma; } cfg_t;   // 全部 4 バイト (パディングなし)

static cfg_t cfg_saved;          // 最後に保存 (または読み込み) した内容
static int64_t cfg_chg_us;
static int tmo_saved = -1;       // 打ち切り時間 (ms) は、 別のキー "tmo" で保存する (cfg_t の形を変えないため)
static int64_t tmo_chg_us;       // 保存する値が、 最初に変わった時刻 (0: 変わっていない)

static void cfg_current(cfg_t *c) {
    memset(c, 0, sizeof *c);
    c->magic = CFG_MAGIC; c->gain = view_gain_req; c->ae = view_ae_mode; c->step_mode = view_step_mode;
    c->step_n = view_step_n; c->pipe = view_pipe_req; c->step_sigma = (float)view_step_sigma;
}

// NVS から読む。 戻り値: 保存されていたゲイン (なければ -1)。 ほかの項目は view_* に直接入れる
static int cfg_load(void) {
    int gain = -1;
    nvs_handle_t h; if (nvs_open("efinder", NVS_READONLY, &h) != ESP_OK) { tmo_saved = view_solve_tmo_ms; cfg_current(&cfg_saved); cfg_saved.gain = CONFIG_EF_GAIN; return -1; }
    cfg_t c; size_t n = sizeof c;
    if (nvs_get_blob(h, "cfg", &c, &n) == ESP_OK && n == sizeof c && c.magic == CFG_MAGIC
        && c.gain >= 0 && c.gain <= 94 && c.ae >= 0 && c.ae <= 1 && c.step_mode >= 0 && c.step_mode <= 4
        && c.step_n >= 10 && c.step_n <= 100 && c.step_sigma >= 3.0f && c.step_sigma <= 20.0f) {
        gain = c.gain; view_ae_mode = c.ae; view_step_mode = c.step_mode; view_step_n = c.step_n;
        view_step_sigma = c.step_sigma; view_pipe_req = c.pipe ? 1 : 0;
        ESP_LOGI("cfg", "保存した設定を読み込み: ゲイン %d, 露出の方針 %d, ソルブの段 %d (σ%.1f/%d), 並列 %d", (int)c.gain, (int)c.ae, (int)c.step_mode, (double)c.step_sigma, (int)c.step_n, (int)c.pipe);
    } else ESP_LOGI("cfg", "保存した設定なし (Kconfig の既定を使う)");
    { int32_t t; if (nvs_get_i32(h, "tmo", &t) == ESP_OK && t >= 100 && t <= 3000) { view_solve_tmo_ms = t; ESP_LOGI("cfg", "保存した打ち切り時間を読み込み: %d ms", (int)t); } }
    tmo_saved = view_solve_tmo_ms;
    nvs_close(h);
    cfg_current(&cfg_saved);
    cfg_saved.gain = gain >= 0 ? gain : CONFIG_EF_GAIN;   // ゲインは、 まだ view_gain_req に入っていない。 保存がなければ、 既定と同じとみなす (起動直後に、 無駄に書かない)
    return gain;
}

static void cfg_write(const cfg_t *c) {
    nvs_handle_t h; if (nvs_open("efinder", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "cfg", c, sizeof *c) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// メインループから、 毎回呼ぶ。 変わってから 2 秒たったら保存する
static void cfg_poll(int64_t now_us) {
    if (tmo_saved >= 0 && view_solve_tmo_ms != tmo_saved) {   // 打ち切り時間の保存 (変わって 2 秒後)
        if (!tmo_chg_us) tmo_chg_us = now_us;
        else if (now_us - tmo_chg_us >= 2000000) {
            nvs_handle_t h2; int t = view_solve_tmo_ms;
            if (nvs_open("efinder", NVS_READWRITE, &h2) == ESP_OK) { if (nvs_set_i32(h2, "tmo", t) == ESP_OK) nvs_commit(h2); nvs_close(h2); }
            tmo_saved = t; tmo_chg_us = 0; ESP_LOGI("cfg", "打ち切り時間を保存: %d ms", t);
        }
    } else tmo_chg_us = 0;
    cfg_t c; cfg_current(&c);
    if (c.gain < 0) return;   // 起動直後 (ゲインが未設定)
    if (!memcmp(&c, &cfg_saved, sizeof c)) { cfg_chg_us = 0; return; }
    if (!cfg_chg_us) { cfg_chg_us = now_us; return; }
    if (now_us - cfg_chg_us < 2000000) return;
    cfg_write(&c); cfg_saved = c; cfg_chg_us = 0;
    ESP_LOGI("cfg", "設定を保存: ゲイン %d, 露出の方針 %d, ソルブの段 %d (σ%.1f/%d), 並列 %d", (int)c.gain, (int)c.ae, (int)c.step_mode, (double)c.step_sigma, (int)c.step_n, (int)c.pipe);
}

// 保存を消して、 Kconfig の既定に戻す
static void cfg_reset(void) {
    nvs_handle_t h; if (nvs_open("efinder", NVS_READWRITE, &h) == ESP_OK) { nvs_erase_key(h, "cfg"); nvs_erase_key(h, "tmo"); nvs_commit(h); nvs_close(h); }
    view_gain_req = CONFIG_EF_GAIN;
    view_solve_tmo_ms = CONFIG_EF_SOLVE_TIMEOUT_MS; tmo_saved = view_solve_tmo_ms; tmo_chg_us = 0;
#ifdef CONFIG_EF_AE_MODE
    view_ae_mode = CONFIG_EF_AE_MODE;
#else
    view_ae_mode = 0;
#endif
#ifdef CONFIG_EF_STEP_MODE
    view_step_mode = CONFIG_EF_STEP_MODE;
#else
    view_step_mode = 0;
#endif
    view_step_sigma = 5.0; view_step_n = 50;
#ifdef CONFIG_EF_PIPELINE
    view_pipe_req = 1;
#else
    view_pipe_req = 0;
#endif
    cfg_current(&cfg_saved); cfg_saved.gain = CONFIG_EF_GAIN; cfg_chg_us = 0;
    ESP_LOGI("cfg", "保存した設定を消して、 既定に戻した");
}
