// bin2.h: RAW8 の 2x2 ビニング (ソフト)。 src は 1 画素 1 バイト、 行ピッチ bpl。 出力は dw x dh (src は 2dw x 2dh)。
//   mode 1: 4 画素の平均 (÷4)。 黒レベルはそのまま (16)。 8bit に丸めるので、 1 DN 未満の弱い星は消えうる
//   mode 2: 4 画素の合計の 1/2 (255 で飽和)。 画素値は 2 倍 (黒レベル 32)。 丸めの損が小さく、 暗い星に有利
#pragma once
#include <stdint.h>
#include <stddef.h>
static void bin2x2(const uint8_t *src, size_t bpl, uint8_t *dst, uint32_t dw, uint32_t dh, int mode) {
    for (uint32_t y = 0; y < dh; y++) {
        const uint8_t *r0 = src + (size_t)(2 * y) * bpl, *r1 = r0 + bpl;
        uint8_t *d = dst + (size_t)y * dw;
        if (mode == 2) {
            for (uint32_t x = 0; x < dw; x++) {
                unsigned s = (unsigned)r0[2*x] + r0[2*x+1] + r1[2*x] + r1[2*x+1];
                s = (s + 1) >> 1; d[x] = (uint8_t)(s > 255 ? 255 : s);
            }
        } else {
            for (uint32_t x = 0; x < dw; x++)
                d[x] = (uint8_t)(((unsigned)r0[2*x] + r0[2*x+1] + r1[2*x] + r1[2*x+1] + 2) >> 2);
        }
    }
}
