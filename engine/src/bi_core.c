/* math, string and misc builtins */
#include "bi.h"
#include "gfx.h"
#include "hsvfast.h"
#include <time.h>

/* ---------------------------------------------------------------- math */
BI(abs) { ret_real(ret, fabs(AN(argc, a, 0))); }
/* ceil, floor, round of a number below 2^20: read off its bits (a zero result of a negative
 * argument is -0: left to the general code) */
#ifdef UT_SELFCHECK
#define CHECK_RET(expr, what) do { double w_ = (expr); SELFCHECK(dbl_same(&w_, &ret->r), what); } while (0)
#else
#define CHECK_RET(expr, what) ((void)0)
#endif
BI(ceil) {
    int n;
    if (UT_FIXED_PATHS && argc > 0 && a[0].type == VT_REAL && dbl_ceil_int(&a[0].r, &n) && (n || !(DBL_HI(&a[0].r) >> 31))) {
        ret_int(ret, n);
        CHECK_RET(ceil(a[0].r), "ceil");
    } else ret_real(ret, ceil(AN(argc, a, 0)));
}
BI(floor) {
    int n;
    if (UT_FIXED_PATHS && argc > 0 && a[0].type == VT_REAL && dbl_floor_int(&a[0].r, &n) && (n || !(DBL_HI(&a[0].r) >> 31))) {
        ret_int(ret, n);
        CHECK_RET(floor(a[0].r), "floor");
    } else ret_real(ret, floor(AN(argc, a, 0)));
}
BI(round) {
    int n;
    if (UT_FIXED_PATHS && argc > 0 && a[0].type == VT_REAL && dbl_round_int(&a[0].r, &n)) {
        ret_int(ret, n);
        CHECK_RET(floor(a[0].r + 0.5), "round");
    } else ret_real(ret, floor(AN(argc, a, 0) + 0.5));
}
BI(sqrt) { double v = AN(argc, a, 0); ret_real(ret, v > 0 ? sqrt(v) : 0); }
BI(sqr) { double v = AN(argc, a, 0); ret_real(ret, v * v); }
BI(power) { ret_real(ret, pow(AN(argc, a, 0), AN(argc, a, 1))); }
/* sin and cos of an argument met before.  Draw events compute the same angles every frame (the
 * last Flowey fight's pipe rings: about 450 a frame), and these are fdlibm's polynomials (on a 387
 * a few thousand cycles; without one, about 500 instructions of soft float).  A 2-way cache of 512
 * sets per function returns what the function gave for that argument before: the same bits.
 * Where arguments do not repeat it leaves itself out: after 256 calls with under a quarter found
 * it is skipped for the next 4096. */
extern int g_ffast_on;
typedef struct { uint32_t lo, hi; double r; } TrigMemo;
#ifdef UT_COMPACT
#define TRIG_SETS 128
#else
#define TRIG_SETS 512
#endif
static TrigMemo tmemo[2][TRIG_SETS][2];
static unsigned tm_calls, tm_found, tm_off, tm_init;
double gm_trig(int fn, double x) {
    uint32_t lo, hi;
    unsigned h;
    TrigMemo *s;
    double r;
    if (tm_off) {
        tm_off--;
        if (!g_ffast_on) return fn ? cos(x) : sin(x);
    }
    if (!tm_init) {
        /* every entry holds the argument +0 and its result */
        int f, i;
        double z = 0.0;
        for (f = 0; f < 2; f++)
            for (i = 0; i < TRIG_SETS; i++) {
                tmemo[f][i][0].lo = tmemo[f][i][0].hi = tmemo[f][i][1].lo = tmemo[f][i][1].hi = 0;
                tmemo[f][i][0].r = tmemo[f][i][1].r = f ? cos(z) : sin(z);
            }
        tm_init = 1;
    }
    memcpy(&lo, &x, 4);
    memcpy(&hi, (const char *)&x + 4, 4);
    h = lo * 0x9E3779B1u ^ hi * 0x85EBCA77u;
    s = tmemo[fn][(h ^ (h >> 15)) & (TRIG_SETS - 1)];
    if (++tm_calls == 256) {
        /* (kept on in the last Flowey fight, ffast.c: there a miss costs a few thousand cycles and
         * the pipes and the background find most of theirs) */
        if (tm_found < 64 && !g_ffast_on) tm_off = 4096;
        tm_calls = tm_found = 0;
    }
    if (s[0].lo == lo && s[0].hi == hi) { tm_found++; return s[0].r; }
    if (s[1].lo == lo && s[1].hi == hi) {
        TrigMemo t = s[1];
        s[1] = s[0];
        s[0] = t;
        tm_found++;
        return t.r;
    }
    r = fn ? cos(x) : sin(x);
    s[1] = s[0];
    s[0].lo = lo;
    s[0].hi = hi;
    s[0].r = r;
    return r;
}
/* sin and cos of one argument (6.24: a turned box, collide.c - two library calls of the same argument): what gm_trig(0, x)
 * and gm_trig(1, x) give, both from the memo, else both from one reduction (fdsincos.h: the library's bits) and both kept */
