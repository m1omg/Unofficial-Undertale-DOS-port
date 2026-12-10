/* hsvfast.h: make_color_hsv(h, s, v) without double arithmetic where that gives the double code's colour (round 14).
 *
 * The builtin (bi_core.c) is ~27 double operations, five of them divisions: without a 387, ~2000 instructions a call -
 * Asriel's stars make a colour each a frame from a hue that grows by 20 (a new value every time).  The part that
 * depends on s and v alone (c = v s, m = v - c and the two channels made from c + m and from 0 + m) is made by the
 * double code once and kept (HsvSV); the hue's part is worked out in 2^-40 fixed point:
 *
 *   q = h / 255 * 360 / 60 is h 2 / 85 exactly; the double code's q is within 3 eps q < 2^-40.8 of it for
 *   2^-20 <= h < 2^16 (three roundings), and fmod's are exact, so its hh = fmod(q, 6) is within that of the exact
 *   one, except across a multiple of 6.  Here h is taken to 2^-41 (rounded) and q = 2 h / 85 floored: within 2^-40.
 *   The sector (hh < 1, < 2, ...) is taken where hh lies 2^-24 or more from a whole number (which also keeps every
 *   fmod off a multiple of 2 or 6).  x = c (1 - |fmod(hh, 2) - 1|): the double code's within c 2^-40.8 + 3 eps
 *   < 2^-39.7 of the exact one (c < 2); here c is kept in 2^-31 (rounded: 2^-32 off) and the product floored to 2^-40:
 *   within 2^-31.9.  The channel (int)((x + m) * 255 + 0.5): the double code's value before the cut within
 *   255 2^-39.7 + 2^-42 < 2^-31.7 of the exact one, ours within 255 (2^-31.9 + 2^-41) < 2^-23.9: taken where ours lies
 *   2^-20 or more from a whole number.  Anything else (h below 2^-20, at or above 2^16, negative - its x can be
 *   negative there - or not a number; c or m out of range; a value near a decision): the double code.
 *
 * Tested against the double code on random and chosen arguments (260 M calls, none differ, 31 M of them left to the
 * double code); the self-checking build (UT_SELFCHECK) compares every call. */
#ifndef HSVFAST_H
#define HSVFAST_H
#include <stdint.h>
#include <string.h>

typedef struct { uint64_t s, v; int have, ok; uint32_t cf; int64_t mf; int kc, k0; } HsvSV;

static inline uint64_t hsv_bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
/* v 2^n rounded to nearest (half up) for 0 <= |v| < 2^(62 - n), from the bits; 0 for larger values */
static inline int hsv_fix(double d, int n, int64_t *out) {
    const uint64_t b = hsv_bits(d);
    const int e = (int)((b >> 52) & 0x7FF);
    int sh;
    uint64_t m;
    if (!e) { *out = 0; return 1; }                 /* (zero, subnormal: below a unit) */
    if (e >= 1023 + 62 - n) return 0;
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);
    sh = e - 1075 + n;
    if (sh >= 0) m <<= sh;
    else if (sh < -60) m = 0;
    else m = (m + (1ull << (-sh - 1))) >> -sh;
    *out = (b >> 63) ? -(int64_t)m : (int64_t)m;
    return 1;
}
/* n / d and the remainder for a 64-bit n whose high word is below d: one divide instruction on a 386 */
static inline uint32_t hsv_div64_32(uint64_t n, uint32_t d, uint32_t *rem) {
#if defined(__i386__) && defined(__GNUC__)
    uint32_t q, r;
    __asm__("divl %4" : "=a"(q), "=d"(r) : "0"((uint32_t)n), "1"((uint32_t)(n >> 32)), "rm"(d) : "cc");
    *rem = r;
    return q;
#else
    *rem = (uint32_t)(n % d);
    return (uint32_t)(n / d);
#endif
}
/* the s, v part, by the double code */
static void hsv_sv_make(HsvSV *e, double S, double V) {
    const double s = S / 255.0, v = V / 255.0, c = v * s, m = v - c, r0 = 0;
    int64_t cf;
    e->s = hsv_bits(S);
    e->v = hsv_bits(V);
    e->have = 1;
    e->ok = 0;
    if (!(c >= 0 && c < 2 && m > -2 && m < 2) || !hsv_fix(c, 31, &cf) || !hsv_fix(m, 40, &e->mf)) return;
    if (cf < 0 || cf > 0xFFFFFFFFll) return;
    e->cf = (uint32_t)cf;
    e->kc = (int)((c + m) * 255 + 0.5);
    e->k0 = (int)((r0 + m) * 255 + 0.5);
    e->ok = 1;
}
#define HSV_MS (1ll << 16)              /* the sectors' margin in 2^-40: 2^-24 */
#define HSV_MC (1ll << 20)              /* the channels' margin: 2^-20 */
/* 1 and *col the colour (r | g << 8 | b << 16, each & 255 as the builtin) for hue H; 0: the double code */
static int hsv_fast(const HsvSV *e, double H, int *col) {
    const uint64_t b = hsv_bits(H);
    const unsigned ex = (unsigned)(b >> 52);        /* (with the sign: a negative hue is 2048 or more) */
    const int64_t one = 1ll << 40;
    int64_t hf, hh, f, t, x, v;
    uint64_t n, q, t3;
    uint32_t r32, qh, ql;
    int sec, xi, r, g, bl;
    if (!e->ok || ex < 1023 - 20 || ex >= 1023 + 16) return 0;      /* 2^-20 <= H < 2^16 */
    if (!hsv_fix(H, 40, &hf)) return 0;
    n = (uint64_t)hf * 2;                                             /* < 2^57: q = n / 85 */
    qh = hsv_div64_32((uint64_t)(uint32_t)(n >> 32), 85u, &r32);
    ql = hsv_div64_32(((uint64_t)r32 << 32) | (uint32_t)n, 85u, &r32);
    q = ((uint64_t)qh << 32) | ql;
    hh = (int64_t)q - (int64_t)((uint32_t)(q >> 40) / 6u) * 6 * one;  /* q mod 6 (q >> 40 < 2^11) */
    sec = (int)(hh >> 40);
    f = hh & (one - 1);
    if (f < HSV_MS || f > one - HSV_MS) return 0;
    t = (hh & (2 * one - 1)) - one;                                   /* fmod(hh, 2) - 1 */
    t3 = (uint64_t)(one - (t < 0 ? -t : t));                          /* 1 - |...|: 0 .. 2^40 */
    x = (int64_t)((((uint64_t)e->cf * (uint32_t)(t3 >> 32)) << 1) + (((uint64_t)e->cf * (uint32_t)t3) >> 31));
    v = x + e->mf;
    if (v < 0) return 0;
    v = v * 255 + (one >> 1);
    f = v & (one - 1);
    if (f < HSV_MC || f > one - HSV_MC) return 0;
    xi = (int)(v >> 40);
    switch (sec) {
    case 0: r = e->kc; g = xi; bl = e->k0; break;
    case 1: r = xi; g = e->kc; bl = e->k0; break;
    case 2: r = e->k0; g = e->kc; bl = xi; break;
    case 3: r = e->k0; g = xi; bl = e->kc; break;
    case 4: r = xi; g = e->k0; bl = e->kc; break;
    default: r = e->kc; g = e->k0; bl = xi; break;
    }
    *col = (r & 255) | ((g & 255) << 8) | ((bl & 255) << 16);
    return 1;
}
#endif
