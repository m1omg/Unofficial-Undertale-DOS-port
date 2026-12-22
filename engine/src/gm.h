/* Core types for the GameMaker 1.4 compatible runtime (DOS port). */
#ifndef GM_H
#define GM_H

/* In the compact build keep the VM and pixel loops fast while compiling
 * the rest for size. The standard build already uses -O2. */
#if defined(UT_COMPACT) && defined(__GNUC__) && !defined(__clang__)
#define UT_HOT __attribute__((optimize("O2")))
#else
#define UT_HOT
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "fixed.h"      /* UT_FIXED_PATHS: whether the integer shortcuts are used (not in the x87 DOS build) */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ values */
#define VT_REAL  0
#define VT_STR   1
#define VT_ARR   2
#define VT_UNDEF 5

typedef struct GMStr {
    int32_t ref;   /* -1 = static (never freed) */
    int32_t len;
    uint32_t src;  /* a string literal of the game's code: where GAME.DAT holds it (0 = any other
                      string).  ds_map keeps such strings as this number, see code_literal() */
    char s[];      /* len bytes + NUL */
} GMStr;

struct GMArray;
typedef struct RValue {
    union {
        double r;
        GMStr *s;
        struct GMArray *a;
        void *p;
    };
    int32_t type;
    int32_t pad;
} RValue;

/* a double as two 32-bit words: values are copied, tested for zero and compared for identity
 * without FPU work (a 387 is slow; it is left to do the arithmetic) */
typedef union DBits { double d; uint32_t w[2]; } __attribute__((may_alias, packed)) DBits;
#define RV_LO(v) (((DBits *)(v))->w[0])
#define RV_HI(v) (((DBits *)(v))->w[1])
/* value and type without the spare word */
static inline void rv_set(RValue *dst, const RValue *src) {
    RV_LO(dst) = RV_LO(src);
    RV_HI(dst) = RV_HI(src);
    dst->type = src->type;
}

/* ---- doubles read and written as bits.  Most numbers of a game are whole and small; such a
 * double is recognised, converted and produced with a few integer instructions, where the
 * floating point way is a 387 instruction of 20-100 cycles, or (UTNOFPU.EXE) a library call of
 * 30-100 instructions.  Every helper gives exactly what the floating point operation gives.
 * Without UT_FIXED_PATHS (the x87 DOS build, see fixed.h) a helper is the plain double
 * operation, or it says "not that simple" and its caller takes the double code. */
#define DBL_HI(p) (((const DBits *)(p))->w[1])
#define DBL_LO(p) (((const DBits *)(p))->w[0])
extern const uint8_t g_log2tab[256];    /* position of the leading bit of 1..255 */
#define SMALL_INT_MAX 0x1FFFFF          /* whole numbers up to this size take one word of mantissa */
/* the high word of the double n, |n| <= SMALL_INT_MAX; its low word is 0 */
static inline uint32_t int_dhi(int n) {
    uint32_t s = 0, u = (uint32_t)n, p;
    if (n < 0) { s = 0x80000000u; u = 0u - u; }
    if (u < 256) {
        if (!u) return 0;
        p = g_log2tab[u];
    } else if (u < 65536) p = 8u + g_log2tab[u >> 8];
    else p = 16u + g_log2tab[u >> 16];
    return s | ((0x3FFu + p) << 20) | ((u << (20 - p)) & 0xFFFFF);
}
/* the double n for |n| <= SMALL_INT_MAX, put together from bits where the integer shortcuts are used */
static inline double int_dbl(int n) {
    DBits b;
    if (!UT_FIXED_PATHS) return (double)n;
    b.w[0] = 0;
    b.w[1] = int_dhi(n);
    return b.d;
}
/* *p = n */
#if UT_FIXED_PATHS
static inline void dbl_set_int(double *p, int n) {
    if ((unsigned)(n + SMALL_INT_MAX) <= 2u * SMALL_INT_MAX) {
        ((DBits *)p)->w[0] = 0;
        ((DBits *)p)->w[1] = int_dhi(n);
    } else *p = (double)n;
}
#else
static inline void dbl_set_int(double *p, int n) { *p = (double)n; }
#endif
/* is the double with these words a whole number, |n| <= SMALL_INT_MAX (and not -0)?  then *out = n */
static inline int bits_get_int(uint32_t hi, uint32_t lo, int *out) {
    uint32_t a = hi & 0x7FFFFFFF, m;
    unsigned sh;
    if (lo) return 0;
    if (a - 0x3FF00000u >= 0x01500000u) {       /* not in [1, 2^21) */
        if (hi) return 0;
        *out = 0;
        return 1;
    }
    sh = 0x413 - (a >> 20);
    m = (a & 0xFFFFF) | 0x100000;
    if (m & ((1u << sh) - 1)) return 0;
    m >>= sh;
    *out = (int32_t)hi < 0 ? -(int)m : (int)m;
    return 1;
}
static inline int dbl_get_int(const double *p, int *out) { return bits_get_int(DBL_HI(p), DBL_LO(p), out); }
/* (int)*p: truncation */
#if UT_FIXED_PATHS
static inline int dbl_trunc(const double *p) {
    uint32_t hi = DBL_HI(p), a = hi & 0x7FFFFFFF;
    if (a < 0x3FF00000u) return 0;
    if (a < 0x41400000u) {                      /* below 2^21: the integer part is in the high word */
        int r = (int)(((a & 0xFFFFF) | 0x100000) >> (0x413 - (a >> 20)));
        return (int32_t)hi < 0 ? -r : r;
    }
    return (int)*p;
}
#else
static inline int dbl_trunc(const double *p) { return (int)*p; }
#endif
/* *p > 0, *p < 0, *p > 0.5 (all false for a NaN) */
#if UT_FIXED_PATHS
static inline int dbl_gt0(const double *p) {
    uint32_t hi = DBL_HI(p);
    if ((int32_t)hi < 0) return 0;
    return hi < 0x7FF00000u ? (hi | DBL_LO(p)) != 0 : hi == 0x7FF00000u && !DBL_LO(p);
}
#else
static inline int dbl_gt0(const double *p) { return *p > 0; }
#endif
#if UT_FIXED_PATHS
static inline int dbl_lt0(const double *p) {
    uint32_t hi = DBL_HI(p), a = hi & 0x7FFFFFFF;
    if ((int32_t)hi >= 0) return 0;
    return a < 0x7FF00000u ? (a | DBL_LO(p)) != 0 : a == 0x7FF00000u && !DBL_LO(p);
}
#else
static inline int dbl_lt0(const double *p) { return *p < 0; }
#endif
#if UT_FIXED_PATHS
static inline int dbl_gt_half(const double *p) {
    uint32_t hi = DBL_HI(p);
    if ((int32_t)hi < (int32_t)0x3FE00000) return 0;
    if (hi < 0x7FF00000u) return hi > 0x3FE00000u || DBL_LO(p) != 0;
    return hi == 0x7FF00000u && !DBL_LO(p);
}
#else
static inline int dbl_gt_half(const double *p) { return *p > 0.5; }
#endif
/* a < b, a > b for two numbers that are not NaN or infinite; -0 equals +0.  (For those the
 * order of the bit patterns is the order of the numbers.) */
