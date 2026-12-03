/* pfmt.c: printf-style formatting and strtod done with integer arithmetic only.
 *
 * Why: UTNOFPU.EXE must not reach DJGPP's printf("%f") / strtod (387 code), and the builds that
 * are compared frame by frame (DOS with and without a 387, Linux) must turn numbers into text
 * and back in exactly the same way.  Both directions are exact here: a double is expanded to all
 * of its decimal digits and rounded half-to-even on those (what glibc prints), and strtod
 * returns the double nearest to the decimal value (ties to even) for any number of digits.
 * No floating point operation is executed in this file: doubles are taken apart and put
 * together as bits, so the result does not depend on how the compiler does arithmetic.
 *
 * Supported conversions: d i u x X o c s p % f F e E g G with the flags - + space 0 #, width,
 * precision (also *), and the length modifiers hh h l ll z t j.  Not supported: long double,
 * %a, %n, wide characters.
 *
 * Written for this project; no third-party code. */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "pfmt.h"

typedef uint32_t u32;
typedef uint64_t u64;

#define MANT64 0x000FFFFFFFFFFFFFull
#define IMPL64 0x0010000000000000ull

static u64 dbl_bits(double d) { u64 u; memcpy(&u, &d, 8); return u; }
static double dbl_make(u64 u) { double d; memcpy(&d, &u, 8); return d; }

/* ------------------------------------------------------------------ double -> decimal digits */
/* the exact value: digits d[0..nd), the decimal point after the first nint of them */
#define DEC_MAX 1420
typedef struct Dec {
    int neg, special;       /* special: 0 finite, 1 infinity, 2 NaN */
    int nint, nd;
    char d[DEC_MAX];
} Dec;

static void put9(char *p, u32 v) {
    int i;
    for (i = 8; i >= 0; i--) { p[i] = (char)('0' + v % 10); v /= 10; }
}
static void dec_expand(double val, Dec *x) {
    u64 b = dbl_bits(val), m = b & MANT64;
    int e = (int)(b >> 52) & 0x7FF, n = 0;
    x->neg = (int)(b >> 63);
    x->special = 0;
    x->nint = x->nd = 0;
    if (e == 0x7FF) { x->special = m ? 2 : 1; return; }
    if (e) m |= IMPL64; else e = 1;
    e -= 1075;                                   /* the value is m * 2^e */
    if (e >= 0) {
        /* an integer: m * 2^e in base 10^9 */
        u32 l[40];
        int nl = 0, i;
        char buf[9];
        while (m) { l[nl++] = (u32)(m % 1000000000u); m /= 1000000000u; }
        while (e > 0) {
            int sh = e > 29 ? 29 : e;
            u64 carry = 0;
            for (i = 0; i < nl; i++) {
                u64 t = ((u64)l[i] << sh) + carry;
                l[i] = (u32)(t % 1000000000u);
                carry = t / 1000000000u;
            }
            if (carry) l[nl++] = (u32)carry;
            e -= sh;
        }
        for (i = nl - 1; i >= 0; i--) {
            put9(buf, l[i]);
            if (i == nl - 1) {
                int k = 0;
                while (k < 8 && buf[k] == '0') k++;
                memcpy(x->d + n, buf + k, 9 - k);
                n += 9 - k;
            } else { memcpy(x->d + n, buf, 9); n += 9; }
        }
        x->nint = x->nd = n;
        return;
    }
    {
        /* integer part (at most 53 bits) and a binary fraction of nb bits */
        int nb = -e, nw, i, lo, hi;
        u64 ip = nb < 64 ? m >> nb : 0, fr = nb < 64 ? m & ((1ull << nb) - 1) : m;
        u32 w[36];
        char buf[20];
        int k = 0;
        while (ip) { buf[k++] = (char)('0' + ip % 10); ip /= 10; }
        while (k) x->d[n++] = buf[--k];
        x->nint = n;
        /* the fraction as an integer of nw words (w[0] the lowest), scaled by 2^(32 nw) */
        nw = (nb + 31) / 32;
        memset(w, 0, sizeof w);
        {
            int sh = 32 * nw - nb;               /* 0..31 */
            u64 l = fr << sh, h = sh ? fr >> (64 - sh) : 0;
            w[0] = (u32)l;
            w[1] = (u32)(l >> 32);
            w[2] = (u32)h;
        }
        lo = 0;
        hi = nw;
        while (lo < hi && !w[lo]) lo++;
        while (lo < hi) {
            /* times 10^9: what comes out at the top are the next nine digits */
            u64 carry = 0;
            for (i = lo; i < hi; i++) {
                u64 t = (u64)w[i] * 1000000000u + carry;
                w[i] = (u32)t;
                carry = t >> 32;
            }
            put9(x->d + n, (u32)carry);
            n += 9;
            while (lo < hi && !w[lo]) lo++;
        }
        while (n > x->nint && x->d[n - 1] == '0') n--;
        x->nd = n;
    }
}
/* keep the first `keep` digits, rounding half to even on the exact value */
static void dec_round(Dec *x, int keep) {
    int up = 0, i;
    char c;
    if (keep >= x->nd) return;
    if (keep < 0) keep = 0;
    c = x->d[keep];
    if (c > '5') up = 1;
    else if (c == '5') {
        for (i = keep + 1; i < x->nd; i++)
            if (x->d[i] != '0') { up = 1; break; }
        if (!up && keep > 0) up = (x->d[keep - 1] - '0') & 1;
    }
    x->nd = keep;
    if (up) {
        i = keep - 1;
        while (i >= 0 && x->d[i] == '9') x->d[i--] = '0';
        if (i >= 0) x->d[i]++;
        else {
            memmove(x->d + 1, x->d, (size_t)x->nd);
            x->d[0] = '1';
            x->nd++;
            x->nint++;
        }
    }
}

