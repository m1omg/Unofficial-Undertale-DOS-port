/* Floating point without a math co-processor: the IEEE-754 double (and float) operations the
 * compiler calls for when it is told not to use the 387 (-mno-80387).  DJGPP's libgcc has none
 * of them.
 *
 * Results are those of an x86-64 PC doing the same arithmetic with SSE2: correctly rounded,
 * round to nearest even, gradual underflow, quiet NaNs (0xFFF8000000000000 for an invalid
 * operation), out-of-range conversions to integer give 0x80000000 / 0x8000000000000000.
 * No exception flags, no other rounding modes.
 *
 * This file is the plain C version of everything.  softfp_386.S does the operations that matter
 * for speed (with -DSOFTFP_ASM they are left out here, or kept under other names for the cases
 * the assembly passes on).  tests/nofpu/sfhash.c compares both versions, bit for bit, with the
 * arithmetic of the host (build_sf.sh) and runs as a DOS program too (dos_hash.sh).
 *
 * Written for this project; no third-party code. */
#include <stdint.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t i32;
typedef int64_t i64;

/* SFN(name): the name a routine is built under (the test harness builds them as sfc_...) */
#ifndef SFN
#define SFN(n) n
#endif

/* With softfp_386.S: add, multiply and divide are there for the ordinary cases and come here
 * (under these names) for the rest; subtract, the comparisons and double <-> int are there
 * completely. */
#ifdef SOFTFP_ASM
#define ADDDF3 __sfc_adddf3
#define MULDF3 __sfc_muldf3
#define DIVDF3 __sfc_divdf3
double SFN(__adddf3)(double, double);
double SFN(__subdf3)(double, double);
double SFN(__muldf3)(double, double);
double SFN(__divdf3)(double, double);
int SFN(__eqdf2)(double, double);
int SFN(__nedf2)(double, double);
int SFN(__ltdf2)(double, double);
int SFN(__ledf2)(double, double);
int SFN(__gtdf2)(double, double);
int SFN(__gedf2)(double, double);
int SFN(__unorddf2)(double, double);
i32 SFN(__fixdfsi)(double);
double SFN(__floatsidf)(i32);
double SFN(__floatunsidf)(u32);
#else
#define ADDDF3 SFN(__adddf3)
#define MULDF3 SFN(__muldf3)
#define DIVDF3 SFN(__divdf3)
#endif

typedef union { double d; u64 u; } DU;
typedef union { float f; u32 u; } FU;

#define SIGN64 0x8000000000000000ull
#define INF64  0x7FF0000000000000ull
#define QNAN64 0xFFF8000000000000ull
#define MANT64 0x000FFFFFFFFFFFFFull
#define IMPL64 0x0010000000000000ull
#define QBIT64 0x0008000000000000ull

static inline u64 dbits(double d) { DU x; x.d = d; return x.u; }
static inline double dmake(u64 u) { DU x; x.u = u; return x.d; }
static inline u32 fbits(float f) { FU x; x.f = f; return x.u; }
static inline float fmake(u32 u) { FU x; x.u = u; return x.f; }
static inline int clz32(u32 x) { return __builtin_clz(x); }
static inline int clz64(u64 x) { u32 h = (u32)(x >> 32); return h ? clz32(h) : 32 + clz32((u32)x); }
static inline int is_nan64(u64 a) { return (a << 1) > (INF64 << 1); }

/* x >> n, with the bits shifted out collected in bit 0 */
static inline u64 shr_sticky(u64 x, int n) {
    if (n == 0) return x;
    if (n >= 64) return x != 0;
    return (x >> n) | ((x << (64 - n)) != 0);
}

/* sig: the leading bit at bit 62 for exponent field e (lower when the result is subnormal),
 * ten rounding bits at the bottom */
static double round_pack(u64 sign, int e, u64 sig) {
    u32 rb;
    u64 m, r;
    if (e >= 0x7FF) return dmake(sign | INF64);
    if (e <= 0) {
        sig = shr_sticky(sig, 1 - e);
        e = 1;
    }
    rb = (u32)sig & 0x3FF;
    m = sig >> 10;
    /* the implicit bit, when there is one, adds 1 to the exponent field; a carry out of the
     * mantissa on rounding up does the same */
    r = ((u64)(e - 1) << 52) + m;
    if (rb > 0x200 || (rb == 0x200 && (m & 1))) r++;
    return dmake(sign | r);
}

