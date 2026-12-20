// pipe.h: 撮像 (CPU0) とソルブ (CPU1) の受け渡し。 画像バッファ 2 枚を入れ替えるだけで、 コピーしない。
//   撮像側が cur に撮る → ソルブ側が空いていれば、 cur を渡して spare を新しい cur にする。
//   ソルブ側が忙しければ、 そのフレームは捨てる (次のフレームを使う)。
#pragma once
#include <stdint.h>

typedef struct { uint8_t *cur; uint8_t *spare; int busy; } pipe_buf_t;

static inline void pipe_init(pipe_buf_t *p, uint8_t *a, uint8_t *b) { p->cur = a; p->spare = b; p->busy = 0; }
static inline int pipe_busy(pipe_buf_t *p) { return __atomic_load_n(&p->busy, __ATOMIC_ACQUIRE); }
// 撮像側: 空いていれば cur を *job_img に渡して 1 を返す。 忙しければ 0 (cur はそのまま、 次の撮像で上書きされる)
static inline int pipe_try_handoff(pipe_buf_t *p, uint8_t **job_img) {
    if (pipe_busy(p)) return 0;
    *job_img = p->cur; p->cur = p->spare; p->spare = *job_img;
    __atomic_store_n(&p->busy, 1, __ATOMIC_RELEASE);
    return 1;
}
// ソルブ側: 画像を使い終わった
static inline void pipe_done(pipe_buf_t *p) { __atomic_store_n(&p->busy, 0, __ATOMIC_RELEASE); }