/* ------------------------------------------------------------------ output */
typedef struct Out {
    char *buf;              /* string target (NULL: a FILE or a function) */
    size_t cap, len;        /* len: everything produced, also what did not fit */
    FILE *f;
    void (*fn)(void *ctx, const char *s, size_t n);
    void *ctx;
} Out;
static void out_n(Out *o, const char *s, size_t n) {
    if (!n) return;
    if (o->fn) o->fn(o->ctx, s, n);
    else if (o->f) fwrite(s, 1, n, o->f);
    else if (o->len < o->cap) {
        size_t k = o->cap - o->len;
        memcpy(o->buf + o->len, s, n < k ? n : k);
    }
    o->len += n;
}
static void out_pad(Out *o, char c, int n) {
    char b[32];
    if (n <= 0) return;
    memset(b, c, sizeof b);
    while (n > 0) { int k = n > 32 ? 32 : n; out_n(o, b, (size_t)k); n -= k; }
}

#define F_LEFT 1
#define F_PLUS 2
#define F_SPACE 4
#define F_ZERO 8
#define F_ALT 16

/* sign/prefix, then zero padding or the body; pieces of a number are handed over by a callback
 * free layout: [spaces][prefix][zeros][body][spaces] */
static void emit_field(Out *o, int flags, int width, const char *prefix, int plen, const char *body, int blen,
                       int zeros_before_body, const char *tail, int tlen, int zeros_mid) {
    /* body, then zeros_mid '0's, then tail (used for "digits" "000" "e+05" layouts) */
    int total = plen + zeros_before_body + blen + zeros_mid + tlen;
    int padn = width > total ? width - total : 0;
    if (!(flags & (F_LEFT | F_ZERO))) out_pad(o, ' ', padn);
    out_n(o, prefix, (size_t)plen);
    if (!(flags & F_LEFT) && (flags & F_ZERO)) out_pad(o, '0', padn);
    out_pad(o, '0', zeros_before_body);
    out_n(o, body, (size_t)blen);
    out_pad(o, '0', zeros_mid);
    out_n(o, tail, (size_t)tlen);
    if (flags & F_LEFT) out_pad(o, ' ', padn);
}

