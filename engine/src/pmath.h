/* pmath.h: the math library of the builds that must agree bit for bit (pmath.c).
 * Integer code only: the same results with a 387, with SSE and with softfp.c. */
#ifndef PMATH_H
#define PMATH_H
#include <stdint.h>
#include <string.h>

double pm_floor(double x);
double pm_ceil(double x);
double pm_trunc(double x);
double pm_fmod(double x, double y);
double pm_sqrt(double x);
double pm_sin(double x);
double pm_cos(double x);
double pm_tan(double x);
double pm_atan2(double y, double x);
double pm_pow(double x, double y);
static inline double pm_fabs(double x) {
    uint64_t u;
    memcpy(&u, &x, 8);
    u &= 0x7FFFFFFFFFFFFFFFull;
    memcpy(&x, &u, 8);
    return x;
}
#endif
