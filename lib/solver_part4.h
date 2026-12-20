#pragma once
/* solver_part4.h : 辞書ファイル (export_db.py の出力) の検証とゼロコピー読み込み
 *
 *   database_t db;
 *   int rc = t3db_view(blob, len, &db);      // blob は 4バイト境界。PSRAMに読み込んだもの、
 *   if (rc != T3DB_OK) ...                   // またはフラッシュをメモリマップしたもの
 *   uint32_t crc = t3db_payload_crc32(blob); // 任意: 起動時に破損を調べる (約10MBで数十ms〜1s)
 *   bool ok = (crc == t3db_header(blob)->payload_crc32);
 *
 * blob は読み取り専用で使われ、コピーはしない。blob は db を使う間、解放しないこと。 */
#include "solver_part2.h"

#define T3DB_HEADER_SIZE 128
enum { T3DB_OK = 0, T3DB_E_ALIGN = -1, T3DB_E_SIZE = -2, T3DB_E_MAGIC = -3, T3DB_E_VERSION = -4,
       T3DB_E_FORMAT = -5, T3DB_E_RANGE = -6 };
enum { T3DB_F_LINEAR = 1, T3DB_F_PRESORTED = 2, T3DB_F_HASH16 = 4, T3DB_F_EDGE = 8 };

typedef struct {
    char     magic[4];
    uint32_t version, flags, header_size;
    uint32_t n_stars, n_table, num_patterns, bins, verification_stars, pattern_size;
    float    pattern_max_error, min_fov_deg, max_fov_deg, star_max_mag, epoch_pm;
    uint32_t off_star, off_catalog, off_hash16, off_edge;
    uint32_t payload_crc32, total_size;
    uint8_t  reserved[44];
} t3db_header_t;
_Static_assert(sizeof(t3db_header_t) == T3DB_HEADER_SIZE, "header size");

static const t3db_header_t *t3db_header(const void *blob) { return (const t3db_header_t *)blob; }

static int t3db_range_ok(uint64_t off, uint64_t bytes, uint64_t align, uint64_t total) {
    return off >= T3DB_HEADER_SIZE && off % align == 0 && off + bytes <= total;
}

static int t3db_view(const void *blob, size_t len, database_t *db) {
    if (((uintptr_t)blob & 3) != 0) return T3DB_E_ALIGN;
    if (len < T3DB_HEADER_SIZE) return T3DB_E_SIZE;
    const t3db_header_t *h = (const t3db_header_t *)blob;
    if (memcmp(h->magic, "T3DB", 4) != 0) return T3DB_E_MAGIC;
    if (h->version != 1) return T3DB_E_VERSION;
    if (h->header_size != T3DB_HEADER_SIZE || h->pattern_size != 4 || h->bins == 0 ||
        h->n_table == 0 || h->n_stars == 0 || h->n_stars > 65535) return T3DB_E_FORMAT;
    if (h->total_size > len) return T3DB_E_SIZE;                    /* 途中で切れている */
    uint64_t total = h->total_size;
    if (!t3db_range_ok(h->off_star, (uint64_t)h->n_stars * 24, 4, total)) return T3DB_E_RANGE;
    if (!t3db_range_ok(h->off_catalog, (uint64_t)h->n_table * 8, 2, total)) return T3DB_E_RANGE;
    bool has_h = (h->flags & T3DB_F_HASH16) != 0, has_e = (h->flags & T3DB_F_EDGE) != 0;
    if (has_h && !t3db_range_ok(h->off_hash16, (uint64_t)h->n_table * 2, 2, total)) return T3DB_E_RANGE;
    if (has_e && !t3db_range_ok(h->off_edge, (uint64_t)h->n_table * 2, 2, total)) return T3DB_E_RANGE;

    const uint8_t *b = (const uint8_t *)blob;
    memset(db, 0, sizeof *db);
    db->n_stars = h->n_stars;               db->n_table = h->n_table;
    db->star_table = (const float *)(b + h->off_star);
    db->pattern_catalog = (const uint16_t *)(b + h->off_catalog);
    db->key_hash16 = has_h ? (const uint16_t *)(b + h->off_hash16) : NULL;
    db->largest_edge_h = has_e ? (const uint16_t *)(b + h->off_edge) : NULL;
    db->bins = (int)h->bins;                db->linear_probe = (h->flags & T3DB_F_LINEAR) != 0;
    db->num_patterns = h->num_patterns;     db->presorted = (h->flags & T3DB_F_PRESORTED) != 0;
    db->verification_stars = (int)h->verification_stars;
    db->pattern_max_error = h->pattern_max_error;
    db->min_fov_deg = h->min_fov_deg;       db->max_fov_deg = h->max_fov_deg;
    return T3DB_OK;
}

/* zlib と同じ CRC-32 (多項式 0xEDB88320)。ヘッダの直後から total_size まで */
static uint32_t t3db_payload_crc32(const void *blob) {
    static uint32_t tab[256]; static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
            tab[i] = c;
        }
        init = true;
    }
    const t3db_header_t *h = (const t3db_header_t *)blob;
    const uint8_t *p = (const uint8_t *)blob + T3DB_HEADER_SIZE, *e = (const uint8_t *)blob + h->total_size;
    uint32_t c = 0xFFFFFFFFu;
    while (p < e) c = tab[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
