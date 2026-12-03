/* pmath.c: the math library of the builds that must agree bit for bit, in integer code.
 *
 * No floating point operation is executed in this file: numbers are taken apart into bits,
 * worked on as integers and fixed-point fractions, and put together again.  The results are
 * therefore the same whether the program is built for a 387, for SSE or without any FPU
 * (softfp.c), and no 387 code is needed for them.
 *
 * Accuracy:
 *  - floor, ceil, trunc, fmod: exact.  sqrt: correctly rounded.
 *  - sin, cos, atan2: a first pass with 64-bit fixed point (about 2^-60 relative error) whose
 *    result is used when it is clearly not half way between two doubles; otherwise (about one
 *    call in sixty) a second pass with 192-bit fractions.  tan and pow always take the long
 *    way (the game does not call tan; its pow calls are powers of ten, which have an exact
 *    short cut).  In effect the results are the correctly rounded ones: tests/nofpu/pmtest.c
 *    compares them with MPFR (and with glibc, which is within one unit of the last place but
 *    not always correctly rounded).
 *
 * Written for this project; no third-party code.  The constants in pmath_tab.h are computed by
 * tests/nofpu/gen_pmath_tables.py. */
#include "pmath.h"

typedef uint32_t u32;
typedef uint64_t u64;

#define SIGN64 0x8000000000000000ull
#define INF64  0x7FF0000000000000ull
#define QNAN64 0xFFF8000000000000ull
#define MANT64 0x000FFFFFFFFFFFFFull
#define IMPL64 0x0010000000000000ull
#define QBIT64 0x0008000000000000ull

static inline u64 dbits(double d) { u64 u; memcpy(&u, &d, 8); return u; }
static inline double dmake(u64 u) { double d; memcpy(&d, &u, 8); return d; }
static inline int clz32(u32 x) { return __builtin_clz(x); }
static inline int clz64(u64 x) { u32 h = (u32)(x >> 32); return h ? clz32(h) : 32 + clz32((u32)x); }

/* ------------------------------------------------------------------ rounding to integers */
double pm_floor(double x) {
    u64 a = dbits(x), mask;
    int e = (int)((a >> 52) & 0x7FF) - 1023;
    if (e >= 52) return e == 1024 && (a & MANT64) ? dmake(a | QBIT64) : x;
    if (e < 0) {
        if (!(a << 1)) return x;
        return dmake((a >> 63) ? 0xBFF0000000000000ull : 0);
    }
    mask = MANT64 >> e;
    if (!(a & mask)) return x;
    if (a >> 63) a += mask;
    return dmake(a & ~mask);
}
double pm_ceil(double x) {
    u64 a = dbits(x), mask;
    int e = (int)((a >> 52) & 0x7FF) - 1023;
    if (e >= 52) return e == 1024 && (a & MANT64) ? dmake(a | QBIT64) : x;
    if (e < 0) {
        if (!(a << 1)) return x;
        return dmake((a >> 63) ? SIGN64 : 0x3FF0000000000000ull);
    }
    mask = MANT64 >> e;
    if (!(a & mask)) return x;
    if (!(a >> 63)) a += mask;
    return dmake(a & ~mask);
}
double pm_trunc(double x) {
    u64 a = dbits(x);
    int e = (int)((a >> 52) & 0x7FF) - 1023;
    if (e >= 52) return e == 1024 && (a & MANT64) ? dmake(a | QBIT64) : x;
    if (e < 0) return dmake(a & SIGN64);
    return dmake(a & ~(MANT64 >> e));
}

/* ------------------------------------------------------------------ fmod (exact) */
double pm_fmod(double x, double y) {
    u64 a = dbits(x), b = dbits(y), sign = a & SIGN64, ma, mb, r;
    int ea, eb, d, n;
    a &= ~SIGN64;
    b &= ~SIGN64;
    if (a > INF64) return dmake(dbits(x) | QBIT64);
    if (b > INF64) return dmake(dbits(y) | QBIT64);
    if (a == INF64 || b == 0) return dmake(QNAN64);
    if (a < b) return x;                        /* also y infinite */
    if (a == b) return dmake(sign);
    ea = (int)(a >> 52);
    ma = a & MANT64;
    if (ea) ma |= IMPL64; else { n = clz64(ma) - 11; ma <<= n; ea = 1 - n; }
    eb = (int)(b >> 52);
    mb = b & MANT64;
    if (eb) mb |= IMPL64; else { n = clz64(mb) - 11; mb <<= n; eb = 1 - n; }
    /* (ma * 2^(ea - eb)) mod mb, eleven bits at a time */
    r = ma >= mb ? ma - mb : ma;
    for (d = ea - eb; d > 0; ) {
        int k = d > 11 ? 11 : d;
        r = (r << k) % mb;
        d -= k;
    }
    if (!r) return dmake(sign);
    n = clz64(r) - 11;
    r <<= n;
    eb -= n;
    if (eb > 0) return dmake(sign | ((u64)eb << 52) | (r & MANT64));
    return dmake(sign | (r >> (1 - eb)));
}