#if UT_FIXED_PATHS
static inline int dbl_finite2(const double *a, const double *b) {
    return (DBL_HI(a) & 0x7FF00000u) != 0x7FF00000u && (DBL_HI(b) & 0x7FF00000u) != 0x7FF00000u;
}
#else
static inline int dbl_finite2(const double *a, const double *b) { (void)a; (void)b; return 0; }  /* the callers then compare the doubles */
#endif
static inline int dbl_less_fin(const double *a, const double *b) {
    uint32_t ah = DBL_HI(a), bh = DBL_HI(b), al = DBL_LO(a), bl = DBL_LO(b);
    if ((int32_t)(ah ^ bh) < 0) return (int32_t)ah < 0 && (((ah | bh) << 1) | al | bl) != 0;
    if ((int32_t)ah < 0) return ah > bh || (ah == bh && al > bl);
    return ah < bh || (ah == bh && al < bl);
}
/* a < b as the language defines it, without a call in the usual case */
static inline int dbl_less(const double *a, const double *b) { return dbl_finite2(a, b) ? dbl_less_fin(a, b) : *a < *b; }
/* x + 0.5 floored, as a whole number: floor(*p + 0.5) when |*p| < 2^20; 0 if it is not that simple */
#if UT_FIXED_PATHS
static inline int dbl_round_int(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), a = hi & 0x7FFFFFFF, m, f;
    unsigned sh;
    int n;
    if (a >= 0x41300000u) return 0;             /* 2^20 and up, infinite, NaN */
    if (a < 0x3FE00000u) {
        /* |x| < 1/2: 0.  (But the double next below 1/2 plus 0.5 rounds up to 1.) */
        *out = hi == 0x3FDFFFFFu && lo == 0xFFFFFFFFu;
        return 1;
    }
    if (a < 0x3FF00000u) {                      /* 1/2 <= |x| < 1: 1, or 0 / -1 */
        if ((int32_t)hi >= 0) { *out = 1; return 1; }
        *out = (a == 0x3FE00000u && !lo) ? 0 : -1;
        return 1;
    }
    /* |x| = m.f with f the fraction: 20 - e bits of the high word and the low word */
    sh = 0x413 - (a >> 20);                     /* 1..20 */
    m = ((a & 0xFFFFF) | 0x100000);
    n = (int)(m >> sh);
    f = m & ((1u << sh) - 1);
    if ((int32_t)hi >= 0) {
        if (f >> (sh - 1)) n++;                 /* fraction >= 1/2 */
    } else {
        /* floor(-(n + fr) + 0.5): -n if fr <= 1/2, else -n - 1 */
        uint32_t half = 1u << (sh - 1);
        n = (f > half || (f == half && lo)) ? -n - 1 : -n;
    }
    *out = n;
    return 1;
}
#else
static inline int dbl_round_int(const double *p, int *out) { (void)p; (void)out; return 0; }
#endif
/* *x += *d; a zero is not added (x + 0 is x, except that -0 + +0 is +0) */
#if UT_FIXED_PATHS
static inline void dbl_acc(double *x, const double *d) {
    if ((DBL_LO(d) | (DBL_HI(d) << 1)) != 0) *x += *d;
    else if (DBL_HI(x) == 0x80000000u && !DBL_LO(x) && !DBL_HI(d)) ((DBits *)x)->w[1] = 0;
}
#else
static inline void dbl_acc(double *x, const double *d) { *x += *d; }
#endif
/* floor(x + 0.5) for |x| < 2^20 whose fraction is not within 2^-20 of one half; 0 otherwise.
 * For such an x and a whole number k, |k| < 2^20, the double computation floor((x + k) + 0.5)
 * gives exactly k + this (its two rounding errors are below 2^-31), whatever the binary
 * places of x: bounding boxes use it.  dbl_round_guard_any: the same in both programs (the 387 one uses it where
 * main.c's start-up test found the 387 slow, g_geo_int). */
static inline int dbl_round_guard_any(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), a = hi & 0x7FFFFFFF, mh, ip, fr;
    int e, s;
    int32_t d;
    if (a >= 0x41300000u) return 0;
    e = (int)(a >> 20) - 0x3FF;
    if (e < -32) { *out = 0; return 1; }        /* next to nothing: x + 0.5 is next to 0.5 */
    mh = (a & 0xFFFFF) | 0x100000;              /* |x| = mh:lo * 2^(e - 52) */
    ip = e >= 0 ? mh >> (20 - e) : 0;
    s = 20 - e;                                 /* the fraction starts s bits up in mh:lo */
    fr = s < 32 ? (lo >> s) | (mh << (32 - s)) : mh >> (s - 32);
    d = (int32_t)(fr - 0x80000000u);            /* fraction - 1/2, in units of 2^-32 */
    if (d > -0x1000 && d < 0x1000) return 0;
    *out = (int32_t)hi >= 0 ? (int)ip + (d >= 0) : d > 0 ? -(int)ip - 1 : -(int)ip;
    return 1;
}
/* floor(x) for |x| < 2^20 whose fraction is not within 2^-20 of 0 or 1 (a whole number fails); 0 otherwise
 * (gfx.c draw_solid at half scale) */