/* a + b for two numbers of the same sign */
static double add_mag(u64 a, u64 b) {
    u64 sign = a & SIGN64, ma = a & MANT64, mb = b & MANT64, sum;
    int ea = (int)(a >> 52) & 0x7FF, eb = (int)(b >> 52) & 0x7FF;
    if (ea == 0x7FF) {
        if (ma) return dmake(a | QBIT64);
        if (eb == 0x7FF && mb) return dmake(b | QBIT64);
        return dmake(a);
    }
    if (eb == 0x7FF) return dmake(mb ? b | QBIT64 : b);
    if (ea) ma |= IMPL64; else ea = 1;
    if (eb) mb |= IMPL64; else eb = 1;
    ma <<= 10;
    mb <<= 10;
    if (ea < eb) { u64 t = ma; int te = ea; ma = mb; mb = t; ea = eb; eb = te; }
    mb = shr_sticky(mb, ea - eb);
    sum = ma + mb;
    if (sum >> 63) { sum = (sum >> 1) | (sum & 1); ea++; }
    return round_pack(sign, ea, sum);
}
/* a - b for two numbers of the same sign */
static double sub_mag(u64 a, u64 b) {
    u64 sign = a & SIGN64, ma = a & MANT64, mb = b & MANT64, diff;
    int ea = (int)(a >> 52) & 0x7FF, eb = (int)(b >> 52) & 0x7FF, n;
    if (ea == 0x7FF) {
        if (ma) return dmake(a | QBIT64);
        if (eb == 0x7FF) return dmake(mb ? b | QBIT64 : QNAN64);
        return dmake(a);
    }
    if (eb == 0x7FF) return dmake(mb ? b | QBIT64 : b ^ SIGN64);
    if (ea) ma |= IMPL64; else ea = 1;
    if (eb) mb |= IMPL64; else eb = 1;
    ma <<= 10;
    mb <<= 10;
    if (ea < eb || (ea == eb && ma < mb)) {
        u64 t = ma; int te = ea;
        ma = mb; mb = t; ea = eb; eb = te;
        sign ^= SIGN64;
    } else if (ea == eb && ma == mb) return dmake(0);
    mb = shr_sticky(mb, ea - eb);
    diff = ma - mb;
    n = clz64(diff) - 1;
    if (n > ea - 1) n = ea - 1;
    if (n > 0) { diff <<= n; ea -= n; }
    return round_pack(sign, ea, diff);
}
double ADDDF3(double x, double y) {
    u64 a = dbits(x), b = dbits(y);
    return ((a ^ b) >> 63) ? sub_mag(a, b ^ SIGN64) : add_mag(a, b);
}
#ifndef SOFTFP_ASM
double SFN(__subdf3)(double x, double y) {
    u64 a = dbits(x), b = dbits(y);
    return ((a ^ b) >> 63) ? add_mag(a, b ^ SIGN64) : sub_mag(a, b);
}
#endif

