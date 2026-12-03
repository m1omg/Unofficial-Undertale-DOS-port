/* zlib/deflate decoder (RFC 1950/1951), table driven.
 * 9-bit fast lookup table per Huffman alphabet with a canonical slow path for longer codes. */
#include <stdint.h>
#include <string.h>
#include "copyrun.h"

#define FAST_BITS 9
#define FAST_MASK ((1 << FAST_BITS) - 1)

typedef struct {
    uint16_t fast[1 << FAST_BITS];  /* (len << 9) | symbol, 0 = not in table */
    uint16_t firstcode[16];
    int maxcode[17];
    uint16_t firstsym[16];
    uint8_t size[288];
    uint16_t value[288];
} Huff;

typedef struct {
    const uint8_t *src, *end;
    uint32_t buf;
    int nbits;
    uint8_t *dst, *dend, *dstart;
    int zero;                /* a 0 byte was written (see zlib_inflate_zero) */
} Zs;

static int rev16(int n) {
    n = ((n & 0xAAAA) >> 1) | ((n & 0x5555) << 1);
    n = ((n & 0xCCCC) >> 2) | ((n & 0x3333) << 2);
    n = ((n & 0xF0F0) >> 4) | ((n & 0x0F0F) << 4);
    n = ((n & 0xFF00) >> 8) | ((n & 0x00FF) << 8);
    return n;
}
static int bitrev(int v, int bits) { return rev16(v) >> (16 - bits); }

static int build(Huff *z, const uint8_t *lens, int num) {
    int i, k = 0, code, next[16], sizes[17];
    memset(sizes, 0, sizeof sizes);
    memset(z->fast, 0, sizeof z->fast);
    for (i = 0; i < num; i++) sizes[lens[i]]++;
    sizes[0] = 0;
    for (i = 1; i < 16; i++)
        if (sizes[i] > (1 << i)) return 0;
    code = 0;
    for (i = 1; i < 16; i++) {
        next[i] = code;
        z->firstcode[i] = (uint16_t)code;
        z->firstsym[i] = (uint16_t)k;
        code += sizes[i];
        if (sizes[i] && code - 1 >= (1 << i)) return 0;
        z->maxcode[i] = code << (16 - i);
        code <<= 1;
        k += sizes[i];
    }
    z->maxcode[16] = 0x10000;
    for (i = 0; i < num; i++) {
        int s = lens[i];
        if (s) {
            int c = next[s] - z->firstcode[s] + z->firstsym[s];
            uint16_t fv = (uint16_t)((s << 9) | i);
            z->size[c] = (uint8_t)s;
            z->value[c] = (uint16_t)i;
            if (s <= FAST_BITS) {
                int j = bitrev(next[s], s);
                while (j < (1 << FAST_BITS)) {
                    z->fast[j] = fv;
                    j += 1 << s;
                }
            }
            next[s]++;
        }
    }
    return 1;
}

static void fill(Zs *a) {
    while (a->nbits <= 24) {
        uint32_t byte = a->src < a->end ? *a->src : 0;
        a->src++;   /* reading past the end yields zeros; caught by the end check */
        a->buf |= byte << a->nbits;
        a->nbits += 8;
    }
}
static inline uint32_t bits(Zs *a, int n) {
    uint32_t k;
    if (a->nbits < n) fill(a);
    k = a->buf & ((1u << n) - 1);
    a->buf >>= n;
    a->nbits -= n;
    return k;
}
static int decode_slow(Zs *a, const Huff *z) {
    int b, s, k = bitrev((int)(a->buf & 0xFFFF), 16);
    for (s = FAST_BITS + 1;; s++)
        if (k < z->maxcode[s]) break;
    if (s >= 16) return -1;
    b = (k >> (16 - s)) - z->firstcode[s] + z->firstsym[s];
    if (b < 0 || b >= 288 || z->size[b] != s) return -1;
    a->buf >>= s;
    a->nbits -= s;
    return z->value[b];
}
static inline int decode(Zs *a, const Huff *z) {
    int b, s;
    if (a->nbits < 16) fill(a);
    b = z->fast[a->buf & FAST_MASK];
    if (b) {
        s = b >> 9;
        a->buf >>= s;
        a->nbits -= s;
        return b & 511;
    }
    return decode_slow(a, z);
}

static const uint16_t lbase[31] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                   67, 83, 99, 115, 131, 163, 195, 227, 258, 0, 0};
static const uint8_t lextra[31] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
                                   4, 4, 4, 4, 5, 5, 5, 5, 0, 0, 0};
static const uint16_t dbase[32] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 0, 0};
static const uint8_t dextra[32] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                   9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 0, 0};

