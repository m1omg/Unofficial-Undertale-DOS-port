/* fixed.h: float-free shortcuts.  The no-FPU build (UTNOFPU.EXE) pays a library call of ~100
 * cycles for every double operation, and even a real 387 takes 20-100 cycles per instruction,
 * so hot code that only needs exact results from simple values reads the doubles' bits with
 * integer operations instead.  Every helper either gives the exact answer or says it cannot. */
#ifndef FIXED_H
#define FIXED_H
#include <stdlib.h>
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
/* *x + k for a whole k as the double sum gives it, from the high word alone: for 1 <= |x| < 2^21 (exponent E, 0..20)
 * and |k| < 2^(E + 1), k is a whole number of the high word's units of x (2^(E - 20)), the low word is not touched, and
 * the sum is exact while its exponent stays E (with equal signs below 2^(E + 1), with opposite signs not below 2^E).
 * 0 otherwise (the caller adds).  (A counter that is not a whole number, + 1 every step: ~250 fire helixes a frame, soft
 * float without a 387) */
typedef uint32_t __attribute__((may_alias)) fx_u32a;      /* (a double's words read and written in place) */
static inline int dbl_add_int(double *x, int32_t k) {
    const uint32_t hi = ((const fx_u32a *)x)[1];
    const uint32_t e = ((hi >> 20) & 0x7FFu) - 1023u;
    const uint32_t ak = k < 0 ? 0u - (uint32_t)k : (uint32_t)k;
    uint32_t hm, kk;
    if (e > 20u || !ak || (ak >> e) > 1u) return 0;
    kk = ak << (20u - e);                                   /* (below 2^21) */
    hm = (hi & 0xFFFFFu) | 0x100000u;
    if (((int32_t)hi < 0) == (k < 0)) { hm += kk; if (hm >> 21) return 0; }
    else { if (hm < kk + 0x100000u) return 0; hm -= kk; }
    ((fx_u32a *)x)[1] = (hi & 0xFFF00000u) | (hm & 0xFFFFFu);
    return 1;
}
#if UT_FIXED_PATHS
/* ---- integer sine and cosine of an angle in degrees, 2^-62 fixed point (gfx.c rot_xf_int, collide.c bbox_rot_int: a
 * turned sprite's transform and box without soft float).  The angle to 2^-40 of a degree, reduced modulo 360 exactly,
 * Taylor series on [0, 45] degrees to x^15 / 15! and x^16 / 16!: within 2^-46.8 of the true values (tested against the C
 * library over 4 million angles); for |angle| < 2^12 the double code's radians, rounded, are within 2^-46 of the true
 * angle too. */
static inline uint64_t isc_umul128(uint64_t a, uint64_t b, uint64_t *lo) {
    uint32_t al = (uint32_t)a, ah = (uint32_t)(a >> 32), bl = (uint32_t)b, bh = (uint32_t)(b >> 32);
    uint64_t ll = (uint64_t)al * bl, lh = (uint64_t)al * bh, hl = (uint64_t)ah * bl, hh = (uint64_t)ah * bh;
    uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    *lo = (mid << 32) | (uint32_t)ll;
    return hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}
/* (a b) / 2^62 toward zero, for a product below 2^124 */
static inline uint64_t isc_mul62(uint64_t a, uint64_t b) {
    uint64_t lo, hi = isc_umul128(a, b, &lo);
    return (hi << 2) | (lo >> 62);
}
static inline int64_t isc_smul62(int64_t a, int64_t b) {
    uint64_t r = isc_mul62(a < 0 ? 0 - (uint64_t)a : (uint64_t)a, b < 0 ? 0 - (uint64_t)b : (uint64_t)b);
    return (a < 0) != (b < 0) ? -(int64_t)r : (int64_t)r;
}
/* (round 15) isc_sincos_deg's values kept by the angle's bits without its sign (they are a function of |rot|; a negative
 * angle only has the sine negated): a turned sprite's collision box and its draw ask the same angle in one frame -
 * Asriel's stars turn every frame, ~18 of the 36 a frame asked twice.  A direct-mapped table (b: |rot|'s bits with
 * the top bit set, 0 for none), held by gfx.c */
#define ISC_KN 64
typedef struct { uint64_t b; int64_t s, c; } IscKeep;
extern IscKeep isc_keep[ISC_KN];
/* sin and cos of rot degrees in 2^-62; 0 when |rot| >= 2^12 or not a number (the double code's radians, rounded, are then
 * within 2^-46 of the true angle too) */