#include "fdsincos.h"
void gm_sincos(double x, double *sn, double *cs) {
    uint32_t lo, hi;
    unsigned h;
    TrigMemo *a, *b;
    if (tm_off || !tm_init) { *sn = gm_trig(0, x); *cs = gm_trig(1, x); return; }
    memcpy(&lo, &x, 4);
    memcpy(&hi, (const char *)&x + 4, 4);
    h = lo * 0x9E3779B1u ^ hi * 0x85EBCA77u;
    h = (h ^ (h >> 15)) & (TRIG_SETS - 1);
    a = tmemo[0][h];
    b = tmemo[1][h];
    if (((a[0].lo == lo && a[0].hi == hi) || (a[1].lo == lo && a[1].hi == hi)) &&
        ((b[0].lo == lo && b[0].hi == hi) || (b[1].lo == lo && b[1].hi == hi))) {
        *sn = gm_trig(0, x);                              /* (both there: the memo's own way, its counts) */
        *cs = gm_trig(1, x);
        return;
    }
    fd_sincos(x, sn, cs);
    /* (the memo's own counts are gm_trig's) */
    a[1] = a[0]; a[0].lo = lo; a[0].hi = hi; a[0].r = *sn;
    b[1] = b[0]; b[0].lo = lo; b[0].hi = hi; b[0].r = *cs;
}
#ifdef UT_SELFCHECK
BI(sin) { double x = AN(argc, a, 0), r = gm_trig(0, x), w = sin(x); SELFCHECK(dbl_same(&w, &r), "sin memo"); ret_real(ret, r); }
BI(cos) { double x = AN(argc, a, 0), r = gm_trig(1, x), w = cos(x); SELFCHECK(dbl_same(&w, &r), "cos memo"); ret_real(ret, r); }
#else
BI(sin) { ret_real(ret, gm_trig(0, AN(argc, a, 0))); }
BI(cos) { ret_real(ret, gm_trig(1, AN(argc, a, 0))); }
#endif
BI(tan) { ret_real(ret, tan(AN(argc, a, 0))); }
BI(arctan2) { ret_real(ret, atan2(AN(argc, a, 0), AN(argc, a, 1))); }
BI(darctan2) { ret_real(ret, atan2(AN(argc, a, 0), AN(argc, a, 1)) * 180.0 / M_PI); }
BI(dsin) { ret_real(ret, sin(AN(argc, a, 0) * M_PI / 180.0)); }
BI(dcos) { ret_real(ret, cos(AN(argc, a, 0) * M_PI / 180.0)); }
BI(degtorad) { ret_real(ret, AN(argc, a, 0) * M_PI / 180.0); }
BI(radtodeg) { ret_real(ret, AN(argc, a, 0) * 180.0 / M_PI); }
BI(sign) { double v = AN(argc, a, 0); ret_real(ret, dbl_gt0(&v) ? 1.0 : dbl_lt0(&v) ? -1.0 : 0.0); CHECK_RET(v > 0 ? 1 : v < 0 ? -1 : 0, "sign"); }
BI(frac) { double v = AN(argc, a, 0); ret_real(ret, v - trunc(v)); }
BI(max) {
    int i;
    double m;
    if (!argc) { ret_real(ret, 0); return; }
    m = rv_num(&a[0]);
    for (i = 1; i < argc; i++) { double v = rv_num(&a[i]); SELFCHECK(dbl_less(&m, &v) == (v > m), "max"); if (dbl_less(&m, &v)) m = v; }
    ret_real(ret, m);
}
BI(min) {
    int i;
    double m;
    if (!argc) { ret_real(ret, 0); return; }
    m = rv_num(&a[0]);
    for (i = 1; i < argc; i++) { double v = rv_num(&a[i]); SELFCHECK(dbl_less(&v, &m) == (v < m), "min"); if (dbl_less(&v, &m)) m = v; }
    ret_real(ret, m);
}
BI(clamp) {
    double v = AN(argc, a, 0), lo = AN(argc, a, 1), hi = AN(argc, a, 2);
    ret_real(ret, dbl_less(&v, &lo) ? lo : dbl_less(&hi, &v) ? hi : v);
    CHECK_RET(v < lo ? lo : v > hi ? hi : v, "clamp");
}
BI(random) { ret_real(ret, gm_random(AN(argc, a, 0))); }
BI(random_range) { double l = AN(argc, a, 0), h = AN(argc, a, 1); ret_real(ret, l + gm_random(h - l)); }
BI(irandom) {
    double n = floor(AN(argc, a, 0));
    ret_real(ret, n >= 0 ? floor(gm_random(n + 1)) : -floor(gm_random(-n + 1)));
}
BI(irandom_range) {
    double l = floor(AN(argc, a, 0)), h = floor(AN(argc, a, 1));
    if (h < l) { double t = l; l = h; h = t; }
    ret_real(ret, l + floor(gm_random(h - l + 1)));
}
BI(choose) {
    int k;
    if (!argc) { ret_real(ret, 0); return; }
    k = (int)gm_random(argc);
    if (k >= argc) k = argc - 1;
    rv_copy(ret, &a[k]);
}
BI(randomize) { UNUSED; gm_randomize(); }
BI(random_set_seed) { UNUSED; }
BI(lengthdir_x) { ret_real(ret, AN(argc, a, 0) * cos(AN(argc, a, 1) * M_PI / 180.0)); }
BI(lengthdir_y) { ret_real(ret, -AN(argc, a, 0) * sin(AN(argc, a, 1) * M_PI / 180.0)); }
BI(point_direction) {
    double dx = AN(argc, a, 2) - AN(argc, a, 0), dy = AN(argc, a, 3) - AN(argc, a, 1);
    double d = atan2(-dy, dx) * 180.0 / M_PI;
    if (d < 0) d += 360;
    ret_real(ret, d);
}
BI(point_distance) {
    double dx = AN(argc, a, 2) - AN(argc, a, 0), dy = AN(argc, a, 3) - AN(argc, a, 1);
    ret_real(ret, sqrt(dx * dx + dy * dy));
}
BI(is_undefined) { ret_real(ret, argc > 0 && a[0].type == VT_UNDEF); }
BI(is_string) { ret_real(ret, argc > 0 && a[0].type == VT_STR); }
BI(is_real) { ret_real(ret, argc > 0 && a[0].type == VT_REAL); }
BI(is_array) { ret_real(ret, argc > 0 && a[0].type == VT_ARR); }
BI(make_color_rgb) {
    int r = AI(argc, a, 0) & 255, g = AI(argc, a, 1) & 255, b = AI(argc, a, 2) & 255;
    ret_real(ret, r | (g << 8) | (b << 16));
}
static int hsv_dbl(double H, double S, double V) {
    double h = H / 255.0 * 360.0, s = S / 255.0, v = V / 255.0;
    double c = v * s, hh = fmod(h / 60.0, 6.0), x = c * (1 - fabs(fmod(hh, 2.0) - 1)), m = v - c;
    double r = 0, g = 0, b = 0;
    int ir, ig, ib;
    if (hh < 0) hh += 6;
    if (hh < 1) { r = c; g = x; }
    else if (hh < 2) { r = x; g = c; }
    else if (hh < 3) { g = c; b = x; }
    else if (hh < 4) { g = x; b = c; }
    else if (hh < 5) { r = x; b = c; }
    else { r = c; b = x; }
    ir = (int)((r + m) * 255 + 0.5);
    ig = (int)((g + m) * 255 + 0.5);
    ib = (int)((b + m) * 255 + 0.5);
    return (ir & 255) | ((ig & 255) << 8) | ((ib & 255) << 16);
}
BI(make_color_hsv) {
    const double H = AN(argc, a, 0), S = AN(argc, a, 1), V = AN(argc, a, 2);
#if UT_INT_DBLOPS
    {
        /* (round 14, hsvfast.h: the hue's part in fixed point, the s and v part kept - Asriel's stars, a new hue every
         * frame) */
        static HsvSV sv[4];
        const uint64_t bs = hsv_bits(S), bv = hsv_bits(V);
        HsvSV *e = &sv[((uint32_t)(bs >> 44) ^ (uint32_t)(bv >> 42)) & 3];
        int col;
        if (!e->have || e->s != bs || e->v != bv) hsv_sv_make(e, S, V);
        if (hsv_fast(e, H, &col)) {
            SELFCHECK(col == hsv_dbl(H, S, V), "make_color_hsv");
            ret_int(ret, col);
            return;
        }
    }
#endif
    ret_real(ret, hsv_dbl(H, S, V));
}
BI(merge_color) {
    int c1 = AI(argc, a, 0), c2 = AI(argc, a, 1);
    double t = AN(argc, a, 2);
    int r = (int)((c1 & 255) * (1 - t) + (c2 & 255) * t);
    int g = (int)(((c1 >> 8) & 255) * (1 - t) + ((c2 >> 8) & 255) * t);
    int b = (int)(((c1 >> 16) & 255) * (1 - t) + ((c2 >> 16) & 255) * t);
    ret_real(ret, (r & 255) | ((g & 255) << 8) | ((b & 255) << 16));
}
BI(color_get_red) { ret_real(ret, AI(argc, a, 0) & 255); }
BI(color_get_green) { ret_real(ret, (AI(argc, a, 0) >> 8) & 255); }
BI(color_get_blue) { ret_real(ret, (AI(argc, a, 0) >> 16) & 255); }
BI(array_length_1d) { ret_real(ret, argc > 0 && a[0].type == VT_ARR ? arr_len1d(a[0].a) : 0); }
BI(array_length_2d) {
    int n = AI(argc, a, 1);
    if (argc > 0 && a[0].type == VT_ARR && n >= 0 && n < a[0].a->nrows) ret_real(ret, a[0].a->rows[n].len);
    else ret_real(ret, 0);
}
BI(array_height_2d) { ret_real(ret, argc > 0 && a[0].type == VT_ARR ? a[0].a->nrows : 0); }