/* ------------------------------------------------------------------ sqrt (correctly rounded) */
double pm_sqrt(double x) {
    u64 a = dbits(x), m, q64;
    u32 q, r, hi, lo;
    int e, i;
    if (!(a << 1)) return x;
    if ((a << 1) > (INF64 << 1)) return dmake(a | QBIT64);
    if (a >> 63) return dmake(QNAN64);
    if (a == INF64) return x;
    e = (int)(a >> 52);
    m = a & MANT64;
    if (e) m |= IMPL64; else { int n = clz64(m) - 11; m <<= n; e = 1 - n; }
    e -= 1023;
    if (e & 1) m <<= 1;                         /* m in [2^52, 2^54), the exponent now even */
    e >>= 1;
    /* the root of m * 2^54 has 54 bits: 53 and a rounding bit.  The first 27 bit by bit (two
     * bits of the number per bit of the root, in 32-bit registers): */
    hi = (u32)(m >> 32);
    lo = (u32)m;
    q = r = 0;
    for (i = 20; i >= 0; i -= 2) {              /* the 22 bits of hi */
        u32 t = (q << 2) | 1;
        r = (r << 2) | ((hi >> i) & 3);
        q <<= 1;
        if (r >= t) { r -= t; q |= 1; }
    }
    for (i = 30; i >= 0; i -= 2) {              /* the 32 bits of lo */
        u32 t = (q << 2) | 1;
        r = (r << 2) | ((lo >> i) & 3);
        q <<= 1;
        if (r >= t) { r -= t; q |= 1; }
    }
    /* q = floor(sqrt(m)) (27 bits), r = m - q^2 <= 2q.  The 54-bit root of m * 2^54 is
     * 2^27 sqrt(m) = 2^27 q + 2^26 r / q - (a little): one division, then at most a few
     * steps down, checked against the exact square. */
    {
        u64 mh = m >> 10, ml = m << 54, sh, sl;     /* m * 2^54 as 128 bits */
        q64 = ((u64)q << 27) + (((u64)r << 26) / q);
        for (;;) {
            u32 q1 = (u32)(q64 >> 32), q0 = (u32)q64;
            u64 p00 = (u64)q0 * q0, p01 = (u64)q0 * q1, mid = (p00 >> 32) + ((p01 << 1) & 0xFFFFFFFFull);
            sl = (mid << 32) | (u32)p00;
            sh = (u64)q1 * q1 + (p01 >> 31) + (mid >> 32);
            if (sh < mh || (sh == mh && sl <= ml)) break;
            q64--;
        }
    }
    /* q64 in [2^53, 2^54).  A root is never exactly half way between two doubles: the rounding
     * bit alone decides. */
    m = (q64 >> 1) + (q64 & 1);
    return dmake(((u64)(e + 1022) << 52) + m);
}

/* ================================================================== fixed point tools */
/* a fraction of fxn words (4 or 6): w[0] lowest, the value is the integer / 2^(32 fxn) */
#define FXMAX 6
typedef struct fx { u32 w[FXMAX]; } fx;
static int fxn = FXMAX;
#define FXN fxn
#include "pmath_tab.h"
/* a constant of pmath_tab.h (6 words) in the current length */
static void fx_const(fx *r, const fx *c) {
    int i;
    for (i = 0; i < FXMAX; i++) r->w[i] = i < fxn ? c->w[i + FXMAX - fxn] : 0;
}

static inline void mul64(u64 a, u64 b, u64 *hi, u64 *lo) {
    u32 a0 = (u32)a, a1 = (u32)(a >> 32), b0 = (u32)b, b1 = (u32)(b >> 32);
    u64 p00 = (u64)a0 * b0, p01 = (u64)a0 * b1, p10 = (u64)a1 * b0, p11 = (u64)a1 * b1;
    u64 mid = (p00 >> 32) + (u32)p01 + (u32)p10;
    *lo = (mid << 32) | (u32)p00;
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}
/* the high 64 bits of a * b, less at most 3 (three multiplications: what the low words carry up is left out) */
static inline u64 mulhi(u64 a, u64 b) {
    u32 a0 = (u32)a, a1 = (u32)(a >> 32), b0 = (u32)b, b1 = (u32)(b >> 32);
    return (u64)a1 * b1 + (u32)(((u64)a0 * b1) >> 32) + (u32)(((u64)a1 * b0) >> 32);
}
/* n / d and the remainder for a 64-bit n whose high word is below d: one instruction on a 386
 * (the compiler would call a library routine for the 64-bit division) */
static inline u32 div64_32(u64 n, u32 d, u32 *rem) {
#if defined(__i386__) && defined(__GNUC__)
    u32 q, r;
    __asm__("divl %4" : "=a"(q), "=d"(r) : "0"((u32)n), "1"((u32)(n >> 32)), "rm"(d) : "cc");
    *rem = r;
    return q;
#else
    *rem = (u32)(n % d);
    return (u32)(n / d);
#endif
}
/* floor((nh * 2^64 + nl) / d) for nh < d, d with its top bit set */
static u64 div128(u64 nh, u64 nl, u64 d) {
    u32 d1 = (u32)(d >> 32), d0 = (u32)d, n1 = (u32)(nl >> 32), n0 = (u32)nl, r32;
    u64 q1, q0, r;
    if ((u32)(nh >> 32) < d1) { q1 = div64_32(nh, d1, &r32); r = r32; }
    else { q1 = nh / d1; r = nh % d1; }
    while ((q1 >> 32) || q1 * d0 > ((r << 32) | n1)) {
        q1--;
        r += d1;
        if (r >> 32) break;
    }
    nh = ((nh << 32) | n1) - q1 * d;
    if ((u32)(nh >> 32) < d1) { q0 = div64_32(nh, d1, &r32); r = r32; }
    else { q0 = nh / d1; r = nh % d1; }
    while ((q0 >> 32) || q0 * d0 > ((r << 32) | n0)) {
        q0--;
        r += d1;
        if (r >> 32) break;
    }
    return (q1 << 32) | q0;
}

/* sig: the leading bit at bit 62 for exponent field e, ten rounding bits below (the lowest
 * also stands for everything further down) */
static double round_pack(u64 sign, int e, u64 sig) {
    u32 rb;
    u64 m, r;
    if (e >= 0x7FF) return dmake(sign | INF64);
    if (e <= 0) {
        int n = 1 - e;
        sig = n >= 64 ? (sig != 0) : (sig >> n) | ((sig << (64 - n)) != 0);
        e = 1;
    }
    rb = (u32)sig & 0x3FF;
    m = sig >> 10;
    r = ((u64)(e - 1) << 52) + m;
    if (rb > 0x200 || (rb == 0x200 && (m & 1))) r++;
    return dmake(sign | r);
}
/* how far (in units of the last of 64 bits) a first pass result may be off; the error bounds of
 * the code below are about that, and pmtest finds no wrongly rounded result with half of it */
#ifndef PM_ERR
#define PM_ERR 12
#endif
/* first pass results: m = 64 bits, the top one set, of a value in [2^e2, 2^(e2+1)) that is
 * right to within err units of the last of them.  0: too close to the middle between two
 * doubles to round safely. */
static int pack_checked(u64 sign, u64 m, int e2, u32 err, double *out) {
    u32 r = (u32)m & 0x7FF;
    if (r + err >= 0x400 && r <= 0x400 + err) return 0;
    *out = dmake(sign | (((u64)(e2 + 1022) << 52) + (m >> 11) + (r > 0x400)));
    return 1;
}