static int codes(Zs *a, const Huff *lc, const Huff *dc) {
    for (;;) {
        int sym = decode(a, lc);
        if (sym < 0) return 1;
        if (sym < 256) {
            if (a->dst >= a->dend) return 1;
            if (!sym) a->zero = 1;
            *a->dst++ = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            int len, dist;
            uint8_t *p;
            sym -= 257;
            if (sym >= 29) return 1;
            len = lbase[sym] + (lextra[sym] ? (int)bits(a, lextra[sym]) : 0);
            sym = decode(a, dc);
            if (sym < 0 || sym >= 30) return 1;
            dist = dbase[sym] + (dextra[sym] ? (int)bits(a, dextra[sym]) : 0);
            if (a->dst - a->dstart < dist || a->dst + len > a->dend) return 1;
            p = a->dst - dist;
            if (dist == 1) {
                memset(a->dst, *p, len);
                a->dst += len;
            } else if (dist >= 8) {
                /* copy in pieces of at most dist bytes: each piece's source lies wholly before it,
                 * so a block copy gives what the byte-by-byte rule gives (repeated rows are matches
                 * of a whole row back, up to 258 bytes) */
                while (len > 0) {
                    int c = len < dist ? len : dist;
                    copy_run(a->dst, a->dst - dist, c);
                    a->dst += c;
                    len -= c;
                }
            } else {
                while (len--) *a->dst++ = *p++;
            }
        }
    }
}

static Huff fixed_l, fixed_d;
static int fixed_ready;

static int dynamic(Zs *a, Huff *lc, Huff *dc) {
    static const uint8_t ord[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t lens[286 + 32], cl[19];
    Huff hc;
    int nlen = (int)bits(a, 5) + 257, ndist = (int)bits(a, 5) + 1, ncl = (int)bits(a, 4) + 4, i, n = 0;
    if (nlen > 286 || ndist > 30) return 1;
    memset(cl, 0, sizeof cl);
    for (i = 0; i < ncl; i++) cl[ord[i]] = (uint8_t)bits(a, 3);
    if (!build(&hc, cl, 19)) return 1;
    while (n < nlen + ndist) {
        int c = decode(a, &hc), rep, val = 0;
        if (c < 0) return 1;
        if (c < 16) { lens[n++] = (uint8_t)c; continue; }
        if (c == 16) {
            if (!n) return 1;
            val = lens[n - 1];
            rep = 3 + (int)bits(a, 2);
        } else if (c == 17) rep = 3 + (int)bits(a, 3);
        else rep = 11 + (int)bits(a, 7);
        if (n + rep > nlen + ndist) return 1;
        memset(lens + n, val, rep);
        n += rep;
    }
    if (!build(lc, lens, nlen) || !build(dc, lens + nlen, ndist)) return 1;
    return 0;
}

static int stored(Zs *a) {
    uint8_t h[4];
    int i, len, nlen;
    bits(a, a->nbits & 7);              /* align to a byte boundary */
    for (i = 0; i < 4; i++) {           /* header comes from the bit buffer first */
        if (a->nbits >= 8) h[i] = (uint8_t)bits(a, 8);
        else { if (a->src >= a->end) return 1; h[i] = *a->src++; }
    }
    len = h[0] | (h[1] << 8);
    nlen = h[2] | (h[3] << 8);
    if (len != (~nlen & 0xFFFF) || a->dst + len > a->dend) return 1;
    while (len > 0 && a->nbits >= 8) { if (!(*a->dst++ = (uint8_t)bits(a, 8))) a->zero = 1; len--; }
    if (a->src + len > a->end) return 1;
    for (i = 0; i < len && !a->zero; i++) if (!a->src[i]) a->zero = 1;
    memcpy(a->dst, a->src, len);
    a->src += len;
    a->dst += len;
    return 0;
}

/* whether the last zlib_inflate wrote a 0 byte.  Every byte it writes is a literal, a stored byte or a copy of a
 * byte written before, so it is enough to watch the literals and stored bytes: for a complete output this is
 * exactly "the output holds a 0" (gfx.c: an image without transparent pixels), without scanning it again */
static int last_zero;
int zlib_inflate_zero(void) { return last_zero; }
/* returns number of bytes written, -1 on error */
int zlib_inflate(const uint8_t *src, int srclen, uint8_t *dst, int dstlen) {
    Zs a;
    int last;
    if (!fixed_ready) {
        uint8_t l[288];
        int i;
        for (i = 0; i < 144; i++) l[i] = 8;
        for (; i < 256; i++) l[i] = 9;
        for (; i < 280; i++) l[i] = 7;
        for (; i < 288; i++) l[i] = 8;
        build(&fixed_l, l, 288);
        for (i = 0; i < 30; i++) l[i] = 5;
        build(&fixed_d, l, 30);
        fixed_ready = 1;
    }
    if (srclen < 2) return -1;
    a.src = src + 2;   /* skip zlib header */
    a.end = src + srclen;
    a.buf = 0;
    a.nbits = 0;
    a.dst = a.dstart = dst;
    a.dend = dst + dstlen;
    a.zero = 0;
    last_zero = 1;            /* (until a complete output says otherwise) */
    do {
        int type;
        last = (int)bits(&a, 1);
        type = (int)bits(&a, 2);
        if (type == 0) { if (stored(&a)) return -1; }
        else if (type == 1) { if (codes(&a, &fixed_l, &fixed_d)) return -1; }
        else if (type == 2) {
            Huff lc, dc;
            if (dynamic(&a, &lc, &dc) || codes(&a, &lc, &dc)) return -1;
        } else return -1;
        if (a.src > a.end + 4) return -1;   /* ran far past the input */
    } while (!last);
    last_zero = a.zero;
    return (int)(a.dst - a.dstart);
}
