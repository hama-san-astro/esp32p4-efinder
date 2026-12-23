// target.h: 目標 (ブラウザの /goto で指定) と、 今の照準から見た「押す向き」の計算。
//   座標の取り方は boresight.h と同じ。 カメラ座標: 光軸 r0、 u 方向 r1、 w 方向 r2。 画像の右 = -u、 画像の上 = +w。
//   照準 = 光軸 + Sync / タップで決めたずれ (bs_u, bs_w)。 カメラは筒に固定なので、 画像の向き = 筒を押す向き (時刻・場所は要らない)。
//   上 / 右 の角度は、 カメラ座標の「方位 (右が正)」「仰角 (上が正)」の差。 距離は、 照準と目標の間の正確な角距離。
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "esp_log.h"
#include "catalog.h"

static SemaphoreHandle_t tgt_mu;
static volatile int tgt_set;                    // 1: 目標がある
static double tgt_ra, tgt_dec;                  // 目標 (度, J2000)
static char tgt_name[16], tgt_con[4];           // "NGC 7331", "Peg"
static const char *tgt_type = "";               // OpenNGC の種類 ("G" など)
static int tgt_cat = -1, tgt_num = 0;
static int tgt_mag = 255;                       // 等級 x10 (255 = 不明)
// 計算結果 (ソルブのたびに更新。 ブラウザが読む)
static volatile int view_tgt_ok;                // 1: 上の値が有効 (目標があり、 直近のソルブが成功)
static volatile double view_tgt_up, view_tgt_right, view_tgt_dist;   // 度。 up > 0: 上へ、 right > 0: 右へ押す
static volatile double view_tgt_px = -1, view_tgt_py = -1;           // 目標の画像上の位置 (-1: 画像の外または背面)

static void tgt_init(void) { if (!tgt_mu) tgt_mu = xSemaphoreCreateMutex(); }

typedef struct { uint32_t magic; uint8_t cat; uint16_t num; } tgt_blob_t;
#define TGT_MAGIC 0x54473031u
static void tgt_save(int cat, int num) {   // cat < 0: 消す
    nvs_handle_t h; if (nvs_open("efinder", NVS_READWRITE, &h) != ESP_OK) return;
    tgt_blob_t b = { TGT_MAGIC, (uint8_t)cat, (uint16_t)num };
    if (cat >= 0) nvs_set_blob(h, "tgt", &b, sizeof b); else nvs_erase_key(h, "tgt");
    nvs_commit(h); nvs_close(h);
}

