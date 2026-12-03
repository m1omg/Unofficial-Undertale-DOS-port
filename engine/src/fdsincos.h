/* fdsincos.h: sin and cos of one argument from one argument reduction, for the x87 DOS program
 * (natives.c, the last Flowey fight's glove soul: lengthdir_x and lengthdir_y of the same angle, about 170 a frame).
 *
 * DJGPP's libm sin and cos are fdlibm 5.3 (s_sin.c, s_cos.c, e_rem_pio2.c, k_sin.c, k_cos.c).  On the 386DX-40
 * with a 387 a call costs about 75 us, 43 of them in the argument reduction.  fd_sincos does what the two calls
 * do, the reduction once: every step is the same double operation in the same order as in fdlibm (the constants
 * are the library's, read from its object files), so with the 387 at double precision (main.c: PC_53) the results
 * are the library's bit for bit.  Arguments beyond the medium range (|x| > 2^19 pi/2), infinities and NaN go to
 * the library.  Elsewhere it is the two library calls, sin first (UTNOFPU.EXE and ut_sdl_pm: pmath's pm_sin and
 * pm_cos; the live tree's pmath.c keeps the reduction of the sin for the cos of the same angle). */
#ifndef FDSINCOS_H
#define FDSINCOS_H
#include <math.h>
#include <stdint.h>
#include <string.h>

#if defined(__DJGPP__) && !defined(UT_NOFPU) && !defined(UT_PORTABLE)
static inline int32_t fd_hi(double x) { int32_t h; memcpy(&h, (const char *)&x + 4, 4); return h; }
static inline double fd_mk(int32_t hi, uint32_t lo) { double d; memcpy(&d, &lo, 4); memcpy((char *)&d + 4, &hi, 4); return d; }

static const double
    fd_half = 5.00000000000000000000e-01,
    fd_one = 1.00000000000000000000e+00,
    fd_invpio2 = 6.36619772367581382433e-01,   /* 0x3FE45F30 6DC9C883 */
    fd_pio2_1 = 1.57079632673412561417e+00,    /* 0x3FF921FB 54400000 */
    fd_pio2_1t = 6.07710050650619224932e-11,   /* 0x3DD0B461 1A626331 */
    fd_pio2_2 = 6.07710050630396597660e-11,    /* 0x3DD0B461 1A600000 */
    fd_pio2_2t = 2.02226624879595063154e-21,   /* 0x3BA3198A 2E037073 */
    fd_pio2_3 = 2.02226624871116645580e-21,    /* 0x3BA3198A 2E000000 */
    fd_pio2_3t = 8.47842766036889956997e-32,   /* 0x397B839A 252049C1 */
    fd_S1 = -1.66666666666666324348e-01,       /* 0xBFC55555 55555549 */
    fd_S2 = 8.33333333332248946124e-03,        /* 0x3F811111 1110F8A6 */
    fd_S3 = -1.98412698298579493134e-04,       /* 0xBF2A01A0 19C161D5 */
    fd_S4 = 2.75573137070700676789e-06,        /* 0x3EC71DE3 57B1FE7D */
    fd_S5 = -2.50507602534068634195e-08,       /* 0xBE5AE5E6 8A2B9CEB */
    fd_S6 = 1.58969099521155010221e-10,        /* 0x3DE5D93A 5ACFD57C */
    fd_C1 = 4.16666666666666019037e-02,        /* 0x3FA55555 5555554C */
    fd_C2 = -1.38888888888741095749e-03,       /* 0xBF56C16C 16C15177 */
    fd_C3 = 2.48015872894767294178e-05,        /* 0x3EFA01A0 19CB1590 */
    fd_C4 = -2.75573143513906633035e-07,       /* 0xBE927E4F 809C52AD */
    fd_C5 = 2.08757232129817482790e-09,        /* 0x3E21EE9E BDB4B1C4 */
    fd_C6 = -1.13596475577881948265e-11;       /* 0xBDA8FAE9 BE8838D4 */
static const int32_t fd_npio2_hw[32] = {
    0x3FF921FB, 0x400921FB, 0x4012D97C, 0x401921FB, 0x401F6A7A, 0x4022D97C, 0x4025FDBB, 0x402921FB,
    0x402C463A, 0x402F6A7A, 0x4031475C, 0x4032D97C, 0x40346B9C, 0x4035FDBB, 0x40378FDB, 0x403921FB,
    0x403AB41B, 0x403C463A, 0x403DD85A, 0x403F6A7A, 0x40407E4C, 0x4041475C, 0x4042106C, 0x4042D97C,
    0x4043A28C, 0x40446B9C, 0x404534AC, 0x4045FDBB, 0x4046C6CB, 0x40478FDB, 0x404858EB, 0x404921FB };

