/* vmnum.h: the VM's comparison of two numbers (vm.c), shared with the events done in C (natives.c): GameMaker's
 * comparison with its tolerance, decided from the bits where the outcome is certain. */
#ifndef VMNUM_H
#define VMNUM_H
#include "gm.h"

#define D_ONE_HI 0x3FF00000u
#define D_HALF_HI 0x3FE00000u
#define D_INF_HI 0x7FF00000u

/* key of the high word: grows with the number (for anything that is not a NaN) */
static inline int32_t hkey(uint32_t hi) { return (int32_t)(hi ^ (uint32_t)(((int32_t)hi >> 31) & 0x7FFFFFFF)); }
#define KEY_NEG_INF ((int32_t)0x800FFFFF)

/* Comparison with the tolerance GameMaker uses: -1, 0 (within 1e-5), 1.  A NaN compares as 1. */
static inline int cmp3_bits(double d) {
    uint32_t hi = DBL_HI(&d), m = hi & 0x7FFFFFFF;
    /* fabs(d) < 0.00001 ? 0 : (d < 0 ? -1 : 1), read off the bits of d (0.00001 is 3EE4F8B5 88E368F1) */
    if (m < 0x3EE4F8B5u || (m == 0x3EE4F8B5u && DBL_LO(&d) < 0x88E368F1u)) return 0;
    if (m > D_INF_HI || (m == D_INF_HI && DBL_LO(&d))) return 1;
    return (int32_t)hi < 0 ? -1 : 1;
}
static int cmp3_fpu(double a, double b) {
    double d = a - b;
    SELFCHECK(cmp3_bits(d) == (fabs(d) < 0.00001 ? 0 : (d < 0 ? -1 : 1)), "cmp3");
    return cmp3_bits(d);
}

/* Two numbers compared: identical bits are equal; high words 64 steps apart with one magnitude of 1 or more
 * are more than 3e-5 apart.  The cases the bits do not decide at once: two whole numbers that are close (large
 * counts, instance ids) are still compared as integers; the rest by their difference. */
static int cmp3_dslow(const double *a, const double *b) {
    int x, y;
    if (UT_FIXED_PATHS && bits_get_int(DBL_HI(a), DBL_LO(a), &x) && bits_get_int(DBL_HI(b), DBL_LO(b), &y)) {
        SELFCHECK((x < y ? -1 : x > y) == (fabs(*a - *b) < 0.00001 ? 0 : (*a - *b < 0 ? -1 : 1)), "cmp whole numbers");
        return x < y ? -1 : x > y;
    }
    return cmp3_fpu(*a, *b);
}
static inline __attribute__((always_inline)) int cmp3_d(const double *a, const double *b) {
    uint32_t ha = DBL_HI(a), hb = DBL_HI(b);
    uint32_t aa = ha & 0x7FFFFFFF, ab = hb & 0x7FFFFFFF;
    if (aa < D_INF_HI && ab < D_INF_HI) {
        if (ha == hb) {
            if (DBL_LO(a) == DBL_LO(b)) return 0;
        } else if (aa >= D_ONE_HI || ab >= D_ONE_HI) {
            int32_t ka = hkey(ha), kb = hkey(hb);
            if (ka > kb) { if ((uint32_t)ka - (uint32_t)kb >= 64) return 1; }
            else if ((uint32_t)kb - (uint32_t)ka >= 64) return -1;
        } else if (UT_FIXED_PATHS) {
            /* both below 1, one of them 0 (a fraction against zero): the difference is the
             * other one, or minus it */
            if (!(aa | DBL_LO(a))) {
                int c = -cmp3_bits(*b);
                SELFCHECK(c == (fabs(*a - *b) < 0.00001 ? 0 : (*a - *b < 0 ? -1 : 1)), "cmp with 0");
                return c;
            }
            if (!(ab | DBL_LO(b))) {
                SELFCHECK(cmp3_bits(*a) == (fabs(*a - *b) < 0.00001 ? 0 : (*a - *b < 0 ? -1 : 1)), "cmp with 0");
                return cmp3_bits(*a);
            }
        }
    }
    return cmp3_dslow(a, b);
}
/* the same for two values that hold numbers */
static inline __attribute__((always_inline)) int cmp3_real(const RValue *a, const RValue *b) { return cmp3_d(&a->r, &b->r); }

#endif
