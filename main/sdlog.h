// sdlog.h: ESP_LOG の出力を SD カード (TF) にも書く。 デバッグ用 (夜の観測のあと、 カードを Mac で読む)。
//   ・ログは PSRAM のリングバッファに溜める。 SD への書き込みは、 別の低い優先度のタスクが数秒ごとにまとめて行う。
//     (SD は書き込みが数十〜数百 ms 止まることがある。 撮像・ソルブのタスクからは、 絶対に直接書かない)
//   ・書くたびに fsync する。 電源を落としても、 失うのは直近の数秒だけ。
//   ・カードが無い・書けない場合は、 何もせずそのまま動く (UART への出力も今までどおり)。
//   ・ファイル名は 8.3 形式 (LOG0001.TXT, LOG0002.TXT, ...)。 起動のたびに番号が増える。
//   ・SDMMC のスロット 0 を使う。 ESP32-C6 (Wi-Fi) はスロット 1 なので、 ホストの初期化は共有。 ホスト全体は止めない。
#pragma once
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define SDL_RING_SIZE (128 * 1024)   // 2 のべき乗 (カウンタが 2^32 で戻っても、 剰余が崩れないように)

static char *sdl_buf;
static volatile uint32_t sdl_head, sdl_tail;   // 書いた量・読んだ量 (増え続ける。 位置は & (SDL_RING_SIZE-1))
static volatile uint32_t sdl_dropped;          // バッファが満杯で捨てた行の数

// ESC [ ... m (色指定) を取り除く。 その場で詰める。 戻り値は新しい長さ
static int sdl_strip_ansi(char *s, int n) {
    int w = 0;
    for (int r = 0; r < n; r++) {
        if (s[r] == 0x1b && r + 1 < n && s[r + 1] == '[') {
            int q = r + 2;
            while (q < n && s[q] != 'm' && q - r < 12) q++;
            if (q < n && s[q] == 'm') { r = q; continue; }
        }
        s[w++] = s[r];
    }
    return w;
}

// n バイトを積む。 入り切らなければ、 その行ごと捨てる (行の途中で切れないように)。 lock/unlock は呼び出し側
static int sdl_ring_put(const char *p, uint32_t n) {
    uint32_t used = sdl_head - sdl_tail;
    if (n > SDL_RING_SIZE - used) { sdl_dropped++; return 0; }
    uint32_t pos = sdl_head & (SDL_RING_SIZE - 1), first = SDL_RING_SIZE - pos;
    if (first > n) first = n;
    memcpy(sdl_buf + pos, p, first);
    if (n > first) memcpy(sdl_buf, p + first, n - first);
    sdl_head += n;
    return 1;
}

#ifndef SDLOG_HOST_TEST
#include "sdkconfig.h"
#ifdef CONFIG_EF_SDLOG
#include <unistd.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"

static portMUX_TYPE sdl_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t sdl_prev;

static int sdl_vprintf(const char *fmt, va_list ap) {
    va_list ap2; va_copy(ap2, ap);
    int r = sdl_prev ? sdl_prev(fmt, ap) : vprintf(fmt, ap);   // UART へは今までどおり
    if (sdl_buf) {
        char line[320];
        int n = vsnprintf(line, sizeof line, fmt, ap2);
        if (n > 0) {
            if (n >= (int)sizeof line) n = (int)sizeof line - 1;
            n = sdl_strip_ansi(line, n);
            portENTER_CRITICAL(&sdl_mux);
            sdl_ring_put(line, (uint32_t)n);
            portEXIT_CRITICAL(&sdl_mux);
        }
    }
    va_end(ap2);
    return r;
}

// ホストの初期化は、 ESP32-C6 (スロット 1) の側で済んでいる。 二重でも ESP_ERR_INVALID_STATE が返るだけなので無視する
static esp_err_t sdl_host_init(void) { esp_err_t e = sdmmc_host_init(); return e == ESP_ERR_INVALID_STATE ? ESP_OK : e; }
static esp_err_t sdl_host_deinit(void) { return ESP_OK; }   // ホスト全体は止めない (Wi-Fi が切れる)