static inline int dbl_floor_guard_any(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), a = hi & 0x7FFFFFFF, mh, ip, fr;
    int e, s;
    if (a >= 0x41300000u) return 0;
    e = (int)(a >> 20) - 0x3FF;
    if (e < -20) return 0;                      /* |x| < 2^-20: next to 0 */
    mh = (a & 0xFFFFF) | 0x100000;              /* |x| = mh:lo * 2^(e - 52) */
    ip = e >= 0 ? mh >> (20 - e) : 0;
    s = 20 - e;                                 /* the fraction starts s bits up in mh:lo */
    fr = s < 32 ? (lo >> s) | (mh << (32 - s)) : mh >> (s - 32);
    if (fr < 0x1000u || fr > 0xFFFFF000u) return 0;
    *out = (int32_t)hi >= 0 ? (int)ip : -(int)ip - 1;
    return 1;
}
#if UT_FIXED_PATHS
static inline int dbl_round_guard(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), a = hi & 0x7FFFFFFF, mh, ip, fr;
    int e, s;
    int32_t d;
    if (a >= 0x41300000u) return 0;
    e = (int)(a >> 20) - 0x3FF;
    if (e < -32) { *out = 0; return 1; }        /* next to nothing: x + 0.5 is next to 0.5 */
    mh = (a & 0xFFFFF) | 0x100000;              /* |x| = mh:lo * 2^(e - 52) */
    ip = e >= 0 ? mh >> (20 - e) : 0;
    s = 20 - e;                                 /* the fraction starts s bits up in mh:lo */
    fr = s < 32 ? (lo >> s) | (mh << (32 - s)) : mh >> (s - 32);
    d = (int32_t)(fr - 0x80000000u);            /* fraction - 1/2, in units of 2^-32 */
    if (d > -0x1000 && d < 0x1000) return 0;
    *out = (int32_t)hi >= 0 ? (int)ip + (d >= 0) : d > 0 ? -(int)ip - 1 : -(int)ip;
    return 1;
}
#else
static inline int dbl_round_guard(const double *p, int *out) { (void)p; (void)out; return 0; }
#endif
/* floor(*p) and ceil(*p) as whole numbers, for |*p| < 2^20; 0 if it is not that simple */
#if UT_FIXED_PATHS
static inline int dbl_floor_int(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), a = hi & 0x7FFFFFFF, m;
    unsigned sh;
    int n, frac;
    if (a >= 0x41300000u) return 0;
    if (a < 0x3FF00000u) {
        *out = ((int32_t)hi < 0 && (a | lo)) ? -1 : 0;
        return 1;
    }
    sh = 0x413 - (a >> 20);
    m = ((a & 0xFFFFF) | 0x100000);
    n = (int)(m >> sh);
    frac = (m & ((1u << sh) - 1)) || lo;
    *out = (int32_t)hi < 0 ? -n - frac : n;
    return 1;
}
#else
static inline int dbl_floor_int(const double *p, int *out) { (void)p; (void)out; return 0; }
#endif
#if UT_FIXED_PATHS
static inline int dbl_ceil_int(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), a = hi & 0x7FFFFFFF, m;
    unsigned sh;
    int n, frac;
    if (a >= 0x41300000u) return 0;
    if (a < 0x3FF00000u) {
        *out = ((int32_t)hi >= 0 && (a | lo)) ? 1 : 0;
        return 1;
    }
    sh = 0x413 - (a >> 20);
    m = ((a & 0xFFFFF) | 0x100000);
    n = (int)(m >> sh);
    frac = (m & ((1u << sh) - 1)) || lo;
    *out = (int32_t)hi < 0 ? -n : n + frac;
    return 1;
}
#else
static inline int dbl_ceil_int(const double *p, int *out) { (void)p; (void)out; return 0; }
#endif

/* make sdl-check: every integer shortcut also does it the floating point way and compares
 * (the tours then run with "shortcut differs" lines counted) */
#ifdef UT_SELFCHECK
void selfcheck_fail(const char *what, int line);
#define SELFCHECK(cond, what) do { if (!(cond)) selfcheck_fail(what, __LINE__); } while (0)
#else
#define SELFCHECK(cond, what) ((void)0)
#endif

typedef struct ARow { int len, cap; RValue *v; } ARow;
typedef struct GMArray { int ref; int nrows; ARow *rows; } GMArray;

GMStr *str_new(const char *s, int len);
GMStr *str_newz(const char *s);
GMStr *str_alloc(int len);          /* uninitialised content, NUL placed at len */
void str_free(GMStr *s);
extern const GMStr *g_str_scanned;
static inline void str_ref(GMStr *s) { if (s->ref >= 0) s->ref++; }
static inline void str_unref(GMStr *s) { if (s->ref > 0 && --s->ref == 0) str_free(s); }

GMArray *arr_new(void);
void arr_free(GMArray *a);
static inline void arr_unref(GMArray *a) { if (--a->ref == 0) arr_free(a); }
GMArray *arr_copy(GMArray *a);
RValue *arr_slot(GMArray *a, int row, int col);           /* grows */
const RValue *arr_get(const GMArray *a, int row, int col); /* NULL if out of range */
int arr_len1d(const GMArray *a);