/* -------------------------------------------------------------- strings */
static int u8len(const char *s, int bytes) {
    int n = 0, i;
    for (i = 0; i < bytes; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) n++;
    return n;
}
/* byte offset of character index ci (0 based); returns bytes if beyond */
static int u8off(const char *s, int bytes, int ci) {
    int i, n = 0;
    if (ci <= 0) return 0;
    for (i = 0; i < bytes; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) {
            if (n == ci) return i;
            n++;
        }
    return bytes;
}
static GMStr *argstr(int argc, RValue *a, int i) {
    if (i >= argc) { str_ref(g_empty_str); return g_empty_str; }
    return rv_tostr(&a[i]);
}

BI(string) { if (argc) ret_str(ret, rv_tostr(&a[0])); else ret_cstr(ret, ""); }
BI(real) {
    if (argc && a[0].type == VT_STR) {
        char *end;
        double d = strtod(a[0].s->s, &end);
        ret_real(ret, d);
    } else ret_real(ret, AN(argc, a, 0));
}
BI(chr) {
    int c = AI(argc, a, 0);
    char b[5];
    int n = 0;
    if (c < 0x80) b[n++] = (char)c;
    else if (c < 0x800) { b[n++] = (char)(0xC0 | (c >> 6)); b[n++] = (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) {
        b[n++] = (char)(0xE0 | (c >> 12)); b[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); b[n++] = (char)(0x80 | (c & 0x3F));
    } else {
        b[n++] = (char)(0xF0 | (c >> 18)); b[n++] = (char)(0x80 | ((c >> 12) & 0x3F));
        b[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); b[n++] = (char)(0x80 | (c & 0x3F));
    }
    ret_str(ret, str_new(b, n));
}
BI(ord) {
    const char *s = AS(argc, a, 0);
    ret_real(ret, *s ? utf8_next(&s) : 0);
}
BI(string_byte_length) {
    GMStr *s = argstr(argc, a, 0);
    ret_real(ret, s->len);
    str_unref(s);
}
/* Text is drawn by asking for the characters of a string one by one, every frame.  The layout
 * of the string asked about last is remembered (g_str_scanned; forgotten when it is freed):
 * its number of characters and, for the walk through UTF-8, how many characters start before
 * byte sc_pos.  Single ASCII characters are returned as shared constant strings. */
static int sc_n, sc_count, sc_pos;
static GMStr *one_char(unsigned char c) {
    static GMStr *tab[128];
    if (!tab[c]) {
        tab[c] = str_new((const char *)&c, 1);
        tab[c]->ref = -1;
    }
    return tab[c];
}
/* the string string_char_at gives for the ASCII character c (c < 128): natives.c (spec 078) */
GMStr *str_one_char(unsigned c) { return one_char((unsigned char)(c & 127)); }
/* u8off(s->s, s->len, ci) for the remembered string */
static int sc_off(const GMStr *s, int ci) {
    int i, n;
    if (ci <= 0) return 0;
    if (ci < sc_count) { sc_count = 0; sc_pos = 0; }
    n = sc_count;
    for (i = sc_pos; i < s->len; i++)
        if (((unsigned char)s->s[i] & 0xC0) != 0x80) {
            if (n == ci) break;
            n++;
        }
    if (i < s->len) { sc_count = ci; sc_pos = i; }
    return i;
}
/* the character count of s, its layout remembered as above */
static int scan_count(const GMStr *s) {
    if (s != g_str_scanned) {
        g_str_scanned = s;
        sc_n = u8len(s->s, s->len);
        sc_count = sc_pos = 0;
    }
    return sc_n;
}
/* string_length's (and string_char_at's) count of the characters of s, through the same memory: natives.c (spec 078) */
int str_char_count(const GMStr *s) { return scan_count(s); }
/* u8off(s->s, s->len, ci) for the string scan_count was last asked about: when every byte is a
 * character the offset is the index (game text is mostly ASCII; the text lookup walks a whole
 * line with string_copy, which was a quadratic scan per line) */
static int scan_off(const GMStr *s, int ci) {
    if (sc_n == s->len) return ci <= 0 ? 0 : ci < s->len ? ci : s->len;
    return sc_off(s, ci);
}
BI(string_length) {
    if (argc && a[0].type == VT_STR) ret_real(ret, scan_count(a[0].s));
    else { GMStr *s = argstr(argc, a, 0); ret_real(ret, scan_count(s)); str_unref(s); }
}
BI(string_char_at) {
    GMStr *s = argstr(argc, a, 0);
    int i = AI(argc, a, 1);
    int n;
    n = scan_count(s);
    if (i < 1 || i > n || !s->len) ret_str(ret, g_empty_str);
    else {
        int o, e;
        if (n == s->len) { o = i - 1; e = i; }      /* every byte is a character */
        else { o = sc_off(s, i - 1); e = sc_off(s, i); }
        if (e - o == 1 && (unsigned char)s->s[o] < 128) ret_str(ret, one_char((unsigned char)s->s[o]));
        else ret_str(ret, str_new(s->s + o, e - o));
    }
    str_unref(s);
}
BI(string_ord_at) {
    GMStr *s = argstr(argc, a, 0);
    int i = AI(argc, a, 1);
    int n = u8len(s->s, s->len);
    if (i < 1) i = 1;
    if (i > n) ret_real(ret, -1);
    else {
        const char *p = s->s + u8off(s->s, s->len, i - 1);
        ret_real(ret, utf8_next(&p));
    }
    str_unref(s);
}
BI(string_copy) {
    GMStr *s = argstr(argc, a, 0);
    int idx = AI(argc, a, 1), cnt = AI(argc, a, 2);
    int n = scan_count(s), o, e;
    if (idx < 1) idx = 1;
    if (cnt < 0) cnt = 0;
    if (idx > n || !cnt) ret_cstr(ret, "");
    else {
        o = scan_off(s, idx - 1);
        e = scan_off(s, idx - 1 + cnt);
        if (e - o == 1 && (unsigned char)s->s[o] < 128) ret_str(ret, one_char((unsigned char)s->s[o]));
        else ret_str(ret, str_new(s->s + o, e - o));
    }
    str_unref(s);
}
BI(string_delete) {
    GMStr *s = argstr(argc, a, 0), *r;
    int idx = AI(argc, a, 1), cnt = AI(argc, a, 2);
    int n = u8len(s->s, s->len), o, e;
    if (idx < 1 || idx > n || cnt <= 0) { ret_str(ret, s); return; }
    o = u8off(s->s, s->len, idx - 1);
    e = u8off(s->s, s->len, idx - 1 + cnt);
    r = str_alloc(s->len - (e - o));
    memcpy(r->s, s->s, o);
    memcpy(r->s + o, s->s + e, s->len - e);
    ret_str(ret, r);
    str_unref(s);
}
BI(string_insert) {
    GMStr *sub = argstr(argc, a, 0), *s = argstr(argc, a, 1), *r;
    int idx = AI(argc, a, 2), o;
    int n = u8len(s->s, s->len);
    if (idx < 1) idx = 1;
    if (idx > n + 1) idx = n + 1;
    o = u8off(s->s, s->len, idx - 1);
    r = str_alloc(s->len + sub->len);
    memcpy(r->s, s->s, o);
    memcpy(r->s + o, sub->s, sub->len);
    memcpy(r->s + o + sub->len, s->s + o, s->len - o);
    ret_str(ret, r);
    str_unref(s);
    str_unref(sub);
}
BI(string_pos) {
    GMStr *sub = argstr(argc, a, 0), *s = argstr(argc, a, 1);
    const char *p = sub->len ? strstr(s->s, sub->s) : NULL;
    ret_real(ret, p ? u8len(s->s, (int)(p - s->s)) + 1 : 0);
    str_unref(s);
    str_unref(sub);
}
BI(string_count) {
    GMStr *sub = argstr(argc, a, 0), *s = argstr(argc, a, 1);
    int n = 0;
    const char *p = s->s;
    if (sub->len)
        while ((p = strstr(p, sub->s)) != NULL) { n++; p += sub->len; }
    ret_real(ret, n);
    str_unref(s);
    str_unref(sub);
}
BI(string_lower) {
    GMStr *s = argstr(argc, a, 0), *r = str_new(s->s, s->len);
    int i;
    for (i = 0; i < r->len; i++) if (r->s[i] >= 'A' && r->s[i] <= 'Z') r->s[i] += 32;
    ret_str(ret, r);
    str_unref(s);
}
BI(string_upper) {
    GMStr *s = argstr(argc, a, 0), *r = str_new(s->s, s->len);
    int i;
    for (i = 0; i < r->len; i++) if (r->s[i] >= 'a' && r->s[i] <= 'z') r->s[i] -= 32;
    ret_str(ret, r);
    str_unref(s);
}
BI(string_repeat) {
    GMStr *s = argstr(argc, a, 0), *r;
    int n = AI(argc, a, 1), i;
    if (n < 0) n = 0;
    r = str_alloc(s->len * n);
    for (i = 0; i < n; i++) memcpy(r->s + i * s->len, s->s, s->len);
    ret_str(ret, r);
    str_unref(s);
}
static GMStr *replace(GMStr *s, GMStr *sub, GMStr *nw, int all) {
    int cnt = 0, len;
    const char *p = s->s, *q;
    GMStr *r;
    char *d;
    if (!sub->len) { str_ref(s); return s; }
    while ((q = strstr(p, sub->s)) != NULL) { cnt++; p = q + sub->len; if (!all) break; }
    if (!cnt) { str_ref(s); return s; }
    len = s->len + cnt * (nw->len - sub->len);
    r = str_alloc(len);
    d = r->s;
    p = s->s;
    while (cnt-- && (q = strstr(p, sub->s)) != NULL) {
        memcpy(d, p, q - p);
        d += q - p;
        memcpy(d, nw->s, nw->len);
        d += nw->len;
        p = q + sub->len;
    }
    memcpy(d, p, s->s + s->len - p);
    return r;
}
BI(string_replace_all) {
    GMStr *s = argstr(argc, a, 0), *sub = argstr(argc, a, 1), *nw = argstr(argc, a, 2);
    ret_str(ret, replace(s, sub, nw, 1));
    str_unref(s); str_unref(sub); str_unref(nw);
}
BI(string_replace) {
    GMStr *s = argstr(argc, a, 0), *sub = argstr(argc, a, 1), *nw = argstr(argc, a, 2);
    ret_str(ret, replace(s, sub, nw, 0));
    str_unref(s); str_unref(sub); str_unref(nw);
}
BI(string_digits) {
    GMStr *s = argstr(argc, a, 0), *r = str_alloc(s->len);
    int i, n = 0;
    for (i = 0; i < s->len; i++) if (s->s[i] >= '0' && s->s[i] <= '9') r->s[n++] = s->s[i];
    r->len = n;
    r->s[n] = 0;
    ret_str(ret, r);
    str_unref(s);
}
BI(string_letters) {
    GMStr *s = argstr(argc, a, 0), *r = str_alloc(s->len);
    int i, n = 0;
    for (i = 0; i < s->len; i++) {
        char c = s->s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) r->s[n++] = c;
    }
    r->len = n;
    r->s[n] = 0;
    ret_str(ret, r);
    str_unref(s);
}
BI(string_format) {
    double v = AN(argc, a, 0);
    int tot = AI(argc, a, 1), dec = AI(argc, a, 2);
    char buf[64];
    snprintf(buf, sizeof buf, "%*.*f", tot, dec, v);
    ret_cstr(ret, buf);
}
BI(string_width) { GMStr *s = argstr(argc, a, 0); ret_real(ret, text_width(s->s)); str_unref(s); }
BI(string_height) { GMStr *s = argstr(argc, a, 0); ret_real(ret, text_height(s->s)); str_unref(s); }