// 目標を設定する。 0: 成功、 -1: カタログにない
static int tgt_goto(int cat, int num, int save) {
    const cat_obj_t *o = cat_find(cat, num);
    if (!o) return -1;
    tgt_init();
    xSemaphoreTake(tgt_mu, portMAX_DELAY);
    tgt_ra = o->ra; tgt_dec = o->dec; tgt_cat = cat; tgt_num = num;
    snprintf(tgt_name, sizeof tgt_name, "%s %d", CAT_NAME[cat], num);
    memcpy(tgt_con, o->con, 4); tgt_con[3] = 0;
    tgt_type = CAT_TYPE_NAME[o->type]; tgt_mag = o->mag;
    tgt_set = 1; view_tgt_ok = 0;
    xSemaphoreGive(tgt_mu);
    if (save) tgt_save(cat, num);
    trk_target(cat, num);
    ESP_LOGI("tgt", "目標: %s (%s %s) RA=%.4f Dec=%.4f", tgt_name, tgt_type, tgt_con, o->ra, o->dec);
    return 0;
}
// 座標 (J2000, 度) から目標を設定する (SkySafari の GoTo)。 0.05° (3 分角) 以内に M / NGC / IC / C の天体があれば、 一番明るいものの名前を付ける
//   (等級不明は最後。 同じ天体の別名 (M 31 / NGC 224 など) は M が先)。 なければ名前は "SkySafari"。 戻り値: 名前が付いたら 1
static int tgt_goto_coords(double ra, double dec) {
    double lim = 0.05, d1 = dec * M_PI / 180.0, sd1 = sin(d1), cd1 = cos(d1);
    const cat_obj_t *bo = NULL;
    for (size_t i = 0; i < CAT_COUNT; i++) {
        const cat_obj_t *o = &CAT_DATA[i];
        if (fabs((double)o->dec - dec) > lim) continue;
        double d2 = (double)o->dec * M_PI / 180.0, dr = ((double)o->ra - ra) * M_PI / 180.0;
        double c = sd1 * sin(d2) + cd1 * cos(d2) * cos(dr);
        if (c > 1.0) c = 1.0;
        if (acos(c) * 180.0 / M_PI < lim && (!bo || cat_before(o, bo))) bo = o;
    }
    tgt_init();
    xSemaphoreTake(tgt_mu, portMAX_DELAY);
    tgt_ra = ra; tgt_dec = dec;
    if (bo) {
        tgt_cat = bo->cat; tgt_num = bo->num;
        snprintf(tgt_name, sizeof tgt_name, "%s %d", CAT_NAME[bo->cat], bo->num);
        memcpy(tgt_con, bo->con, 4); tgt_con[3] = 0;
        tgt_type = CAT_TYPE_NAME[bo->type]; tgt_mag = bo->mag;
    } else {
        tgt_cat = -1; tgt_num = 0;
        snprintf(tgt_name, sizeof tgt_name, "SkySafari");
        tgt_con[0] = 0; tgt_type = ""; tgt_mag = 255;
    }
    tgt_set = 1; view_tgt_ok = 0;
    xSemaphoreGive(tgt_mu);
    if (bo) tgt_save(bo->cat, bo->num); else tgt_save(-1, 0);
    trk_target(bo ? bo->cat : 255, bo ? bo->num : 0);
    ESP_LOGI("tgt", "目標 (SkySafari の GoTo): %s RA=%.4f Dec=%.4f%s", tgt_name, ra, dec, bo ? "" : " (近くにカタログの天体なし)");
    return bo != NULL;
}
static void tgt_clear(void) {
    tgt_init();
    xSemaphoreTake(tgt_mu, portMAX_DELAY); tgt_set = 0; view_tgt_ok = 0; view_tgt_px = view_tgt_py = -1; xSemaphoreGive(tgt_mu);
    tgt_save(-1, 0);
    trk_target(254, 0);
    ESP_LOGI("tgt", "目標を解除");
}
static void tgt_load(void) {   // 起動時: 前回の目標を戻す
    tgt_init();
    nvs_handle_t h; if (nvs_open("efinder", NVS_READONLY, &h) != ESP_OK) return;
    tgt_blob_t b; size_t n = sizeof b;
    if (nvs_get_blob(h, "tgt", &b, &n) == ESP_OK && n == sizeof b && b.magic == TGT_MAGIC) tgt_goto(b.cat, b.num, 0);
    nvs_close(h);
}

// 解 (光軸 ra, dec, roll) から、 目標までの「押す向き」を出す。 呼び出し側が、 bs_* を守るロックを持っていること。
//   sc: 1 ピクセルあたりのカメラ座標 (aim_scale)、 cx, cy: 画像の中心
static void tgt_compute(double ra, double dec, double roll, double sc, double cx, double cy) {
    if (!tgt_set || !tgt_mu) { view_tgt_ok = 0; return; }
    xSemaphoreTake(tgt_mu, portMAX_DELAY); double tra = tgt_ra, tdec = tgt_dec; xSemaphoreGive(tgt_mu);
    double r0[3], r1[3], r2[3], v[3];
    bs_axes(ra, dec, roll, r0, r1, r2);
    double a = tra * M_PI / 180.0, d = tdec * M_PI / 180.0;
    v[0] = cos(d) * cos(a); v[1] = cos(d) * sin(a); v[2] = sin(d);
    double cxx = bs_dot(r0, v), cyy = bs_dot(r1, v), czz = bs_dot(r2, v);   // 目標のカメラ座標 (光軸, u, w)
    double bu = (bs_active && bs_enable) ? bs_u : 0.0, bw = (bs_active && bs_enable) ? bs_w : 0.0;
    double an = sqrt(1.0 + bu * bu + bw * bw);
    double ax = 1.0 / an, ay = bu / an, az = bw / an;                          // 照準のカメラ座標
    double ph_t = atan2(-cyy, cxx), ph_a = atan2(-ay, ax);                    // 方位: 右が正
    double pv_t = atan2(czz, hypot(cxx, cyy)), pv_a = atan2(az, hypot(ax, ay)); // 仰角: 上が正
    double dr = ph_t - ph_a; if (dr > M_PI) dr -= 2 * M_PI; if (dr < -M_PI) dr += 2 * M_PI;
    double dot = ax * cxx + ay * cyy + az * czz; if (dot > 1) dot = 1; if (dot < -1) dot = -1;
    view_tgt_right = dr * 180.0 / M_PI;
    view_tgt_up = (pv_t - pv_a) * 180.0 / M_PI;
    view_tgt_dist = acos(dot) * 180.0 / M_PI;
    if (cxx > 0.05) { view_tgt_px = cx - (cyy / cxx) / sc; view_tgt_py = cy - (czz / cxx) / sc; }
    else view_tgt_px = view_tgt_py = -1;
    view_tgt_ok = 1;
}