static inline void rv_release(RValue *v) {
    if (v->type == VT_STR) str_unref(v->s);
    else if (v->type == VT_ARR) arr_unref(v->a);
}
static inline void rv_addref(RValue *v) {
    if (v->type == VT_STR) str_ref(v->s);
    else if (v->type == VT_ARR) v->a->ref++;
}
static inline void rv_copy(RValue *dst, const RValue *src) { *dst = *src; rv_addref(dst); }
static inline void rv_assign(RValue *dst, const RValue *src) {
    RValue old = *dst; rv_copy(dst, src); rv_release(&old);
}
/* move: dst takes ownership of src's reference */
static inline void rv_move(RValue *dst, RValue *src) { RValue old = *dst; *dst = *src; rv_release(&old); }
static inline RValue rv_real(double d) { RValue v; v.r = d; v.type = VT_REAL; v.pad = 0; return v; }
static inline RValue rv_undef(void) { RValue v; v.r = 0; v.type = VT_UNDEF; v.pad = 0; return v; }
static inline RValue rv_str(GMStr *s) { RValue v; v.s = s; v.type = VT_STR; v.pad = 0; return v; } /* takes ref */
static inline void ret_real_d(RValue *r, double d) { r->r = d; r->type = VT_REAL; }
static inline void ret_int(RValue *r, int n) { dbl_set_int(&r->r, n); r->type = VT_REAL; }   /* a whole number */
/* ret_real(r, x): r = the number x.  An int that is not a constant goes through ret_int (no
 * int -> double conversion) where the integer shortcuts are used. */
#define ret_real(r, x) __builtin_choose_expr(UT_FIXED_PATHS && __builtin_types_compatible_p(__typeof__((x) + 0), int), \
        (__builtin_constant_p(x) ? ret_real_d((r), (double)(x)) : ret_int((r), (int)(x))), ret_real_d((r), (x)))
static inline void ret_str(RValue *r, GMStr *s) { r->s = s; r->type = VT_STR; }  /* takes ref */
void ret_cstr(RValue *r, const char *s);

double rv_num(const RValue *v);        /* real value (strings -> 0) */
int rv_int(const RValue *v);           /* rounded int */
int rv_truthy(const RValue *v);
GMStr *rv_tostr(const RValue *v);      /* new reference */
const char *rv_cstr(const RValue *v);  /* borrowed pointer or "" */
void real_to_string(double d, char *buf);  /* GM style formatting */
extern GMStr *g_empty_str;

/* --------------------------------------------------------------- variables */
/* Instance variables: open addressing table of RValues whose spare word (pad) holds the key
 * (0 = free entry).  Entries must therefore be written field by field (var_set, rv_set), never
 * by struct assignment.  An empty map points at one shared free entry, so a lookup never has to
 * test for "no table".
 * The key of variable slot s is (s + 1) * 40503 mod 65536, and it is its own hash: an object's
 * variables tend to be runs of neighbouring slots, which the multiplication spreads over the
 * table.  The byte code carries keys, not slots (conv/codegen.py). */
#define VAR_KEY(slot) ((int)((((unsigned)(slot) + 1) * 40503u) & 0xFFFF))
#define VAR_KEY_SLOT(key) ((int)(((unsigned)(key) * 30599u) & 0xFFFF) - 1)
typedef struct VarMap { RValue *e; int mask, n; } VarMap;
extern RValue g_var_none;
static inline void varmap_init(VarMap *m) { m->e = &g_var_none; m->mask = 0; m->n = 0; }
RValue *varmap_probe(VarMap *m, int key);  /* the rest of a lookup after a miss at the home entry */
RValue *varmap_add(VarMap *m, int key);    /* new entry (undefined); the key must not be present */
static inline RValue *varmap_find(VarMap *m, int slot) {
    int key = VAR_KEY(slot);
    RValue *e = &m->e[key & m->mask];
    return e->pad == key ? e : varmap_probe(m, key);
}
static inline RValue *varmap_get(VarMap *m, int slot) {   /* creates (undefined) */
    RValue *e = varmap_find(m, slot);
    return e ? e : varmap_add(m, VAR_KEY(slot));
}
void varmap_free(VarMap *m);
/* dst (a map entry) = src, references counted; the key in dst->pad stays */
static inline void var_set(RValue *dst, const RValue *src) {
    RValue old = *dst;
    rv_set(dst, src);
    rv_addref(dst);
    rv_release(&old);
}

/* --------------------------------------------------------------- instances */
typedef struct Instance {
    int id, obj;
    double x, y, xprevious, yprevious, xstart, ystart;
    double hspeed, vspeed, speed_, direction_, friction, gravity, gravity_direction;   /* speed_, direction_: see inst_speed() */
    double image_index, image_speed, image_xscale, image_yscale, image_angle, image_alpha;
    double depth;
    int image_blend, sprite_index, mask_index;
    double alarm[12];
    int alarm_mask;      /* bit i set while alarm[i] may be > 0 */
    int visible, solid, persistent;
    int active;          /* not deactivated */
    int marked;          /* destroyed */
    int path_index, path_endaction;
    double path_position, path_positionprevious, path_speed, path_scale, path_orientation;
    double path_xstart, path_ystart;
    int outside;
    int sd_stale;        /* speed_ and direction_ have not followed hspeed, vspeed yet */
    int trig_ok;         /* trig_cos, trig_sin are the cosine and sine of the direction trig_dir */
    double trig_dir, trig_cos, trig_sin;
#ifdef UT_SELFCHECK
    double chk_speed, chk_direction;    /* what they are when they follow at once */
#endif
    uint32_t serial;
    /* bbox cache (valid while the inputs below are unchanged) */
    double bc_x, bc_y, bc_xs, bc_ys, bc_ang;
    int bc_spr, bc_ok;
    double bc_l, bc_t, bc_r, bc_b;   /* (made from bi_l.. when first read: inst_bc_dbl) */
    int bi_l, bi_t, bi_r, bi_b;      /* the same box as integers; valid when bi_ok */
    int bi_ok, bc_lazy;              /* bc_lazy: bc_l.. not made yet (bi_ok holds) */
    /* collide.c reach_at: the far-apart tests' reach (from the mask and scales) and whole position (from
     * x and y), and what they were made from */
    uint64_t rq_x, rq_y, rq_xs, rq_ys;
    int rq_si, rq_rok, rq_fok, rq_fx, rq_fy;
    int64_t rq_r;
    /* step.c do_animation: whether (sprite an_spr1 - 1, object an_obj, sprite generation an_gen) is a one-frame sprite
     * of an object with no Animation End event (an_spr1 0: not known) */
    int an_spr1, an_obj;
    uint32_t an_gen;
    int an_one;
    /* four variables' entries a handler family may keep per instance (natives.c nv_ok): valid while nv_e0 is the
     * table and nv_tag the family and the table's number of entries */
    const struct RValue *nv_e0;
    int nv_tag;
    struct RValue *nv_v[4];
    VarMap vars;
    struct Instance *next, *prev;    /* global list, creation order */
    struct Instance *onext, *oprev;  /* object list */
    struct Instance *hnext;          /* id hash chain */
} Instance;