static void fmt_double(Out *o, double v, int flags, int width, int prec, char conv) {
    Dec x;
    char prefix[2], body[DEC_MAX + 8], tail[8];
    int plen = 0, blen = 0, tlen = 0, zeros_mid = 0, upper = conv >= 'A' && conv <= 'Z';
    char c = (char)(upper ? conv + 32 : conv);
    dec_expand(v, &x);
    if (x.neg) prefix[plen++] = '-';
    else if (flags & F_PLUS) prefix[plen++] = '+';
    else if (flags & F_SPACE) prefix[plen++] = ' ';
    if (x.special) {
        const char *s = x.special == 1 ? (upper ? "INF" : "inf") : (upper ? "NAN" : "nan");
        emit_field(o, flags & ~F_ZERO, width, prefix, plen, s, 3, 0, "", 0, 0);
        return;
    }
    if (prec < 0) prec = 6;
    if (c == 'g') {
        /* %g: P significant digits, then the style by the decimal exponent of the rounded value */
        int P = prec ? prec : 1, z = 0, X, i;
        while (z < x.nd && x.d[z] == '0') z++;
        if (z == x.nd) { z = 0; X = 0; x.nint = x.nd = 0; }
        else {
            dec_round(&x, z + P);
            z = 0;
            while (z < x.nd && x.d[z] == '0') z++;
            X = x.nint - 1 - z;
        }
        if (X < -4 || X >= P) {
            /* d.ddde+XX with P-1 decimals, trailing zeros dropped unless # */
            int nfrac = P - 1, have = x.nd - (z + 1);
            if (have < 0) have = 0;
            if (have > nfrac) have = nfrac;
            if (!(flags & F_ALT)) {
                while (have > 0 && x.d[z + have] == '0') have--;
                nfrac = have;
            }
            body[blen++] = z < x.nd ? x.d[z] : '0';
            if (nfrac > 0 || (flags & F_ALT)) body[blen++] = '.';
            memcpy(body + blen, x.d + z + 1, (size_t)have);
            blen += have;
            zeros_mid = nfrac - have;
            tail[tlen++] = upper ? 'E' : 'e';
            tail[tlen++] = X < 0 ? '-' : '+';
            i = X < 0 ? -X : X;
            if (i >= 100) { tail[tlen++] = (char)('0' + i / 100); i %= 100; }
            tail[tlen++] = (char)('0' + i / 10);
            tail[tlen++] = (char)('0' + i % 10);
        } else {
            /* plain digits with P-1-X decimals */
            int nfrac = P - 1 - X, have = x.nd - x.nint;
            if (have < 0) have = 0;
            if (have > nfrac) have = nfrac;
            if (!(flags & F_ALT)) {
                while (have > 0 && x.d[x.nint + have - 1] == '0') have--;
                nfrac = have;
            }
            if (x.nint == 0) body[blen++] = '0';
            else { memcpy(body, x.d, (size_t)x.nint); blen = x.nint; }
            if (nfrac > 0 || (flags & F_ALT)) body[blen++] = '.';
            memcpy(body + blen, x.d + x.nint, (size_t)have);
            blen += have;
            zeros_mid = nfrac - have;
        }
        emit_field(o, flags, width, prefix, plen, body, blen, 0, tail, tlen, zeros_mid);
        return;
    }
    if (c == 'e') {
        int z = 0, X, i, have;
        while (z < x.nd && x.d[z] == '0') z++;
        if (z == x.nd) { z = 0; X = 0; x.nint = x.nd = 0; }
        else {
            dec_round(&x, z + prec + 1);
            z = 0;
            while (z < x.nd && x.d[z] == '0') z++;
            X = x.nint - 1 - z;
        }
        have = x.nd - (z + 1);
        if (have < 0) have = 0;
        if (have > prec) have = prec;
        body[blen++] = z < x.nd ? x.d[z] : '0';
        if (prec > 0 || (flags & F_ALT)) body[blen++] = '.';
        memcpy(body + blen, x.d + z + 1, (size_t)have);
        blen += have;
        zeros_mid = prec - have;
        tail[tlen++] = upper ? 'E' : 'e';
        tail[tlen++] = X < 0 ? '-' : '+';
        i = X < 0 ? -X : X;
        if (i >= 100) { tail[tlen++] = (char)('0' + i / 100); i %= 100; }
        tail[tlen++] = (char)('0' + i / 10);
        tail[tlen++] = (char)('0' + i % 10);
        emit_field(o, flags, width, prefix, plen, body, blen, 0, tail, tlen, zeros_mid);
        return;
    }
    {
        /* %f */
        int have;
        dec_round(&x, x.nint + prec);
        have = x.nd - x.nint;
        if (have < 0) have = 0;
        if (x.nint == 0) body[blen++] = '0';
        else { memcpy(body, x.d, (size_t)x.nint); blen = x.nint; }
        if (prec > 0 || (flags & F_ALT)) body[blen++] = '.';
        memcpy(body + blen, x.d + x.nint, (size_t)have);
        blen += have;
        emit_field(o, flags, width, prefix, plen, body, blen, 0, "", 0, prec - have);
    }
}