static void fx_mul(fx *r, const fx *a, const fx *b) {       /* the top half of the product */
    u32 t[2 * FXMAX];
    int i, j;
    memset(t, 0, sizeof t);
    for (i = 0; i < FXN; i++) {
        u64 c = 0;
        u32 ai = a->w[i];
        if (!ai) continue;
        for (j = FXN - 2 - i > 0 ? FXN - 2 - i : 0; j < FXN; j++) {
            c += (u64)ai * b->w[j] + t[i + j];
            t[i + j] = (u32)c;
            c >>= 32;
        }
        t[i + FXN] = (u32)c;
    }
    memcpy(r->w, t + FXN, (size_t)FXN * 4);
}
static void fx_mulu(fx *r, const fx *a, u32 k) {             /* a * k, what goes over the top is lost */
    u64 c = 0;
    int i;
    for (i = 0; i < FXN; i++) {
        c += (u64)a->w[i] * k;
        r->w[i] = (u32)c;
        c >>= 32;
    }
}
static void fx_divu(fx *r, const fx *a, u32 d) {               /* d < 65536: 16 bits at a time, 32-bit divisions */
    u32 rem = 0;
    int i;
    for (i = FXN - 1; i >= 0; i--) {
        u32 w = a->w[i], n = (rem << 16) | (w >> 16), qh = n / d, ql;
        n = ((n - qh * d) << 16) | (w & 0xFFFF);
        ql = n / d;
        rem = n - ql * d;
        r->w[i] = (qh << 16) | ql;
    }
}
static u32 fx_add(fx *r, const fx *a, const fx *b) {
    u64 c = 0;
    int i;
    for (i = 0; i < FXN; i++) {
        c += (u64)a->w[i] + b->w[i];
        r->w[i] = (u32)c;
        c >>= 32;
    }
    return (u32)c;
}
static u32 fx_sub(fx *r, const fx *a, const fx *b) {
    u32 borrow = 0;
    int i;
    for (i = 0; i < FXN; i++) {
        u64 t = (u64)a->w[i] - b->w[i] - borrow;
        r->w[i] = (u32)t;
        borrow = (u32)(t >> 63);
    }
    return borrow;
}
static int fx_zero(const fx *a) {
    int i;
    for (i = 0; i < FXN; i++) if (a->w[i]) return 0;
    return 1;
}
static int fx_cmp(const fx *a, const fx *b) {
    int i;
    for (i = FXN - 1; i >= 0; i--)
        if (a->w[i] != b->w[i]) return a->w[i] < b->w[i] ? -1 : 1;
    return 0;
}
static void fx_ones(fx *r) { memset(r->w, 0xFF, (size_t)FXN * 4); }      /* as good as 1 */
/* 1 - a */
static void fx_from_one(fx *r, const fx *a) {
    fx z;
    memset(&z, 0, sizeof z);
    fx_sub(r, &z, a);
    if (fx_zero(r)) fx_ones(r);
}
static void fx_shl(fx *r, const fx *a, int n) {              /* 0 <= n < 32 */
    int i;
    if (!n) { *r = *a; return; }
    for (i = FXN - 1; i > 0; i--) r->w[i] = (a->w[i] << n) | (a->w[i - 1] >> (32 - n));
    r->w[0] = a->w[0] << n;
}
static void fx_shr(fx *r, const fx *a, int n) {              /* any n >= 0 */
    int ws = n / 32, bs = n % 32, i;
    fx t;
    for (i = 0; i < FXN; i++) {
        u32 lo = i + ws < FXN ? a->w[i + ws] : 0, hi = i + ws + 1 < FXN ? a->w[i + ws + 1] : 0;
        t.w[i] = bs ? (lo >> bs) | (hi << (32 - bs)) : lo;
    }
    *r = t;
}
static void fx_shl_any(fx *r, const fx *a, int n) {          /* any n >= 0 */
    int ws = n / 32, i;
    fx t;
    for (i = FXN - 1; i >= 0; i--) t.w[i] = i - ws >= 0 ? a->w[i - ws] : 0;
    fx_shl(r, &t, n % 32);
}
static int fx_clz(const fx *a) {                              /* 192 for zero */
    int i;
    for (i = FXN - 1; i >= 0; i--)
        if (a->w[i]) return (FXN - 1 - i) * 32 + clz32(a->w[i]);
    return 32 * FXN;
}
/* a / b for a < b, bit by bit (only the second pass divides) */
static void fx_div(fx *r, const fx *a, const fx *b) {
    fx rem = *a;
    int i;
    memset(r, 0, sizeof *r);
    for (i = 32 * FXN - 1; i >= 0; i--) {
        u32 top = rem.w[FXN - 1] >> 31;
        fx_shl(&rem, &rem, 1);
        if (top || fx_cmp(&rem, b) >= 0) {
            fx_sub(&rem, &rem, b);
            r->w[i >> 5] |= 1u << (i & 31);
        }
    }
}
/* num / den (num < den < 2^62) as a fraction */
static void fx_ratio(fx *r, u64 num, u64 den) {
    int i;
    memset(r, 0, sizeof *r);
    for (i = 32 * FXN - 1; i >= 0; i--) {
        num <<= 1;
        if (num >= den) { num -= den; r->w[i >> 5] |= 1u << (i & 31); }
    }
}
/* the fraction v times 2^e2, rounded to nearest */
static double fx_to_double(u64 sign, const fx *v, int e2) {
    int lz = fx_clz(v), i;
    fx t;
    u64 sig;
    if (lz == 32 * FXN) return dmake(sign);
    fx_shl_any(&t, v, lz);                      /* the leading bit to the top */
    sig = ((u64)t.w[FXN - 1] << 32) | t.w[FXN - 2];
    sig = (sig >> 1) | (sig & 1);
    for (i = 0; i < FXN - 2; i++) if (t.w[i]) sig |= 1;
    return round_pack(sign, 1023 + e2 - lz - 1, sig);
}

/* ================================================================== sin, cos, tan
 * x = m * 2^e (m: the 53 bits of the mantissa).  x * 2/pi = (a multiple of 4) + q + f with
 * q = 0..3 and -1/2 <= f < 1/2; the angle left is f * pi/2.  The product is formed with as
 * many bits of 2/pi (nw words, starting where they first matter) as the wanted precision
 * needs; fr[] receives |f| as a fraction of nf words (fr[0] lowest), *neg its sign. */
