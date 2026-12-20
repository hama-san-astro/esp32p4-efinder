// exp_policy.h: ソルブモードの露出の決め方 (固定 + 失敗が続いたときだけ延長)。 星の数は見ない。
//   既定 def で撮る。 連続 fail_n 回ソルブに失敗したら 2 倍にする (上限 max まで)。
//   延長中に ret_n 回連続で成功したら、 既定に戻す。
//   背景が明るすぎるときの短縮 (bg_guard) は、 main.c 側でこの後にかける。
#pragma once
typedef struct { double def, max, min, target; int fail, ok, fail_n, ret_n, hi_run, lo_run; } exp_pol_t;
static void exp_pol_init(exp_pol_t *p, double def_s, double max_s, int fail_n, int ret_n) {
    p->def = def_s; p->max = max_s < def_s ? def_s : max_s; p->target = def_s;
    p->fail = 0; p->ok = 0; p->fail_n = fail_n < 1 ? 1 : fail_n; p->ret_n = ret_n < 1 ? 1 : ret_n;
    p->min = def_s; p->hi_run = 0; p->lo_run = 0;
}
static void exp_pol_set_min(exp_pol_t *p, double min_s) { p->min = min_s > p->def ? p->def : min_s; }
static void exp_pol_reset(exp_pol_t *p) { p->target = p->def; p->fail = 0; p->ok = 0; p->hi_run = 0; p->lo_run = 0; }
// solved: そのフレームでソルブできたか。 戻り値: 0 変化なし / 1 延長した / -1 既定に戻した
static int exp_pol_update(exp_pol_t *p, int solved) {
    if (solved) {
        p->fail = 0;
        if (p->target > p->def && ++p->ok >= p->ret_n) { p->target = p->def; p->ok = 0; return -1; }
    } else {
        p->ok = 0;
        if (++p->fail >= p->fail_n && p->target < p->max) {
            p->target *= 2; if (p->target > p->max) p->target = p->max; p->fail = 0; return 1;
        }
    }
    return 0;
}
// 星の数で露出を短くする方式 (上限は max = 既定の def)。 解けた星の数 n で決める:
//   n >= hi が 5 回続いたら、 0.7 倍に短縮 (下限 min)。  n < lo が 3 回続いたら、 1/0.7 倍に戻す (上限 def)。
//   解けないことが 2 回続いたら、 既定 def まで一気に戻す。 既定以上では、 従来の延長 (exp_pol_update) に任せる。
// 戻り値: 0 変化なし / 1 長くした / -1 短くした
static int exp_pol_adapt(exp_pol_t *p, int solved, int n, int hi, int lo) {
    if (!solved) {
        p->hi_run = 0; p->lo_run = 0;
        if (p->target < p->def) { p->ok = 0; if (++p->fail >= 2) { p->target = p->def; p->fail = 0; return 1; } return 0; }
        return exp_pol_update(p, 0);
    }
    if (p->target > p->def) return exp_pol_update(p, 1);
    p->fail = 0;
    if (n >= hi) {
        p->lo_run = 0;
        if (++p->hi_run >= 5 && p->target > p->min) { double t = p->target * 0.7; p->target = t < p->min ? p->min : t; p->hi_run = 0; return -1; }
    } else if (n < lo) {
        p->hi_run = 0;
        if (++p->lo_run >= 3 && p->target < p->def) { double t = p->target / 0.7; p->target = t > p->def ? p->def : t; p->lo_run = 0; return 1; }
    } else { p->hi_run = 0; p->lo_run = 0; }
    return 0;
}
// 現在の露出 e [s] から、 次の露出 (背景ガードの前) を返す。 目標より短いとき (明るい所から戻るとき) は 2 倍ずつ戻す。
static double exp_pol_next(const exp_pol_t *p, double e) {
    if (e < p->target) { double n = e * 2; return n < p->target ? n : p->target; }
    return p->target;
}
