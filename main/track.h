// track.h: 航跡ログ。 10 秒ごとの照準点 (LX200 に返している位置) と、 起動・時刻合わせ・目標の変更を、 8 バイトの記録として残す。
//   ・PSRAM のリング (32768 件) に溜め、 ブラウザが HTTP (/track) で差分を取る。
//   ・同じ記録を、 専用のフラッシュ区画 "track" (256 KB) にも、 30 秒ごとに追記する。 電源を切っても、 失うのは直近の 30 秒まで。
//     起動時に、 区画から RAM に読み戻す。 ブラウザを開かなくても、 観望の記録が残る (スタンドアロン運用)。
//   ・区画が無い (partitions.csv が古い) ときは、 RAM だけで動く。
//   ・フラッシュの書き込みは、 追記のみ (NVS と同じ使い方)。 4 KB の区画ごとに、 先頭に区画の見出しを置く。 満杯になったら、 一番古い区画を消して再利用する。
//   記録の種類 (flags の bit14..12。 bit15 は常に 0 = 書き込み済みの印。 全ビット 1 = 未使用):
//     0 位置   a=tick, b=ra (0..65535 → 0..360°), c=dec (±32767 → ±90°), flags bit0 = 目標あり
//     1 起動   a=起動番号
//     2 時刻   a=tick, b/c = UNIX 秒の下位/上位 16 ビット (その tick の時刻。 ブラウザが /time で渡したとき)
//     3 目標   a=tick, b=番号, c=カタログ (0 M, 1 NGC, 2 IC, 3 C, 4 Abell, 254 解除, 255 カタログ外 = SkySafari の座標指定)
//     4 区画の見出し (フラッシュ内だけ)  a=0x5452, b/c = この区画の最初の記録の連番 seq の下位/上位 16 ビット
//   tick = 起動からの 10 秒単位。 起動ごとに 0 から。 実際の時刻は、 同じ起動の「時刻」記録から、 ブラウザが復元する。
//   設計: docs/DESIGN-TRACK-LOG.md
#pragma once
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define TRK_N        32768          // RAM のリング。 2 のべき乗
#define TRK_PERIOD_S 10
#define TRK_MAX_REQ  4000           // 1 回の /track で返す最大件数 (約 32 KB)
#define TRK_SECT     4096
#define TRK_SLOTS    (TRK_SECT / 8) // 1 区画の枠数 (先頭の 1 枠は見出し)
#define TRK_FLUSH_MS 30000

enum { TRK_POS = 0, TRK_BOOT = 1, TRK_TIME = 2, TRK_TGT = 3, TRK_SECTHDR = 4 };
typedef struct __attribute__((packed)) { uint16_t a, b; int16_t c; uint16_t flags; } trk_rec_t;   // 8 バイト
#define TRK_KIND(r)  (((r).flags >> 12) & 7)
#define TRK_EMPTY(r) ((r).flags == 0xFFFF)

static trk_rec_t *trk_buf;
static uint32_t trk_head, trk_tail_min;            // trk_head: 次に書く連番。 trk_tail_min: 読み戻せた最古の連番
static uint16_t trk_boot;
static SemaphoreHandle_t trk_mu;
// フラッシュ側
static const esp_partition_t *trk_part;
static uint32_t trk_nsect, trk_fs, trk_fo, trk_fl_seq;   // 書いている区画、 区画内の次の枠、 フラッシュに書き終えた連番
static int trk_fl_ok;
static volatile int trk_clear_req;      // 1: 記録の消去を依頼 (実行は trk_poll。 フラッシュの書き込みと同じ場所で行う)
static int64_t trk_time_last_us;       // 直近に「時刻」記録を書いた時刻 (消去のあとに 0 に戻して、 すぐ書き直す)

static uint16_t trk_tick(void) { return (uint16_t)((esp_timer_get_time() / (TRK_PERIOD_S * 1000000LL)) & 0xFFFF); }

static void trk_put(trk_rec_t r) {   // trk_mu を取った状態で呼ぶ
    trk_buf[trk_head % TRK_N] = r; trk_head++;
}
static uint32_t trk_tail(void) { uint32_t t = trk_head > TRK_N ? trk_head - TRK_N : 0; return t > trk_tail_min ? t : trk_tail_min; }