static int rem_pio2(u64 m, int e, int nw, u32 *fr, int nf, int *neg) {
    u32 buf[4 + 12 + 4], *p = buf + 4, ml = (u32)m, mh = (u32)(m >> 32);
    int k0 = e >= 2 ? (e - 2) / 32 : 0, sh, i, q, w, b;
    u64 c;
    /* p = m * (the nw words from k0 on), lowest word first, with zeros on both sides */
    buf[0] = buf[1] = buf[2] = buf[3] = 0;
    c = 0;
    for (i = 0; i < nw; i++) {
        c += (u64)ml * two_over_pi[k0 + nw - 1 - i];
        p[i] = (u32)c;
        c >>= 32;
    }
    p[nw] = (u32)c;
    c = 0;
    for (i = 0; i < nw; i++) {
        c += (u64)mh * two_over_pi[k0 + nw - 1 - i] + p[i + 1];
        p[i + 1] = (u32)c;
        c >>= 32;
    }
    p[nw + 1] = (u32)c;
    p[nw + 2] = p[nw + 3] = p[nw + 4] = p[nw + 5] = 0;
    /* the binary point is sh bits up in p: word w, bit b */
    sh = 32 * (k0 + nw) - e;
    w = sh >> 5;
    b = sh & 31;
    if (w > nw + 4) { w = nw + 4; b = 0; }      /* (cannot be: |x| >= 2^-27) */
    if (b) {
        q = (int)((p[w] >> b) | (p[w + 1] << (32 - b))) & 3;
        for (i = 0; i < nf; i++) fr[nf - 1 - i] = (p[w - i] << (32 - b)) | (p[w - 1 - i] >> b);
    } else {
        q = (int)p[w] & 3;
        for (i = 0; i < nf; i++) fr[nf - 1 - i] = p[w - 1 - i];
    }
    *neg = 0;
    if (fr[nf - 1] >> 31) {             /* 1/2 or more: the next quarter turn, less the rest */
        u32 borrow = 0;
        for (i = 0; i < nf; i++) {
            u64 t = (u64)0 - fr[i] - borrow;
            fr[i] = (u32)t;
            borrow = (u32)(t >> 63);
        }
        q = (q + 1) & 3;
        *neg = 1;
    }
    return q;
}

/* first pass.  what: 0 sin, 1 cos.  0 if the result cannot be rounded safely. */
/* the reduction of the last argument (a function of m and e alone): sin and cos of one angle are often
 * asked for one after the other (a movement's x and y), the second skips it */
static struct { u64 m; int e, state, q, neg, te; u64 T, th, z; } red;
static int sincos_fast(u64 m, int e, u64 xsign, int what, double *out) {
    u32 fr[3];
    int neg, q, lz, te, i, kernel;
    u64 F, T, th, z, r, u, hi, lo, sign;
    if (red.state && red.m == m && red.e == e) {
        if (red.state == 2) return 0;
        q = red.q; neg = red.neg; te = red.te; T = red.T; th = red.th; z = red.z;
    } else {
        q = rem_pio2(m, e, e <= -31 ? 4 : 6, fr, 3, &neg);
        red.m = m; red.e = e; red.state = 2;
        /* |f| = F * 2^-(64 + lz), F with its top bit set.  Very close to a multiple of pi/2 (more
         * than 30 zero bits): not enough bits of 2/pi here */
        if (!fr[2] || (lz = clz32(fr[2])) > 30) return 0;
        F = ((u64)fr[2] << 32) | fr[1];
        if (lz) F = (F << lz) | (fr[0] >> (32 - lz));
        /* the angle f * pi/2 = T * 2^-(64 + te) */
        mul64(F, PIO2_Q63, &hi, &lo);
        if (hi >> 63) { T = hi; te = lz - 1; }
        else { T = (hi << 1) | (lo >> 63); te = lz; }
        th = te < 64 ? T >> te : 0;
        z = mulhi(th, th);
        red.state = 1; red.q = q; red.neg = neg; red.te = te; red.T = T; red.th = th; red.z = z;
    }
    /* which series, and the sign of the result */
    if (what == 0) { kernel = q & 1; sign = xsign ^ ((q & 2) ? SIGN64 : 0) ^ ((neg && !kernel) ? SIGN64 : 0); }
    else { kernel = !(q & 1); sign = (q == 1 || q == 2) ? SIGN64 : 0; if (!kernel && neg) sign ^= SIGN64; }
    if (!kernel) {
        /* sin t = t (1 - z (1/3! - z (1/5! - ...))), z = t^2 */
        r = sin_coef[9];
        for (i = 8; i >= 0; i--) r = sin_coef[i] - mulhi(z, r);
        u = mulhi(z, r);
        mul64(T, u, &hi, &lo);
        lo = (u64)0 - lo;
        hi = T - hi - (lo != 0);
        if (hi >> 63) return pack_checked(sign, hi, -te - 1, PM_ERR, out);
        return pack_checked(sign, (hi << 1) | (lo >> 63), -te - 2, 2 * PM_ERR, out);
    }
    /* cos t = 1 - z (1/2! - z (1/4! - ...)) */
    r = cos_coef[9];
    for (i = 8; i >= 0; i--) r = cos_coef[i] - mulhi(z, r);
    u = mulhi(z, r);
    if (!u) { *out = dmake(sign | 0x3FF0000000000000ull); return 1; }
    return pack_checked(sign, (u64)0 - u, -1, PM_ERR, out);
}

