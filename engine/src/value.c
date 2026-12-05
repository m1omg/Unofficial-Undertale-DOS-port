/* Values: strings, arrays, conversions, variable maps. */
#include "gm.h"
#include <stdarg.h>

GMStr *g_empty_str;

const uint8_t g_log2tab[256] = {
    0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
};

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) fatal("out of memory (%u bytes)", (unsigned)n);
    return p;
}
void *xcalloc(size_t n, size_t m) {
    void *p = calloc(n ? n : 1, m ? m : 1);
    if (!p) fatal("out of memory (%u x %u bytes)", (unsigned)n, (unsigned)m);
    return p;
}
void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) fatal("out of memory (realloc %u)", (unsigned)n);
    return q;
}

GMStr *str_alloc(int len) {
    GMStr *s = (GMStr *)xmalloc(sizeof(GMStr) + len + 1);
    s->ref = 1;
    s->len = len;
    s->src = 0;
    s->s[len] = 0;
    return s;
}
GMStr *str_new(const char *p, int len) {
    GMStr *s = str_alloc(len);
    memcpy(s->s, p, len);
    return s;
}
GMStr *str_newz(const char *p) { return str_new(p, (int)strlen(p)); }
const GMStr *g_str_scanned;   /* the string whose layout string_char_at remembers */
void str_free(GMStr *s) {
    if (s == g_str_scanned) g_str_scanned = NULL;
    free(s);
}

void ret_cstr(RValue *r, const char *s) { r->s = str_newz(s); r->type = VT_STR; }

/* ------------------------------------------------------------- arrays */
GMArray *arr_new(void) {
    GMArray *a = (GMArray *)xcalloc(1, sizeof(GMArray));
    a->ref = 1;
    return a;
}
void arr_free(GMArray *a) {
    int i, j;
    for (i = 0; i < a->nrows; i++) {
        for (j = 0; j < a->rows[i].len; j++) rv_release(&a->rows[i].v[j]);
        free(a->rows[i].v);
    }
    free(a->rows);
    free(a);
}
GMArray *arr_copy(GMArray *a) {
    GMArray *b = arr_new();
    int i, j;
    b->nrows = a->nrows;
    b->rows = (ARow *)xcalloc(a->nrows, sizeof(ARow));
    for (i = 0; i < a->nrows; i++) {
        ARow *s = &a->rows[i], *d = &b->rows[i];
        d->len = d->cap = s->len;
        d->v = (RValue *)xmalloc(sizeof(RValue) * (s->len ? s->len : 1));
        for (j = 0; j < s->len; j++) rv_copy(&d->v[j], &s->v[j]);
    }
    return b;
}
RValue *arr_slot(GMArray *a, int row, int col) {
    ARow *r;
    if (row < 0) row = 0;
    if (col < 0) col = 0;
    if (row >= a->nrows) {
        a->rows = (ARow *)xrealloc(a->rows, sizeof(ARow) * (row + 1));
        memset(a->rows + a->nrows, 0, sizeof(ARow) * (row + 1 - a->nrows));
        a->nrows = row + 1;
    }
    r = &a->rows[row];
    if (col >= r->len) {
        int i;
        if (col >= r->cap) {
            int nc = r->cap ? r->cap * 2 : 8;
            while (nc <= col) nc *= 2;
            r->v = (RValue *)xrealloc(r->v, sizeof(RValue) * nc);
            r->cap = nc;
        }
        for (i = r->len; i <= col; i++) r->v[i] = rv_real(0);
        r->len = col + 1;
    }
    return &r->v[col];
}
const RValue *arr_get(const GMArray *a, int row, int col) {
    if (row < 0 || row >= a->nrows || col < 0 || col >= a->rows[row].len) return NULL;
    return &a->rows[row].v[col];
}
int arr_len1d(const GMArray *a) { return a->nrows ? a->rows[0].len : 0; }

/* ------------------------------------------------------- conversions */
double rv_num(const RValue *v) {
    if (v->type == VT_REAL) return v->r;
    return 0;
}
int rv_int(const RValue *v) {
    int n;
    if (v->type != VT_REAL) return 0;
    if (dbl_round_int(&v->r, &n)) return n;
    return (int)floor(v->r + 0.5);
}
int rv_truthy(const RValue *v) {
    if (v->type == VT_REAL) return dbl_gt_half(&v->r);
    return 0;
}
void real_to_string(double d, char *buf) {
    int n;
    if (dbl_get_int(&d, &n)) {                  /* the usual case: a small whole number */
        char t[12];
        int i = 0, k = 0;
        unsigned u = n < 0 ? 0u - (unsigned)n : (unsigned)n;
        if (n < 0) buf[k++] = '-';
        do { t[i++] = (char)('0' + u % 10); u /= 10; } while (u);
        while (i) buf[k++] = t[--i];
        buf[k] = 0;
#ifdef UT_SELFCHECK
        { char w[64]; sprintf(w, "%.0f", d); SELFCHECK(!strcmp(w, buf), "real_to_string"); }
#endif
        return;
    }
    if (d != d) { strcpy(buf, "nan"); return; }
    if (d == floor(d) && fabs(d) < 1e15) {
        if (d == 0) d = 0;  /* -0 */
        sprintf(buf, "%.0f", d);
    } else {
        sprintf(buf, "%.2f", d);
    }
}
GMStr *rv_tostr(const RValue *v) {
    char buf[320];       /* any double in "%.2f": up to 309 digits, sign, point, 2 decimals (64 overflowed from ~1e61) */
    if (v->type == VT_STR) { str_ref(v->s); return v->s; }
    if (v->type == VT_REAL) { real_to_string(v->r, buf); return str_newz(buf); }
    if (v->type == VT_UNDEF) return str_newz("undefined");
    return str_newz("array");
}
const char *rv_cstr(const RValue *v) {
    if (v->type == VT_STR) return v->s->s;
    return "";
}

