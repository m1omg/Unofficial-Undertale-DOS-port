/* maskaff.h: which pixel of its mask sprite does a rotated or scaled instance show at a room
 * pixel?  The double code (mask_uv, below) answers with about 15 double operations a pixel; in
 * a precise collision it is asked for every pixel of the overlap of two boxes, which without a
 * co-processor is 15 library calls a pixel.
 *
 * u and v are affine in the pixel, so MaskAff steps them in 2^-48 fixed point from the values
 * the double code gives at the first pixel, and takes floor(u), floor(v) from the stepped value
 * whenever that is safely away from a whole number.  The bound that makes this exact:
 *
 *   With D = |pixel - position| <= 2^12, |scale| >= 2^-4 and |u| < 2^15, the double code's u
 *   differs from the real value U of its expression by less than
 *       E = 2^-53 * (8.2 * D / |scale| + |u|) < 2^-33.9
 *   (five rounded operations: the subtraction, two products and their difference - 6.1 eps D
 *   in all -, the division, the sum).  The stepped value starts at the double code's own u of
 *   the first pixel (off by E from U there, and by 2^-48 from its conversion) and adds the
 *   double quotients cos/scale, sin/scale (relative error 2^-53, conversion error 2^-48) at most
 *   1024 times: 2^-37.4.  So stepped value and double result differ by less than
 *   2 E + 2^-37.4 + 2^-48 < 2^-32.8, and a stepped value that is at least 2^-28 away from every
 *   whole number has the same floor as the double result.  A pixel closer than that is
 *   computed by the double code, as before.
 *
 * tests/nofpu/afftest.c checks it against the double code on random instances; the self-check
 * build (make sdl-check) compares every pixel of every collision in the tours. */
#ifndef MASKAFF_H
#define MASKAFF_H
#include <math.h>
#include "fixed.h"

/* cos and sin of the angle (degrees): a precise collision asks for every pixel of the overlap
 * with the same angle.  The game passes the memo of its sin/cos builtins (bi_core.c gm_trig: the
 * same values) as MASKAFF_TRIG; a test program of this file alone gets the plain functions. */
#ifdef MASKAFF_TRIG
double MASKAFF_TRIG(int fn, double x);
#endif
static inline void mask_cs(double ang, double *ca, double *sa) {
    double a = ang * M_PI / 180.0;
#ifdef MASKAFF_TRIG
    *ca = MASKAFF_TRIG(1, a);
    *sa = MASKAFF_TRIG(0, a);
#else
    *ca = cos(a);
    *sa = sin(a);
#endif
}
/* the double code: (u, v) of the room point (px, py) in the sprite of an instance at (X, Y) */
static inline void mask_uv(double X, double Y, double ang, double xs, double ys, int ox, int oy,
                           double px, double py, double *u, double *v) {
    px -= X;
    py -= Y;
    if (ang != 0) {
        double ca, sa;
        mask_cs(ang, &ca, &sa);
        double qx = px * ca - py * sa;
        double qy = px * sa + py * ca;
        px = qx;
        py = qy;
    }
    *u = px / xs + ox;
    *v = py / ys + oy;
}

typedef struct MaskAff {
    int ok;
    int64_t ru, rv;         /* u, v at the first pixel of the current row, in 2^-48 */
    int64_t au, av;         /* their change per column */
    int64_t bu, bv;         /* and per row */
} MaskAff;

/* d * 2^48 cut off toward zero, for |d| < 2^14; 0 for larger, infinite, NaN */
static inline int dfix48(double d, int64_t *out) {
    uint64_t b = dbits(d), m;
    int e = (int)((b >> 52) & 0x7FF), sh;
    int64_t r;
    if (e >= 1023 + 14) return 0;
    sh = e - 1027;                                  /* d * 2^48 = m * 2^sh with the 53-bit m */
    if (sh < -53) { *out = 0; return 1; }           /* below one unit (0 and subnormal too) */
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);
    r = sh >= 0 ? (int64_t)(m << sh) : (int64_t)(m >> -sh);
    *out = (b >> 63) ? -r : r;
    return 1;
}
/* 2^-4 <= |d| < 2^20 */
static inline int aff_scale_ok(double d) {
    int e = (int)((dbits(d) >> 52) & 0x7FF);
    return e >= 1023 - 4 && e < 1023 + 20;
}
static inline int aff_finite(double d) { return ((dbits(d) >> 52) & 0x7FF) != 0x7FF; }

/* MaskAff for the pixel centres of columns l..r, rows t..b; ix, iy: floor of the position.
 * g->ok = 0 when the values are outside the bound above. */
static inline void mask_aff_setup(MaskAff *g, double X, double Y, int ix, int iy, double ang, double xs, double ys,
                                  int ox, int oy, int l, int t, int r, int b) {
    double u, v, au, av, bu, bv;
    const int64_t lim = (int64_t)1 << 61;           /* 2^13 */
    g->ok = 0;
    g->ru = g->rv = g->au = g->av = g->bu = g->bv = 0;
    if (r - l > 512 || b - t > 512) return;
    if (l - ix < -2048 || r - ix > 2048 || t - iy < -2048 || b - iy > 2048) return;
    if (ox <= -4096 || ox >= 4096 || oy <= -4096 || oy >= 4096) return;
    if (!aff_scale_ok(xs) || !aff_scale_ok(ys) || !aff_finite(ang)) return;
    if (ang != 0) {
        double ca, sa;
        mask_cs(ang, &ca, &sa);
        au = ca / xs;
        bu = -sa / xs;
        av = sa / ys;
        bv = ca / ys;
    } else {
        au = 1.0 / xs;
        bu = 0.0;
        av = 0.0;
        bv = 1.0 / ys;
    }
    mask_uv(X, Y, ang, xs, ys, ox, oy, l + 0.5, t + 0.5, &u, &v);
    if (!dfix48(u, &g->ru) || !dfix48(v, &g->rv) || !dfix48(au, &g->au) || !dfix48(av, &g->av) ||
        !dfix48(bu, &g->bu) || !dfix48(bv, &g->bv))
        return;
    if (g->ru <= -lim || g->ru >= lim || g->rv <= -lim || g->rv >= lim) return;
    g->ok = 1;
}
/* floor(U / 2^48), unless U is within 2^-28 of a whole number (then 0 is returned).
 * (AFF_GUARD: the 2^-28 as a number of 2^-48 bits; afftest is also run with smaller ones, to see
 * that mismatches only begin far below it.) */
#ifndef AFF_GUARD
#define AFF_GUARD 20
#endif
static inline int aff_floor(int64_t U, int *out) {
    uint64_t w = (uint64_t)U + (1u << AFF_GUARD);
    if (!((w >> (AFF_GUARD + 1)) & ((1ull << (47 - AFF_GUARD)) - 1))) return 0;      /* bits GUARD+1 .. 47 */
    *out = (int)(U >> 48);
    return 1;
}
#endif