/* second pass: sin and cos of |f| * pi/2 as 192-bit fractions */
static void sincos_fx(const fx *f, fx *s, fx *c) {
    fx th, z, t;
    int k, terms = fxn == 4 ? 17 : 22;
    fx_const(&t, &fx_pio4);
    fx_mul(&th, f, &t);
    fx_shl(&th, &th, 1);
    fx_mul(&z, &th, &th);
    if (s) {
        fx_ones(&t);
        for (k = terms; k >= 1; k--) {
            fx_mul(&t, &t, &z);
            fx_divu(&t, &t, (u32)(2 * k * (2 * k + 1)));
            fx_from_one(&t, &t);
        }
        fx_mul(s, &th, &t);
    }
    if (c) {
        fx_ones(&t);
        for (k = terms; k >= 1; k--) {
            fx_mul(&t, &t, &z);
            fx_divu(&t, &t, (u32)((2 * k - 1) * 2 * k));
            fx_from_one(&t, &t);
        }
        *c = t;
    }
}
/* what: 0 sin, 1 cos, 2 tan */
static double sincos_slow(u64 m, int e, u64 xsign, int what) {
    fx f, s, c;
    int neg, q, kernel;
    u64 sign;
    /* 128-bit fractions do unless the angle is very near a multiple of pi/2 (or for tan) */
    fxn = 4;
    q = rem_pio2(m, e, 8, f.w, 4, &neg);
    if (what == 2 || fx_clz(&f) > 30) {
        fxn = 6;
        q = rem_pio2(m, e, 10, f.w, 6, &neg);
    }
    if (what == 2) {
        sincos_fx(&f, &s, &c);
        sign = xsign ^ (neg ? SIGN64 : 0);
        if (q & 1) {
            /* -cos / sin: both moved up to the top (sin by ls bits, cos by lc), then
             * (cos / 2) / sin is a fraction and the quotient is that times 2^(ls - lc + 1) */
            int ls = fx_clz(&s), lc = fx_clz(&c);
            fx a, b;
            fx_shl_any(&b, &s, ls);
            fx_shl_any(&a, &c, lc);
            fx_shr(&a, &a, 1);
            fx_div(&f, &a, &b);
            return fx_to_double(sign ^ SIGN64, &f, ls - lc + 1);
        }
        /* sin / cos: sin <= cos * tan(pi/4) = cos; equal only at the very end of the range */
        if (fx_cmp(&s, &c) >= 0) return dmake(sign | 0x3FF0000000000000ull);
        fx_div(&f, &s, &c);
        return fx_to_double(sign, &f, 0);
    }
    if (what == 0) { kernel = q & 1; sign = xsign ^ ((q & 2) ? SIGN64 : 0) ^ ((neg && !kernel) ? SIGN64 : 0); }
    else { kernel = !(q & 1); sign = (q == 1 || q == 2) ? SIGN64 : 0; if (!kernel && neg) sign ^= SIGN64; }
    if (!kernel) { sincos_fx(&f, &s, NULL); return fx_to_double(sign, &s, 0); }
    sincos_fx(&f, NULL, &c);
    return fx_to_double(sign, &c, 0);
}
#ifdef PM_STATS
unsigned long pm_stat_fast, pm_stat_slow;
#define STAT_FAST() (pm_stat_fast++)
#define STAT_SLOW() (pm_stat_slow++)
#else
#define STAT_FAST() ((void)0)
#define STAT_SLOW() ((void)0)
#endif
static double sin_cos_tan(double x, int what) {
    u64 a = dbits(x), sign = a & SIGN64, m;
    int e = (int)(a >> 52) & 0x7FF;
    double r;
    if (e == 0x7FF) return dmake((a & MANT64) ? a | QBIT64 : QNAN64);
    /* tiny arguments: sin x rounds to x below 2^-26 (x^3/6 is under half a unit of the last
     * place), tan x to x and cos x to 1 below 2^-27 */
    if (e < 1023 - 27 || (what == 0 && e < 1023 - 26)) {
        if (what == 1) return dmake(0x3FF0000000000000ull);
        return x;
    }
    m = (a & MANT64) | IMPL64;
    e -= 1075;
    if (what != 2 && sincos_fast(m, e, sign, what, &r)) { STAT_FAST(); return r; }
    STAT_SLOW();
    return sincos_slow(m, e, sign, what);
}
/* The game asks for the sine and cosine of the same few angles again and again (directions of
 * movement, lengthdir_x/y): the last results are kept, 64 of each. */
typedef struct Memo { u64 x, r; } Memo;
static Memo memo[2][64];
static double sin_cos_memo(double x, int what) {
    u64 a = dbits(x);
    u32 h = (u32)(a >> 32) ^ (u32)a;
    Memo *mm = &memo[what][(h ^ (h >> 9) ^ (h >> 19)) & 63];
    double r;
    if (mm->x == a && mm->r) return dmake(mm->r);       /* (an empty entry has r = 0) */
    r = sin_cos_tan(x, what);
    mm->x = a;
    mm->r = dbits(r);
    return r;
}
double pm_sin(double x) { return sin_cos_memo(x, 0); }
double pm_cos(double x) { return sin_cos_memo(x, 1); }
double pm_tan(double x) { return sin_cos_tan(x, 2); }

/* ================================================================== atan2 */
#define PI_BITS    0x400921FB54442D18ull
#define PIO2_BITS  0x3FF921FB54442D18ull
#define PIO4_BITS  0x3FE921FB54442D18ull
#define PI3O4_BITS 0x4002D97C7F3321D2ull

/* first pass: a = (ms / mb) * 2^de (0 < a <= 1, the mantissas 53 bits), the result is
 * atan(a), pi/2 - atan(a) (swap), pi - that (xneg).  0: cannot be rounded safely.
 * atan(a) = atan(i/64) + atan(t), t = (a - i/64) / (1 + a i/64), |t| <= 1/128: the first from
 * a table, the second from its series. */