/* -------------------------------------------------------- variable map */
RValue g_var_none;   /* the table of every empty map: one free entry */

static void varmap_grow(VarMap *m) {
    int oc = m->e == &g_var_none || !m->e ? 0 : m->mask + 1, i;
    RValue *oe = m->e;
    int nc = oc ? oc * 2 : 16;
    m->e = (RValue *)xcalloc(nc, sizeof(RValue));
    m->mask = nc - 1;
    m->n = 0;
    for (i = 0; i < oc; i++) {
        if (oe[i].pad) {
            int j = oe[i].pad & (nc - 1);
            while (m->e[j].pad) j = (j + 1) & (nc - 1);
            m->e[j] = oe[i];
            m->n++;
        }
    }
    if (oc) free(oe);
}
RValue *varmap_probe(VarMap *m, int key) {
    int j;
    if (!m->e) return NULL;
    j = key & m->mask;
    while (m->e[j].pad) {
        if (m->e[j].pad == key) return &m->e[j];
        j = (j + 1) & m->mask;
    }
    return NULL;
}
RValue *varmap_add(VarMap *m, int key) {
    int j, cap = m->e == &g_var_none || !m->e ? 0 : m->mask + 1;
    if ((m->n + 1) * 4 >= cap * 3) varmap_grow(m);
    j = key & m->mask;
    while (m->e[j].pad) j = (j + 1) & m->mask;
    m->e[j].r = 0;
    m->e[j].type = VT_UNDEF;
    m->e[j].pad = key;
    m->n++;
    return &m->e[j];
}
void varmap_free(VarMap *m) {
    int i;
    if (m->e && m->e != &g_var_none) {
        for (i = 0; i <= m->mask; i++)
            if (m->e[i].pad) rv_release(&m->e[i]);
        free(m->e);
    }
    varmap_init(m);
}

#ifdef UT_SELFCHECK
unsigned long g_selfcheck_fails;
void selfcheck_fail(const char *what, int line) {
    if (g_selfcheck_fails++ < 50) fprintf(stderr, "SELFCHECK: shortcut differs: %s (line %d), frame %u\n", what, line, (unsigned)g_frame);
}
#endif
/* -------------------------------------------------------------- misc */
int g_debug = 0;
void dbg(const char *fmt, ...) {
    va_list ap;
    if (!g_debug) return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* GM uses a Mersenne-twister-ish generator; exact sequence does not matter. */
static uint32_t rng_s[4] = {0x12345678u, 0x9abcdef0u, 0x0fedcba9u, 0x87654321u};
uint32_t g_rng_state_hash(void) { return ((rng_s[0] * 31u ^ rng_s[1]) * 31u ^ rng_s[2]) * 31u ^ rng_s[3]; }
static uint32_t rng_next(void) {
    uint32_t t = rng_s[3];
    uint32_t s = rng_s[0];
    rng_s[3] = rng_s[2];
    rng_s[2] = rng_s[1];
    rng_s[1] = s;
    t ^= t << 11;
    t ^= t >> 8;
    rng_s[0] = t ^ s ^ (s >> 19);
    return rng_s[0];
}
double gm_random(double n) {
    uint32_t k = rng_next() >> 5;
    double u;
    if (UT_FIXED_PATHS) {
        /* k * 2^-27 (k has 27 bits: exact) put together as bits */
        DBits b;
        b.w[0] = b.w[1] = 0;
        if (k) {
            unsigned p = k < 256 ? g_log2tab[k] : k < 65536 ? 8u + g_log2tab[k >> 8] : k < (1u << 24) ? 16u + g_log2tab[k >> 16] : 24u + g_log2tab[k >> 24];
            /* the leading bit to bit 52: 20 in the high word */
            if (p <= 20) b.w[1] = (k << (20 - p)) & 0xFFFFF;
            else { b.w[1] = (k >> (p - 20)) & 0xFFFFF; b.w[0] = k << (52 - p); }
            b.w[1] |= (0x3FFu - 27 + p) << 20;
        }
        u = b.d;
#ifdef UT_SELFCHECK
        { double w = k * (1.0 / 134217728.0); SELFCHECK(dbl_same(&u, &w), "gm_random"); }
#endif
    } else u = k * (1.0 / 134217728.0);
    return u * n;
}
/* random(+0) is +0 for any draw: the generator moves as gm_random(0) moves it (natives.c, the writers) */
void gm_random_skip(void) { (void)rng_next(); }
/* the generator moved as n calls of random() move it (natives.c: a writer's kept letters) */
void gm_random_skipn(unsigned n) { while (n--) (void)rng_next(); }
uint32_t g_fixed_seed;
void gm_randomize(void) {
    extern uint32_t plat_seed(void);
    uint32_t s = g_fixed_seed ? g_fixed_seed : plat_seed();
    int i;
    rng_s[0] ^= s;
    rng_s[1] ^= s * 2654435761u;
    for (i = 0; i < 16; i++) rng_next();
}
