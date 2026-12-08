/* copyrun.h: inline copy of a short pixel run.  The library memcpy costs a call, a frame and an
 * alignment loop (~25 instructions) per run, more than the copy itself for the 20-60 px opaque runs
 * that sprites and cached tile layers are drawn with; on a 386 that overhead was a third of a
 * Snowdin frame's sprite time. */
#ifndef COPYRUN_H
#define COPYRUN_H
#include <stdint.h>
#include <string.h>
static inline void copy_run(uint8_t *d, const uint8_t *s, int n) {
#if defined(__DJGPP__) || (defined(__i386__) && !defined(__x86_64__))
    int c;
    if (n >= 16) {
        c = (-(int)(uintptr_t)d) & 3;   /* align the destination: misaligned dwords cost two bus cycles */
        n -= c;
        __asm__ __volatile__("rep movsb" : "+S"(s), "+D"(d), "+c"(c) : : "memory");
        c = n >> 2;
        __asm__ __volatile__("rep movsl" : "+S"(s), "+D"(d), "+c"(c) : : "memory");
        n &= 3;
    }
    c = n;
    __asm__ __volatile__("rep movsb" : "+S"(s), "+D"(d), "+c"(c) : : "memory");
#else
    memcpy(d, s, (size_t)n);
#endif
}
/* the nonzero bytes of n columns (n <= 8 unrolled) of rows rows: a narrow piece of a layer with holes - the column a
 * sideways scroll uncovers - where finding its runs in every row costs more than testing each byte (a 386: ~11 clocks
 * a byte against ~28 in a loop) */
#define CNZ_B(k) if ((v = s[k])) d[k] = v
static inline void copy_nz_rows(uint8_t *d, int dp, const uint8_t *s, int sp, int n, int rows) {
    uint8_t v;
    if (rows <= 0 || n <= 0) return;
    switch (n) {
    case 1: do { CNZ_B(0); d += dp; s += sp; } while (--rows); break;
    case 2: do { CNZ_B(0); CNZ_B(1); d += dp; s += sp; } while (--rows); break;
    case 3: do { CNZ_B(0); CNZ_B(1); CNZ_B(2); d += dp; s += sp; } while (--rows); break;
    case 4: do { CNZ_B(0); CNZ_B(1); CNZ_B(2); CNZ_B(3); d += dp; s += sp; } while (--rows); break;
    case 5: do { CNZ_B(0); CNZ_B(1); CNZ_B(2); CNZ_B(3); CNZ_B(4); d += dp; s += sp; } while (--rows); break;
    case 6: do { CNZ_B(0); CNZ_B(1); CNZ_B(2); CNZ_B(3); CNZ_B(4); CNZ_B(5); d += dp; s += sp; } while (--rows); break;
    case 7: do { CNZ_B(0); CNZ_B(1); CNZ_B(2); CNZ_B(3); CNZ_B(4); CNZ_B(5); CNZ_B(6); d += dp; s += sp; } while (--rows); break;
    case 8: do { CNZ_B(0); CNZ_B(1); CNZ_B(2); CNZ_B(3); CNZ_B(4); CNZ_B(5); CNZ_B(6); CNZ_B(7); d += dp; s += sp; } while (--rows); break;
    default: do { int x; for (x = 0; x < n; x++) CNZ_B(x); d += dp; s += sp; } while (--rows); break;
    }
}
#undef CNZ_B
/* inline memset of a short span (same reason) */
static inline void fill_run(uint8_t *d, uint8_t v, int n) {
#if defined(__DJGPP__) || (defined(__i386__) && !defined(__x86_64__))
    int c;
    if (n >= 16) {
        uint32_t w = v * 0x01010101u;
        c = (-(int)(uintptr_t)d) & 3;
        n -= c;
        __asm__ __volatile__("rep stosb" : "+D"(d), "+c"(c) : "a"(w) : "memory");
        c = n >> 2;
        __asm__ __volatile__("rep stosl" : "+D"(d), "+c"(c) : "a"(w) : "memory");
        n &= 3;
    }
    c = n;
    __asm__ __volatile__("rep stosb" : "+D"(d), "+c"(c) : "a"((uint32_t)v) : "memory");
#else
    memset(d, v, (size_t)n);
#endif
}
/* n4 words of the 4-byte pattern v from d on (a dithered row: its pattern repeats every 4 pixels) - one string store on
 * a 386: ~5 clocks a word, where the loop of single word stores was ~13 */
static inline void fill_pat32(uint8_t *d, uint32_t v, int n4) {
#if defined(__DJGPP__) || (defined(__i386__) && !defined(__x86_64__))
    int c = n4;
    if (c > 0) __asm__ __volatile__("rep stosl" : "+D"(d), "+c"(c) : "a"(v) : "memory");
#else
    int k;
    for (k = 0; k < n4; k++) memcpy(d + 4 * k, &v, 4);
#endif
}
#endif
