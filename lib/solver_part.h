#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>

typedef struct { float y, x; } centroid_t;
typedef struct { double v[3]; } vec3_t;

void compute_vectors(const centroid_t *c, int n, int height, int width,
                     double fov_rad, vec3_t *out)
{
    double s  = 2.0 * tan(fov_rad / 2.0) / width;
    double cy = height / 2.0, cx = width / 2.0;
    for (int i = 0; i < n; i++) {
        double j = (cx - c[i].x) * s;
        double k = (cy - c[i].y) * s;
        double inv = 1.0 / sqrt(1.0 + j * j + k * k);
        out[i].v[0] = inv;
        out[i].v[1] = j * inv;
        out[i].v[2] = k * inv;
    }
}

/* ---- breadth_first_combinations (r=4) : colex order -------------------- */
#define P_SIZE 4
typedef struct { int n; int c[P_SIZE]; bool done; } bfc_t;

static void bfc_init(bfc_t *it, int n) {
    it->n = n;
    it->done = (n < P_SIZE);
    for (int i = 0; i < P_SIZE; i++) it->c[i] = i;
}
/* 現在の組を pos[] に返し、次へ進める。終わりなら false */
static bool bfc_next(bfc_t *it, int pos[P_SIZE]) {
    if (it->done) return false;
    for (int i = 0; i < P_SIZE; i++) pos[i] = it->c[i];
    int i = 0;
    for (; i < P_SIZE; i++) {
        int limit = (i + 1 < P_SIZE) ? it->c[i + 1] : it->n;
        if (it->c[i] + 1 < limit) break;
    }
    if (i == P_SIZE) { it->done = true; }
    else {
        it->c[i]++;
        for (int k = 0; k < i; k++) it->c[k] = k;
    }
    return true;
}

/* ---- pattern keys ------------------------------------------------------ */
static const int EI[6] = {0,0,0,1,1,2};
static const int EJ[6] = {1,2,3,2,3,3};

typedef struct { int d2; int key[5]; } keycand_t;

static int cmp_cand(const void *pa, const void *pb) {
    const keycand_t *a = pa, *b = pb;
    if (a->d2 != b->d2) return a->d2 - b->d2;
    for (int i = 0; i < 5; i++)
        if (a->key[i] != b->key[i]) return a->key[i] - b->key[i];
    return 0;
}

static double angle_from_distance(double d) { return 2.0 * asin(0.5 * d); }

int make_keys(const vec3_t v[4], int bins, double max_err,
              double *largest_edge, keycand_t *out, int max_out)
{
    double e[6];
    for (int k = 0; k < 6; k++) {
        const double *a = v[EI[k]].v, *b = v[EJ[k]].v;
        double d = sqrt((a[0]-b[0])*(a[0]-b[0]) + (a[1]-b[1])*(a[1]-b[1])
                      + (a[2]-b[2])*(a[2]-b[2]));
        e[k] = angle_from_distance(d);
    }
    for (int i = 1; i < 6; i++) {
        double x = e[i]; int j = i - 1;
        while (j >= 0 && e[j] > x) { e[j+1] = e[j]; j--; }
        e[j+1] = x;
    }
    *largest_edge = e[5];

    int center[5], lo[5], hi[5], cur[5];
    for (int i = 0; i < 5; i++) {
        double r = e[i] / e[5];
        center[i] = (int)(r * bins);
        double l = (r - max_err) * bins; if (l < 0) l = 0;
        double h = (r + max_err) * bins; if (h > bins) h = bins;
        lo[i] = (int)l; hi[i] = (int)h; cur[i] = lo[i];
    }
    int n = 0;
    for (;;) {
        if (n >= max_out) return -1;
        keycand_t *c = &out[n++];
        c->d2 = 0;
        for (int i = 0; i < 5; i++) {
            c->key[i] = cur[i];
            int dd = cur[i] - center[i];
            c->d2 += dd * dd;
        }
        int ax = 4;
        while (ax >= 0 && ++cur[ax] > hi[ax]) { cur[ax] = lo[ax]; ax--; }
        if (ax < 0) break;
    }
    qsort(out, n, sizeof(keycand_t), cmp_cand);
    return n;
}
