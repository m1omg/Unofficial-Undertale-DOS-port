/* fixed.h: float-free shortcuts.  The no-FPU build (UTNOFPU.EXE) pays a library call of ~100
 * cycles for every double operation, and even a real 387 takes 20-100 cycles per instruction,
 * so hot code that only needs exact results from simple values reads the doubles' bits with
 * integer operations instead.  Every helper either gives the exact answer or says it cannot. */
#ifndef FIXED_H
#define FIXED_H
/* UT_FIXED_PATHS: use the integer shortcuts.  They pay off without a co-processor (UTNOFPU.EXE)
 * and on real 387s, but DOSBox charges one cycle per x87 instruction, where they lose: the x87
 * build keeps its double code.  The Linux test build uses them, so the tours keep checking them
 * against the regular port. */
#ifndef UT_FIXED_PATHS
#if defined(UT_NOFPU) || !defined(__DJGPP__)
#define UT_FIXED_PATHS 1
#else
#define UT_FIXED_PATHS 0
#endif
#endif
/* UT_INT_DBLOPS: double comparisons, conversions and floors done as integer code on the bits.  Worth it where each is
 * a library call (the no-FPU program, and ut_sdl_pm, its Linux reference, which the tests run them in); not in the
 * Linux test build, where each is an SSE instruction and the integer code is longer (the battles' blits: +1.5 %).
 * The results are the same either way. */
#ifndef UT_INT_DBLOPS
#if UT_FIXED_PATHS && (defined(UT_NOFPU) || defined(UT_PORTABLE))
#define UT_INT_DBLOPS 1
#else
#define UT_INT_DBLOPS 0
#endif
#endif
#include <stdint.h>
#include <string.h>
static inline uint64_t dbits(double v) { uint64_t b; memcpy(&b, &v, 8); return b; }
static inline int dzero(double v) { return (dbits(v) << 1) == 0; }          /* +0 or -0 */
static inline int done(double v) { return dbits(v) == 0x3FF0000000000000ull; } /* exactly 1.0 */
/* v as a fixed-point value with 24 fractional bits, if v is a multiple of 2^-12 with |v| < 2^24.
 * Such values have at most 36 significant bits, so sums and power-of-two scalings of a few of
 * them are exact in double arithmetic too: computing with these integers gives the same
 * numbers the double code computes. */
#define FX_ONE (1ll << 24)
#define FX_HALF (1ll << 23)
static int dfix_slow(double v, int64_t *out);
static inline int dfix(double v, int64_t *out) {
    /* whole numbers below 2^21 (positions, sizes, origins mostly are): 32-bit work only */
    uint64_t b = dbits(v);
    uint32_t hi = (uint32_t)(b >> 32), lo = (uint32_t)b;
    int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (!lo && e >= 0 && e <= 20) {
        uint32_t m = (hi & 0xFFFFFu) | 0x100000u;
        if (!(m & ((1u << (20 - e)) - 1))) {
            int32_t iv = (int32_t)(m >> (20 - e));
            *out = (int64_t)((hi >> 31) ? -iv : iv) * FX_ONE;
            return 1;
        }
    }
    if (!(b << 1)) { *out = 0; return 1; }
    return dfix_slow(v, out);
}
static int dfix_slow(double v, int64_t *out) {
    uint64_t b = dbits(v), m;
    int e = (int)((b >> 52) & 0x7FF), z;
    if (!e) {
        if ((b << 1) == 0) { *out = 0; return 1; }
        return 0;                                   /* subnormal */
    }
    if (e >= 1023 + 24) return 0;                   /* |v| >= 2^24, inf, nan */
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);    /* v = m * 2^(e-1075) */
    z = 1063 - e;                                   /* v * 2^12 = m * 2^-z: these low bits must be 0 */
    if (z > 52) return 0;
    if (z > 0 && (m & ((1ull << z) - 1))) return 0;
    m >>= 1051 - e;                                 /* fixed = m * 2^(e-1051); e <= 1046 */
    *out = (b >> 63) ? -(int64_t)m : (int64_t)m;
    return 1;
}
/* v == +-2^k with -2 <= k <= 2: *k and *neg; else 0 */
static inline int dpow2(double v, int *k, int *neg) {
    uint64_t b = dbits(v);
    int e = (int)((b >> 52) & 0x7FF) - 1023;
    if (b & 0xFFFFFFFFFFFFFull) return 0;
    if (e < -2 || e > 2) return 0;
    *k = e;
    *neg = (int)(b >> 63);
    return 1;
}
/* floor(v) as int, exactly, for |v| < 2^30 */
static inline int dfloor_i(double v, int *out) {
    uint64_t b = dbits(v), m, ip;
    int e = (int)((b >> 52) & 0x7FF) - 1023, frac;
    if (e >= 30) return 0;
    if (e < 0) {
        if ((b << 1) == 0) { *out = 0; return 1; }
        *out = (b >> 63) ? -1 : 0;
        return 1;
    }
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);
    ip = m >> (52 - e);
    frac = (m & ((1ull << (52 - e)) - 1)) != 0;
    *out = (b >> 63) ? -(int)ip - frac : (int)ip;
    return 1;
}
/* floor(v + 1/2) as int from the bits, for 0 <= v < 2^30 (the simplified snow's dot places: no floating point,
 * which UTNOFPU.EXE does in software); 0 for anything else */
