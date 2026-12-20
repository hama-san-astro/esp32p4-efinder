/*
 * lx200.h -- Meade LX200 プロトコル (SkySafari / Stellarium 向けの「望遠鏡エミュレータ」) の最小実装
 *
 *   通信 (TCP) は含まない。1 コマンド分の文字列 (":GR#" など) を渡すと、応答の文字列を返す。
 *   Cedar の server/src/lx200_server.rs の動作 (Copyright (c) 2025 Omair Kamil, Cedar / FSL-1.1-MIT) に合わせてある。
 *   SkySafari は WiFi 接続ではコマンドごとに接続を開閉する (TCP ポート 4030)。
 *
 *   使い方:
 *     lx200_t s; lx200_init(&s, 2026.9);             // 引数: 現在の年 (十進年)。時計が無ければビルド日付で十分
 *     lx200_set_position(&s, ra_j2000_deg, dec_j2000_deg, valid);   // plate solve の結果を随時入れる
 *     len = lx200_process(&s, buf, n, out, sizeof out);             // 受信した文字列 → 送り返す文字列
 *   座標は内部では J2000。SkySafari へは現在の年 (JNow) に歳差補正して返す。
 *   SkySafari が送る Sync (:CM#) / GoTo (:MS#) の目標は、s.sync_pending / s.slew_active で取り出せる。
 *
 *   Copyright notice: derived from CedarServer behavior (FSL-1.1-MIT). See LICENSE-cedar-detect.md.
 */
#ifndef LX200_H
#define LX200_H
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

typedef struct {
    double ra_deg, dec_deg;          /* 光軸 (J2000, 度) */
    int    valid;                    /* 解が有効か。無効なら赤緯を 0.1° 揺らして「不明」を知らせる */
    double jnow_epoch;               /* 現在の年 (十進年)。:SC# で更新される */
    int    wiggle;
    int    have_snap; double snap_dec;           /* :GR# のときの赤緯を :GD# で使う (RA/Dec の時刻ずれ防止) */
    double tgt_ra, tgt_dec; int have_tra, have_tdec;   /* :Sr# / :Sd# で来た目標 (JNow, 度) */
    int    sync_pending; double sync_ra, sync_dec;     /* :CM# で来た同期 (J2000, 度) */
    int    slew_active;  double slew_ra, slew_dec;     /* :MS# で来た GoTo 目標 (J2000, 度) */
    char   lat[8], lon[9];           /* :St# / :Sg# で来た観測地。 "+35*40" など */
    char   tz[8];                    /* :SG# の文字列 */
    char   time_s[9];                /* :SL# の文字列 "HH:MM:SS" */
    char   date_s[9];                /* :SC# の文字列 "MM/DD/YY" */
} lx200_t;

/* ---------- 歳差補正 (Meeus "Astronomical Algorithms" 21.2-21.4 の厳密式) ---------- */
static void lx200_precess(double ra, double dec, double ep_from, double ep_to, double *ra2, double *dec2) {
    if (fabs(ep_from - ep_to) < 1e-10) { *ra2 = ra; *dec2 = dec; return; }
    double jd0 = 2451545.0 + (ep_from - 2000.0) * 365.25, jd = 2451545.0 + (ep_to - 2000.0) * 365.25;
    double T = (jd0 - 2451545.0) / 36525.0, t = (jd - jd0) / 36525.0, as = M_PI / (180.0 * 3600.0);
    double zeta  = ((2306.2181 + 1.39656 * T - 0.000139 * T * T) * t + (0.30188 - 0.000344 * T) * t * t + 0.017998 * t * t * t) * as;
    double z     = ((2306.2181 + 1.39656 * T - 0.000139 * T * T) * t + (1.09468 + 0.000066 * T) * t * t + 0.018203 * t * t * t) * as;
    double theta = ((2004.3109 - 0.85330 * T - 0.000217 * T * T) * t - (0.42665 + 0.000217 * T) * t * t - 0.041833 * t * t * t) * as;
    double A = cos(dec) * sin(ra + zeta);
    double B = cos(theta) * cos(dec) * cos(ra + zeta) - sin(theta) * sin(dec);
    double C = sin(theta) * cos(dec) * cos(ra + zeta) + cos(theta) * sin(dec);
    double r = atan2(A, B) + z;
    r = fmod(r, 2.0 * M_PI); if (r < 0) r += 2.0 * M_PI;
    *ra2 = r; *dec2 = asin(C > 1.0 ? 1.0 : (C < -1.0 ? -1.0 : C));
}
/* 度 → 度 (J2000 から現在の年へ / 現在の年から J2000 へ) */
static void lx200_to_jnow(const lx200_t *s, double ra, double dec, double *ra2, double *dec2) {
    double r, d; lx200_precess(ra * M_PI / 180.0, dec * M_PI / 180.0, 2000.0, s->jnow_epoch, &r, &d);
    *ra2 = fmod(r * 180.0 / M_PI + 360.0, 360.0); *dec2 = d * 180.0 / M_PI;
}
static void lx200_to_j2000(const lx200_t *s, double ra, double dec, double *ra2, double *dec2) {
    double r, d; lx200_precess(ra * M_PI / 180.0, dec * M_PI / 180.0, s->jnow_epoch, 2000.0, &r, &d);
    *ra2 = fmod(r * 180.0 / M_PI + 360.0, 360.0); *dec2 = d * 180.0 / M_PI;
}

