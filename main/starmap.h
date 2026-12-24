// starmap.h: 星図の出力 (ブラウザが HTML を作る) に渡す、 星と天体の小さな表。 HTTP の外側は、 ESP-IDF なしで試せるようにしてある。
//   星: 辞書の星表 (float[n][6] = ra, dec, x, y, z, mag。 ra/dec はラジアン) から、 等級の限界以下を 5 バイトずつ
//     ra u16 (0..65535 → 0..360°)、 dec i16 (±32767 → ±90°)、 mag i8 (等級 x10)
//   天体: catalog_data.h (OpenNGC) から、 13 バイトずつ
//     cat u8 (0 M, 1 NGC, 2 IC, 3 C)、 type u8 (CAT_TYPE_NAME の添字)、 num u16、 ra f32 (度)、 dec f32 (度)、 mag u8 (等級 x10。 255 = 不明)
//   どちらも、 先頭に 8 バイトの見出し ('STR1' または 'DSO1' + 件数 u32) を付けて返す。 リトルエンディアン。
#pragma once
#include <stdint.h>
#include <string.h>
#include <math.h>

#define SMAP_STAR_REC 5
#define SMAP_DSO_REC  13

static int smap_star_pick(const float *s, int maglim10) { return (int)lroundf(s[5] * 10.0f) <= maglim10; }
static void smap_star_enc(const float *s, uint8_t *o) {
    double ra = fmod((double)s[0] * 180.0 / M_PI, 360.0), dec = (double)s[1] * 180.0 / M_PI;
    if (ra < 0) ra += 360.0;
    if (dec > 90) dec = 90;
    if (dec < -90) dec = -90;
    uint16_t r = (uint16_t)((uint32_t)lround(ra / 360.0 * 65536.0) & 0xFFFF);
    int16_t d = (int16_t)lround(dec / 90.0 * 32767.0);
    long m = lroundf(s[5] * 10.0f); if (m < -128) m = -128; if (m > 127) m = 127;
    o[0] = r & 0xFF; o[1] = r >> 8; o[2] = (uint16_t)d & 0xFF; o[3] = (uint16_t)d >> 8; o[4] = (uint8_t)(int8_t)m;
}
// 天体を載せるか: M は全部。 そのほか (NGC / IC / C) は、 等級が分かっていて maglim10 以下のものだけ。 重複・存在しない・星・二重星などは除く
// type の番号は catalog_data.h の CAT_TYPE_NAME の並び: 13 *Ass, 14 *, 15 **, 16 Nova, 18 Other, 19 Dup, 20 NonEx
static int smap_dso_pick(uint8_t cat, uint8_t type, uint8_t mag, int maglim10) {
    if (type == 13 || type == 14 || type == 15 || type == 16 || type == 18 || type == 19 || type == 20) return 0;
    if (cat == 0) return 1;
    return mag != 255 && mag <= maglim10;
}
static void smap_dso_enc(uint8_t cat, uint8_t type, uint16_t num, float ra, float dec, uint8_t mag, uint8_t *o) {
    o[0] = cat; o[1] = type; o[2] = num & 0xFF; o[3] = num >> 8; memcpy(o + 4, &ra, 4); memcpy(o + 8, &dec, 4); o[12] = mag;
}