/* ------------------------------------------------------------------ events */
enum {
    EV_CREATE = 0, EV_DESTROY = 1, EV_ALARM0 = 2,
    EV_STEP_BEGIN = 14, EV_STEP = 15, EV_STEP_END = 16,
    EV_DRAW = 17, EV_DRAW_GUI, EV_DRAW_BEGIN, EV_DRAW_END, EV_DRAW_GUI_BEGIN, EV_DRAW_GUI_END,
    EV_PRE_DRAW, EV_POST_DRAW, EV_DRAW_RESIZE,
    EV_OTHER0 = 26,          /* other subtypes 0..25 -> 26..51 */
    EV_OTHER_CLOSE = 52,     /* 30 */
    EV_OTHER_VIEW = 53,      /* 40..47 outside view, 50..57 boundary view -> 53..68 */
    EV_OTHER_ASYNC = 69,     /* 60..75 -> 69..84 */
    EV_SLOTS = 85
};
#define EV_OTHER(n) (EV_OTHER0 + (n))
#define OTHER_OUTSIDE 0
#define OTHER_BOUNDARY 1
#define OTHER_GAME_START 2
#define OTHER_GAME_END 3
#define OTHER_ROOM_START 4
#define OTHER_ROOM_END 5
#define OTHER_ANIM_END 7
#define OTHER_PATH_END 8
#define OTHER_USER0 10

/* Events.  The tables come resolved through the parent chain from the converter
 * (conv/export_game.py: object_tables), in the layout they have here. */
typedef struct Handler {
    int16_t obj, slot;           /* object that defines it; slot, or -1 - list kind */
    int32_t sub;
    int32_t n;                   /* number of code entries */
    int32_t code;                /* the code entry (n == 1), else the first one in G.hcodes */
} Handler;
typedef struct SubEv { int32_t sub; int32_t h; } SubEv;   /* subtype (key, other object) -> handler index */
enum { SUB_KEY, SUB_KEY_PRESS, SUB_KEY_RELEASE, SUB_MOUSE, SUB_COLLISION, SUB_KINDS };

typedef struct Object {
    GMStr *name;
    int32_t depth;
    int16_t sprite, mask, parent;
    uint8_t visible, solid, persistent;
    uint8_t nev;                 /* events with a slot, own and inherited */
    int32_t pre, post;           /* number in parent-first order; the descendants are pre..post */
    uint32_t evmask[3];          /* bit per slot: has that event */
    const uint32_t *ev;          /* nev entries, by slot: slot << 24 | handler index */
    const SubEv *sub[SUB_KINDS]; /* keyboard, key press, key release, mouse, collision events */
    uint16_t nsub[SUB_KINDS];
    Instance *first, *last;
    int count;
} Object;

/* ------------------------------------------------------------------ assets */
typedef struct Gfx {
    uint32_t off, csize;
    uint16_t w, h;
    int16_t tx, ty;
    uint16_t bw, bh;
    uint8_t kind, flags;   /* flags: 1 dynamic, 2 opaque, 4 solid (single colour) */
    uint8_t solid;         /* the colour when flags & 4 */
    uint8_t *pix;     /* loaded pixels (w*h), NULL if not resident */
    uint32_t *srow;   /* h+1 indices into runs (opaque spans), NULL if opaque/none */
    uint16_t *runs;   /* pairs: x, length */
    uint32_t lru;
} Gfx;

typedef struct Sprite {
    GMStr *name;
    int w, h, ox, oy;
    int bl, br, bb, bt;   /* bbox margins */
    int bbox_mode, sep_masks;
    int nframes;
    int *frames;          /* gfx ids */
    int nmasks;
    const uint8_t *masks; /* nmasks * ((w+7)/8*h), loaded on demand */
    uint32_t mask_off;    /* file offset in GAME.DAT */
    int dynamic;          /* created at runtime */
} Sprite;

typedef struct Background { GMStr *name; int w, h, gfx; } Background;

typedef struct Glyph { int ch, x, y, w, h, shift, offset; } Glyph;
typedef struct Font {
    GMStr *name;
    int size, bold, italic, first, last;
    float sx, sy;
    int gfx;
    int nglyphs;
    Glyph *glyphs;
    Glyph *ascii[256];
    int line_h;
    uint32_t glyph_off;     /* the Japanese fonts: their glyph records' place in GAME.DAT, read at first use (glyphs NULL
                             * until then; font_glyphs_load, data.c) */
} Font;
void font_glyphs_load(Font *f);

typedef struct PathPt { float x, y, speed; } PathPt;
typedef struct Path {
    GMStr *name; int smooth, closed, precision, npts; PathPt *pts;
    /* computed */
    int n; double *px, *py, *ps, *dist; double length;
} Path;

/* dfile.c: the big data files read at random places through a few DOS handles */
typedef struct DFile DFile;
DFile *df_open(const char *path, int nh);
uint32_t df_read(DFile *f, uint32_t off, void *dst, uint32_t n);
uint32_t df_size(const DFile *f);