static void fmt_int(Out *o, u64 v, int neg, int flags, int width, int prec, char conv) {
    char digits[24], prefix[3];
    int n = 0, plen = 0, zeros = 0, base = conv == 'x' || conv == 'X' || conv == 'p' ? 16 : conv == 'o' ? 8 : 10;
    const char *hex = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    u64 t = v;
    while (t) {
        if (base == 10) { digits[23 - n++] = (char)('0' + t % 10); t /= 10; }
        else { digits[23 - n++] = hex[t & (u64)(base - 1)]; t >>= base == 16 ? 4 : 3; }
    }
    if (neg) prefix[plen++] = '-';
    else if (conv == 'd') {
        if (flags & F_PLUS) prefix[plen++] = '+';
        else if (flags & F_SPACE) prefix[plen++] = ' ';
    }
    if (conv == 'p' || ((flags & F_ALT) && base == 16 && v)) { prefix[plen++] = '0'; prefix[plen++] = conv == 'X' ? 'X' : 'x'; }
    if (prec >= 0) {
        flags &= ~F_ZERO;
        if (prec > n) zeros = prec - n;
    } else if (!n) zeros = 1;                    /* the value 0 with no precision: "0" */
    if ((flags & F_ALT) && base == 8 && !zeros) zeros = 1;
    emit_field(o, flags, width, prefix, plen, digits + 24 - n, n, zeros, "", 0, 0);
}

static int pf_format(Out *o, const char *fmt, va_list ap) {
    const char *p = fmt;
    for (;;) {
        const char *q = p;
        int flags = 0, width = 0, prec = -1, len = 0;
        char c;
        while (*q && *q != '%') q++;
        out_n(o, p, (size_t)(q - p));
        if (!*q) break;
        p = q + 1;
        for (;; p++) {
            if (*p == '-') flags |= F_LEFT;
            else if (*p == '+') flags |= F_PLUS;
            else if (*p == ' ') flags |= F_SPACE;
            else if (*p == '0') flags |= F_ZERO;
            else if (*p == '#') flags |= F_ALT;
            else break;
        }
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) { flags |= F_LEFT; width = -width; }
            p++;
        } else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
        }
        for (;; p++) {
            if (*p == 'h') len--;
            else if (*p == 'l') len++;
            else if (*p == 'z' || *p == 't') len = sizeof(size_t) > sizeof(int) ? 1 : 0;
            else if (*p == 'j' || *p == 'q') len = 2;
            else if (*p == 'L') len = 0;
            else break;
        }
        c = *p;
        if (!c) break;
        p++;
        switch (c) {
        case 'd': case 'i': {
            long long v = len >= 2 ? va_arg(ap, long long) : len == 1 ? va_arg(ap, long) : va_arg(ap, int);
            if (len == -1) v = (short)v;
            else if (len <= -2) v = (signed char)v;
            fmt_int(o, v < 0 ? 0 - (u64)v : (u64)v, v < 0, flags, width, prec, 'd');
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            u64 v = len >= 2 ? va_arg(ap, unsigned long long) : len == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            if (len == -1) v = (unsigned short)v;
            else if (len <= -2) v = (unsigned char)v;
            fmt_int(o, v, 0, flags, width, prec, c);
            break;
        }
        case 'p':
            fmt_int(o, (u64)(uintptr_t)va_arg(ap, void *), 0, flags, width, prec, 'p');
            break;
        case 'c': {
            char ch = (char)va_arg(ap, int);
            emit_field(o, flags & ~F_ZERO, width, "", 0, &ch, 1, 0, "", 0, 0);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            size_t n = 0;
            if (!s) s = "(null)";
            while ((prec < 0 || n < (size_t)prec) && s[n]) n++;
            emit_field(o, flags & ~F_ZERO, width, "", 0, s, (int)n, 0, "", 0, 0);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            fmt_double(o, va_arg(ap, double), flags, width, prec, c);
            break;
        case '%':
            out_n(o, "%", 1);
            break;
        default:
            /* unknown: printed as it stands */
            out_n(o, q, (size_t)(p - q));
            break;
        }
    }
    return (int)o->len;
}