static void trk_add(double ra, double dec, int target) {
    if (!trk_buf) return;
    ra = fmod(ra, 360.0); if (ra < 0) ra += 360.0;
    if (dec > 90) dec = 90;
    if (dec < -90) dec = -90;
    trk_rec_t r = { .a = trk_tick(), .b = (uint16_t)((uint32_t)lround(ra / 360.0 * 65536.0) & 0xFFFF), .c = (int16_t)lround(dec / 90.0 * 32767.0), .flags = (uint16_t)(target ? 1 : 0) };
    xSemaphoreTake(trk_mu, portMAX_DELAY); trk_put(r); xSemaphoreGive(trk_mu);
}
// 目標の変更。 cat: 0..4 = M NGC IC C Abell、 254 = 解除、 255 = カタログ外
static void trk_target(int cat, int num) {
    if (!trk_buf) return;
    trk_rec_t r = { .a = trk_tick(), .b = (uint16_t)num, .c = (int16_t)cat, .flags = (uint16_t)(TRK_TGT << 12) };
    xSemaphoreTake(trk_mu, portMAX_DELAY); trk_put(r); xSemaphoreGive(trk_mu);
}
// ブラウザ (または SkySafari) から時刻をもらったとき。 30 分に 1 回だけ記録する
static void trk_time(int64_t epoch_s) {
    if (!trk_buf || epoch_s < 1700000000LL) return;
    int64_t now = esp_timer_get_time();
    if (trk_time_last_us && now - trk_time_last_us < 1800LL * 1000000LL) return;
    trk_time_last_us = now;
    trk_rec_t r = { .a = trk_tick(), .b = (uint16_t)(epoch_s & 0xFFFF), .c = (int16_t)((epoch_s >> 16) & 0xFFFF), .flags = (uint16_t)(TRK_TIME << 12) };
    xSemaphoreTake(trk_mu, portMAX_DELAY); trk_put(r); xSemaphoreGive(trk_mu);
}

