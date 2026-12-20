// timesync.h: ブラウザ (スマホ・タブレット) の時刻で、 本機の時計を合わせる。
//   本機には時計の電池がなく、 電源を入れるたびに 1970 年から始まる。 ページを開いたときに /time で時刻を受け取って、 settimeofday() する。
//   合わせたあとは、 SD のファイルの更新日時 (FatFS は time() を使う) が正しくなる。 ログの各行は、 起動からの ms なので、
//   「時刻合わせ」の 1 行で、 全行の実際の時刻が分かる。
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "esp_log.h"
#include "esp_timer.h"

static int ts_done;   // 1 度でも合わせたか

// epoch_ms: 1970-01-01 からの UTC のミリ秒 (JavaScript の Date.now())。 off_min: JavaScript の getTimezoneOffset() (UTC - 現地、 分。 日本は -540)
// 戻り値: 1 = 合わせた (または、 ほぼ合っていた)、 0 = 値がおかしい
static int ts_set(int64_t epoch_ms, int off_min) {
    if (epoch_ms < 1700000000000LL || epoch_ms > 4000000000000LL || off_min < -840 || off_min > 720) return 0;
    char tz[24];
    int a = off_min < 0 ? -off_min : off_min;
    snprintf(tz, sizeof tz, "UTC%c%d:%02d", off_min < 0 ? '-' : '+', a / 60, a % 60);   // POSIX の TZ は、 東が負。 getTimezoneOffset と同じ向き
    setenv("TZ", tz, 1);
    tzset();
    struct timeval now;
    gettimeofday(&now, NULL);
    int64_t cur_ms = (int64_t)now.tv_sec * 1000 + now.tv_usec / 1000;
    int64_t step = epoch_ms - cur_ms;
    if (!ts_done || step > 2000 || step < -2000) {   // 2 秒以内のずれは、 そのままにする (時計が飛ばないように)
        struct timeval tv = { .tv_sec = (time_t)(epoch_ms / 1000), .tv_usec = (suseconds_t)((epoch_ms % 1000) * 1000) };
        settimeofday(&tv, NULL);
        time_t t = tv.tv_sec;
        struct tm lt;
        localtime_r(&t, &lt);
        ESP_LOGI("time", "時刻合わせ: %04d-%02d-%02d %02d:%02d:%02d (%s)、 起動から %.1f 秒", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec, tz,
                 esp_timer_get_time() * 1e-6);
    }
    ts_done = 1;
    return 1;
}