static inline void mul64(u64 a, u64 b, u64 *hi, u64 *lo) {
    u32 a0 = (u32)a, a1 = (u32)(a >> 32), b0 = (u32)b, b1 = (u32)(b >> 32);
    u64 p00 = (u64)a0 * b0, p01 = (u64)a0 * b1, p10 = (u64)a1 * b0, p11 = (u64)a1 * b1;
    u64 mid = (p00 >> 32) + (u32)p01 + (u32)p10;
    *lo = (mid << 32) | (u32)p00;
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}
double MULDF3(double x, double y) {
    u64 a = dbits(x), b = dbits(y), sign = (a ^ b) & SIGN64, ma = a & MANT64, mb = b & MANT64, hi, lo;
    int ea = (int)(a >> 52) & 0x7FF, eb = (int)(b >> 52) & 0x7FF, e;
    if (ea == 0x7FF) {
        if (ma) return dmake(a | QBIT64);
        if (eb == 0x7FF && mb) return dmake(b | QBIT64);
        if (!(b << 1)) return dmake(QNAN64);
        return dmake(sign | INF64);
    }
    if (eb == 0x7FF) {
        if (mb) return dmake(b | QBIT64);
        if (!(a << 1)) return dmake(QNAN64);
        return dmake(sign | INF64);
    }
    if (ea) ma |= IMPL64;
    else {
        int sh;
        if (!ma) return dmake(sign);
        sh = clz64(ma) - 11;
        ma <<= sh;
        ea = 1 - sh;
    }
    if (eb) mb |= IMPL64;
    else {
        int sh;
        if (!mb) return dmake(sign);
        sh = clz64(mb) - 11;
        mb <<= sh;
        eb = 1 - sh;
    }
    mul64(ma << 10, mb << 11, &hi, &lo);
    if (lo) hi |= 1;
    e = ea + eb - 1022;
    if (!(hi >> 62)) { hi <<= 1; e--; }
    return round_pack(sign, e, hi);
}
double DIVDF3(double x, double y) {
    u64 a = dbits(x), b = dbits(y), sign = (a ^ b) & SIGN64, ma = a & MANT64, mb = b & MANT64, q;
    int ea = (int)(a >> 52) & 0x7FF, eb = (int)(b >> 52) & 0x7FF, e, i;
    if (ea == 0x7FF) {
        if (ma) return dmake(a | QBIT64);
        if (eb == 0x7FF) return dmake(mb ? b | QBIT64 : QNAN64);
        return dmake(sign | INF64);
    }
    if (eb == 0x7FF) return dmake(mb ? b | QBIT64 : sign);
    if (eb) mb |= IMPL64;
    else {
        int sh;
        if (!mb) return dmake((a << 1) ? sign | INF64 : QNAN64);
        sh = clz64(mb) - 11;
        mb <<= sh;
        eb = 1 - sh;
    }
    if (ea) ma |= IMPL64;
    else {
        int sh;
        if (!ma) return dmake(sign);
        sh = clz64(ma) - 11;
        ma <<= sh;
        ea = 1 - sh;
    }
    e = ea - eb + 1023;
    if (ma < mb) { ma <<= 1; e--; }
    /* 63 quotient bits (the first is 1) and the rest of the division as a sticky bit */
    q = 0;
    for (i = 0; i < 63; i++) {
        q <<= 1;
        if (ma >= mb) { ma -= mb; q |= 1; }
        ma <<= 1;
    }
    if (ma) q |= 1;
    return round_pack(sign, e, q);
}

#ifndef SOFTFP_ASM
/* -1, 0, 1, or unord when one of them is a NaN */
static inline int cmp_core(u64 a, u64 b, int unord) {
    if (is_nan64(a) || is_nan64(b)) return unord;
    if (!((a | b) << 1)) return 0;
    if ((a ^ b) >> 63) return (a >> 63) ? -1 : 1;
    if (a == b) return 0;
    return ((a < b) != (int)(a >> 63)) ? -1 : 1;
}
int SFN(__eqdf2)(double x, double y) { return cmp_core(dbits(x), dbits(y), 1); }
int SFN(__nedf2)(double x, double y) { return cmp_core(dbits(x), dbits(y), 1); }
int SFN(__ltdf2)(double x, double y) { return cmp_core(dbits(x), dbits(y), 1); }
int SFN(__ledf2)(double x, double y) { return cmp_core(dbits(x), dbits(y), 1); }
int SFN(__gtdf2)(double x, double y) { return cmp_core(dbits(x), dbits(y), -1); }
int SFN(__gedf2)(double x, double y) { return cmp_core(dbits(x), dbits(y), -1); }
int SFN(__unorddf2)(double x, double y) { return is_nan64(dbits(x)) || is_nan64(dbits(y)); }