/* ------------------------------------------------------------------ misc */
static long days_from_civil(long y, long m, long d) {
    long era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
BI(date_current_datetime) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    long days = days_from_civil(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday) + 25569;
    UNUSED;
    ret_real(ret, (double)days + (t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec) / 86400.0);
}
BI(os_get_language) { UNUSED; ret_cstr(ret, "en"); }
BI(os_get_region) { UNUSED; ret_cstr(ret, "US"); }
BI(os_is_paused) { UNUSED; ret_real(ret, 0); }
BI(os_get_config) { UNUSED; ret_cstr(ret, "Default"); }
BI(steam_initialised) { UNUSED; ret_real(ret, 0); }
BI(steam_file_exists) { UNUSED; ret_real(ret, 0); }
BI(steam_file_delete) { UNUSED; ret_real(ret, 0); }
BI(steam_file_write_file) { UNUSED; ret_real(ret, 0); }
BI(steam_stats_ready) { UNUSED; ret_real(ret, 0); }
BI(steam_set_achievement) { UNUSED; ret_real(ret, 0); }
BI(psn_init_np_libs) { UNUSED; ret_real(ret, 0); }
BI(psn_setup_trophies) { UNUSED; ret_real(ret, 0); }
BI(psn_init_trophy) { UNUSED; ret_real(ret, 0); }
BI(psn_unlock_trophy) { UNUSED; ret_real(ret, 0); }
BI(psn_get_trophy_unlock_state) { UNUSED; ret_real(ret, 0); }
BI(extension_stubfunc_real) { UNUSED; ret_real(ret, 0); }
BI(get_string_async) { UNUSED; ret_real(ret, -1); }
BI(show_debug_message) {
    if (argc) { GMStr *s = rv_tostr(&a[0]); dbg("[gml] %s", s->s); str_unref(s); }
    ret_real(ret, 0);
}
BI(variable_global_exists) {
    int i = game_var_slot(AS(argc, a, 0));
    ret_real(ret, i >= 0 && g_globals[i].type != VT_UNDEF);
}
BI(variable_global_get) {
    int i = game_var_slot(AS(argc, a, 0));
    if (i >= 0) rv_copy(ret, &g_globals[i]);
    else *ret = rv_undef();
}
BI(variable_global_set) {
    int i = game_var_slot(AS(argc, a, 0));
    if (i >= 0) { if (argc > 1) rv_assign(&g_globals[i], &a[1]); return; }
    ret_real(ret, 0);
}
BI(code_is_compiled) { UNUSED; ret_real(ret, 0); }
BI(parameter_count) { UNUSED; ret_real(ret, 0); }
BI(parameter_string) { UNUSED; ret_cstr(ret, ""); }
BI(environment_get_variable) { UNUSED; ret_cstr(ret, ""); }