typedef struct Sound {
    GMStr *name;
    uint32_t kind;  /* 0 none, 1 sfx pcm8, 2 adpcm stream */
    float volume, pitch;
    uint32_t offset, length, rate, bits, loop_start, samples;
    int8_t *data;   /* loaded sfx */
    double gain;    /* asset gain */
    double apitch;  /* asset pitch */
} Sound;

typedef struct RoomView { int32_t enabled, x, y, w, h, px, py, pw, ph, bx, by, sx, sy, obj; } RoomView;
typedef struct RoomBg { int32_t enabled, fg, bg, x, y, htiled, vtiled, hspeed, vspeed, stretch; } RoomBg;
typedef struct RoomInst { int32_t x, y, obj; uint32_t id; int32_t code; float sx, sy; uint32_t color; float rot; int32_t precode; } RoomInst;
typedef struct RoomTile { int32_t x, y, bg, sx, sy, w, h, depth; uint32_t id; float scx, scy; uint32_t color; } RoomTile;

struct SavedRoom;
typedef struct Room {
    GMStr *name, *caption;
    int w, h, speed, persistent;
    uint32_t bgcolor;
    int draw_bgcolor, code, flags;
    /* file offsets in GAME.DAT of what is read when the room is entered: 8 RoomView and
     * 8 RoomBg, the instances, the tiles */
    uint32_t view_off;
    int ninst; uint32_t inst_off;
    int ntile; uint32_t tile_off;
    struct SavedRoom *saved;
} Room;

/* Code: the entry table is resident, the byte code itself is loaded page by page on demand
 * (code.c).  A page holds a few consecutive entries and their string literals. */
typedef struct CodeEnt { uint16_t page, off; uint8_t nlocals, pad; uint16_t pad2; } CodeEnt;
typedef struct CodePage {
    uint32_t stamp;          /* frame of the last use */
    uint32_t size;           /* bytes held */
    int32_t id;
    int32_t big;             /* takes a large share of the budget: dropped as soon as it has run */
    GMStr **strs;            /* string literals; an odd value = not made yet (see code_string) */
    const uint8_t *code;
} CodePage;
typedef struct PageRef { CodePage *p; uint32_t off, size; } PageRef;

/* ----------------------------------------------------------------- globals */
typedef struct Game {
    struct DFile *df;    /* GAME.DAT (dfile.c) */
    int nstr; GMStr **str;     /* names used by the data tables (not the code's literals) */
    int ncode; CodeEnt *code;
    int npages; PageRef *page;
    int code_depth;            /* most values one code entry keeps on the stack */
    int nconst; const double *consts;
    int nbifn; int nbivar;
    int *bivar_map;            /* game builtin var index -> internal id */
    void (**bifn)(RValue *, int, RValue *);
    GMStr **bifn_names;
    int nslots;                /* variable slots (the names stay in GAME.DAT: game_var_slot) */
    int nscripts; int *script_code; GMStr **script_names;
    int nobj; Object *obj;
    Handler *handlers; int nhandlers;
    const int32_t *hcodes;     /* code lists of the handlers that have several */
    int nroom; Room *room;
    int nroomorder; int *roomorder;
    int nspr; Sprite *spr;
    int nbg; Background *bg;
    int nfont; Font *font;
    int npath; Path *path;
    int nsnd; Sound *snd;
    int ngfx; Gfx *gfx;
    uint8_t pal[768];
    const uint8_t *inv565;     /* 65536 entries */
    GMStr *name;
    int win_w, win_h;
    int last_obj_id;
    uint32_t mask_base;
} Game;
extern Game G;

void fatal(const char *fmt, ...) __attribute__((noreturn));
void dbg(const char *fmt, ...);
void mem_note(const char *what);   /* -debug: print free memory */
extern int g_debug;
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t m);
void *xrealloc(void *p, size_t n);

/* data.c */
int game_load(const char *path);
void *game_read(uint32_t off, uint32_t size);   /* malloc'd copy of a GAME.DAT range */
void game_read_into(void *dst, uint32_t off, uint32_t size);
int game_section(const char *id, uint32_t *off, uint32_t *size);
int game_var_slot(const char *name);            /* first variable slot with this name, -1 if none */
const char *game_var_name(int slot);            /* for messages */
const uint8_t *sprite_masks(Sprite *s);
int find_object(const char *name);

/* code.c: code pages */
CodePage *code_page_load(int page);
static inline CodePage *code_page(int page) {
    extern uint32_t g_frame;
    CodePage *pg = G.page[page].p;
    if (!pg) pg = code_page_load(page);
    pg->stamp = g_frame;
    return pg;
}
GMStr *code_string(CodePage *pg, int idx);   /* makes the literal (the page keeps one reference) */
GMStr *code_literal(uint32_t src);           /* the literal stored at src (GMStr.src): a new reference */
void code_page_done(CodePage *pg);           /* a "big" page has finished running: drop it if nothing else runs it */
void code_set_budget(size_t bytes);
size_t code_mem_used(void);
const char *code_name(int ci);               /* for messages (read from GAME.DAT) */
void code_load_tables(void);

/* vm.c */
extern Instance *g_self, *g_other;
extern int g_event_obj, g_event_slot, g_event_sub;
void vm_init(void);
void vm_run(int code, Instance *self, Instance *other, int argc, RValue *args, RValue *result);
struct Handler;
void vm_run_event(struct Handler *h, int obj, Instance **list, int n);
void vm_run_event_cold(struct Handler *h, int obj, Instance **list, int n);   /* the same while g_vm_cold */
extern int g_vm_cold;
int vm_page_in_use(const CodePage *pg);
void vm_nskip_forget(CodePage *pg);       /* vm.c: the skipped-frame patches of a dropped page */
void vm_nskip_restore(void);              /* vm.c: their original bytes back (out of the Flowey fight) */
void vm_nskip_prepare(const Handler *h);  /* vm.c: a Draw event's code looked through for a skipped frame */
RValue *vm_global(int slot);
extern RValue *g_globals;
extern int g_vm_depth;
const char *vm_cur_code_name(void);