i32 SFN(__fixdfsi)(double x) {
    u64 a = dbits(x);
    int e = ((int)(a >> 52) & 0x7FF) - 1023;
    u32 r;
    if (e < 0) return 0;
    if (e >= 31) return (i32)0x80000000u;
    r = (u32)(((a & MANT64) | IMPL64) >> (52 - e));
    return (a >> 63) ? -(i32)r : (i32)r;
}
double SFN(__floatsidf)(i32 n) {
    u64 sign = n < 0 ? SIGN64 : 0;
    u32 m = n < 0 ? 0u - (u32)n : (u32)n;
    int lz;
    if (!m) return dmake(0);
    lz = clz32(m);
    return dmake(sign | ((u64)(1023 + 31 - lz) << 52) | ((((u64)m << lz) << 21) & MANT64));
}
double SFN(__floatunsidf)(u32 m) {
    int lz;
    if (!m) return dmake(0);
    lz = clz32(m);
    return dmake(((u64)(1023 + 31 - lz) << 52) | ((((u64)m << lz) << 21) & MANT64));
}
#endif /* !SOFTFP_ASM */

double SFN(__negdf2)(double x) { return dmake(dbits(x) ^ SIGN64); }
int SFN(__cmpdf2)(double x, double y) {
    u64 a = dbits(x), b = dbits(y);
    if (is_nan64(a) || is_nan64(b)) return 1;
    if (!((a | b) << 1)) return 0;
    if ((a ^ b) >> 63) return (a >> 63) ? -1 : 1;
    if (a == b) return 0;
    return ((a < b) != (int)(a >> 63)) ? -1 : 1;
}

i64 SFN(__fixdfdi)(double x) {
    u64 a = dbits(x), m;
    int e = ((int)(a >> 52) & 0x7FF) - 1023;
    if (e < 0) return 0;
    if (e >= 63) return (i64)SIGN64;
    m = (a & MANT64) | IMPL64;
    m = e <= 52 ? m >> (52 - e) : m << (e - 52);
    return (a >> 63) ? -(i64)m : (i64)m;
}
/* double to unsigned as an x86-64 compiler does it: through the signed 64-bit conversion */
u32 SFN(__fixunsdfsi)(double x) { return (u32)SFN(__fixdfdi)(x); }
u64 SFN(__fixunsdfdi)(double x) {
    u64 a = dbits(x);
    int e = ((int)(a >> 52) & 0x7FF) - 1023;
    if (!(a >> 63) && e >= 63 && !is_nan64(a))
        return e == 63 ? ((a & MANT64) | IMPL64) << 11 : 0;
    return (u64)SFN(__fixdfdi)(x);
}
static double from_u64(u64 sign, u64 n) {
    int lz;
    if (!n) return dmake(0);
    lz = clz64(n);
    if (lz == 0) return round_pack(sign, 1023 + 63, (n >> 1) | (n & 1));
    return round_pack(sign, 1023 + 63 - lz, n << (lz - 1));
}
double SFN(__floatdidf)(i64 n) { return n < 0 ? from_u64(SIGN64, 0 - (u64)n) : from_u64(0, (u64)n); }
double SFN(__floatundidf)(u64 n) { return from_u64(0, n); }

/* ------------------------------------------------------------------ float */
double SFN(__extendsfdf2)(float x) {
    u32 f = fbits(x), m = f & 0x7FFFFF;
    u64 sign = (u64)(f >> 31) << 63;
    int e = (f >> 23) & 0xFF;
    if (e == 0xFF) return dmake(sign | INF64 | (m ? QBIT64 | ((u64)m << 29) : 0));
    if (!e) {
        int sh;
        if (!m) return dmake(sign);
        sh = clz32(m) - 8;
        m = (m << sh) & 0x7FFFFF;
        e = 1 - sh;
    }
    return dmake(sign | ((u64)(e + 1023 - 127) << 52) | ((u64)m << 29));
}
float SFN(__truncdfsf2)(double x) {
    u64 a = dbits(x), ma = a & MANT64;
    u32 sign = (u32)(a >> 63) << 31, sig, rb, r;
    int e = (int)(a >> 52) & 0x7FF;
    if (e == 0x7FF) return fmake(sign | 0x7F800000u | (ma ? 0x400000u | (u32)(ma >> 29) : 0));
    if (!e && !ma) return fmake(sign);
    /* the leading bit at bit 30, seven rounding bits at the bottom */
    sig = (u32)(ma >> 22) | ((ma & 0x3FFFFF) != 0);
    if (e) sig |= 0x40000000u;
    e = e - 1023 + 127;
    if (e >= 0xFF) return fmake(sign | 0x7F800000u);
    if (e <= 0) {
        int n = 1 - e;
        sig = n >= 32 ? (sig != 0) : (sig >> n) | ((sig << (32 - n)) != 0);
        e = 1;
    }
    rb = sig & 0x7F;
    sig >>= 7;
    r = ((u32)(e - 1) << 23) + sig;
    if (rb > 0x40 || (rb == 0x40 && (sig & 1))) r++;
    return fmake(sign | r);
}
/* float arithmetic through double: one operation of two floats, done in double and rounded to
 * float, is the correctly rounded float result (53 >= 2 * 24 + 2 bits) */