static int atan2_fast(u64 ms, u64 mb, int de, int swap, int xneg, u64 sign, double *out) {
    u64 n = ms << 11, d = mb << 11, Q, ah, al, T, th, u, r, w, hi, lo, A, vh, vl;
    int ae, te, i, k, neg = 0;
    if (n == d && de == 0) {                    /* a = 1 */
        vh = ((u64)atan_tab[64].w[5] << 32) | atan_tab[64].w[4];
        vl = ((u64)atan_tab[64].w[3] << 32) | atan_tab[64].w[2];
        goto have_v;
    }
    /* a = Q * 2^-(64 + ae), Q with its top bit set */
    if (n < d) { Q = div128(n, 0, d); ae = -de; }
    else { Q = (1ull << 63) | (div128(n - d, 0, d) >> 1); ae = -de - 1; }
    ah = Q >> ae;                               /* a as 128 bits */
    al = ae ? Q << (64 - ae) : 0;
    i = ae >= 7 ? 0 : (int)(ah >> 58) + (int)((ah >> 57) & 1);
    if (i == 0) { T = Q; te = ae; }
    else {
        u64 nh, nl, den;
        int nz;
        if (i == 64) { nl = (u64)0 - al; nh = (u64)0 - ah - (al != 0); neg = 1; }       /* 1 - a */
        else {
            u64 ch = (u64)i << 58;
            if (ah >= ch) { nh = ah - ch; nl = al; }
            else { nl = (u64)0 - al; nh = ch - ah - (al != 0); neg = 1; }
        }
        if (!(nh | nl)) { A = 0; te = 64; goto combine; }
        if (nh) { nz = clz64(nh); nh = nz ? (nh << nz) | (nl >> (64 - nz)) : nh; }
        else { nz = 64 + clz64(nl); nh = nl << (nz - 64); }
        den = (1ull << 63) + mulhi(ah, (u64)i << 57);           /* (1 + a i/64) / 2 */
        if (nh < den) { T = div128(nh, 0, den); te = nz + 1; }
        else { T = (1ull << 63) | (div128(nh - den, 0, den) >> 1); te = nz; }
    }
    /* atan t = t (1 - u (1/3 - u (1/5 - ...))), u = t^2; t = T * 2^-(64 + te) */
    th = te < 64 ? T >> te : 0;
    u = mulhi(th, th);
    r = atan_coef[4];
    for (k = 3; k >= 0; k--) r = atan_coef[k] - mulhi(u, r);
    w = mulhi(u, r);
    mul64(T, w, &hi, &lo);
    lo = (u64)0 - lo;
    A = T - hi - (lo != 0);                     /* top bit set, or the one below it */
    if (i == 0) {
        if (!swap && !xneg) {
            if (A >> 63) return pack_checked(sign, A, -te - 1, PM_ERR, out);
            return pack_checked(sign, (A << 1) | (lo >> 63), -te - 2, 2 * PM_ERR, out);
        }
        vh = te < 64 ? A >> te : 0;
        vl = 0;
        goto have_v;
    }
combine:
    /* atan(i/64) +- atan(t) in 128 bits */
    vh = ((u64)atan_tab[i].w[5] << 32) | atan_tab[i].w[4];
    vl = ((u64)atan_tab[i].w[3] << 32) | atan_tab[i].w[2];
    if (te < 128) {
        u64 xh = te < 64 ? A >> te : 0, xl = te < 64 ? (te ? A << (64 - te) : 0) : A >> (te - 64);
        if (neg) { u64 t = vl; vl -= xl; vh = vh - xh - (vl > t); }
        else { u64 t = vl; vl += xl; vh = vh + xh + (vl < t); }
    }
have_v:
    if (!swap && !xneg) {
        k = clz64(vh);                          /* at most 7 */
        return pack_checked(sign, k ? (vh << k) | (vl >> (64 - k)) : vh, -k - 1, 2 * PM_ERR, out);
    }
    if (swap && !xneg) { vh = PIO2_Q63 - (vh >> 1); k = 1; }    /* pi/2 - v, in [pi/4, pi/2): units of 2^-63 */
    else if (swap) { vh = PIO2_Q62 + (vh >> 2); k = 2; }        /* pi/2 + v, in (pi/2, 3pi/4] */
    else { vh = PI_Q62 - (vh >> 2); k = 2; }                    /* pi - v, in [3pi/4, pi) */
    {
        int lz = clz64(vh);
        return pack_checked(sign, vh << lz, k - 1 - lz, 2 * PM_ERR, out);
    }
}
static double atan2_slow(u64 ms, u64 mb, int de, int swap, int xneg, u64 sign) {
    fx a, t, u, r, c, num, den, v, one, ck;
    int i, k, neg = 0, terms;
    fxn = de >= -30 ? 4 : 6;                    /* 128-bit fractions unless the quotient is tiny */
    terms = fxn == 4 ? 10 : 14;
    if (ms == mb && de == 0) fx_const(&v, &atan_tab[64]);
    else {
        /* a = (ms / mb) * 2^de as a fraction */
        if (ms < mb) { fx_ratio(&a, ms, mb); fx_shr(&a, &a, -de); }
        else {
            fx_ratio(&a, ms - mb, mb);          /* the fraction of a quotient in [1, 2) */
            fx_shr(&a, &a, 1);
            a.w[FXN - 1] |= 0x80000000u;
            fx_shr(&a, &a, -de - 1);
        }
        i = (int)(a.w[FXN - 1] >> 26) + (int)((a.w[FXN - 1] >> 25) & 1);
        if (i == 0) t = a;
        else {
            /* t = (a - c) / (1 + a c), c = i / 64: as ((a - c) / 2) / ((1 + a c) / 2) */
            memset(&c, 0, sizeof c);
            if (i == 64) { fx_sub(&num, &c, &a); neg = 1; }
            else {
                c.w[FXN - 1] = (u32)i << 26;
                if (fx_cmp(&a, &c) >= 0) fx_sub(&num, &a, &c);
                else { fx_sub(&num, &c, &a); neg = 1; }
            }
            fx_shr(&num, &num, 1);
            fx_shr(&den, &a, 7);
            fx_mulu(&den, &den, (u32)i);        /* a i / 128 < 1/2 */
            den.w[FXN - 1] |= 0x80000000u;      /* + 1/2 */
            fx_div(&t, &num, &den);
        }
        /* atan t = t (1 - u (1/3 - u (1/5 - ...))) */
        fx_mul(&u, &t, &t);
        fx_ones(&one);
        fx_divu(&r, &one, (u32)(2 * terms + 1));
        for (k = terms - 1; k >= 1; k--) {
            fx_divu(&ck, &one, (u32)(2 * k + 1));
            fx_mul(&r, &r, &u);
            fx_sub(&r, &ck, &r);
        }
        fx_mul(&r, &r, &u);
        fx_from_one(&r, &r);
        fx_mul(&t, &t, &r);
        if (i == 0) v = t;
        else {
            fx_const(&c, &atan_tab[i]);
            if (neg) fx_sub(&v, &c, &t);
            else fx_add(&v, &c, &t);
        }
    }
    if (!swap && !xneg) return fx_to_double(sign, &v, 0);
    /* in quarters, so that pi fits a fraction */
    fx_shr(&v, &v, 2);
    if (swap && !xneg) { fx_const(&c, &fx_pio8); fx_sub(&v, &c, &v); }      /* pi/2 - v */
    else if (swap) { fx_const(&c, &fx_pio8); fx_add(&v, &c, &v); }          /* pi/2 + v */
    else { fx_const(&c, &fx_pio4); fx_sub(&v, &c, &v); }                    /* pi - v */
    return fx_to_double(sign, &v, 2);
}
double pm_atan2(double y, double x) {
    u64 by = dbits(y), bx = dbits(x), sign = by & SIGN64, ay = by & ~SIGN64, ax = bx & ~SIGN64, my, mx, ms, mb;
    int xneg = (int)(bx >> 63), ey, ex, de, swap;
    double r;
    if (ay > INF64) return dmake(by | QBIT64);
    if (ax > INF64) return dmake(bx | QBIT64);
    if (!ay) return dmake(sign | (xneg ? PI_BITS : 0));
    if (!ax) return dmake(sign | PIO2_BITS);
    if (ax == INF64) {
        if (ay == INF64) return dmake(sign | (xneg ? PI3O4_BITS : PIO4_BITS));
        return dmake(sign | (xneg ? PI_BITS : 0));
    }
    if (ay == INF64) return dmake(sign | PIO2_BITS);
    ey = (int)(ay >> 52);
    my = ay & MANT64;
    if (ey) my |= IMPL64; else { int n = clz64(my) - 11; my <<= n; ey = 1 - n; }
    ex = (int)(ax >> 52);
    mx = ax & MANT64;
    if (ex) mx |= IMPL64; else { int n = clz64(mx) - 11; mx <<= n; ex = 1 - n; }
    swap = ey > ex || (ey == ex && my > mx);
    if (swap) { ms = mx; mb = my; de = ex - ey; }
    else { ms = my; mb = mx; de = ey - ex; }
    if (de < -60) {
        /* the smaller one is next to nothing */
        u64 n, d, q;
        int ae;
        if (swap) return dmake(sign | PIO2_BITS);
        if (xneg) return dmake(sign | PI_BITS);
        /* atan(a) = a - a^3/3 + ...: a little below y / x.  The quotient, correctly rounded as
         * a number just under itself: an exact quotient gives way one step in the last place
         * kept here, with the rest marked as cut off. */
        n = ms << 11;
        d = mb << 11;
        if (n < d) { q = div128(n, 0, d); ae = -de; if (q * d == 0) q--; }
        else {
            u64 qf = div128(n - d, 0, d);
            ae = -de - 1;
            if (qf * d == 0 && !(qf & 1)) {
                /* exact: 1.xxx with nothing below */
                q = (1ull << 63) | (qf >> 1);
                if (q == (1ull << 63)) { q = ~0ull; ae++; } else q--;
            } else q = (1ull << 63) | (qf >> 1) | 1;
        }
        return round_pack(sign, 1023 - ae - 1, (q >> 1) | 1);
    }
    if (atan2_fast(ms, mb, de, swap, xneg, sign, &r)) { STAT_FAST(); return r; }
    STAT_SLOW();
    return atan2_slow(ms, mb, de, swap, xneg, sign);
}