/* ---------- 度分秒の整形 (Cedar の to_dms / to_hms と同じ丸め) ---------- */
static void lx200_dms(double deg, long *d, long *m, long *sec) {
    double a = fabs(deg); long dd = (long)a; double rem = (a - dd) * 60.0; long mm = (long)rem;
    double rem2 = (rem - mm) * 60.0; long ss = (long)floor(rem2 + 0.5);
    if (ss == 60) { ss = 0; mm++; if (mm == 60) { mm = 0; dd++; } }
    *d = deg < 0 ? -dd : dd; *m = mm; *sec = ss;
}

static void lx200_init(lx200_t *s, double epoch) {
    memset(s, 0, sizeof *s);
    s->jnow_epoch = epoch; s->valid = 0;
    strcpy(s->lat, "+00*00"); strcpy(s->lon, "000*00"); strcpy(s->tz, "+00.0");
    strcpy(s->time_s, "00:00:00"); strcpy(s->date_s, "01/01/26");
}
static void lx200_set_position(lx200_t *s, double ra_deg, double dec_deg, int valid) { s->ra_deg = ra_deg; s->dec_deg = dec_deg; s->valid = valid; }

/* "±DD" / "HH" などの整数 + 分 + 秒 → 度 (Cedar の parse_coordinates)。失敗なら 0。 */
static int lx200_parse3(const char *d, const char *m, const char *sec, double *out) {
    char *e1, *e2, *e3; long dd = strtol(d, &e1, 10), mm = strtol(m, &e2, 10), ss = strtol(sec, &e3, 10);
    if (e1 == d || e2 == m || e3 == sec) return 0;
    while (*d == ' ') d++;
    int neg = dd < 0 || *d == '-';
    double v = labs(dd) + mm / 60.0 + ss / 3600.0; *out = neg ? -v : v; return 1;
}