// ---- フラッシュ ----
static int trk_fl_write(uint32_t off, const void *p, size_t n) { return esp_partition_write(trk_part, off, p, n) == ESP_OK; }
static int trk_fl_read(uint32_t off, void *p, size_t n) { return esp_partition_read(trk_part, off, p, n) == ESP_OK; }
static int trk_fl_new_sector(uint32_t s, uint32_t base_seq) {   // 区画 s を消して、 見出しを書く。 以後、 枠 1 から追記
    if (esp_partition_erase_range(trk_part, s * TRK_SECT, TRK_SECT) != ESP_OK) return 0;
    trk_rec_t h = { .a = 0x5452, .b = (uint16_t)(base_seq & 0xFFFF), .c = (int16_t)(base_seq >> 16), .flags = (uint16_t)(TRK_SECTHDR << 12) };
    if (!trk_fl_write(s * TRK_SECT, &h, sizeof h)) return 0;
    trk_fs = s; trk_fo = 1; return 1;
}
static int trk_hdr_base(const trk_rec_t *h, uint32_t *base) {   // 区画の見出しなら 1
    if (h->a != 0x5452 || (h->flags & 0x8000) || TRK_KIND(*h) != TRK_SECTHDR) return 0;
    *base = (uint32_t)h->b | ((uint32_t)(uint16_t)h->c << 16); return 1;
}
// 起動時: 区画を調べて、 RAM のリングに読み戻す。 書き込み位置を決める。
static void trk_fl_restore(void) {
    uint32_t base[256]; int valid[256]; uint32_t nv = 0, newest = 0, nb = 0;
    if (trk_nsect > 256) trk_nsect = 256;
    for (uint32_t s = 0; s < trk_nsect; s++) {
        trk_rec_t h; valid[s] = 0;
        if (trk_fl_read(s * TRK_SECT, &h, sizeof h) && trk_hdr_base(&h, &base[s])) { valid[s] = 1; if (!nv || base[s] > nb) { nb = base[s]; newest = s; } nv++; }
    }
    if (!nv) { trk_fl_seq = trk_head; trk_fl_ok = trk_fl_new_sector(0, trk_head); return; }   // 初回
    // 新しい区画から、 連番がつながっている限り、 古い方へたどる
    uint32_t chain[256], nc = 0, s = newest, b = nb;
    for (;;) {
        chain[nc++] = s;
        uint32_t ps = (s + trk_nsect - 1) % trk_nsect;
        if (nc >= trk_nsect || !valid[ps] || base[ps] + (TRK_SLOTS - 1) != b) break;
        s = ps; b = base[ps];
    }
    uint8_t *sec = heap_caps_malloc(TRK_SECT, MALLOC_CAP_SPIRAM);
    if (!sec) { trk_fl_seq = trk_head; trk_fl_ok = trk_fl_new_sector(newest, nb); return; }   // 読み戻せないので、 新しい連番で始める (まれ)
    uint32_t restored = 0, cur_fo = 1;
    for (int k = (int)nc - 1; k >= 0; k--) {            // 古い順
        uint32_t sc = chain[k], bs = base[sc];
        if (!trk_fl_read(sc * TRK_SECT, sec, TRK_SECT)) continue;
        const trk_rec_t *rs = (const trk_rec_t *)sec; uint32_t fo = 1;
        for (; fo < TRK_SLOTS; fo++) { if (TRK_EMPTY(rs[fo])) break; trk_buf[(bs + fo - 1) % TRK_N] = rs[fo]; }
        restored += fo - 1;
        if (k == 0) cur_fo = fo;
    }
    free(sec);
    trk_head = nb + cur_fo - 1;
    trk_tail_min = trk_head - restored;
    trk_fl_seq = trk_head; trk_fs = newest; trk_fo = cur_fo; trk_fl_ok = 1;
    ESP_LOGI("trk", "航跡ログ: フラッシュから %u 件を読み戻した (連番 %u〜%u)", (unsigned)restored, (unsigned)trk_tail_min, (unsigned)trk_head);
}
// RAM の新しい記録を、 フラッシュに追記する。 区画が満杯なら、 次の区画 (一番古いもの) を消して続ける。
static void trk_flush(void) {
    if (!trk_fl_ok) return;
    static trk_rec_t *tmp;   // 内部 RAM を食わないよう PSRAM に置く (esp-hosted の受信バッファが内部 RAM を使うため)
    if (!tmp) tmp = heap_caps_malloc(sizeof(trk_rec_t) * TRK_SLOTS, MALLOC_CAP_SPIRAM);
    if (!tmp) return;
    for (;;) {
        if (trk_fo >= TRK_SLOTS) {
            xSemaphoreTake(trk_mu, portMAX_DELAY); uint32_t seq = trk_fl_seq; xSemaphoreGive(trk_mu);
            if (!trk_fl_new_sector((trk_fs + 1) % trk_nsect, seq)) { trk_fl_ok = 0; ESP_LOGW("trk", "航跡ログ: フラッシュの消去に失敗。 以後は RAM だけ"); return; }
        }
        xSemaphoreTake(trk_mu, portMAX_DELAY);
        uint32_t tail = trk_tail(), head = trk_head;
        if (trk_fl_seq < tail) trk_fl_seq = tail;          // 追いつけず上書きされた分 (通常は起きない)
        uint32_t n = head - trk_fl_seq;
        if (n > TRK_SLOTS - trk_fo) n = TRK_SLOTS - trk_fo;
        for (uint32_t i = 0; i < n; i++) tmp[i] = trk_buf[(trk_fl_seq + i) % TRK_N];
        xSemaphoreGive(trk_mu);
        if (!n) return;
        if (!trk_fl_write(trk_fs * TRK_SECT + trk_fo * 8, tmp, n * 8)) { trk_fl_ok = 0; ESP_LOGW("trk", "航跡ログ: フラッシュの書き込みに失敗。 以後は RAM だけ"); return; }
        trk_fo += n; trk_fl_seq += n;
    }
}
// 専用タスクは作らない (スタック 4 KB が内部 RAM を食うため)。 メインのループから呼ぶ
// 記録を全部消す (連番は続ける。 ブラウザに写してある分とずれない)。 フラッシュの消去に 1〜3 秒かかるので、 ソルブ中は依頼を受けない
static void trk_do_clear(void) {
    if (!trk_buf) return;
    xSemaphoreTake(trk_mu, portMAX_DELAY); uint32_t h = trk_head; trk_tail_min = h; xSemaphoreGive(trk_mu);   // RAM の分は、 これで読めなくなる
    if (trk_part) {
        trk_fl_seq = h;
        trk_fl_ok = 0;
        int ok = 1;
        for (uint32_t s = 0; s < trk_nsect && ok; s++) ok = esp_partition_erase_range(trk_part, s * TRK_SECT, TRK_SECT) == ESP_OK;
        trk_fl_ok = ok && trk_fl_new_sector(0, h);
        if (!trk_fl_ok) ESP_LOGW("trk", "航跡ログ: フラッシュの消去に失敗。 以後は RAM だけ");
    }
    trk_rec_t b = { .a = trk_boot, .flags = (uint16_t)(TRK_BOOT << 12) };   // 消したあとの先頭に、 起動の記録と時刻を置き直す
    xSemaphoreTake(trk_mu, portMAX_DELAY); trk_put(b); xSemaphoreGive(trk_mu);
    trk_time_last_us = 0; trk_time((int64_t)time(NULL));
    ESP_LOGI("trk", "航跡ログ: 全部消した (連番 %u から)", (unsigned)h);
}

static void trk_poll(void) {
    static int64_t next_us;
    if (trk_clear_req) { trk_clear_req = 0; trk_do_clear(); next_us = esp_timer_get_time() + (int64_t)TRK_FLUSH_MS * 1000; return; }
    int64_t nu = esp_timer_get_time();
    if (nu < next_us) return;
    next_us = nu + (int64_t)TRK_FLUSH_MS * 1000;
    trk_flush();
}