int pf_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    Out o;
    o.buf = buf;
    o.cap = n ? n - 1 : 0;
    o.len = 0;
    o.f = NULL;
    o.fn = NULL;
    pf_format(&o, fmt, ap);
    if (n) buf[o.len < o.cap ? o.len : o.cap] = 0;
    return (int)o.len;
}
int pf_vsprintf(char *buf, const char *fmt, va_list ap) { return pf_vsnprintf(buf, (size_t)-1 >> 1, fmt, ap); }
int pf_snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = pf_vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}
int pf_sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = pf_vsnprintf(buf, (size_t)-1 >> 1, fmt, ap);
    va_end(ap);
    return r;
}
int pf_vfprintf(FILE *f, const char *fmt, va_list ap) {
    Out o;
    o.buf = NULL;
    o.cap = o.len = 0;
    o.f = f;
    o.fn = NULL;
    return pf_format(&o, fmt, ap);
}
int pf_vcbprintf(void (*fn)(void *ctx, const char *s, size_t n), void *ctx, const char *fmt, va_list ap) {
    Out o;
    o.buf = NULL;
    o.cap = o.len = 0;
    o.f = NULL;
    o.fn = fn;
    o.ctx = ctx;
    return pf_format(&o, fmt, ap);
}
int pf_fprintf(FILE *f, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = pf_vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}
int pf_vprintf(const char *fmt, va_list ap) { return pf_vfprintf(stdout, fmt, ap); }
int pf_printf(const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = pf_vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

/* ------------------------------------------------------------------ strtod */
/* sig: the leading bit at bit 62 for exponent field e, ten rounding bits below it (the lowest
 * also stands for everything that was cut off) */
static u64 round_pack(int e, u64 sig) {
    u32 rb;
    u64 m, r;
    if (e >= 0x7FF) return 0x7FF0000000000000ull;
    if (e <= 0) {
        int n = 1 - e;
        sig = n >= 64 ? (sig != 0) : (sig >> n) | ((sig << (64 - n)) != 0);
        e = 1;
    }
    rb = (u32)sig & 0x3FF;
    m = sig >> 10;
    r = ((u64)(e - 1) << 52) + m;
    if (rb > 0x200 || (rb == 0x200 && (m & 1))) r++;
    return r;
}

#define BIG_MAX 132
typedef struct Big { int n; u32 w[BIG_MAX]; } Big;
static void big_mul_add(Big *b, u32 mul, u32 add) {
    u64 carry = add;
    int i;
    for (i = 0; i < b->n; i++) {
        u64 t = (u64)b->w[i] * mul + carry;
        b->w[i] = (u32)t;
        carry = t >> 32;
    }
    if (carry && b->n < BIG_MAX) b->w[b->n++] = (u32)carry;
}
static void big_pow10(Big *b, int e) {
    while (e >= 9) { big_mul_add(b, 1000000000u, 0); e -= 9; }
    while (e > 0) { big_mul_add(b, 10, 0); e--; }
}
static int big_bits(const Big *b) {
    int n = b->n, k = 32;
    if (!n) return 0;
    while (!(b->w[n - 1] >> (k - 1))) k--;
    return (n - 1) * 32 + k;
}
static void big_shl(Big *b, int s) {
    int ws = s / 32, bs = s % 32, i;
    if (!b->n || !s) return;
    if (bs) {
        u32 top = b->w[b->n - 1] >> (32 - bs);
        for (i = b->n - 1; i > 0; i--) b->w[i] = (b->w[i] << bs) | (b->w[i - 1] >> (32 - bs));
        b->w[0] <<= bs;
        if (top && b->n < BIG_MAX) b->w[b->n++] = top;
    }
    if (ws) {
        if (b->n + ws > BIG_MAX) ws = BIG_MAX - b->n;
        memmove(b->w + ws, b->w, (size_t)b->n * 4);
        memset(b->w, 0, (size_t)ws * 4);
        b->n += ws;
    }
}
static int big_cmp(const Big *a, const Big *b) {
    int i;
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (i = a->n - 1; i >= 0; i--)
        if (a->w[i] != b->w[i]) return a->w[i] < b->w[i] ? -1 : 1;
    return 0;
}
static void big_sub(Big *a, const Big *b) {     /* a -= b, a >= b */
    u32 borrow = 0;
    int i;
    for (i = 0; i < a->n; i++) {
        u64 t = (u64)a->w[i] - (i < b->n ? b->w[i] : 0) - borrow;
        a->w[i] = (u32)t;
        borrow = (u32)(t >> 63);
    }
    while (a->n && !a->w[a->n - 1]) a->n--;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
#define DIG_MAX 780     /* digits beyond these cannot change the result except as "something follows" */

double pf_strtod(const char *str, char **end) {
    const char *s = str, *p;
    u64 sign = 0, bits;
    while (*s == ' ' || (*s >= '\t' && *s <= '\r')) s++;
    if (*s == '-') { sign = 0x8000000000000000ull; s++; }
    else if (*s == '+') s++;
    if (lower(s[0]) == 'i' && lower(s[1]) == 'n' && lower(s[2]) == 'f') {
        s += 3;
        if (lower(s[0]) == 'i' && lower(s[1]) == 'n' && lower(s[2]) == 'i' && lower(s[3]) == 't' && lower(s[4]) == 'y') s += 5;
        if (end) *end = (char *)s;
        return dbl_make(sign | 0x7FF0000000000000ull);
    }
    if (lower(s[0]) == 'n' && lower(s[1]) == 'a' && lower(s[2]) == 'n') {
        s += 3;
        if (*s == '(') {
            p = s + 1;
            while ((*p >= '0' && *p <= '9') || (lower(*p) >= 'a' && lower(*p) <= 'z') || *p == '_') p++;
            if (*p == ')') s = p + 1;
        }
        if (end) *end = (char *)s;
        return dbl_make(sign | 0x7FF8000000000000ull);
    }
    if (s[0] == '0' && lower(s[1]) == 'x' && (hexval(s[2]) >= 0 || (s[2] == '.' && hexval(s[3]) >= 0))) {
        /* hexadecimal: up to 64 bits of mantissa and a sticky bit */
        u64 m = 0;
        int e2 = 0, sticky = 0, seen_dot = 0, lz;
        p = s + 2;
        for (;; p++) {
            int h;
            if (*p == '.' && !seen_dot) { seen_dot = 1; continue; }
            h = hexval(*p);
            if (h < 0) break;
            if (m >> 60) { sticky |= h != 0; if (!seen_dot) e2 += 4; }
            else { m = (m << 4) | (u64)h; if (seen_dot) e2 -= 4; }
        }
        s = p;
        if (lower(*p) == 'p') {
            int es = 1, ev = 0;
            const char *t = p + 1;
            if (*t == '-') { es = -1; t++; } else if (*t == '+') t++;
            if (*t >= '0' && *t <= '9') {
                while (*t >= '0' && *t <= '9') { if (ev < 100000) ev = ev * 10 + (*t - '0'); t++; }
                e2 += es * ev;
                s = t;
            }
        }
        if (end) *end = (char *)s;
        if (!m) return dbl_make(sign);
        lz = 0;
        while (!((m << lz) >> 63)) lz++;
        m <<= lz;                                   /* the value is m * 2^(e2 - lz), leading bit at 63 */
        if (e2 - lz + 63 + 1023 > 4000) return dbl_make(sign | 0x7FF0000000000000ull);
        if (e2 - lz + 63 + 1023 < -4000) return dbl_make(sign);
        bits = round_pack(e2 - lz + 63 + 1023, (m >> 1) | (m & 1) | (u64)sticky);
        return dbl_make(sign | bits);
    }
    {
        /* decimal: the digits as one big integer d, the value is d * 10^dexp */
        static const u32 p10[10] = { 1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000 };
        Big num, den;
        u32 acc = 0;
        int nacc = 0, ndig = 0, dexp = 0, any = 0, seen_dot = 0, more = 0, nb, db, sh, e, i;
        u64 q;
        num.n = 0;
        for (p = s;; p++) {
            if (*p == '.' && !seen_dot) { seen_dot = 1; continue; }
            if (*p < '0' || *p > '9') break;
            any = 1;
            if (ndig == 0 && *p == '0') { if (seen_dot) dexp--; continue; }   /* leading zeros */
            if (ndig < DIG_MAX) {
                acc = acc * 10 + (u32)(*p - '0');
                if (++nacc == 9) { big_mul_add(&num, 1000000000u, acc); acc = 0; nacc = 0; }
                ndig++;
                if (seen_dot) dexp--;
            } else {
                if (*p != '0') more = 1;
                if (!seen_dot) dexp++;
            }
        }
        if (!any) {
            if (end) *end = (char *)str;
            return 0;
        }
        if (nacc) big_mul_add(&num, p10[nacc], acc);
        if (more) { big_mul_add(&num, 10, 1); dexp--; }       /* "and something more" */
        s = p;
        if (lower(*p) == 'e') {
            int es = 1, ev = 0;
            const char *t = p + 1;
            if (*t == '-') { es = -1; t++; } else if (*t == '+') t++;
            if (*t >= '0' && *t <= '9') {
                while (*t >= '0' && *t <= '9') { if (ev < 100000) ev = ev * 10 + (*t - '0'); t++; }
                dexp += es * ev;
                s = t;
            }
        }
        if (end) *end = (char *)s;
        if (!num.n) return dbl_make(sign);
        ndig += more;
        if (ndig + dexp > 310) return dbl_make(sign | 0x7FF0000000000000ull);
        if (ndig + dexp < -330) return dbl_make(sign);
        den.n = 1;
        den.w[0] = 1;
        if (dexp > 0) big_pow10(&num, dexp);
        else big_pow10(&den, -dexp);
        /* q = num * 2^sh / den with 2^63 <= q < 2^65, bit by bit; what is left over is sticky */
        nb = big_bits(&num);
        db = big_bits(&den);
        sh = 64 - (nb - db);
        if (sh >= 0) big_shl(&num, sh); else big_shl(&den, -sh);
        q = 0;
        /* num / den is now in (2^63, 2^65): take the bits of weight 2^64 down to 2^0 */
        big_shl(&den, 64);
        e = 0;
        for (i = 64; i >= 0; i--) {
            /* den holds den * 2^i */
            if (i < 64) {
                /* shift den right by one: done as shifting num left (keeps den intact) */
                big_shl(&num, 1);
            }
            if (big_cmp(&num, &den) >= 0) {
                big_sub(&num, &den);
                if (i == 64) e = 1; else q |= 1ull << i;
            }
        }
        /* value = (e * 2^64 + q + rest) * 2^-sh, rest in [0,1) */
        if (e) { q = (q >> 1) | (q & 1) | 0x8000000000000000ull; sh--; }
        else if (!(q >> 63)) {
            /* cannot happen for nb, db as computed (q >= 2^63), kept for safety */
            int lz = 0;
            while (!((q << lz) >> 63)) lz++;
            q <<= lz;
            sh += lz;
        }
        if (num.n) q |= 1;
        /* leading bit at 63 with value 2^(63 - sh): exponent field 1023 + 63 - sh */
        bits = round_pack(1023 + 63 - sh, (q >> 1) | (q & 1));
        return dbl_make(sign | bits);
    }
}
double pf_atof(const char *s) { return pf_strtod(s, NULL); }