/* k_sin.c (for |x| < 2^-27, (int)x == 0 always holds: x) */
static inline double fd_ksin(double x, double y, int iy) {
    double z, r, v;
    if ((fd_hi(x) & 0x7fffffff) < 0x3e400000) return x;
    z = x * x;
    v = z * x;
    r = fd_S2 + z * (fd_S3 + z * (fd_S4 + z * (fd_S5 + z * fd_S6)));
    if (iy == 0) return x + v * (fd_S1 + z * r);
    return x - ((z * (fd_half * y - v * r) - y) - v * fd_S1);
}
/* k_cos.c */
static inline double fd_kcos(double x, double y) {
    double a, hz, z, r, qx;
    int32_t ix = fd_hi(x) & 0x7fffffff;
    if (ix < 0x3e400000) return fd_one;
    z = x * x;
    r = z * (fd_C1 + z * (fd_C2 + z * (fd_C3 + z * (fd_C4 + z * (fd_C5 + z * fd_C6)))));
    if (ix < 0x3FD33333) return fd_one - (0.5 * z - (z * r - x * y));
    qx = ix > 0x3fe90000 ? 0.28125 : fd_mk(ix - 0x00200000, 0);
    hz = 0.5 * z - qx;
    a = fd_one - qx;
    return a - (hz - (z * r - x * y));
}
/* e_rem_pio2.c for pi/4 < |x| <= 2^19 pi/2: n, and x - n pi/2 as y0 + y1 */
static inline int fd_rem_pio2(double x, int32_t hx, double *y0p, double *y1p) {
    double z, w, t, r, fn, y0, y1;
    int32_t ix = hx & 0x7fffffff;
    int n, i, j;
    if (ix < 0x4002d97c) {                   /* |x| < 3pi/4: n = +-1 */
        if (hx > 0) {
            z = x - fd_pio2_1;
            if (ix != 0x3ff921fb) { y0 = z - fd_pio2_1t; y1 = (z - y0) - fd_pio2_1t; }
            else { z -= fd_pio2_2; y0 = z - fd_pio2_2t; y1 = (z - y0) - fd_pio2_2t; }
            *y0p = y0; *y1p = y1;
            return 1;
        }
        z = x + fd_pio2_1;
        if (ix != 0x3ff921fb) { y0 = z + fd_pio2_1t; y1 = (z - y0) + fd_pio2_1t; }
        else { z += fd_pio2_2; y0 = z + fd_pio2_2t; y1 = (z - y0) + fd_pio2_2t; }
        *y0p = y0; *y1p = y1;
        return -1;
    }
    t = fabs(x);
    n = (int)(t * fd_invpio2 + fd_half);
    fn = (double)n;
    r = t - fn * fd_pio2_1;
    w = fn * fd_pio2_1t;
    if (n < 32 && ix != fd_npio2_hw[n - 1]) y0 = r - w;
    else {
        j = ix >> 20;
        y0 = r - w;
        i = j - ((fd_hi(y0) >> 20) & 0x7ff);
        if (i > 16) {
            t = r; w = fn * fd_pio2_2; r = t - w; w = fn * fd_pio2_2t - ((t - r) - w); y0 = r - w;
            i = j - ((fd_hi(y0) >> 20) & 0x7ff);
            if (i > 49) { t = r; w = fn * fd_pio2_3; r = t - w; w = fn * fd_pio2_3t - ((t - r) - w); y0 = r - w; }
        }
    }
    y1 = (r - y0) - w;
    if (hx < 0) { *y0p = -y0; *y1p = -y1; return -n; }
    *y0p = y0; *y1p = y1;
    return n;
}
/* s_sin.c and s_cos.c with the reduction shared */
static inline void fd_sincos(double x, double *s, double *c) {
    double y0, y1;
    int32_t hx = fd_hi(x), ix = hx & 0x7fffffff;
    if (ix <= 0x3fe921fb) { *s = fd_ksin(x, 0.0, 0); *c = fd_kcos(x, 0.0); return; }
    if (ix > 0x413921fb) { *s = sin(x); *c = cos(x); return; }
    switch (fd_rem_pio2(x, hx, &y0, &y1) & 3) {
    case 0: *s = fd_ksin(y0, y1, 1); *c = fd_kcos(y0, y1); break;
    case 1: *s = fd_kcos(y0, y1); *c = -fd_ksin(y0, y1, 1); break;
    case 2: *s = -fd_ksin(y0, y1, 1); *c = -fd_kcos(y0, y1); break;
    default: *s = -fd_kcos(y0, y1); *c = fd_ksin(y0, y1, 1); break;
    }
}
#else
static inline void fd_sincos(double x, double *s, double *c) { *s = sin(x); *c = cos(x); }
#endif
#endif