// NVS は net_start の中で初期化済みの前提
static void trk_init(void) {
    trk_mu = xSemaphoreCreateMutex();
    trk_buf = heap_caps_malloc(sizeof(trk_rec_t) * TRK_N, MALLOC_CAP_SPIRAM);
    if (!trk_buf) { ESP_LOGW("trk", "航跡ログ: メモリ不足、 記録しない"); return; }
    nvs_handle_t h; uint16_t b = 0;
    if (nvs_open("efinder", NVS_READWRITE, &h) == ESP_OK) { nvs_get_u16(h, "trk_boot", &b); b++; nvs_set_u16(h, "trk_boot", b); nvs_commit(h); nvs_close(h); }
    trk_boot = b;
    trk_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x41, "track");
    if (trk_part) { trk_nsect = trk_part->size / TRK_SECT; trk_fl_restore(); }
    else ESP_LOGW("trk", "航跡ログ: フラッシュ区画 \"track\" が無い (partitions.csv が古い?)。 RAM だけで記録する");
    trk_rec_t r = { .a = trk_boot, .flags = (uint16_t)(TRK_BOOT << 12) };
    xSemaphoreTake(trk_mu, portMAX_DELAY); trk_put(r); xSemaphoreGive(trk_mu);
    ESP_LOGI("trk", "航跡ログ: RAM %d 件 (%d KB), フラッシュ %s, 起動番号 %u", TRK_N, (int)(sizeof(trk_rec_t) * TRK_N / 1024), trk_fl_ok ? "あり" : "なし", (unsigned)trk_boot);
    ESP_LOGI("trk", "内部 RAM 空き %u バイト (最小 %u)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

// ---- HTTP ----
static int trk_q_u32(httpd_req_t *req, const char *key, uint32_t def, uint32_t *out) {
    char q[64], t[16]; *out = def;
    if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) return 0;
    if (httpd_query_key_value(q, key, t, sizeof t) != ESP_OK) return 0;
    *out = (uint32_t)strtoul(t, NULL, 10); return 1;
}
// GET /track/info → {"boot":3,"head":123,"tail":0,"tick":45,"period":10,"n":32768,"flash":1,"unsaved":7}
static esp_err_t trk_h_info(httpd_req_t *req) {
    char b[160];
    xSemaphoreTake(trk_mu, portMAX_DELAY);
    int n = snprintf(b, sizeof b, "{\"boot\":%u,\"head\":%u,\"tail\":%u,\"tick\":%u,\"period\":%d,\"n\":%d,\"flash\":%d,\"unsaved\":%u}",
                     (unsigned)trk_boot, (unsigned)trk_head, (unsigned)trk_tail(), (unsigned)trk_tick(), TRK_PERIOD_S, TRK_N, trk_fl_ok,
                     (unsigned)(trk_fl_ok ? trk_head - trk_fl_seq : 0));
    xSemaphoreGive(trk_mu);
    httpd_resp_set_hdr(req, "Connection", "close"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b, n);
}
// GET /track?from=<seq>&n=<件数> → 16 バイトのヘッダ + 8 バイト × 件数 (リトルエンディアン。 記録の種類は先頭のコメントを参照)
//   ヘッダ: 'T','R','K','2' | boot u16 | count u16 | from_seq u32 (実際に返した先頭の連番。 古くて消えていたら、 tail に繰り上がる) | head u32
static esp_err_t trk_h_data(httpd_req_t *req) {
    uint32_t from, nreq;
    trk_q_u32(req, "from", 0, &from); trk_q_u32(req, "n", TRK_MAX_REQ, &nreq);
    if (nreq > TRK_MAX_REQ) nreq = TRK_MAX_REQ;
    uint8_t *buf = heap_caps_malloc(16 + 8 * (size_t)nreq, MALLOC_CAP_SPIRAM);
    if (!buf) { httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory"); return ESP_FAIL; }
    xSemaphoreTake(trk_mu, portMAX_DELAY);
    uint32_t head = trk_head, tail = trk_tail();
    if (from < tail) from = tail;
    uint32_t cnt = from < head ? head - from : 0;
    if (cnt > nreq) cnt = nreq;
    trk_rec_t *dst = (trk_rec_t *)(buf + 16);
    for (uint32_t i = 0; i < cnt; i++) dst[i] = trk_buf[(from + i) % TRK_N];
    xSemaphoreGive(trk_mu);
    memcpy(buf, "TRK2", 4); memcpy(buf + 4, &trk_boot, 2); uint16_t c16 = (uint16_t)cnt; memcpy(buf + 6, &c16, 2);
    memcpy(buf + 8, &from, 4); memcpy(buf + 12, &head, 4);
    httpd_resp_set_hdr(req, "Connection", "close"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "application/octet-stream");
    esp_err_t r = httpd_resp_send(req, (const char *)buf, 16 + 8 * (size_t)cnt);
    free(buf);
    return r;
}