/* 1 コマンド (':' で始まり '#' で終わる文字列) → 応答。戻り値は out に書いたバイト数 (応答なしは 0)。 */
static int lx200_process(lx200_t *s, const char *in, int n, char *out, int cap) {
    char cmd[64]; int ci = 0;
    if (n < 2 || in[0] != ':') return 0;
    if (n > 63) n = 63;
    memcpy(cmd, in, (size_t)n); cmd[n] = 0;
    int k = 1; while (k < n && ((cmd[k] >= 'A' && cmd[k] <= 'Z') || (cmd[k] >= 'a' && cmd[k] <= 'z'))) k++;
    if (k == 1) return 0;
    char name[8]; ci = k - 1 < 7 ? k - 1 : 7; memcpy(name, cmd + 1, (size_t)ci); name[ci] = 0;
    const char *R = NULL; char buf[96]; buf[0] = 0;
#define IS(x) (strcmp(name, x) == 0)
    if (IS("GR")) {
        double ra, dec; lx200_to_jnow(s, s->ra_deg, s->dec_deg, &ra, &dec);
        s->snap_dec = dec; s->have_snap = 1;
        double h = fmod(fmod(ra, 360.0) / 15.0 + 24.0, 24.0); long hh, mm, ss; lx200_dms(h, &hh, &mm, &ss); if (hh == 24) hh = 0;
        snprintf(buf, sizeof buf, "%02ld:%02ld:%02ld#", hh, mm, ss); R = buf;
    } else if (IS("GD")) {
        double dec;
        if (s->have_snap) { dec = s->snap_dec; s->have_snap = 0; }
        else { double r; lx200_to_jnow(s, s->ra_deg, s->dec_deg, &r, &dec); }
        if (!s->valid) { s->wiggle = !s->wiggle; if (s->wiggle) dec += dec > 0 ? -0.1 : 0.1; }
        char sign = '+'; if (dec < 0) { dec = -dec; sign = '-'; }
        long d, m, ss; lx200_dms(dec, &d, &m, &ss);
        snprintf(buf, sizeof buf, "%c%02ld*%02ld'%02ld#", sign, d, m, ss); R = buf;
    } else if (IS("Sr")) {
        double h; if (n >= 11 && lx200_parse3(cmd + 3, cmd + 6, cmd + 9, &h)) { s->tgt_ra = h * 15.0; s->have_tra = 1; R = "1"; } else R = "0";
    } else if (IS("Sd")) {
        double dg; if (n >= 12 && lx200_parse3(cmd + 3, cmd + 7, cmd + 10, &dg)) { s->tgt_dec = dg; s->have_tdec = 1; R = "1"; } else R = "0";
    } else if (IS("CM")) {
        if (s->have_tra && s->have_tdec) { lx200_to_j2000(s, s->tgt_ra, s->tgt_dec, &s->sync_ra, &s->sync_dec); s->sync_pending = 1; }
        s->have_tra = s->have_tdec = 0; R = " M31 EX GAL MAG 3.5 SZ178.0'#";
    } else if (IS("MS")) {
        if (s->have_tra && s->have_tdec) { lx200_to_j2000(s, s->tgt_ra, s->tgt_dec, &s->slew_ra, &s->slew_dec); s->slew_active = 1; R = "0"; }
        else R = "1No object#";
        s->have_tra = s->have_tdec = 0;
    } else if (IS("D")) { R = s->slew_active ? "\x7f#" : "#";
    } else if (IS("Q")) { s->slew_active = 0; return 0;
    } else if (IS("Qe") || IS("Qn") || IS("Qs") || IS("Qw") || IS("Me") || IS("Mn") || IS("Ms") || IS("Mw") || IS("RS") || IS("U")) { return 0;
    } else if (IS("GVP")) { R = "Cedar#";   /* 製品名。SkySafari は文字列を気にしない */
    } else if (IS("GVN")) { R = "01.0#";
    } else if (IS("GVD")) { R = "Nov 14 2025#";
    } else if (IS("GVT")) { R = "23:00:00#";
    } else if (IS("GW")) { R = "AT1";
    } else if (IS("Gt")) { snprintf(buf, sizeof buf, "%s#", s->lat); R = buf;
    } else if (IS("Gg")) { snprintf(buf, sizeof buf, "%s#", s->lon); R = buf;
    } else if (IS("GG")) { snprintf(buf, sizeof buf, "%s#", s->tz); R = buf;
    } else if (IS("GL")) { snprintf(buf, sizeof buf, "%s#", s->time_s); R = buf;
    } else if (IS("GC")) { snprintf(buf, sizeof buf, "%s#", s->date_s); R = buf;
    } else if (IS("St")) { if (n >= 9) { memcpy(s->lat, cmd + 3, 6); s->lat[6] = 0; R = "1"; } else R = "0";
    } else if (IS("Sg")) { if (n >= 9) { memcpy(s->lon, cmd + 3, 6); s->lon[6] = 0; R = "1"; } else R = "0";
    } else if (IS("SG")) { if (n >= 8) { memcpy(s->tz, cmd + 3, 5); s->tz[5] = 0; R = "1"; } else R = "0";
    } else if (IS("SL")) { if (n >= 11) { memcpy(s->time_s, cmd + 3, 8); s->time_s[8] = 0; R = "1"; } else R = "0";
    } else if (IS("SC")) {
        if (n >= 11) {
            memcpy(s->date_s, cmd + 3, 8); s->date_s[8] = 0;
            int mo = atoi(cmd + 3), da = atoi(cmd + 6), yr = 2000 + atoi(cmd + 9);
            static const int cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
            int leap = (yr % 4 == 0 && (yr % 100 != 0 || yr % 400 == 0));
            if (mo >= 1 && mo <= 12) { int doy = cum[mo - 1] + da - 1 + (leap && mo > 2); s->jnow_epoch = yr + (doy + 0.5) / (leap ? 366.0 : 365.0); }
            R = "1Updating Planetary Data# #";
        } else R = "0";
    } else if (IS("Sw")) { R = "1";
    } else { return 0; }
#undef IS
    int len = (int)strlen(R); if (len > cap) len = cap;
    memcpy(out, R, (size_t)len); return len;
}

/* 受信バッファに複数のコマンドが入っていても '#' で区切って順に処理し、応答を連結する (Cedar と同じ) */
static int lx200_process_stream(lx200_t *s, const char *in, int n, char *out, int cap) {
    int used = 0, start = 0;
    for (int i = 0; i < n; i++) if (in[i] == '#') {
        used += lx200_process(s, in + start, i - start + 1, out + used, cap - used);
        start = i + 1;
    }
    return used;
}
#endif