float SFN(__addsf3)(float x, float y) { return SFN(__truncdfsf2)(SFN(__adddf3)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y))); }
float SFN(__subsf3)(float x, float y) { return SFN(__truncdfsf2)(SFN(__subdf3)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y))); }
float SFN(__mulsf3)(float x, float y) { return SFN(__truncdfsf2)(SFN(__muldf3)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y))); }
float SFN(__divsf3)(float x, float y) { return SFN(__truncdfsf2)(SFN(__divdf3)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y))); }
float SFN(__negsf2)(float x) { return fmake(fbits(x) ^ 0x80000000u); }
int SFN(__eqsf2)(float x, float y) { return SFN(__eqdf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
int SFN(__nesf2)(float x, float y) { return SFN(__nedf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
int SFN(__ltsf2)(float x, float y) { return SFN(__ltdf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
int SFN(__lesf2)(float x, float y) { return SFN(__ledf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
int SFN(__gtsf2)(float x, float y) { return SFN(__gtdf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
int SFN(__gesf2)(float x, float y) { return SFN(__gedf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
int SFN(__unordsf2)(float x, float y) { return SFN(__unorddf2)(SFN(__extendsfdf2)(x), SFN(__extendsfdf2)(y)); }
i32 SFN(__fixsfsi)(float x) { return SFN(__fixdfsi)(SFN(__extendsfdf2)(x)); }
u32 SFN(__fixunssfsi)(float x) { return SFN(__fixunsdfsi)(SFN(__extendsfdf2)(x)); }
i64 SFN(__fixsfdi)(float x) { return SFN(__fixdfdi)(SFN(__extendsfdf2)(x)); }
u64 SFN(__fixunssfdi)(float x) { return SFN(__fixunsdfdi)(SFN(__extendsfdf2)(x)); }
/* integer to float: a 32-bit integer is exact in double, so one rounding; 64-bit integers
 * are rounded straight to 24 bits */
float SFN(__floatsisf)(i32 n) { return SFN(__truncdfsf2)(SFN(__floatsidf)(n)); }
float SFN(__floatunsisf)(u32 n) { return SFN(__truncdfsf2)(SFN(__floatunsidf)(n)); }
static float f_from_u64(u32 sign, u64 n) {
    int lz, e;
    u32 sig, rb, r;
    if (!n) return fmake(0);
    lz = clz64(n);
    n <<= lz;                                   /* leading bit at 63 */
    sig = (u32)(n >> 33) | ((n << 31) != 0);    /* leading bit at 30, sticky at the bottom */
    e = 127 + 63 - lz;
    rb = sig & 0x7F;
    sig >>= 7;
    r = ((u32)(e - 1) << 23) + sig;
    if (rb > 0x40 || (rb == 0x40 && (sig & 1))) r++;
    return fmake(sign | r);
}
float SFN(__floatdisf)(i64 n) { return n < 0 ? f_from_u64(0x80000000u, 0 - (u64)n) : f_from_u64(0, (u64)n); }
float SFN(__floatundisf)(u64 n) { return f_from_u64(0, n); }