static int sdl_mount(sdmmc_card_t **out) {
    const int pin = CONFIG_EF_SD_PWR_GPIO;
    gpio_config_t io = { .pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&io);
    sd_pwr_ctrl_handle_t pwr = NULL;
#if CONFIG_EF_SD_LDO_CHAN > 0
    sd_pwr_ctrl_ldo_config_t ldo = { .ldo_chan_id = CONFIG_EF_SD_LDO_CHAN };
    esp_err_t le = sd_pwr_ctrl_new_on_chip_ldo(&ldo, &pwr);
    if (le != ESP_OK) { ESP_LOGW("sdlog", "チップ内 LDO %d を使えない (%s)。 LDO なしで試す", CONFIG_EF_SD_LDO_CHAN, esp_err_to_name(le)); pwr = NULL; }
#endif
    for (int a = 0; a < 2; a++) {
        int lvl = CONFIG_EF_SD_PWR_ON_LEVEL ^ a;   // 1 回目は設定どおり、 だめなら逆の向きも試す (基板の資料に向きがない)
        gpio_set_level(pin, lvl);
        vTaskDelay(pdMS_TO_TICKS(150));
        sdmmc_host_t host = SDMMC_HOST_DEFAULT();
        host.slot = SDMMC_HOST_SLOT_0;
        host.max_freq_khz = SDMMC_FREQ_DEFAULT;      // 20 MHz。 ログ用なので十分
        host.init = &sdl_host_init;
        host.deinit = &sdl_host_deinit;
        host.pwr_ctrl_handle = pwr;
        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();   // スロット 0 の既定ピン (CLK43 CMD44 D0-3 39-42)
        slot.width = 4;
        esp_vfs_fat_sdmmc_mount_config_t mc = { .format_if_mount_failed = false, .max_files = 2, .allocation_unit_size = 16 * 1024 };
        esp_err_t e = esp_vfs_fat_sdmmc_mount("/sdcard", &host, &slot, &mc, out);
        if (e == ESP_OK) { ESP_LOGI("sdlog", "SD カードをマウント (電源スイッチ GPIO%d=%d)", pin, lvl); return 1; }
        ESP_LOGW("sdlog", "マウントできない (GPIO%d=%d): %s", pin, lvl, esp_err_to_name(e));
    }
    return 0;
}

static void sdl_task(void *arg) {
    sdmmc_card_t *card = NULL;
    FILE *f = NULL;
    if (sdl_mount(&card)) {
        char path[32];
        for (int i = 1; i < 10000; i++) {
            snprintf(path, sizeof path, "/sdcard/LOG%04d.TXT", i);
            struct stat st;
            if (stat(path, &st) != 0) break;
        }
        f = fopen(path, "wb");
        if (f) ESP_LOGI("sdlog", "ログを %s に書く (%d ms ごと)", path, CONFIG_EF_SDLOG_FLUSH_MS);
        else ESP_LOGW("sdlog", "%s を開けない", path);
    }
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CONFIG_EF_SDLOG_FLUSH_MS));
        uint32_t h, t, dr;
        portENTER_CRITICAL(&sdl_mux); h = sdl_head; t = sdl_tail; dr = sdl_dropped; portEXIT_CRITICAL(&sdl_mux);
        uint32_t n = h - t;
        if (!f) {   // カードなし: 溜めても無駄なので捨てる (バッファが満杯のまま、 新しい行まで捨てるのを防ぐ)
            portENTER_CRITICAL(&sdl_mux); sdl_tail = h; portEXIT_CRITICAL(&sdl_mux);
            continue;
        }
        if (n == 0) continue;
        // 細かく刻んで書く。 1 回の書き込みで SDMMC を長く占有すると、 同じコントローラを使う C6 (Wi-Fi) の受信が待たされる
        int64_t t0 = esp_timer_get_time();
        int ok = 1;
        for (uint32_t off = 0; ok && off < n; ) {
            uint32_t pos = (t + off) & (SDL_RING_SIZE - 1), len = n - off;
            if (len > CONFIG_EF_SDLOG_CHUNK) len = CONFIG_EF_SDLOG_CHUNK;
            if (len > SDL_RING_SIZE - pos) len = SDL_RING_SIZE - pos;
            ok = fwrite(sdl_buf + pos, 1, len, f) == len;
            off += len;
            if (ok && off < n) vTaskDelay(pdMS_TO_TICKS(CONFIG_EF_SDLOG_GAP_MS));   // C6 の通信が割り込める隙間
        }
        if (ok && dr) { fprintf(f, "[sdlog: バッファ満杯で %u 行を捨てた]\n", (unsigned)dr); portENTER_CRITICAL(&sdl_mux); sdl_dropped -= dr; portEXIT_CRITICAL(&sdl_mux); }
        if (ok) ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
        { int64_t ms = (esp_timer_get_time() - t0) / 1000;   // 遅かったときだけ記録 (Wi-Fi 側の警告 mempool OOM との時刻の照合用)
          if (ms >= 100) ESP_LOGW("sdlog", "書き出しに %d ms かかった (%u バイト)", (int)ms, (unsigned)n); }
        if (!ok) {
            ESP_LOGW("sdlog", "書き込みに失敗 (カードが抜けた?)。 以後は書かない");
            fclose(f); f = NULL;
        }
        portENTER_CRITICAL(&sdl_mux); sdl_tail = t + n; portEXIT_CRITICAL(&sdl_mux);
    }
}

// app_main の最初で呼ぶ。 以後のログがすべて対象 (起動直後のログもバッファに残り、 マウント後に書かれる)
static void sdlog_start(void) {
    sdl_buf = heap_caps_malloc(SDL_RING_SIZE, MALLOC_CAP_SPIRAM);
    if (!sdl_buf) return;
    sdl_prev = esp_log_set_vprintf(&sdl_vprintf);
    xTaskCreate(sdl_task, "sdlog", 6144, NULL, 1, NULL);
}
#else
static void sdlog_start(void) {}
#endif
#endif