/* builtin variables (bvars.c) */
enum {
#define BV(n) BV_##n,
#include "bvars.def"
#undef BV
    BV_COUNT
};
int bvar_lookup(const char *name);
void bvar_get(Instance *inst, int id, int idx, RValue *out);
void bvar_set(Instance *inst, int id, int idx, const RValue *v);
int bvar_is_array(int id);
int bvar_field(int id, int write);   /* offset of the Instance double behind a plain variable, 0 if none */

/* builtins registry */
typedef void (*BuiltinFn)(RValue *ret, int argc, RValue *args);
BuiltinFn builtin_lookup(const char *name);

/* inst.c */
#define INST_ID_BASE 100000
Instance *inst_create(int obj, double x, double y, int id, int do_create, Instance *creator);
void inst_destroy(Instance *in, int run_event);
Instance *inst_by_id(int id);
Instance *inst_resolve_first(int target);    /* obj index / instance id / -1 / -2 */
int inst_collect(int target, Instance ***out); /* returns count; buffer valid until next call of same depth */
void inst_free_list(Instance **l);
Instance **inst_list_alloc(int n);           /* a list buffer for inst_free_list */
void inst_change(Instance *in, int obj, int perf);
extern unsigned long g_st_inst_changes;
void event_perform(Instance *in, Instance *other, int slot, int sub);
void event_perform_handler(Instance *in, Instance *other, Handler *h);
Handler *obj_handler_find(const Object *o, int slot);
/* the handler of an object for an event slot, own or inherited (NULL: none).  Mostly the answer
 * is "none", from the object's event mask. */
static inline Handler *obj_handler(int obj, int slot) {
    const Object *o;
    if ((unsigned)obj >= (unsigned)G.nobj) return NULL;
    o = &G.obj[obj];
    if (!((o->evmask[slot >> 5] >> (slot & 31)) & 1)) return NULL;
    return obj_handler_find(o, slot);
}
Handler *find_sub_handler(int obj, int kind, int sub);
static inline int handler_code(const Handler *h, int i) { return h->n == 1 ? h->code : G.hcodes[h->code + i]; }
int obj_is_a(int obj, int ancestor);
void inst_purge(void);
void inst_set_speed(Instance *in, double spd);
void inst_set_direction(Instance *in, double dir);
void inst_set_direction_only(Instance *in, double dir);  /* (inst.c: hspeed and vspeed not made - see there) */
void inst_set_hspeed(Instance *in, double hs);
void inst_set_vspeed(Instance *in, double vs);
void inst_set_hv(Instance *in, double hs, double vs);    /* both at once */
/* speed and direction follow hspeed and vspeed.  Where the integer shortcuts are used they
 * follow lazily: setting hspeed or vspeed marks them stale, and the square root and the
 * arctangent are computed when something reads them (most things that move never do).  All
 * reading and writing of the two goes through these. */
void inst_sync_sd(Instance *in);
static inline double *inst_speed(Instance *in) { if (in->sd_stale) inst_sync_sd(in); return &in->speed_; }
static inline double *inst_direction(Instance *in) { if (in->sd_stale) inst_sync_sd(in); return &in->direction_; }
extern Instance *g_inst_first, *g_inst_last;
extern int g_inst_count;
/* objects that have instances right now ("live"), sorted by Object.pre */
extern int *g_live_pre;
extern int g_nlive;
void inst_init(void);
/* The live objects that have a given kind of event, sorted by object index: the order a step
 * runs the event in.  A list can change while its events run, so the next object is looked up
 * again after each one (live_after). */
enum { LC_STEP_BEGIN, LC_STEP, LC_STEP_END, LC_KEY, LC_KEY_PRESS, LC_KEY_RELEASE, LC_OUTSIDE, LC_COLLISION, LC_COUNT };
typedef struct LiveList { int *obj; int n; } LiveList;
extern LiveList g_live_ev[LC_COUNT];
/* position of the first object with an index above o (hint: where the previous one was) */
static inline int live_after(const LiveList *l, int o, int pos) {
    if (pos > l->n) pos = l->n;
    while (pos > 0 && l->obj[pos - 1] > o) pos--;
    while (pos < l->n && l->obj[pos] <= o) pos++;
    return pos;
}
static inline int dbl_nonzero(const double *p) { const DBits *b = (const DBits *)p; return (b->w[0] | (b->w[1] << 1)) != 0; }
static inline __attribute__((always_inline)) int dbl_same(const double *p, const double *q) {
    const DBits *a = (const DBits *)p, *b = (const DBits *)q;
    return a->w[0] == b->w[0] && a->w[1] == b->w[1];
}
static inline void dbl_copy(double *dst, const double *src) {
    DBits *a = (DBits *)dst; const DBits *b = (const DBits *)src;
    a->w[0] = b->w[0]; a->w[1] = b->w[1];
}
/* The bounding box of an instance is cached with the values it was computed from; this is the
 * test that the cache (bc_l.., bi_l..) still holds: 1 = usable, 0 = no mask sprite. */
int inst_bbox_update(Instance *in);          /* computes the cached box; 0 = no mask sprite */
/* the box's doubles bc_l .. bc_b, made from the integers where the box was made as integers (a moving bullet's box is
 * made every step, mostly only for its integers' overlap tests) */
