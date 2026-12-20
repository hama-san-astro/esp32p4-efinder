// catalog.h: M / NGC / IC / C の名前から座標を引く (目標指定用)。 データは catalog_data.h (OpenNGC, CC BY-SA 4.0)。
#pragma once
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include "catalog_data.h"

enum { CAT_M = 0, CAT_NGC = 1, CAT_IC = 2, CAT_C = 3, CAT_ABELL = 4, CAT_NAMES_N = 5 };
static const char *const CAT_NAME[CAT_NAMES_N] = { "M", "NGC", "IC", "C", "Abell" };

// カタログ名 ("M", "NGC", "IC", "C", "Abell"。 大文字小文字は問わない) → 番号。 未知は -1
static int cat_parse(const char *s) {
    for (int i = 0; i < CAT_NAMES_N; i++) if (!strcasecmp(s, CAT_NAME[i])) return i;
    return -1;
}

// (cat, num) → 天体。 見つかれば、 データへのポインタ。 なければ NULL (二分探索)
static const cat_obj_t *cat_find(int cat, int num) {
    if (cat < 0 || cat > 255 || num < 0 || num > 65535) return NULL;
    uint32_t key = ((uint32_t)cat << 16) | (uint32_t)num;
    size_t lo = 0, hi = CAT_COUNT;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        uint32_t k = ((uint32_t)CAT_DATA[mid].cat << 16) | CAT_DATA[mid].num;
        if (k == key) return &CAT_DATA[mid];
        if (k < key) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

// 同定の順序: 明るい方 (mag が小さい方) が先。 等級不明 (255) は最後。 同じなら M, NGC, IC, C の順、 番号の小さい方
//   (M 31 と NGC 224 は同じ天体で等級も同じ → M が先)
static int cat_before(const cat_obj_t *a, const cat_obj_t *b) {
    if (a->mag != b->mag) return a->mag < b->mag;
    if (a->cat != b->cat) return a->cat < b->cat;
    return a->num < b->num;
}