// ---- 視野内の天体 (照準を中心に、 半径 rad° 以内を明るい順に) ----
#define FLD_MAX 8
#define FLD_POOL 48
typedef struct { const cat_obj_t *o; float up, right, dist; } fld_hit_t;   // up / right: 照準から見て、 その天体を中心に入れるために押す向き (度)
static volatile double fld_ra, fld_dec, fld_roll;   // 直近の解 (main が、 ソルブが成功するたびに更新する)

// maxmag: これより暗い (数字が大きい) 天体は除く (255 = 等級不明も含める)。 戻り値: 件数 (最大 nmax)。 同じ位置の別名は、 先に来る方だけ
static int fld_find(double ra, double dec, double roll, double rad, int maxmag, fld_hit_t *out, int nmax) {
    double r0[3], r1[3], r2[3];
    bs_axes(ra, dec, roll, r0, r1, r2);
    double bu = (bs_active && bs_enable) ? bs_u : 0.0, bw = (bs_active && bs_enable) ? bs_w : 0.0;
    double an = sqrt(1.0 + bu * bu + bw * bw), ax = 1.0 / an, ay = bu / an, az = bw / an;   // 照準のカメラ座標
    double A[3];
    for (int k = 0; k < 3; k++) A[k] = ax * r0[k] + ay * r1[k] + az * r2[k];               // 照準の方向 (天球上)
    double adec = asin(A[2] > 1 ? 1 : (A[2] < -1 ? -1 : A[2])) * 180.0 / M_PI, cr = cos(rad * M_PI / 180.0);
    double ph_a = atan2(-ay, ax), pv_a = atan2(az, hypot(ax, ay));
    const cat_obj_t *c[FLD_POOL]; int nc = 0;
    for (size_t i = 0; i < CAT_COUNT; i++) {
        const cat_obj_t *o = &CAT_DATA[i];
        if (o->mag > maxmag || fabs((double)o->dec - adec) > rad) continue;
        double a = (double)o->ra * M_PI / 180.0, d = (double)o->dec * M_PI / 180.0;
        double v[3] = { cos(d) * cos(a), cos(d) * sin(a), sin(d) };
        if (bs_dot(A, v) < cr) continue;
        int j;
        if (nc < FLD_POOL) j = nc++;
        else if (cat_before(o, c[FLD_POOL - 1])) j = FLD_POOL - 1;
        else continue;
        while (j > 0 && cat_before(o, c[j - 1])) { c[j] = c[j - 1]; j--; }
        c[j] = o;
    }
    int n = 0;
    for (int i = 0; i < nc && n < nmax; i++) {
        const cat_obj_t *o = c[i];
        int dup = 0;
        for (int k = 0; k < n; k++) {
            double dd = fabs((double)o->dec - (double)out[k].o->dec), dr = fabs((double)o->ra - (double)out[k].o->ra) * cos((double)o->dec * M_PI / 180.0);
            if (dd < 0.002 && dr < 0.002) { dup = 1; break; }
        }
        if (dup) continue;
        double a = (double)o->ra * M_PI / 180.0, d = (double)o->dec * M_PI / 180.0;
        double v[3] = { cos(d) * cos(a), cos(d) * sin(a), sin(d) };
        double cxx = bs_dot(r0, v), cyy = bs_dot(r1, v), czz = bs_dot(r2, v);
        double ph = atan2(-cyy, cxx), pv = atan2(czz, hypot(cxx, cyy));
        double dr = ph - ph_a; if (dr > M_PI) dr -= 2 * M_PI; if (dr < -M_PI) dr += 2 * M_PI;
        double dot = bs_dot(A, v); if (dot > 1) dot = 1; if (dot < -1) dot = -1;
        out[n].o = o; out[n].right = (float)(dr * 180.0 / M_PI); out[n].up = (float)((pv - pv_a) * 180.0 / M_PI); out[n].dist = (float)(acos(dot) * 180.0 / M_PI);
        n++;
    }
    return n;
}