static inline int dround_pos_i(double v, int *out) {
    uint64_t b, m;
    int e, sh;
    {
        /* (below 2^20 - every place on a screen - the whole part and the half bit lie in the high word: m >> sh is
         * mh >> (sh - 32) for sh >= 33, the same numbers by 32-bit shifts; a 386's 64-bit shifts were ~half of
         * dot_place) */
        uint32_t w[2], mh;
        memcpy(w, &v, 8);
        e = (int)((w[1] >> 20) & 0x7FF) - 1023;
        if (!(w[1] >> 31) && e >= -1 && e <= 19) {
            mh = (w[1] & 0xFFFFFu) | 0x100000u;
            sh = 20 - e;                              /* 52 - e - 32: 1 .. 21 */
            *out = (int)(mh >> sh) + (int)((mh >> (sh - 1)) & 1);
            return 1;
        }
    }
    b = dbits(v);
    e = (int)((b >> 52) & 0x7FF) - 1023;
    if ((b >> 63) || e >= 30) return 0;
    if (e < -1) { *out = 0; return 1; }
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);
    sh = 52 - e;                                  /* (53 at e = -1: the half bit is the leading one) */
    *out = (int)(m >> sh) + (int)((m >> (sh - 1)) & 1);
    return 1;
}
/* v as int if it is an integer with |v| < 2^30 */
static inline int dint(double v, int *out) {
    int64_t f;
    if (!dfix(v, &f) || (f & (FX_ONE - 1))) return 0;
    *out = (int)(f >> 24);
    return 1;
}
/* an unsigned key that orders like the double: a > b exactly when dkey(a) > dkey(b), with -0 equal
 * to +0.  Not for NaN (dnan tells). */
static inline uint64_t dkey(double v) {
    uint64_t b = dbits(v);
    if ((b << 1) == 0) b = 0;
    return (b >> 63) ? ~b : (b | 0x8000000000000000ull);
}
static inline int dnan(double v) {
    uint64_t b = dbits(v);
    return ((b >> 52) & 0x7FF) == 0x7FF && (b & 0xFFFFFFFFFFFFFull);
}
/* the double with the value of a fixed-point number (exact for |f| < 2^53), built from bits */
static inline double fx_to_d(int64_t f) {
    uint64_t m, b;
    int e = 0, neg = f < 0;
    double d;
    if (!f) return 0.0;
    m = neg ? (uint64_t)(-f) : (uint64_t)f;
    while (m >= (1ull << 53)) { m >>= 1; e++; }     /* not reached for our values */
    while (m < (1ull << 52)) { m <<= 1; e--; }
    /* value = m * 2^(e - 24); double exponent field = 1023 + 52 + e - 24 */
    b = ((uint64_t)(1023 + 52 + e - 24) << 52) | (m & 0xFFFFFFFFFFFFFull) | ((uint64_t)neg << 63);
    memcpy(&d, &b, 8);
    return d;
}
/* v * 2^40 rounded down, for |v| < 2^20 (error under one unit); 0 for larger, inf or nan */
static inline int dfix40(double v, int64_t *out) {
    uint64_t b = dbits(v), m;
    int e = (int)((b >> 52) & 0x7FF), sh;
    int64_t r;
    if (!e) { *out = 0; return 1; }                 /* zero or subnormal (below one unit) */
    if (e >= 1023 + 20) return 0;
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);    /* v = m * 2^(e-1075) */
    sh = e - 1035;                                  /* v * 2^40 = m * 2^sh, sh <= 7 */
    if (sh >= 0) r = (int64_t)(m << sh);
    else r = sh <= -64 ? 0 : (int64_t)(m >> -sh);
    *out = (b >> 63) ? -r : r;
    return 1;
}
/* floor and ceil of a fixed value as int (arithmetic right shift floors) */
static inline int fx_floor(int64_t v) { return (int)(v >> 24); }
static inline int fx_ceil(int64_t v) { return -(int)((-v) >> 24); }
/* v * 2^k for |k| <= 4, exact for the values above (their low 8 bits are zero) */
static inline int64_t fx_scale(int64_t v, int k) {
    /* exact for the values here (their low bits are zero): a shift, not a library division */
    return k >= 0 ? (int64_t)((uint64_t)v << k) : v >> -k;
}
/* a / b for a 64-bit a whose quotient is known to fit 31 bits (|a / b| < 2^30 checked by the caller): the 386's one
 * divide instruction (idiv: EDX:EAX by a 32-bit value, the quotient truncated toward zero - as C's division) instead
 * of the library's 64-bit division, ~1000 clocks on a 386 */
static inline int32_t div64_32(int64_t a, int32_t b) {
#if defined(__i386__)
    int32_t q, r;
    __asm__("idivl %4" : "=a"(q), "=d"(r) : "a"((int32_t)a), "d"((int32_t)(a >> 32)), "rm"(b) : "cc");
    (void)r;
    return q;
#else
    return (int32_t)(a / b);
#endif
}
#endif
