/* Host-side regression test for the no-FPU square root. Run at the default
 * round-to-nearest setting, without -ffast-math. No game data required. */
#include "../src/pmath.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static uint64_t bits(double x) {
    uint64_t n;
    memcpy(&n, &x, sizeof n);
    return n;
}

static unsigned long cases;

static void check(uint64_t n) {
    double x, actual, expected;
    memcpy(&x, &n, sizeof x);
    actual = pm_sqrt(x);
    expected = sqrt(x);
    if (bits(actual) != bits(expected) && !(isnan(actual) && isnan(expected))) {
        fprintf(stderr, "sqrt(%a) returned %a, expected %a\n", x, actual, expected);
        exit(1);
    }
    cases++;
}

int main(void) {
    uint64_t state = UINT64_C(0x9fe187acdb751204);
    unsigned i;
    check(bits(0.0));
    check(bits(-0.0));
    check(bits(-1.0));
    check(bits(INFINITY));
    check(bits(-INFINITY));
    check(bits(NAN));
    /* Normalisation boundaries, including the subnormal range. */
    for (i = 0; i < 52; i++) {
        uint64_t x = UINT64_C(1) << i;
        check(x - 1);
        check(x);
        check(x + 1);
    }
    for (i = 1; i <= 2046; i++) {
        uint64_t x = (uint64_t)i << 52;
        check(x - 1);
        check(x);
        check(x + 1);
    }
    for (i = 0; i < 1000000; i++) {
        /* Either side of exact squares and throughout the binary64 range. */
        uint64_t x = bits((double)i * i);
        if (i) check(x - 1);
        check(x);
        check(x + 1);
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        check(state >> 1);
    }
    printf("%lu square roots matched\n", cases);
    return 0;
}
