// summary.h: 1 分ごとの要約ログ。 夜空の条件 (星の数・解けた割合・露出) を、 あとから比べられるようにする。
//   solve_job が 1 枚ごとに sm_add() し、 主ループが 5 秒ごとに sm_tick() を呼ぶ。 60 秒たったら 2 行を出して、 数え直す。
//   ソルブ中でない (sm_add が呼ばれなかった) 60 秒は、 何も出さない。
//   1 行を 320 バイト以内にする (sdlog.h の 1 行の上限)。
#pragma once
#include <stdint.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#define SM_PERIOD_US 60000000LL
#define SM_FEW_STARS 8                     // 「星が少ない」の目安 (これ未満だと、 ほぼ解けなかった)

typedef struct {
    int n, ok, st[6];                      // ソルブした枚数、 解けた枚数、 状態別 (1=解けた 2=一致なし 3=時間切れ 4=中止 5=星不足、 0=その他)
    long star_sum; int smin, smax, few;    // 星の数
    double ms_sum, ms_max;                 // 解けたものの、 ソルブ時間 [ms]
    double e_min, e_max, bg_sum;           // 露出 [s]、 背景
    int inval; double ra, dec; int have;   // 位置を無効にした回数、 最後に解けた位置
    long cap, drop;                        // 撮像した枚数、 捨てた枚数
    int64_t t0;
} sm_t;
static sm_t sm_a;
static int sm_ready;
static portMUX_TYPE sm_lock = portMUX_INITIALIZER_UNLOCKED;

static void sm_reset(sm_t *s, int64_t now) { memset(s, 0, sizeof *s); s->smin = 1 << 30; s->e_min = 1e9; s->t0 = now; }

static void sm_add(int stars, int status, double e_s, double bg, double solve_ms, double ra, double dec) {
    portENTER_CRITICAL(&sm_lock);
    sm_t *s = &sm_a;
    s->n++;
    s->st[(status >= 1 && status <= 5) ? status : 0]++;
    s->star_sum += stars;
    if (stars < s->smin) {
        s->smin = stars;
    }
    if (stars > s->smax) {
        s->smax = stars;
    }
    if (stars < SM_FEW_STARS) {
        s->few++;
    }
    if (e_s < s->e_min) {
        s->e_min = e_s;
    }
    if (e_s > s->e_max) {
        s->e_max = e_s;
    }
    s->bg_sum += bg;
    if (status == 1) {
        s->ok++;
        s->ms_sum += solve_ms;
        if (solve_ms > s->ms_max) {
            s->ms_max = solve_ms;
        }
        s->ra = ra;
        s->dec = dec;
        s->have = 1;
    }
    portEXIT_CRITICAL(&sm_lock);
}
static void sm_inval(void) { portENTER_CRITICAL(&sm_lock); sm_a.inval++; portEXIT_CRITICAL(&sm_lock); }
static void sm_cap(int grabbed, int dropped) { portENTER_CRITICAL(&sm_lock); sm_a.cap += grabbed; sm_a.drop += dropped; portEXIT_CRITICAL(&sm_lock); }

// 60 秒たっていたら、 要約を出して数え直す。 gain: 今のゲイン。 now_us: esp_timer_get_time()
static void sm_tick(int64_t now_us, int gain) {
    if (!sm_ready) { sm_ready = 1; portENTER_CRITICAL(&sm_lock); sm_reset(&sm_a, now_us); portEXIT_CRITICAL(&sm_lock); return; }
    if (now_us - sm_a.t0 < SM_PERIOD_US) return;
    sm_t s;
    portENTER_CRITICAL(&sm_lock); s = sm_a; sm_reset(&sm_a, now_us); portEXIT_CRITICAL(&sm_lock);
    // メモリの見張り: 内部 RAM の空きが減ると、 Wi-Fi の受信バッファ確保に失敗する (mempool OOM)。 解けていない間も出す
    ESP_LOGI("mem", "内部 RAM 空き %u (最小 %u、 最大連続 %u、 DMA 対応の最大連続 %u) | PSRAM 空き %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (s.n <= 0) return;
    double dt = (now_us - s.t0) * 1e-6;
    ESP_LOGI("sum", "要約 %.0f秒: ソルブ %d 回、 解けた %d (%.0f%%)、 失敗: 一致なし %d, 時間切れ %d, 星不足 %d, 他 %d | 星 平均 %.1f 最小 %d 最大 %d、 %d 個未満 %d 回 (%.0f%%)",
             dt, s.n, s.ok, 100.0 * s.ok / s.n, s.st[2], s.st[3], s.st[5], s.st[0] + s.st[4],
             (double)s.star_sum / s.n, s.smin, s.smax, SM_FEW_STARS, s.few, 100.0 * s.few / s.n);
    ESP_LOGI("sum", "要約 続き: 解けた時間 平均 %.0f ms 最大 %.0f ms | 露出 %.0f〜%.0f ms ゲイン %d 背景 %.0f | 撮像 %.1f fps ソルブ %.1f 回/秒 捨てた %ld | 位置を無効にした %d 回 | 最後の解 %s",
             s.ok ? s.ms_sum / s.ok : 0.0, s.ms_max, s.e_min * 1e3, s.e_max * 1e3, gain, s.bg_sum / s.n, s.cap / dt, s.n / dt, s.drop, s.inval,
             s.have ? "あり" : "なし");
    if (s.have) ESP_LOGI("sum", "要約 位置: RA %.1f° Dec %.1f° (最後に解けた光軸)", s.ra, s.dec);
}