/* ================================================================== pow */
/* 0: not a whole number, 1: odd, 2: even */
static int int_kind(u64 a) {
    int e = (int)((a >> 52) & 0x7FF) - 1023;
    u64 m;
    if (e < 0) return 0;
    if (e > 52) return 2;
    m = (a & MANT64) | IMPL64;
    if (m & ((1ull << (52 - e)) - 1)) return 0;
    return ((m >> (52 - e)) & 1) ? 1 : 2;
}
/* x^y for finite x > 0 and finite y != 0, the long way: 2^(y log2 x) with 192-bit fractions.
 * log2 x = E + log2 u, u in [0.71, 1.42): ln u = 2 atanh((u - 1) / (u + 1)) by its series. */
static double pow_slow(u64 sign, u64 m, int E, u64 by) {
    fx w, w2, r, one, ck, lg, g, b, t;
    u32 prod[9], ym[2], acc[7];
    u64 K, my, c;
    int wneg, i, j, k, lneg, I0, ey, yneg = (int)(by >> 63), neg, pos, I;
    fxn = 6;
    /* u = m / K */
    if (m > 0x16A09E667F3BCDull) { K = 1ull << 53; E++; } else K = 1ull << 52;
    if (m >= K) { fx_ratio(&w, m - K, m + K); wneg = 0; } else { fx_ratio(&w, K - m, m + K); wneg = 1; }
    /* atanh w = w (1 + w^2/3 + w^4/5 + ...); |w| < 0.172 */
    fx_mul(&w2, &w, &w);
    fx_ones(&one);
    fx_divu(&r, &one, 79);
    for (k = 38; k >= 1; k--) {
        fx_divu(&ck, &one, (u32)(2 * k + 1));
        fx_mul(&r, &r, &w2);
        fx_add(&r, &r, &ck);
    }
    fx_mul(&r, &r, &w2);                        /* the sum less its first term 1 */
    fx_mul(&r, &r, &w);
    fx_add(&lg, &r, &w);                        /* atanh w < 0.174 */
    fx_shl(&lg, &lg, 1);                        /* |ln u| < 0.347 */
    fx_mul(&lg, &lg, &fx_inv_ln2_half);
    fx_shl(&lg, &lg, 1);                        /* |log2 u| <= 0.5 */
    /* |log2 x| = I0 + lg (lg a fraction), its sign lneg */
    if (fx_zero(&lg)) { lneg = E < 0; I0 = E < 0 ? -E : E; }
    else if (!wneg) {
        if (E >= 0) { lneg = 0; I0 = E; }
        else { lneg = 1; I0 = -E - 1; fx_from_one(&lg, &lg); }
    } else {
        if (E >= 1) { lneg = 0; I0 = E - 1; fx_from_one(&lg, &lg); }
        else { lneg = 1; I0 = -E; }
    }
    /* times |y| = my * 2^ey: the product of (I0 : lg), 7 words, and my, 2 words */
    my = by & MANT64;
    ey = (int)((by >> 52) & 0x7FF);
    if (ey) my |= IMPL64; else ey = 1;
    ey -= 1075;
    for (i = 0; i < FXN; i++) acc[i] = lg.w[i];
    acc[FXN] = (u32)I0;
    ym[0] = (u32)my;
    ym[1] = (u32)(my >> 32);
    memset(prod, 0, sizeof prod);
    for (j = 0; j < 2; j++) {
        c = 0;
        for (i = 0; i < 7; i++) {
            c += (u64)acc[i] * ym[j] + prod[i + j];
            prod[i + j] = (u32)c;
            c >>= 32;
        }
        prod[7 + j] = (u32)c;
    }
    /* the value is prod * 2^(ey - 192): the binary point is 192 - ey bits up */
    pos = 192 - ey;
    neg = lneg ^ yneg;
    /* anything at 2^12 or above: the result is out of range */
    for (i = 8; i >= 0; i--) {
        int topbit;
        if (!prod[i]) continue;
        topbit = 32 * i + 31 - clz32(prod[i]);
        if (topbit - pos >= 12) return neg ? dmake(sign) : dmake(sign | INF64);
        break;
    }
#define PRBITS(at) ((at) >= 288 || (at) <= -32 ? 0u : (at) >= 0 ? \
        (((at) & 31) ? (prod[(at) >> 5] >> ((at) & 31)) | ((((at) >> 5) + 1 < 9 ? prod[((at) >> 5) + 1] : 0) << (32 - ((at) & 31))) : prod[(at) >> 5]) : \
        prod[0] << -(at))
    I = (int)(PRBITS(pos) & 0xFFF);
    for (i = 0; i < FXN; i++) g.w[i] = PRBITS(pos - 192 + 32 * i);