static int isc_sincos_deg(double rot, int64_t *s62, int64_t *c62) {
    static const uint64_t K69 = 10302605451487463598ull;          /* pi / 180 * 2^69 */
    static const uint64_t S[8] = {4611686018427387904ull, 768614336404564651ull, 38430716820228233ull, 915017067148291ull,
                                  12708570377060ull, 115532457973ull, 740592679ull, 3526632ull};     /* 1/1!, 1/3! .. 1/15! */
    static const uint64_t C[9] = {4611686018427387904ull, 2305843009213693952ull, 192153584101141163ull,
                                  6405119470038039ull, 114377133393536ull, 1270857037706ull, 9627704831ull, 52899477ull,
                                  220414ull};                                                        /* 1/0!, 1/2! .. 1/16! */
    uint64_t b = dbits(rot), m, R, r, x, z, ts, tc, sn, cs, t;
    int e = (int)((b >> 52) & 0x7FF), sh, q, k;
    const int neg = (int)(b >> 63);
    const uint64_t kb = b | (1ull << 63);
    IscKeep *const kp = &isc_keep[(((uint32_t)kb ^ (uint32_t)(kb >> 32)) * 0x9E3779B1u) >> 26];
    if (e >= 1023 + 12) return 0;                          /* |rot| >= 2^12, inf, NaN */
    if (kp->b == kb) {
        *s62 = neg ? -kp->s : kp->s;
        *c62 = kp->c;
        return 1;
    }
    if (!e) R = 0;
    else {
        m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);       /* |rot| = m 2^(e - 1075); R = |rot| 2^40 rounded */
        sh = e - 1075 + 40;
        if (sh >= 0) R = m << sh;
        else if (sh <= -60) R = 0;
        else R = (m + (1ull << (-sh - 1))) >> -sh;
    }
    r = ((uint64_t)((uint32_t)(R >> 43) % 45u) << 43) | (R & ((1ull << 43) - 1));     /* modulo 360 2^40 = 45 2^43 */
    q = 0;
    if (r >= (180ull << 40)) { r -= 180ull << 40; q = 2; }
    if (r >= (90ull << 40)) { r -= 90ull << 40; q++; }
    k = r > (45ull << 40);                                 /* (above 45 degrees: the other one of 90 - r) */
    if (k) r = (90ull << 40) - r;
    x = isc_umul128(r << 17, K69, &t);                     /* radians in 2^-62 */
    z = isc_mul62(x, x);
    ts = S[7];
    for (sh = 6; sh >= 0; sh--) ts = S[sh] - isc_mul62(z, ts);
    sn = isc_mul62(x, ts);
    tc = C[8];
    for (sh = 7; sh >= 0; sh--) tc = C[sh] - isc_mul62(z, tc);
    cs = tc;
    if (k) { t = sn; sn = cs; cs = t; }
    switch (q) {
    case 0: *s62 = (int64_t)sn; *c62 = (int64_t)cs; break;
    case 1: *s62 = (int64_t)cs; *c62 = -(int64_t)sn; break;
    case 2: *s62 = -(int64_t)sn; *c62 = -(int64_t)cs; break;
    default: *s62 = -(int64_t)cs; *c62 = (int64_t)sn; break;
    }
    kp->b = kb;
    kp->s = *s62;
    kp->c = *c62;
    if (neg) *s62 = -*s62;
    return 1;
}
#endif
/* s * g == 0.5 as the doubles say it, for g a positive power of two (a view scale): s == 2^(-1 - k) by the bits - a
 * product with a power of two only moves the exponent, short of the subnormal numbers, which 0.5 is far from; else
 * the product (a writer's letters ask it once a letter: soft float without a 387) */
static inline int dmul_half(double s, double g) {
#if UT_FIXED_PATHS
    const uint64_t bg = dbits(g);
    const unsigned eg = (unsigned)(bg >> 52) & 0x7FF;
    if (!(bg & 0x800FFFFFFFFFFFFFull) && eg - 1u < 0x7FEu) {        /* g = 2^k, positive and normal: eg = k + 1023 */
        const int es = 2045 - (int)eg;                               /* the exponent field of 2^(-1 - k) */
        if (es >= 1 && es <= 2046) return dbits(s) == (uint64_t)es << 52;
    }
#endif
    return s * g == 0.5;
}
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
#if UT_FIXED_PATHS
/* isc_sincos_deg of a whole number of degrees (|rot| < 2^12, as isc_sincos_deg takes) from a table of the 360, each
 * made by isc_sincos_deg itself the first time it is asked: its reduction is exact, so |rot| and |rot| mod 360 give the
 * same values, and a negative angle the sine negated, as isc_sincos_deg does it.  0 for other angles.  (Glyde's shots
 * turn by whole degrees: ~140 new transforms a frame, each a Taylor series of ~20 128-bit products) */
static int isc_sincos_whole(double rot, int64_t *s62, int64_t *c62) {
    /* (the table made at its first use: 6.39) */
    static struct { int64_t ts[360], tc[360]; uint8_t have[360]; } *t;
    int d, a;
    if (!dint(rot, &d) || d <= -4096 || d >= 4096) return 0;
    if (!t && !(t = calloc(1, sizeof *t))) return 0;
    a = (d < 0 ? -d : d) % 360;
    if (!t->have[a]) {
        if (!isc_sincos_deg((double)a, &t->ts[a], &t->tc[a])) return 0;
        t->have[a] = 1;
    }
    *s62 = d < 0 ? -t->ts[a] : t->ts[a];
    *c62 = t->tc[a];
    return 1;
}
#endif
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