static inline void inst_bc_dbl(Instance *in) {
    if (__builtin_expect(in->bc_lazy, 0)) {
        in->bc_lazy = 0;
        dbl_set_int(&in->bc_l, in->bi_l);
        dbl_set_int(&in->bc_t, in->bi_t);
        dbl_set_int(&in->bc_r, in->bi_r);
        dbl_set_int(&in->bc_b, in->bi_b);
    }
}
static inline int inst_bbox_cached(Instance *in) {
    int si = in->mask_index >= 0 ? in->mask_index : in->sprite_index;
    if (in->bc_ok && in->bc_spr == si && dbl_same(&in->bc_x, &in->x) && dbl_same(&in->bc_y, &in->y) &&
        dbl_same(&in->bc_xs, &in->image_xscale) && dbl_same(&in->bc_ys, &in->image_yscale) &&
        dbl_same(&in->bc_ang, &in->image_angle))
        return 1;
    return inst_bbox_update(in);
}
/* a parked eye shot of the Lite / Plain Flowey fight (natives.c, spec 070): left alone by the step */
extern int g_park_obj;
static inline int inst_parked(const Instance *in) { return in->obj == g_park_obj && !in->visible; }
/* ---- a handler family's variables, kept per instance (natives.c).  nv_v holds the entries of up to four variables
 * (NULL: the instance has none of that name) for the family `who`.  A table never loses an entry, and one that has
 * gained an entry, or been made anew, has another count or address: the entries are good while both are the same. */
enum { NV_KNIFE = 1, NV_SHOT = 2, NV_HELIX = 3, NV_EMBER = 4, NV_CFIRE = 5 };
#define NV_TAG(who, in) ((who) << 20 | (in)->vars.n)
static inline int nv_ok(const Instance *in, int who) { return in->nv_e0 == in->vars.e && in->nv_tag == NV_TAG(who, in); }
/* the eye shots' (NV_SHOT): memorymode, size, active */
void shot_nv_fill(Instance *in);
static inline RValue **shot_nv(Instance *in) {
    if (__builtin_expect(!nv_ok(in, NV_SHOT), 0)) shot_nv_fill(in);
    return in->nv_v;
}
/* step.c, the outside pass: a parked shot whose test is left out - its memorymode is exactly 1: the event would only
 * set active and visible to 0, as they are */
static inline int inst_parked_out(Instance *in) {
    const RValue *mm;
    if (in->obj != g_park_obj || in->visible) return 0;
    mm = shot_nv(in)[0];
    return mm && mm->type == VT_REAL && DBL_HI(&mm->r) == 0x3FF00000u && !DBL_LO(&mm->r);
}
extern int g_next_inst_id;
extern uint32_t g_spr_gen;           /* bumped when a sprite slot's frames change at run time (bi_draw.c) */
void inst_set_depth(Instance *in, double d);
void inst_deactivate_all(int notme);
void inst_activate_all(void);
void inst_activate_object(int obj);
void inst_deactivate_object(int obj);
int inst_number(int obj);
void inst_detach(Instance *in);
void inst_attach(Instance *in);
int inst_id_exists_any(int id);

/* bbox / collision (collide.c) */
typedef struct BBox { double l, t, r, b; } BBox;
int inst_bbox(Instance *in, BBox *bb);
int inst_mask_sprite(Instance *in);
int collide_inst_inst(Instance *a, Instance *b);
int collide_inst_point(Instance *a, double x, double y);
int collide_inst_rect(Instance *a, double x1, double y1, double x2, double y2);
int collide_inst_circle(Instance *a, double x, double y, double r);
int collide_inst_line(Instance *a, double x1, double y1, double x2, double y2);

/* room.c */
typedef struct RTile {
    double x, y; int bg, sx, sy, w, h; double depth; int id; double scx, scy;
    uint32_t color; double alpha; int visible;
} RTile;
typedef struct RunRoom {
    int index;
    int w, h, speed, persistent;
    uint32_t bgcolor; int draw_bgcolor;
    struct { int visible, fg, index; double x, y; int htiled, vtiled; double hspeed, vspeed, xscale, yscale, alpha;
             uint32_t blend; int stretch; } bg[8];
    struct { int visible; double x, y, w, h; int px, py, pw, ph; double angle; int hborder, vborder, hspeed, vspeed, obj; } view[8];
    int views_enabled;
    RTile *tiles; int ntiles, captiles;
} RunRoom;
extern RunRoom R;
extern int g_room_goto;      /* pending room change, -1 none */
extern int g_view_current;
extern int g_game_end, g_game_restart;
void room_start_game(void);
void room_switch(int room);
void room_update_views(void);
int room_next_of(int r);
int room_prev_of(int r);
void room_set_persistent(int r, int p);

/* main loop (step.c) */
void game_step(void);
void game_draw(void);
extern uint32_t g_frame;
extern double g_current_time_ms;
extern int g_fps;

/* input */
int key_down(int vk);
int key_pressed(int vk);
int key_released(int vk);
void input_frame(void);
void input_clear(int vk);
void input_sim(int vk, int down);
extern int g_last_key;

/* audio.c */
void audio_init(int rate, int stereo);
void audio_update(void);
int audio_play(int snd, int prio, int loop);
void audio_stop(int id);
void audio_stop_all(void);
int audio_is_playing(int id);
void audio_pause(int id, int pause);
void audio_pause_all(int pause);
void audio_gain(int id, double vol, double ms);
double audio_get_gain(int id);
void audio_pitch(int id, double p);
double audio_get_pitch(int id);
double audio_get_pos(int id);
void audio_set_pos(int id, double secs);
void audio_mix(int16_t *out, int frames);
void audio_pump(void);   /* main.c: top up the sound card buffer now */
extern int g_audio_rate;

/* gfx (gfx.c) */
uint8_t *gfx_pixels(int gid);
void gfx_init(void);
uint8_t col_index(uint32_t gmcol);   /* BGR -> palette index */
uint32_t index_col(uint8_t idx);

/* files */
FILE *gm_fopen(const char *gmname, const char *mode);
int gm_file_exists(const char *gmname);
int gm_file_delete(const char *gmname);
int gm_file_rename(const char *a, const char *b);
extern char g_save_dir[256];
extern char g_data_dir[256];
/* disk reads by file, for the frame-time log (-ftlog): 0 GAME.DAT, 1 GFX.DAT, 2 SFX.DAT, 3 MUSIC.DAT */
typedef struct { unsigned long n, bytes, ms; } IoStat;
extern IoStat g_io[4];
void game_vars_release(void);
uint32_t plat_time_ms(void);

/* random */
double gm_random(double n);
void gm_randomize(void);

#endif