const BiEntry bi_core[] = {
    REG(abs), REG(ceil), REG(floor), REG(round), REG(sqrt), REG(sqr), REG(power), REG(sin), REG(cos), REG(tan),
    REG(arctan2), REG(darctan2), REG(dsin), REG(dcos), REG(degtorad), REG(radtodeg), REG(sign), REG(frac),
    REG(max), REG(min), REG(clamp), REG(random), REG(random_range), REG(irandom), REG(irandom_range),
    REG(choose), REG(randomize), REG(random_set_seed), REG(lengthdir_x), REG(lengthdir_y),
    REG(point_direction), REG(point_distance), REG(is_undefined), REG(is_string), REG(is_real), REG(is_array),
    REG(make_color_rgb), {"make_colour_rgb", f_make_color_rgb}, REG(make_color_hsv),
    {"make_colour_hsv", f_make_color_hsv}, REG(merge_color), {"merge_colour", f_merge_color},
    REG(color_get_red), REG(color_get_green), REG(color_get_blue),
    REG(array_length_1d), REG(array_length_2d), REG(array_height_2d),
    REG(string), REG(real), REG(chr), REG(ord), REG(string_length), REG(string_byte_length),
    REG(string_char_at), REG(string_ord_at), REG(string_copy), REG(string_delete), REG(string_insert),
    REG(string_pos), REG(string_count), REG(string_lower), REG(string_upper), REG(string_repeat),
    REG(string_replace_all), REG(string_replace), REG(string_digits), REG(string_letters), REG(string_format),
    REG(string_width), REG(string_height),
    REG(date_current_datetime), REG(os_get_language), REG(os_get_region), REG(os_is_paused), REG(os_get_config),
    REG(steam_initialised), REG(steam_file_exists), REG(steam_file_delete), REG(steam_file_write_file),
    REG(steam_stats_ready), REG(steam_set_achievement),
    REG(psn_init_np_libs), REG(psn_setup_trophies), REG(psn_init_trophy), REG(psn_unlock_trophy),
    REG(psn_get_trophy_unlock_state), REG(extension_stubfunc_real), REG(get_string_async),
    REG(show_debug_message), REG(variable_global_exists), REG(variable_global_get), REG(variable_global_set),
    REG(code_is_compiled), REG(parameter_count), REG(parameter_string), REG(environment_get_variable),
    {NULL, NULL}
};
