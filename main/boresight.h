// boresight.h: SkySafari の Sync / Align で決まる「照準のずれ」の保持と適用。
//   光軸 (カメラの中心) と、 接眼レンズで見ている向きの差を、 カメラ座標の接平面 (u, w) で持つ。
//   ずれはカメラに固定された量なので、 ドブソニアンで roll が変わっても正しく回る。
//   ソルバーの回転行列 R の行 (r0, r1, r2) は、 (ra, dec, roll) から再構成できる (solver_part3.h の定義):
//     r0 = 光軸,  r1 = cos(roll)*東 + sin(roll)*北,  r2 = -sin(roll)*東 + cos(roll)*北
//   星の向き v のカメラ座標は (r0·v, r1·v, r2·v)。 ずれ (u, w) = (r1·v / r0·v, r2·v / r0·v)。
//   適用: 照準 = 正規化(r0 + u*r1 + w*r2)
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "nvs.h"
#include "esp_log.h"

static double bs_u = 0, bs_w = 0;
static volatile int bs_active = 0;
static volatile int bs_enable = 0;   // 1: Sync をデバイス側で反映する。 0: 反映しない (SkySafari 側のずれだけ)。 ブラウザで切り替え、 NVS に保存

static void bs_axes(double ra_deg, double dec_deg, double roll_deg, double r0[3], double r1[3], double r2[3]) {
    double ra = ra_deg * M_PI / 180.0, dec = dec_deg * M_PI / 180.0, f = roll_deg * M_PI / 180.0;
    double cr = cos(ra), sr = sin(ra), cd = cos(dec), sd = sin(dec), cf = cos(f), sf = sin(f);
    double E[3] = { -sr, cr, 0 }, N[3] = { -sd * cr, -sd * sr, cd };
    r0[0] = cd * cr; r0[1] = cd * sr; r0[2] = sd;
    for (int i = 0; i < 3; i++) { r1[i] = cf * E[i] + sf * N[i]; r2[i] = -sf * E[i] + cf * N[i]; }
}
static double bs_dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// 現在の解 (光軸 ra, dec, roll) と、 SkySafari が示した目標 (tra, tdec) から、 ずれを決める。 0: 成功, -1: 目標が視野の反対側, -2: ずれが大きすぎる
static int bs_set_from_sync(double ra, double dec, double roll, double tra, double tdec) {
    double r0[3], r1[3], r2[3], v[3];
    bs_axes(ra, dec, roll, r0, r1, r2);
    double a = tra * M_PI / 180.0, d = tdec * M_PI / 180.0;
    v[0] = cos(d) * cos(a); v[1] = cos(d) * sin(a); v[2] = sin(d);
    double x = bs_dot(r0, v);
    if (x <= 0.05) return -1;
    double u = bs_dot(r1, v) / x, w = bs_dot(r2, v) / x;
    if (atan(hypot(u, w)) * 180.0 / M_PI > 10.0) return -2;
    bs_u = u; bs_w = w; bs_active = 1;
    return 0;
}

// 光軸の解から、 照準 (ra, dec) を出す。 ずれが無ければ、 光軸そのまま
static void bs_apply(double ra, double dec, double roll, double *pra, double *pdec) {
    if (!bs_active || !bs_enable) { *pra = ra; *pdec = dec; return; }
    double r0[3], r1[3], r2[3], p[3];
    bs_axes(ra, dec, roll, r0, r1, r2);
    for (int i = 0; i < 3; i++) p[i] = r0[i] + bs_u * r1[i] + bs_w * r2[i];
    double n = sqrt(bs_dot(p, p));
    double r = atan2(p[1], p[0]) * 180.0 / M_PI; if (r < 0) r += 360.0;
    *pra = r; *pdec = asin(p[2] / n) * 180.0 / M_PI;
}

// カメラ座標でのずれの大きさ (度)。 表示用: x = u, y = w の方向
static void bs_deg(double *dx, double *dy) {
    *dx = bs_active ? atan(bs_u) * 180.0 / M_PI : 0; *dy = bs_active ? atan(bs_w) * 180.0 / M_PI : 0;
}

typedef struct { uint32_t magic; double u, w; } bs_blob_t;
#define BS_MAGIC 0x42533031u
static void bs_save(void) {
    nvs_handle_t h; if (nvs_open("efinder", NVS_READWRITE, &h) != ESP_OK) return;
    bs_blob_t b = { BS_MAGIC, bs_u, bs_w };
    if (bs_active) nvs_set_blob(h, "bs", &b, sizeof b); else nvs_erase_key(h, "bs");
    nvs_commit(h); nvs_close(h);
}
static void bs_save_enable(void) {
    nvs_handle_t h; if (nvs_open("efinder", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "bsen", (uint8_t)(bs_enable ? 1 : 0)); nvs_commit(h); nvs_close(h);
}
static void bs_load(void) {
    nvs_handle_t h; if (nvs_open("efinder", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t en = 0; if (nvs_get_u8(h, "bsen", &en) == ESP_OK) bs_enable = en ? 1 : 0;
    ESP_LOGI("bs", "Sync のデバイス側反映: %s", bs_enable ? "ON" : "OFF");
    bs_blob_t b; size_t n = sizeof b;
    if (nvs_get_blob(h, "bs", &b, &n) == ESP_OK && n == sizeof b && b.magic == BS_MAGIC && isfinite(b.u) && isfinite(b.w)) {
        bs_u = b.u; bs_w = b.w; bs_active = 1;
        ESP_LOGI("bs", "照準のずれを読み込み: u=%.5f w=%.5f", bs_u, bs_w);
    }
    nvs_close(h);
}
static void bs_clear(void) { bs_u = bs_w = 0; bs_active = 0; bs_save(); }