#undef PRBITS
    if (neg) {
        /* 2^-(I + g) = 2^-(I + 1) * 2^(1 - g) */
        if (fx_zero(&g)) I = -I;
        else { I = -I - 1; fx_from_one(&g, &g); }
    }
    if (I > 1100) return dmake(sign | INF64);
    if (I < -1200) return dmake(sign);
    /* 2^g = e^t, t = g ln 2 < 0.6932: b = e^t / 2 from b_k = 1/2 + (t / k) b_(k+1) */
    fx_mul(&t, &g, &fx_ln2);
    memset(&b, 0, sizeof b);
    b.w[FXN - 1] = 0x80000000u;
    for (k = 46; k >= 1; k--) {
        fx_mul(&b, &b, &t);
        fx_divu(&b, &b, (u32)k);
        b.w[FXN - 1] += 0x80000000u;
    }
    return fx_to_double(sign, &b, I + 1);
}
double pm_pow(double x, double y) {
    u64 bx = dbits(x), by = dbits(y), ax = bx & ~SIGN64, ay = by & ~SIGN64, sign = 0, m, odd, p;
    int yk, ex, tz, t;
    if (!ay) return dmake(0x3FF0000000000000ull);               /* x^0 = 1, also for a NaN */
    if (bx == 0x3FF0000000000000ull) return x;                  /* 1^y = 1 */
    if (ax > INF64) return dmake(bx | QBIT64);
    if (ay > INF64) return dmake(by | QBIT64);
    yk = int_kind(by);
    if (ay == INF64) {
        if (ax == 0x3FF0000000000000ull) return dmake(0x3FF0000000000000ull);      /* (-1)^inf = 1 */
        return dmake(((ax > 0x3FF0000000000000ull) == !(by >> 63)) ? INF64 : 0);
    }
    if (bx >> 63) {
        if (yk == 1) sign = SIGN64;
        else if (yk == 0 && ax && ax != INF64) return dmake(QNAN64);        /* negative to a fraction */
    }
    if (!ax) return dmake((by >> 63) ? sign | INF64 : sign);
    if (ax == INF64) return dmake((by >> 63) ? sign : sign | INF64);
    /* x = m * 2^(ex - 52), m with bit 52 set */
    ex = (int)(ax >> 52);
    m = ax & MANT64;
    if (ex) m |= IMPL64; else { int n = clz64(m) - 11; m <<= n; ex = 1 - n; }
    ex -= 1023;
    if (by == 0x4000000000000000ull) {
        /* the square: the exact product, rounded once */
        u64 hi, lo;
        mul64(m << 10, m << 11, &hi, &lo);
        if (lo) hi |= 1;
        if (hi >> 62) return round_pack(0, 2 * ex + 1023 + 1, hi);
        return round_pack(0, 2 * ex + 1023, hi << 1);
    }
    if (by == 0x3FE0000000000000ull) return pm_sqrt(dmake(ax));
    /* a whole power of a number with few bits: exact in 64 bits, rounded once (such powers can
     * be doubles, or fall exactly half way between two).  x = odd * 2^t.  The same for
     * y = n / 2^j when x is a 2^j-th power: x^y = (the root)^n. */
    tz = (u32)m ? __builtin_ctz((u32)m) : 32 + __builtin_ctz((u32)(m >> 32));
    odd = m >> tz;
    t = ex - 52 + tz;
    if (ay < 0x4130000000000000ull && ay >= 0x3F50000000000000ull) {       /* 2^-10 <= |y| < 2^20 */
        u64 ymant = (ay & MANT64) | IMPL64, base, hi, lo;
        int ysh = 52 - (int)((ay >> 52) - 1023), j = 0, ok = 1, lz;      /* y = ymant * 2^-ysh */
        u32 n, k;
        { int z = (u32)ymant ? __builtin_ctz((u32)ymant) : 32 + __builtin_ctz((u32)(ymant >> 32)); ymant >>= z; ysh -= z; }
        if (ysh > 0) {
            /* a fraction with j = ysh binary places: take the square root j times, if it goes */
            if (ysh > 10) ok = 0;
            for (j = 0; ok && j < ysh; j++) {
                u64 q = 0, rem = 0;
                int i;
                if (t & 1) { ok = 0; break; }
                for (i = 62; i >= 0; i -= 2) {
                    u64 tt = (q << 2) | 1;
                    rem = (rem << 2) | ((odd >> i) & 3);
                    q <<= 1;
                    if (rem >= tt) { rem -= tt; q |= 1; }
                }
                if (rem) { ok = 0; break; }
                odd = q;
                t /= 2;
            }
            ysh = 0;
        }
        if (ymant >> 32 || (ysh < 0 && (ymant << -ysh) >> 21)) ok = 0;
        n = ok ? (u32)(ysh < 0 ? ymant << -ysh : ymant) : 0;
        base = odd;
        k = n;
        p = 1;
        while (ok && k) {
            if (k & 1) { mul64(p, base, &hi, &lo); if (hi) { ok = 0; break; } p = lo; }
            k >>= 1;
            if (k) { mul64(base, base, &hi, &lo); if (hi) { ok = 0; break; } base = lo; }
        }
        if (ok) {
            long long te = (long long)t * n;
            if (te > 5000) te = 5000;
            if (te < -5000) te = -5000;
            lz = clz64(p);
            if (!(by >> 63)) {
                u64 sig = p << lz;
                return round_pack(sign, 1023 + 63 - lz + (int)te, (sig >> 1) | (sig & 1));
            }
            if (p == 1) return round_pack(sign, 1023 - (int)te, 1ull << 62);
            /* 1 / p: never exact for an odd p > 1 */
            {
                u64 q = div128(1ull << 63, 0, p << lz);
                return round_pack(sign, 1023 + lz - 64 - (int)te, (q >> 1) | 1);
            }
        }
    }
    return pow_slow(sign, m, ex, by);
}
