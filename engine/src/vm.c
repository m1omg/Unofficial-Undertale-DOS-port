/* GML byte code interpreter (instruction set: conv/opcodes.py).
 *
 * Built for slow machines, a 386 with a 387 in particular:
 *  - threaded dispatch (computed goto), the instruction pointer and the stack pointer live in
 *    registers, no per-instruction checks;
 *  - the value stack grows downwards: the arguments of a call, pushed last first by the GML
 *    compiler, are then already the forward array a builtin or script expects;
 *  - values are moved, tested and (where the outcome is certain) compared as 32-bit words; the
 *    FPU is left with the arithmetic itself;
 *  - compare-and-branch, arithmetic with a constant and "variable = constant" are single
 *    instructions (fused by the converter).
 */
#include "gm.h"
#include "opcodes.h"

#define STACK_MAX 2048      /* values */
#define LOCALS_MAX 4096
#define ENV_MAX 512
#define DEPTH_MAX 400

static RValue vstack[STACK_MAX];
static RValue *g_sp = vstack + STACK_MAX;      /* top of the value stack between instructions of a caller */
static RValue locals_stack[LOCALS_MAX];
static RValue *g_lp = locals_stack;

typedef struct Env { Instance **list; int n, pos; Instance *self, *other; } Env;
static Env envs[ENV_MAX];
static int nenv;

/* One record per running code entry (g_vm_depth of them).  A script called by a script runs in
 * the same interpreter loop: the caller's state waits in its record meanwhile. */
typedef struct Frame {
    CodePage *pg;            /* page and index of the entry: for the page cache and for messages */
    int code;
    const uint8_t *ip;       /* the caller's CALL instruction */
    RValue *locals, *stack_base, *result, *args;
    int argc, env_base;
} Frame;
static Frame frames[DEPTH_MAX + 1];

Instance *g_self, *g_other;
RValue *g_globals;
RValue *g_args;
int g_argc;
int g_vm_depth;
int g_event_obj = -1, g_event_slot = -1, g_event_sub = 0;
static RValue *stack_low;              /* a running entry must stay above this ... */
static RValue *stack_enter;            /* ... and can start only above this */
/* per builtin variable of the game: Instance offset of a plain double (1..0x7FFF),
 * for reading also 0x8000 + n for argument<n>; 0 = go through bvar_get / bvar_set */
static uint16_t *bv_get, *bv_set;
/* (natives2.c, the still text option: during one writer's Draw event its hspeed and vspeed are read through bvar_get,
 * which reads them as 0 for that writer, instead of from the instance directly; vm_still_motion(0) puts it back) */
static int bvi_hs = -1, bvi_vs = -1;
static uint16_t bvs_hs, bvs_vs;
void vm_still_motion(int on) {
    if (bvi_hs < 0 || bvi_vs < 0) return;
    if (on) { bvs_hs = bv_get[bvi_hs]; bvs_vs = bv_get[bvi_vs]; bv_get[bvi_hs] = bv_get[bvi_vs] = 0; }
    else { bv_get[bvi_hs] = bvs_hs; bv_get[bvi_vs] = bvs_vs; }
}

unsigned long g_vm_icount;
unsigned long g_vm_opcount[128];

const char *vm_cur_code_name(void) { return g_vm_depth > 0 ? code_name(frames[g_vm_depth - 1].code) : ""; }
/* is a code entry of this page running (or waiting for a call to return)? */
int vm_page_in_use(const CodePage *pg) {
    int d;
    for (d = 0; d < g_vm_depth; d++)
        if (frames[d].pg == pg) return 1;
    return 0;
}

/* ---------------------------------------------------------------- numbers as bits */
#define D_ONE_HI 0x3FF00000u
#define D_HALF_HI 0x3FE00000u
#define D_INF_HI 0x7FF00000u

/* key of the high word: grows with the number (for anything that is not a NaN) */
static inline int32_t hkey(uint32_t hi) { return (int32_t)(hi ^ (uint32_t)(((int32_t)hi >> 31) & 0x7FFFFFFF)); }
#define KEY_NEG_INF ((int32_t)0x800FFFFF)

static inline void set_real_bits(RValue *v, uint32_t hi) { RV_LO(v) = 0; RV_HI(v) = hi; v->type = VT_REAL; }
static inline void set_bool(RValue *v, int t) { set_real_bits(v, t ? D_ONE_HI : 0); }

/* real > 0.5 */
static inline int real_truthy(const RValue *v) {
    uint32_t hi = RV_HI(v);
    if ((int32_t)hi < (int32_t)D_HALF_HI) return 0;            /* below 0.5, zero, negative */
    if (hi < D_INF_HI) return hi > D_HALF_HI || RV_LO(v) != 0;
    return hi == D_INF_HI && RV_LO(v) == 0;                     /* +inf yes, NaN no */
}
static inline int truthy(const RValue *v) { return v->type == VT_REAL && real_truthy(v); }

/* (int)d of a C cast: truncation; small magnitudes without the FPU */
static inline int real_to_int(const RValue *v) { return dbl_trunc(&v->r); }
static inline int to_int(const RValue *v) { return v->type == VT_REAL ? real_to_int(v) : 0; }

/* trunc() */
static inline void real_trunc(RValue *v) {
    uint32_t hi = RV_HI(v), a = hi & 0x7FFFFFFF;
    int e;
    if (a >= 0x43300000u) return;                               /* 2^52 and up, inf, NaN: integral already */
    if (a < D_ONE_HI) { RV_HI(v) = hi & 0x80000000u; RV_LO(v) = 0; return; }
    e = (int)(a >> 20) - 1023;
    if (e <= 20) {
        RV_HI(v) = hi & ~((1u << (20 - e)) - 1);
        RV_LO(v) = 0;
    } else {
        RV_LO(v) &= ~((1u << (52 - e)) - 1);
    }
}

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

/* Arithmetic with a whole-number constant on a variable that holds a small whole number (loop
 * counters, timers, indices: most of them): done on the integers.  0: not such a value, the
 * caller does it in floating point.  The results are the doubles the floating point operation
 * gives, also in the sign of a zero. */
static inline int add_small_(RValue *v, int k) {
    int n;
    if (!bits_get_int(RV_HI(v), RV_LO(v), &n)) return 0;
    n += k;
    if ((unsigned)(n + SMALL_INT_MAX) > 2u * SMALL_INT_MAX) return 0;
    RV_HI(v) = int_dhi(n);
    return 1;
}
/* times (j > 0) or divided by (j < 0) 2^|j|, negated if neg: for any number whose exponent
 * allows it, only the exponent field and the sign change.  0: not such a number. */
static inline int scale_pow2(RValue *v, int j, int neg) {
    uint32_t hi = RV_HI(v), e = (hi >> 20) & 0x7FF;
    if (e - 64u < 0x7FFu - 128u) RV_HI(v) = (hi + ((uint32_t)j << 20)) ^ (neg ? 0x80000000u : 0);   /* e in 64..1982 */
    else if (!((hi << 1) | RV_LO(v))) RV_HI(v) = hi ^ (neg ? 0x80000000u : 0);                      /* a zero */
    else return 0;
    return 1;
}
/* k = +-2^j (0 <= j <= 15): j, else -1 */
static inline int pow2_of(int k) {
    unsigned u = k < 0 ? 0u - (unsigned)k : (unsigned)k;
    if (!u || (u & (u - 1))) return -1;
    return u < 256 ? g_log2tab[u] : 8 + g_log2tab[u >> 8];
}
static inline int mul_small_(RValue *v, int k) {
    int n, j = pow2_of(k);
    if (j >= 0 && scale_pow2(v, j, k < 0)) return 1;
    if (!bits_get_int(RV_HI(v), RV_LO(v), &n)) return 0;
    if ((unsigned)(n + 0x7FFF) > 0xFFFEu) return 0;         /* the product stays in 32 bits */
    if (!n || !k) { RV_HI(v) = ((n < 0) != (k < 0)) ? 0x80000000u : 0; return 1; }
    n *= k;
    if ((unsigned)(n + SMALL_INT_MAX) > 2u * SMALL_INT_MAX) { v->r = (double)n; return 1; }
    RV_HI(v) = int_dhi(n);
    return 1;
}
static inline int div_small_(RValue *v, int k) {    /* k != 0 */
    int n, j = pow2_of(k);
    if (j >= 0 && scale_pow2(v, -j, k < 0)) return 1;
    if (!bits_get_int(RV_HI(v), RV_LO(v), &n)) return 0;
    if (!n) { RV_HI(v) = k < 0 ? 0x80000000u : 0; return 1; }
    if (n % k) return 0;                            /* not a whole quotient */
    RV_HI(v) = int_dhi(n / k);
    return 1;
}
#ifdef UT_SELFCHECK
static int add_small(RValue *v, int k) { double w = v->r + (double)k; int r = add_small_(v, k); SELFCHECK(!r || dbl_same(&w, &v->r), "add"); return r; }
static int mul_small(RValue *v, int k) { double w = v->r * (double)k; int r = mul_small_(v, k); SELFCHECK(!r || dbl_same(&w, &v->r), "mul"); return r; }
static int div_small(RValue *v, int k) { double w = v->r / (double)k; int r = div_small_(v, k); SELFCHECK(!r || dbl_same(&w, &v->r), "div"); return r; }
#else
#define add_small add_small_
#define mul_small mul_small_
#define div_small div_small_
#endif
/* Against a small integer k: decided from the high word unless the value is within 2e-5 of k.
 * immtab[k - IMM_MIN]: high word of k (the low one is 0), keys of the high words of k + 2e-5
 * and k - 2e-5.  Instructions carry k as a byte offset into the table. */
typedef struct ImmCmp { uint32_t hi; int32_t above, below, pad; } ImmCmp;
static ImmCmp immtab[IMM_N];
#define IMM_AT(off) ((const ImmCmp *)((const char *)immtab + (off)))
#define IMM_VALUE(off) ((int)(off) / IMM_SIZE + IMM_MIN)
/* two reals: identical bits are equal; high words 64 steps apart with one magnitude of 1 or more
 * are more than 3e-5 apart */
/* the cases the bits do not decide at once: two whole numbers that are close (large counts,
 * instance ids) are still compared as integers; the rest by their difference */
static int cmp3_slow(const RValue *a, const RValue *b) {
    int x, y;
    if (UT_FIXED_PATHS && bits_get_int(RV_HI(a), RV_LO(a), &x) && bits_get_int(RV_HI(b), RV_LO(b), &y)) {
        SELFCHECK((x < y ? -1 : x > y) == (fabs(a->r - b->r) < 0.00001 ? 0 : (a->r - b->r < 0 ? -1 : 1)), "cmp whole numbers");
        return x < y ? -1 : x > y;
    }
    return cmp3_fpu(a->r, b->r);
}
static inline __attribute__((always_inline)) int cmp3_real(const RValue *a, const RValue *b) {
    uint32_t ha = RV_HI(a), hb = RV_HI(b);
    uint32_t aa = ha & 0x7FFFFFFF, ab = hb & 0x7FFFFFFF;
    if (aa < D_INF_HI && ab < D_INF_HI) {
        if (ha == hb) {
            if (RV_LO(a) == RV_LO(b)) return 0;
        } else if (aa >= D_ONE_HI || ab >= D_ONE_HI) {
            int32_t ka = hkey(ha), kb = hkey(hb);
            if (ka > kb) { if ((uint32_t)ka - (uint32_t)kb >= 64) return 1; }
            else if ((uint32_t)kb - (uint32_t)ka >= 64) return -1;
        } else if (UT_FIXED_PATHS) {
            /* both below 1, one of them 0 (a fraction against zero): the difference is the
             * other one, or minus it */
            if (!(aa | RV_LO(a))) {
                int c = -cmp3_bits(b->r);
                SELFCHECK(c == (fabs(a->r - b->r) < 0.00001 ? 0 : (a->r - b->r < 0 ? -1 : 1)), "cmp with 0");
                return c;
            }
            if (!(ab | RV_LO(b))) {
                SELFCHECK(cmp3_bits(a->r) == (fabs(a->r - b->r) < 0.00001 ? 0 : (a->r - b->r < 0 ? -1 : 1)), "cmp with 0");
                return cmp3_bits(a->r);
            }
        }
    }
    return cmp3_slow(a, b);
}
/* bit (c + 1) says whether comparison 1 LT .. 6 GT holds for the three-way result c */
static const uint8_t holds_mask[8] = { 0, 1, 3, 2, 5, 6, 4, 0 };
#define HOLDS_LT(c) ((c) < 0)
#define HOLDS_LE(c) ((c) <= 0)
#define HOLDS_EQ(c) ((c) == 0)
#define HOLDS_NE(c) ((c) != 0)
#define HOLDS_GE(c) ((c) >= 0)
#define HOLDS_GT(c) ((c) > 0)
/* strcmp(x, y) == 0 */
static inline int str_same(const char *x, const char *y) {
    if (x[0] != y[0]) return 0;
    if (!x[0]) return 1;
    if (x[1] != y[1]) return 0;
    if (!x[1]) return 1;
    return strcmp(x + 2, y + 2) == 0;
}
static inline int cmp_holds(int c, int kind) {
    switch (kind) {
    case 1: return c < 0;
    case 2: return c <= 0;
    case 3: return c == 0;
    case 4: return c != 0;
    case 5: return c >= 0;
    default: return c > 0;
    }
}

/* ---------------------------------------------------------------- helpers */
static inline int is_ref(int type) { return (unsigned)(type - 1) < 2u; }   /* string or array */
static inline void val_release(RValue *v) { if (is_ref(v->type)) rv_release(v); }
static inline void val_addref(RValue *v) { if (is_ref(v->type)) rv_addref(v); }
/* dst (a variable) takes over src's value and reference; dst->pad, the key when dst is an entry
 * of an instance's variable table, stays */
static inline void val_move(RValue *dst, RValue *src) {
    int ot = dst->type;
    void *op = dst->p;
    rv_set(dst, src);
    if (is_ref(ot)) { RValue o; o.p = op; o.type = ot; rv_release(&o); }
}

void vm_init(void) {
    int i;
    g_globals = (RValue *)xmalloc(sizeof(RValue) * (G.nslots + 1));
    for (i = 0; i <= G.nslots; i++) g_globals[i] = rv_undef();
    for (i = 0; i < IMM_N; i++) {
        RValue v;
        v.r = (double)(i + IMM_MIN);
        immtab[i].hi = RV_HI(&v);
        v.r = (double)(i + IMM_MIN) + 0.00002;
        immtab[i].above = hkey(RV_HI(&v));
        v.r = (double)(i + IMM_MIN) - 0.00002;
        immtab[i].below = hkey(RV_HI(&v));
    }
    bv_get = (uint16_t *)xcalloc(G.nbivar + 1, sizeof(uint16_t));
    bv_set = (uint16_t *)xcalloc(G.nbivar + 1, sizeof(uint16_t));
    for (i = 0; i < G.nbivar; i++) {
        int id = G.bivar_map[i];
        bv_get[i] = (uint16_t)bvar_field(id, 0);
        bv_set[i] = (uint16_t)bvar_field(id, 1);
        if (id >= BV_argument0 && id <= BV_argument15) bv_get[i] = (uint16_t)(0x8000 + id - BV_argument0);
        if (id == BV_hspeed) bvi_hs = i;
        if (id == BV_vspeed) bvi_vs = i;
    }
    i = G.code_depth + 8;
    if (i < 64) i = 64;
    stack_low = vstack + i;
    stack_enter = stack_low + i;
    { void natives_init(void); natives_init(); }
    { void natives2_init(void); natives2_init(); }
    { void natives3_init(void); natives3_init(); }
}
RValue *vm_global(int slot) { return &g_globals[slot]; }

static int warned_unset;
static void warn_unset(Instance *in, int slot) {
    if (g_debug && warned_unset < 200) {
        warned_unset++;
        fprintf(stderr, "[vm] read unset var %s (inst %d %s) in %s\n",
                game_var_name(slot), in ? in->id : -1,
                in ? G.obj[in->obj].name->s : "-", vm_cur_code_name());
    }
}

/* value of an instance variable into *out (0 when it does not exist) */
static void read_var(Instance *in, int slot, RValue *out) {
    RValue *v = in ? varmap_find(&in->vars, slot) : NULL;
    if (v) { rv_set(out, v); val_addref(out); }
    else { set_real_bits(out, 0); warn_unset(in, slot); }
}

/* target resolution: 1 = instance, 2 = global, 3 = local, 0 = none */
static int resolve_target(const RValue *tv, Instance **out) {
    int t = to_int(tv);
    *out = NULL;
    if (t == -1) { *out = g_self; return g_self ? 1 : 0; }
    if (t == -2) { *out = g_other; return g_other ? 1 : 0; }
    if (t == -5) return 2;
    if (t == -7) return 3;
    if (t >= INST_ID_BASE) { *out = inst_by_id(t); return *out ? 1 : 0; }
    if (t >= 0 || t == -3) { *out = inst_resolve_first(t); return *out ? 1 : 0; }
    return 0;
}

/* assign to every instance designated by target (obj index => all instances) */
static void assign_all(int target, int a, int b, const RValue *v) {
    Instance **list;
    int n, i;
    if (target == -1 || target == -2 || target >= INST_ID_BASE) {
        Instance *in = target == -1 ? g_self : target == -2 ? g_other : inst_by_id(target);
        if (!in) return;
        if (a & 1) bvar_set(in, G.bivar_map[b], -1, v);
        else var_set(varmap_get(&in->vars, b), v);
        return;
    }
    if (target == -5) { rv_assign(&g_globals[b], v); return; }
    n = inst_collect(target, &list);
    for (i = 0; i < n; i++) {
        if (a & 1) bvar_set(list[i], G.bivar_map[b], -1, v);
        else var_set(varmap_get(&list[i]->vars, b), v);
    }
    inst_free_list(list);
}

/* general comparison: the result (0/1) replaces *a, which is released */
static void cmp_values(RValue *a, const RValue *b, int kind) {
    int res = 0;
    if (a->type == VT_REAL && b->type == VT_REAL) {
        res = cmp_holds(cmp3_real(a, b), kind);
    } else if (a->type == VT_STR && b->type == VT_STR) {
        res = cmp_holds(strcmp(a->s->s, b->s->s), kind);
    } else {
        int eq;
        if (a->type == VT_UNDEF || b->type == VT_UNDEF) eq = a->type == b->type;
        else if (a->type == VT_ARR && b->type == VT_ARR) eq = a->a == b->a;
        else eq = 0;
        if (kind == 3) res = eq;
        else if (kind == 4) res = !eq;
        else {
            /* mixed ordering: real < string */
            int c = a->type == b->type ? 0 : (a->type < b->type ? -1 : 1);
            switch (kind) {
            case 1: res = c < 0; break;
            case 2: res = c <= 0; break;
            case 5: res = c >= 0; break;
            case 6: res = c > 0; break;
            }
        }
    }
    val_release(a);
    set_bool(a, res);
}

static void arith(RValue *a, RValue *b, int op) {
    if (a->type == VT_REAL && b->type == VT_REAL) {
        double x = a->r, y = b->r;
        switch (op) {
        case OP_ADD: x += y; break;
        case OP_SUB: x -= y; break;
        case OP_MUL: x *= y; break;
        case OP_DIV: x = y != 0 ? x / y : 0; break;
        case OP_REM: x = y != 0 ? trunc(x / y) : 0; break;
        case OP_MOD: x = y != 0 ? fmod(x, y) : 0; break;
        case OP_AND: x = (double)((int64_t)x & (int64_t)y); break;
        case OP_OR: x = (double)((int64_t)x | (int64_t)y); break;
        case OP_XOR: x = (double)((int64_t)x ^ (int64_t)y); break;
        case OP_SHL: x = (double)((int64_t)x << ((int64_t)y & 63)); break;
        case OP_SHR: x = (double)((int64_t)x >> ((int64_t)y & 63)); break;
        }
        a->r = x;
        return;
    }
    if (op == OP_ADD && (a->type == VT_STR || b->type == VT_STR)) {
        GMStr *sa = rv_tostr(a), *sb = rv_tostr(b);
        GMStr *r = str_alloc(sa->len + sb->len);
        memcpy(r->s, sa->s, sa->len);
        memcpy(r->s + sa->len, sb->s, sb->len);
        str_unref(sa);
        str_unref(sb);
        rv_release(a);
        rv_release(b);
        *a = rv_str(r);
        b->type = VT_REAL;
        return;
    }
    if (op == OP_MUL && a->type == VT_STR && b->type == VT_REAL) {
        int n = (int)b->r, i;
        GMStr *r;
        if (n < 0) n = 0;
        r = str_alloc(a->s->len * n);
        for (i = 0; i < n; i++) memcpy(r->s + i * a->s->len, a->s->s, a->s->len);
        rv_release(a);
        *a = rv_str(r);
        return;
    }
    {
        double x = rv_num(a), y = rv_num(b);
        RValue t;
        rv_release(a);
        rv_release(b);
        b->type = VT_REAL;
        t = rv_real(x);
        *a = t;
        b->r = y;
        arith(a, b, op);
    }
}
/* top (sp[0]) and the value below it: the result replaces the lower one; returns the new top */
static RValue *arith2(RValue *sp, int op) {
    arith(sp + 1, sp, op);
    val_release(sp);
    return sp + 1;
}
/* the same with a constant as the right operand */
static void arith_imm(RValue *sp, int op, int k) {
    RValue t = rv_real(int_dbl(k));
    arith(sp, &t, op);
}

static GMArray *ensure_array(RValue *c) {
    if (c->type != VT_ARR) {
        rv_release(c);
        c->a = arr_new();
        c->type = VT_ARR;
    } else if (c->a->ref > 1) {
        GMArray *n = arr_copy(c->a);
        c->a->ref--;
        c->a = n;
    }
    return c->a;
}

/* element idx of the array in variable *c (NULL: there is no such variable) -> *out */
static void arr_read(const RValue *c, int idx, RValue *out) {
    if (c && c->type == VT_ARR) {
        const RValue *e = arr_get(c->a, idx / 32000, idx % 32000);
        if (e) rv_copy(out, e);
        else *out = rv_real(0);
    } else if (c && idx == 0 && c->type != VT_UNDEF) {
        rv_copy(out, c);
    } else {
        *out = rv_real(0);
    }
}
/* element idx of the array in variable *c takes over *v */
static void arr_write(RValue *c, int idx, RValue *v) {
    GMArray *arr = ensure_array(c);
    rv_move(arr_slot(arr, idx / 32000, idx % 32000), v);
}

static uint8_t warned_fn[1024];
static void call_unimplemented(int b) {
    if (b < 1024 && !warned_fn[b]) {
        warned_fn[b] = 1;
        fprintf(stderr, "[vm] unimplemented function %s (in %s)\n", G.bifn_names[b]->s, vm_cur_code_name());
    }
}

/* ---- the rarer instructions, out of line.  sp convention: sp[0] is the top of the stack. */

/* PUSHV_STK: the instance on top is replaced by its variable */
static void op_pushv_stk(RValue *sp, int a, int b) {
    Instance *in;
    RValue tmp = *sp;
    int k = resolve_target(&tmp, &in);
    rv_release(&tmp);
    if (k == 2) rv_copy(sp, &g_globals[b]);
    else if (k == 1) {
        if (a & 1) bvar_get(in, G.bivar_map[b], -1, sp);
        else read_var(in, b, sp);
    } else *sp = rv_real(0);
}
/* PUSHV_ARR: sp[0] = index, sp[1] = instance; the element is left in sp[1] */
static void op_pushv_arr(RValue *sp, RValue *locals, int a, int b) {
    int idx, row, col, k;
    Instance *in = NULL;
    const RValue *c = NULL;
    RValue tmp;
    RValue *out = sp + 1;
    idx = to_int(sp);
    val_release(sp);
    tmp = *out;
    row = idx / 32000;
    col = idx % 32000;
    if (a & 2) { c = &locals[b]; rv_release(&tmp); }
    else {
        k = resolve_target(&tmp, &in);
        rv_release(&tmp);
        if (k == 2) c = &g_globals[b];
        else if (k == 3) c = &locals[b];
        else if (k == 1) {
            if (a & 1) { bvar_get(in, G.bivar_map[b], idx, out); return; }
            c = varmap_find(&in->vars, b);
        }
    }
    if (c && c->type == VT_ARR) {
        const RValue *e = arr_get(c->a, row, col);
        if (e) rv_copy(out, e);
        else *out = rv_real(0);
    } else if (c && idx == 0 && c->type != VT_UNDEF) {
        rv_copy(out, c);
    } else {
        *out = rv_real(0);
    }
}
/* POP_STK: two values are consumed */
static void op_pop_stk(RValue *sp, int a, int b) {
    RValue v, t;
    if (a & 4) { v = sp[0]; t = sp[1]; }
    else { t = sp[0]; v = sp[1]; }
    assign_all(to_int(&t), a, b, &v);
    rv_release(&t);
    rv_release(&v);
}
/* POP_ARR: three values are consumed */
static void op_pop_arr(RValue *sp, RValue *locals, int a, int b) {
    RValue v, t, ix;
    int idx, k;
    Instance *in = NULL;
    RValue *c = NULL;
    if (a & 4) { v = sp[0]; ix = sp[1]; t = sp[2]; }
    else { ix = sp[0]; t = sp[1]; v = sp[2]; }
    idx = to_int(&ix);
    rv_release(&ix);
    if (a & 2) c = &locals[b];
    else {
        k = resolve_target(&t, &in);
        if (k == 2) c = &g_globals[b];
        else if (k == 3) c = &locals[b];
        else if (k == 1) {
            if (a & 1) { bvar_set(in, G.bivar_map[b], idx, &v); rv_release(&v); rv_release(&t); return; }
            c = varmap_get(&in->vars, b);
        }
        /* an object without instances: the assignment is dropped */
    }
    rv_release(&t);
    if (c) {
        GMArray *arr = ensure_array(c);
        rv_move(arr_slot(arr, idx / 32000, idx % 32000), &v);
    } else rv_release(&v);
}
/* comparison of *a with *b where not both are real: does condition cond hold? (*a is released) */
static int cmp_general(RValue *a, const RValue *b, int cond) {
    cmp_values(a, b, cond);
    return RV_HI(a) != 0;
}
/* the same for a variable (not consumed) against an integer */
static int cmp_var_imm(const RValue *v, int k, int cond) {
    RValue l, r = rv_real(int_dbl(k));
    rv_copy(&l, v);
    return cmp_general(&l, &r, cond);
}
/* with (target): returns 0 when there is nothing to run the body on */
static int op_pushenv(RValue *sp) {
    Instance **list = NULL;
    int n, t = to_int(sp);
    val_release(sp);
    if (t == -5 || t == -4) n = 0;
    else n = inst_collect(t, &list);
    if (n == 0) return 0;
    if (nenv >= ENV_MAX) fatal("with nesting too deep");
    envs[nenv].list = list;
    envs[nenv].n = n;
    envs[nenv].pos = 0;
    envs[nenv].self = g_self;
    envs[nenv].other = g_other;
    nenv++;
    g_other = g_self;
    g_self = list[0];
    return 1;
}
/* end of a with body: 1 = run it again for the next instance */
static int op_popenv(int loop) {
    Env *e = &envs[nenv - 1];
    if (loop) {
        e->pos++;
        while (e->pos < e->n && (e->list[e->pos]->marked || !e->list[e->pos]->active)) e->pos++;
        if (e->pos < e->n) {
            g_self = e->list[e->pos];
            return 1;
        }
    }
    g_self = e->self;
    g_other = e->other;
    inst_free_list(e->list);
    nenv--;
    return 0;
}

/* ---------------------------------------------------------------- skipped frames of the last Flowey fight
 * On a skipped frame (g_null_render) the Draw events run for their game logic and a draw call
 * draws nothing, but its arguments are worked out all the same: in the last Flowey fight about 60
 * sprite draws a frame with sines and cosines of the breathing body parts in their arguments.
 * There (g_nskip_on, set by ffast.c while the fight has the reduced picture) the pages of the code
 * that runs on a skipped frame are looked through once: a sprite draw (draw_sprite,
 * draw_sprite_ext ...: nothing at all on a skipped frame) whose arguments only read variables and
 * constants, do arithmetic and call pure functions (sin, cos, min, max, colours ...; not random)
 * gets its first instruction replaced by OP_NSKIP.  On a skipped frame that instruction jumps
 * over the arguments and the call; otherwise it is the instruction it replaced (kept per page with
 * the jump's length).  Nothing a Draw event sets or draws changes: the same variables are set, the
 * same random numbers drawn, a drawn frame runs the same code.  Out of the fight (or with the
 * exact picture) the original bytes are put back. */
#define OP_NSKIP 255
extern int g_null_render;
int g_nskip_on;
typedef struct { uint16_t off, len; uint8_t op; } NSkip;
typedef struct { CodePage *pg; NSkip *k; int n, last; } NSkipPage;
static NSkipPage *nsk;              /* per page: its patches (sorted by offset) */
static uint8_t *bicls;              /* per builtin: 1 pure function, 2 sprite draw */
unsigned long g_st_nskip;           /* patches made (-debug) */
static void nsk_classify(void) {
    static const char *const pure[] = {"sin", "cos", "dsin", "dcos", "degtorad", "radtodeg", "abs", "sign", "frac",
        "floor", "ceil", "round", "sqrt", "sqr", "min", "max", "clamp", "lengthdir_x", "lengthdir_y",
        "point_direction", "point_distance", "make_color_rgb", "make_color_hsv", "merge_color", "color_get_red",
        "color_get_green", "color_get_blue", NULL};
    static const char *const draws[] = {"draw_sprite", "draw_sprite_ext", "draw_sprite_part", "draw_sprite_part_ext",
        "draw_sprite_stretched", "draw_sprite_stretched_ext", NULL};
    int i, k;
    bicls = (uint8_t *)xcalloc((size_t)G.nbifn + 1, 1);
    for (i = 0; i < G.nbifn; i++) {
        if (!G.bifn[i]) continue;
        for (k = 0; pure[k]; k++) if (!strcmp(G.bifn_names[i]->s, pure[k])) bicls[i] = 1;
        for (k = 0; draws[k]; k++) if (!strcmp(G.bifn_names[i]->s, draws[k])) bicls[i] = 2;
    }
}
/* What an instruction does on a skipped frame, for the regions below: the values it takes from
 * and leaves on the stack, whether it changes nothing but the stack ("pure": reads, constants,
 * arithmetic, comparisons, pure functions, a sprite draw - nothing on a skipped frame - and
 * branches), whether it is such a draw, and a branch's target (byte offset in the page; -1: none) */
typedef struct { int16_t pop, push; int8_t pure, draw, uncond; int32_t tgt; } NInfo;
static int16_t rd16(const uint8_t *p) { return (int16_t)(p[0] | p[1] << 8); }
static int32_t rd32(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }
static void nsk_info(const uint8_t *p, int32_t o, NInfo *f) {
    int op = p[0];
    f->pop = f->push = 0;
    f->pure = 1;
    f->draw = f->uncond = 0;
    f->tgt = -1;
    switch (op) {
    case OP_NOP: return;
    case OP_PUSHI8: case OP_PUSHI16: case OP_PUSHC: case OP_PUSHS: case OP_PUSHUNDEF: case OP_PUSHL: case OP_PUSHV:
    case OP_PUSHG: case OP_PUSHB: case OP_PUSHVO: case OP_PUSHBO: case OP_PUSHV_OBJ: case OP_PUSHA_GK: case OP_PUSHA_VK:
        f->push = 1; return;
    case OP_PUSHI8_2: f->push = 2; return;
    case OP_PUSHV_STK: case OP_PUSHA_L: case OP_PUSHA_G: case OP_PUSHA_V: case OP_PUSHA_B: case OP_CONV_I:
    case OP_CONV_B: case OP_NEG: case OP_NOT_B: case OP_NOT_I: case OP_ADDI: case OP_SUBI: case OP_MULI: case OP_DIVI:
        f->pop = 1; f->push = 1; return;
    case OP_PUSHV_ARR: case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_REM: case OP_MOD: case OP_AND:
    case OP_OR: case OP_XOR: case OP_SHL: case OP_SHR: case OP_CMP:
        f->pop = 2; f->push = 1; return;
    case OP_POPZ: f->pop = 1; return;
    case OP_DUP: f->pop = p[1]; f->push = 2 * p[1]; return;
    case OP_CALL_BI: case OP_CALL_BI_Z: {
        unsigned fn = (unsigned)(p[2] | p[3] << 8);
        int c = fn < (unsigned)G.nbifn ? bicls[fn] : 0;
        if (c == 0 || (c == 1 && op == OP_CALL_BI_Z)) break;
        f->pop = p[1];
        f->push = op == OP_CALL_BI;
        f->draw = c == 2;
        return;
    }
    case OP_B: f->uncond = 1; f->tgt = o + rd16(p + 1); return;
    case OP_B_W: f->uncond = 1; f->tgt = o + rd32(p + 1); return;
    case OP_BT: case OP_BF: f->pop = 1; f->tgt = o + rd16(p + 1); return;
    case OP_BT_W: case OP_BF_W: f->pop = 1; f->tgt = o + rd32(p + 1); return;
    case OP_JC_TT_LT: case OP_JC_TT_LE: case OP_JC_TT_EQ: case OP_JC_TT_NE: case OP_JC_TT_GE: case OP_JC_TT_GT:
        f->pop = 2; f->tgt = o + rd16(p + 1); return;
    case OP_JCR_V: case OP_JCR_G: f->pop = 1; f->tgt = o + rd16(p + 4); return;
    case OP_JCR_L: case OP_JCR_B: f->pop = 1; f->tgt = o + rd16(p + 3); return;
    case OP_JC_S_EQ: case OP_JC_S_NE: f->pop = 1; f->tgt = o + rd16(p + 3); return;
    case OP_JC_LS_EQ: case OP_JC_LS_NE: f->tgt = o + rd16(p + 4); return;
    case OP_JC_S: f->pop = 1; f->tgt = o + rd16(p + 4); return;
    default:
        if (op >= OP_JCI_V_LT && op <= OP_JCI_G_GT) { f->tgt = o + rd16(p + 5); return; }
        if (op >= OP_JCI_L_LT && op <= OP_JCI_B_GT) { f->tgt = o + rd16(p + 4); return; }
        if (op >= OP_JCI_T_LT && op <= OP_JCI_T_GT) { f->pop = 1; f->tgt = o + rd16(p + 3); return; }
        break;
    }
    f->pure = 0;
}
/* where a region may begin: an instruction that takes nothing from the stack and whose handler
 * does not read its own opcode byte (L_NSKIP runs it from the replaced byte otherwise) */
static int nsk_startable(int op) {
    switch (op) {
    case OP_PUSHI8: case OP_PUSHI8_2: case OP_PUSHI16: case OP_PUSHC: case OP_PUSHS: case OP_PUSHUNDEF: case OP_PUSHL:
    case OP_PUSHV: case OP_PUSHG: case OP_PUSHB: case OP_PUSHVO: case OP_PUSHBO: case OP_PUSHV_OBJ: case OP_PUSHA_GK:
    case OP_PUSHA_VK:
        return 1;
    }
    return (op >= OP_JCI_V_LT && op <= OP_JCI_G_GT) || (op >= OP_JCI_L_LT && op <= OP_JCI_B_GT);
}
/* The regions jumped over on a skipped frame: stretches of pure instructions that hold at least one
 * sprite draw, take nothing from the stack that was there before them and leave it as it was, and
 * whose branches all land inside them or at their end - an if/else of draws as one jump.  Found by
 * walking forward from the first instruction of each stretch (after an instruction that is not pure,
 * or at a branch target), following the stack depth along the fall-through and the branches; the
 * furthest end that fits is taken. */
static void nsk_patch(CodePage *pg) {
    static const uint8_t oplen[] = OP_LENGTHS;
    const uint32_t len = ((const uint32_t *)(pg + 1))[0];
    uint8_t *code = (uint8_t *)pg->code;
    uint16_t *at, *dg, gen = 0;
    int16_t *dep;           /* the stack depth at each instruction (valid where dg is this walk's gen) */
    uint8_t *mark;          /* 1: a branch target; 2: a candidate start */
    NSkip *k;
    uint32_t o;
    int n = 0, i, nk = 0, s;
    NSkipPage *np;
    if (!nsk) nsk = (NSkipPage *)xcalloc((size_t)G.npages + 1, sizeof(NSkipPage));
    if (!bicls) nsk_classify();
    np = &nsk[pg->id];
    np->pg = pg;                    /* looked through (also when nothing is found) */
    np->last = 0;
    if (len > 65535) return;
    at = (uint16_t *)xmalloc(sizeof(uint16_t) * (len + 1));
    for (o = 0; o < len; o += oplen[code[o]]) {
        if (code[o] >= OP_COUNT) { free(at); return; }     /* not plain code (or patched already) */
        at[n++] = (uint16_t)o;
    }
    at[n] = (uint16_t)len;
    dep = (int16_t *)xmalloc(sizeof(int16_t) * (n + 1));
    dg = (uint16_t *)xcalloc((size_t)n + 1, sizeof(uint16_t));
    mark = (uint8_t *)xcalloc((size_t)n + 1, 1);
    /* branch targets (instruction indexes by binary search on the offsets) */
    for (i = 0; i < n; i++) {
        NInfo f;
        nsk_info(code + at[i], at[i], &f);
        if (f.tgt >= 0 && f.tgt <= (int32_t)len) {
            int lo = 0, hi = n;
            while (lo < hi) { int m = (lo + hi) >> 1; if (at[m] < f.tgt) lo = m + 1; else hi = m; }
            if (at[lo] == f.tgt) mark[lo] |= 1;
        }
        if (i == 0 || (mark[i] & 1)) mark[i] |= 2;
        if (!f.pure && i + 1 < n) mark[i + 1] |= 2;
    }
    /* branch targets found later than their instruction still count as starts */
    for (i = 0; i < n; i++) if (mark[i] & 1) mark[i] |= 2;
    k = (NSkip *)xmalloc(sizeof(NSkip) * (n / 4 + 1));
    for (s = 0; s < n; ) {
        int best = -1, ndraw = 0;
        int32_t maxt;
        if (!(mark[s] & 2) || !nsk_startable(code[at[s]])) { s++; continue; }
        if (++gen == 0) { memset(dg, 0, sizeof(uint16_t) * (n + 1)); gen = 1; }
#define DEP(j) (dg[j] == gen ? dep[j] : INT16_MIN)
#define SETDEP(j, v) (dg[j] = gen, dep[j] = (int16_t)(v))
        SETDEP(s, 0);
        maxt = at[s];
        for (i = s; i < n; i++) {
            NInfo f;
            int d = DEP(i), nd;
            if (d == INT16_MIN) break;                          /* not reached from inside */
            if (i > s && d == 0 && ndraw && maxt <= at[i]) best = i;
            nsk_info(code + at[i], at[i], &f);
            if (!f.pure || d - f.pop < 0) break;
            nd = d - f.pop + f.push;
            if (f.draw) ndraw++;
            if (f.tgt >= 0) {
                int lo = 0, hi = n, bd = d - f.pop;
                if (f.tgt < at[s] || f.tgt > (int32_t)len) break;   /* leaves the region backwards */
                while (lo < hi) { int m = (lo + hi) >> 1; if (at[m] < f.tgt) lo = m + 1; else hi = m; }
                if (at[lo] != f.tgt) break;
                if (DEP(lo) != INT16_MIN && DEP(lo) != bd) break;    /* the depth there differs */
                SETDEP(lo, bd);
                if (f.tgt > maxt) maxt = f.tgt;
            }
            if (!f.uncond) {
                if (DEP(i + 1) != INT16_MIN && DEP(i + 1) != nd) break;
                SETDEP(i + 1, nd);
            }
        }
#undef DEP
#undef SETDEP
        if (best > s && best < n && at[best] - at[s] <= 65535) {
            k[nk].off = at[s];
            k[nk].len = (uint16_t)(at[best] - at[s]);
            k[nk].op = code[at[s]];
            nk++;
            s = best;
        } else s++;
        if (nk >= n / 4) break;
    }
    for (i = 0; i < nk; i++) code[k[i].off] = OP_NSKIP;
    free(at);
    free(dep);
    free(dg);
    free(mark);
    np->k = k;
    np->n = nk;
    g_st_nskip += nk;
}
static const NSkip *nsk_find(const CodePage *pg, const uint8_t *ip) {
    NSkipPage *np = &nsk[pg->id];
    int lo = 0, hi = np->n - 1, l = np->last;
    uint16_t off = (uint16_t)(ip - pg->code);
    /* an event's regions are mostly met in order: the one after the last first */
    if (l + 1 < np->n && np->k[l + 1].off == off) { np->last = l + 1; return &np->k[l + 1]; }
    if (l < np->n && np->k[l].off == off) return &np->k[l];
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (np->k[m].off == off) { np->last = m; return &np->k[m]; }
        if (np->k[m].off < off) lo = m + 1;
        else hi = m - 1;
    }
    return NULL;
}
/* L_NSKIP: where to go on (*op: the replaced instruction to run there, or -1) */
static __attribute__((noinline, cold)) const uint8_t *nsk_go(const CodePage *pg, const uint8_t *ip, int *op) {
    const NSkip *k = nsk ? nsk_find(pg, ip) : NULL;
    if (!k) fatal("bad opcode %d in %s", *ip, vm_cur_code_name());
    if (g_null_render && g_nskip_on) { *op = -1; return ip + k->len; }
    *op = k->op;
    return ip;
}
/* draw.c: a Draw event is about to run on a skipped frame of the fight: its code's page looked through
 * once (when it is loaded: the event's first run loads it) */
void vm_nskip_prepare(const Handler *h) {
    int i;
    for (i = 0; i < h->n; i++) {
        int ci = handler_code(h, i);
        CodePage *pg;
        if ((unsigned)ci >= (unsigned)G.ncode) continue;
        pg = G.page[G.code[ci].page].p;
        if (pg && !pg->big && (!nsk || nsk[pg->id].pg != pg)) nsk_patch(pg);
    }
}
/* code.c: a page is dropped (its patches go with it) */
void vm_nskip_forget(CodePage *pg) {
    if (nsk && nsk[pg->id].pg == pg) {
        free(nsk[pg->id].k);
        nsk[pg->id].k = NULL;
        nsk[pg->id].n = 0;
        nsk[pg->id].pg = NULL;
    }
}
/* ffast.c: out of the fight, or the exact picture: the original bytes back */
void vm_nskip_restore(void) {
    int p, c;
    if (!nsk) return;
    for (p = 0; p < G.npages; p++) {
        NSkipPage *np = &nsk[p];
        if (np->pg && np->pg == G.page[p].p)
            for (c = 0; c < np->n; c++) ((uint8_t *)np->pg->code)[np->k[c].off] = np->k[c].op;
        free(np->k);
    }
    free(nsk);
    nsk = NULL;
}

/* ---------------------------------------------------------------- the interpreter */
typedef uint16_t __attribute__((may_alias, aligned(1))) u16u;
typedef int16_t __attribute__((may_alias, aligned(1))) i16u;
typedef int32_t __attribute__((may_alias, aligned(1))) i32u;
#define U8(o) (ip[o])
#define I8(o) ((int8_t)ip[o])
#define U16(o) (*(const u16u *)(ip + (o)))
#define I16(o) (*(const i16u *)(ip + (o)))
#define I32(o) (*(const i32u *)(ip + (o)))

#ifdef VM_STATS
#define COUNT() (g_vm_icount++, g_vm_opcount[*ip & 127]++)
#else
#define COUNT() ((void)0)
#endif
#define DISPATCH() do { COUNT(); goto *disp[*ip]; } while (0)
#define NEXT(n) do { ip += (n); DISPATCH(); } while (0)
/* a taken branch also checks the stack: code that leaves a value behind on every round of a loop
 * ends in an error, not in other memory */
#define JUMP(rel) do { ip += (rel); if (sp < stack_low) goto L_OVERFLOW; DISPATCH(); } while (0)
/* instance variable with the given key (VAR_KEY of its slot): ent = its entry or NULL */
#define FINDK(inst, key, ent) do { \
        int key_ = (key); \
        ent = &(inst)->vars.e[key_ & (inst)->vars.mask]; \
        if (ent->pad != key_) ent = ent->pad ? varmap_probe(&(inst)->vars, key_) : NULL; \
    } while (0)

/* natives.c: POPA_V's store (the variable's entry made if missing) */
void vm_popa_v(Instance *in, int key, int idx, RValue *v) {
    RValue *e;
    FINDK(in, key, e);
    if (!e) e = varmap_add(&in->vars, key);
    arr_write(e, idx, v);
}
/* Compare-and-branch against a small integer: one handler per source S and condition C.
 * FETCH_S sets v_ to the value (never NULL); the fast path decides from the bits. */
#define FETCH_V Instance *in_ = g_self; RValue *e_ = NULL; if (in_) FINDK(in_, U16(1), e_); v_ = e_ ? e_ : &g_var_none;
#define FETCH_G v_ = &g_globals[U16(1)];
#define FETCH_L v_ = &locals[U8(1)];
#define FETCH_B { Instance *in_ = g_self; int off_ = bv_get[U8(1)]; \
        if ((int16_t)off_ > 0 && in_) { const DBits *f_ = (const DBits *)((const char *)in_ + off_); \
            RV_LO(&tmp_) = f_->w[0]; RV_HI(&tmp_) = f_->w[1]; tmp_.type = VT_REAL; } \
        else bvar_get(in_, G.bivar_map[U8(1)], -1, &tmp_); \
        v_ = &tmp_; }
#define FETCH_T v_ = sp++;
/* the value is not real: V, G, L leave the variable alone; B and T consume the temporary */
#define GENERAL_V(K, IMMO) cmp_var_imm(v_, IMM_VALUE(U16(IMMO)), K)
#define GENERAL_G(K, IMMO) cmp_var_imm(v_, IMM_VALUE(U16(IMMO)), K)
#define GENERAL_L(K, IMMO) cmp_var_imm(v_, IMM_VALUE(U16(IMMO)), K)
#define GENERAL_B(K, IMMO) (r_ = rv_real(int_dbl(IMM_VALUE(U16(IMMO)))), cmp_general(&tmp_, &r_, K))
#define GENERAL_T(K, IMMO) (r_ = rv_real(int_dbl(IMM_VALUE(U16(IMMO)))), cmp_general((RValue *)v_, &r_, K))
#define JCI(S, C, K, IMMO, RELO, LEN) \
L_JCI_##S##_##C: { \
    const RValue *v_; \
    RValue tmp_, r_; \
    FETCH_##S \
    (void)tmp_; (void)r_; \
    if (v_->type == VT_REAL) { \
        const ImmCmp *t_ = IMM_AT(U16(IMMO)); \
        uint32_t hi_ = RV_HI(v_); \
        if (hi_ == t_->hi) { \
            if (RV_LO(v_) == 0) { if (HOLDS_##C(0)) goto T_##S##_##C; goto F_##S##_##C; } \
        } else { \
            int32_t key_ = hkey(hi_); \
            if (key_ > t_->above) { if (HOLDS_##C(1)) goto T_##S##_##C; goto F_##S##_##C; } \
            if (key_ < t_->below && key_ > KEY_NEG_INF) { if (HOLDS_##C(-1)) goto T_##S##_##C; goto F_##S##_##C; } \
        } \
        if (HOLDS_##C(cmp3_fpu(v_->r, int_dbl(IMM_VALUE(U16(IMMO)))))) goto T_##S##_##C; \
        goto F_##S##_##C; \
    } \
    if (GENERAL_##S(K, IMMO)) goto T_##S##_##C; \
    F_##S##_##C: NEXT(LEN); \
    T_##S##_##C: JUMP(I16(RELO)); \
}
#define JCI_ALL(S, IMMO, RELO, LEN) \
    JCI(S, LT, 1, IMMO, RELO, LEN) JCI(S, LE, 2, IMMO, RELO, LEN) JCI(S, EQ, 3, IMMO, RELO, LEN) \
    JCI(S, NE, 4, IMMO, RELO, LEN) JCI(S, GE, 5, IMMO, RELO, LEN) JCI(S, GT, 6, IMMO, RELO, LEN)
#define JC_TT(C, K) \
L_JC_TT_##C: { \
    int go_; \
    if ((sp[0].type | sp[1].type) == VT_REAL) go_ = HOLDS_##C(cmp3_real(&sp[1], &sp[0])); \
    else { go_ = cmp_general(&sp[1], &sp[0], K); val_release(sp); } \
    sp += 2; \
    if (go_) JUMP(I16(1)); \
    NEXT(3); \
}
/* popped value (left) against *r (right, not consumed): cb at 1, offset at RELO */
#define JCR_BODY(r, RELO, LEN) { \
    int go_; \
    if ((sp->type | (r)->type) == VT_REAL) go_ = (holds_mask[U8(1)] >> (cmp3_real(sp, (r)) + 1)) & 1; \
    else go_ = cmp_general(sp, (r), U8(1)); \
    sp++; \
    if (go_) JUMP(I16(RELO)); \
    NEXT(LEN); \
}

static void vm_exec(int ci, RValue *result);
extern int g_objprof;
int objprof_begin(void);
void objprof_end(int obj, int slot, uint32_t t0, int n);
uint32_t plat_ticks_us(void);
typedef int (*NativeFn)(Instance *self);
extern NativeFn *g_native;      /* natives.c */

void vm_run(int ci, Instance *self, Instance *other, int argc, RValue *args, RValue *result) {
    Instance *sv_self = g_self, *sv_other = g_other;
    RValue *sv_args = g_args;
    int sv_argc = g_argc;
    g_self = self;
    g_other = other;
    g_args = args;
    g_argc = argc;
    vm_exec(ci, result);
    g_self = sv_self;
    g_other = sv_other;
    g_args = sv_args;
    g_argc = sv_argc;
}

/* vm_run_event for the rare cases (step.c run_slot takes it while g_vm_cold): -objprof (test), and the last Flowey
 * fight (ffast.c), whose events done by a C translation (the eye shots' step: 73 of them) go straight to it, as
 * vm_exec would go (it runs nothing before that), the VM where it declines */
int g_vm_cold;          /* g_objprof || g_ffast_on (ffast.c, main.c) */
void __attribute__((noinline, cold)) vm_run_event_cold(Handler *h, int obj, Instance **list, int n) {
    Instance *sv_self = g_self, *sv_other = g_other;
    RValue *sv_args = g_args;
    int sv_argc = g_argc;
    int so = g_event_obj, ss = g_event_slot, su = g_event_sub, i, j;
    int op_ = g_objprof ? objprof_begin() : 0;      /* -objprof (test) */
    uint32_t t0_ = op_ ? plat_ticks_us() : 0;
    g_args = NULL;
    g_argc = 0;
    g_event_obj = h->obj;
    g_event_slot = h->slot;
    g_event_sub = h->sub;
    if (h->n == 1 && g_native && g_native[h->code] && (unsigned)h->code < (unsigned)G.ncode) {
        NativeFn fn = g_native[h->code];
        for (j = 0; j < n; j++) {
            Instance *in = list[j];
            if (in->marked || !in->active || in->obj != obj) continue;
            g_self = g_other = in;
            if (!fn(in)) {
                extern Instance *g_wr_still_inst;
                vm_exec(h->code, NULL);
                if (g_wr_still_inst) { g_wr_still_inst = NULL; vm_still_motion(0); }   /* (natives2.c: this event only) */
            }
        }
    } else
    for (j = 0; j < n; j++) {
        Instance *in = list[j];
        if (in->marked || !in->active || in->obj != obj) continue;
        for (i = 0; i < h->n; i++) {
            g_self = g_other = in;
            vm_exec(handler_code(h, i), NULL);
        }
    }
    g_event_obj = so;
    g_event_slot = ss;
    g_event_sub = su;
    g_self = sv_self;
    g_other = sv_other;
    g_args = sv_args;
    g_argc = sv_argc;
    if (op_) objprof_end(obj, h->slot, t0_, n);
}

/* one event for a list of instances of object obj (the instances a step runs it for) */
extern int g_native_scan;
void native_first_run(int ci);
int native_seen(int ci);
void vm_run_event(Handler *h, int obj, Instance **list, int n) {
    Instance *sv_self = g_self, *sv_other = g_other;
    RValue *sv_args = g_args;
    int sv_argc = g_argc;
    int so = g_event_obj, ss = g_event_slot, su = g_event_sub, i, j;
    /* (natives3.c: an event's code is looked at for a translation when it first runs) */
    if (g_native_scan && h->n == 1 && (unsigned)h->code < (unsigned)G.ncode && !native_seen(h->code)) native_first_run(h->code);
    g_args = NULL;
    g_argc = 0;
    g_event_obj = h->obj;
    g_event_slot = h->slot;
    g_event_sub = h->sub;
    for (j = 0; j < n; j++) {
        Instance *in = list[j];
        if (in->marked || !in->active || in->obj != obj) continue;
        for (i = 0; i < h->n; i++) {
            g_self = g_other = in;
            vm_exec(handler_code(h, i), NULL);
        }
    }
    g_event_obj = so;
    g_event_slot = ss;
    g_event_sub = su;
    g_self = sv_self;
    g_other = sv_other;
    g_args = sv_args;
    g_argc = sv_argc;
}

/* run code entry ci for the current g_self / g_other / g_args */
static void vm_exec(int ci, RValue *result) {
    static const void *const disp[256] = {
#define L(n) [OP_##n] = &&L_##n
        L(NOP), L(PUSHI8), L(PUSHI8_2), L(PUSHI16), L(PUSHC), L(PUSHS), L(PUSHUNDEF),
        L(PUSHL), L(PUSHV), L(PUSHG), L(PUSHB), L(PUSHVO), L(PUSHBO), L(PUSHV_OBJ), L(PUSHV_STK), L(PUSHV_ARR),
        L(POPL), L(POPV), L(POPG), L(POPB), L(POPVO), L(POPBO), L(POP_OBJ), L(POP_STK), L(POP_ARR),
        L(PUSHA_L), L(PUSHA_V), L(PUSHA_G), L(PUSHA_B), L(PUSHA_VK), L(PUSHA_GK),
        L(POPA_L), L(POPA_V), L(POPA_G), L(POPA_B), L(POPA_VK), L(POPA_GK),
        L(SETI_L), L(SETI_V), L(SETI_G), L(INCL), L(DECL), L(INCV), L(DECV),
        L(POPZ), L(DUP), L(CONV_I), L(CONV_B),
        L(ADD), L(SUB), L(MUL), L(DIV), L(REM), L(MOD), L(AND), L(OR), L(XOR), L(SHL), L(SHR),
        L(NEG), L(NOT_B), L(NOT_I), L(ADDI), L(SUBI), L(MULI), L(DIVI), L(CMP),
        L(B), L(BT), L(BF), L(B_W), L(BT_W), L(BF_W),
#define L6(n) L(n##_LT), L(n##_LE), L(n##_EQ), L(n##_NE), L(n##_GE), L(n##_GT)
        L6(JCI_V), L6(JCI_G), L6(JCI_L), L6(JCI_B), L6(JCI_T), L6(JC_TT),
#undef L6
        L(JCR_V), L(JCR_G), L(JCR_L), L(JCR_B), L(JC_S_EQ), L(JC_S_NE), L(JC_LS_EQ), L(JC_LS_NE), L(JC_S),
        L(PUSHENV), L(POPENV), L(PUSHENV_W), L(POPENV_W), L(POPENV_X),
        L(CALL_BI), L(CALL_BI_Z), L(CALL_SCR), L(CALL_SCR_Z), L(RET), L(EXIT), L(CHAIN),
#undef L
        [OP_COUNT ... 254] = &&L_BAD, [OP_NSKIP] = &&L_NSKIP
    };
    const CodeEnt *ce;
    CodePage *pg;
    const uint8_t *ip;
    RValue *sp, *locals, *stack_base;
    int env_base = nenv;
    const int depth0 = g_vm_depth;      /* where this call started: deeper frames are scripts called from here */
    int i;

    if ((unsigned)ci >= (unsigned)G.ncode) {
        if (result) *result = rv_real(0);
        return;
    }
    /* an event done by a C translation (natives.c) */
    if (g_native && g_native[ci] && g_native[ci](g_self)) {
        if (result) set_real_bits(result, 0);
        return;
    }
    if (depth0 >= DEPTH_MAX) fatal("VM recursion too deep in %s", code_name(ci));
    ce = &G.code[ci];
    sp = stack_base = g_sp;
    if (sp < stack_enter) fatal("VM stack overflow in %s", code_name(ci));
    /* locals: the unused part of their stack is kept at real 0 (see L_EXIT) */
    locals = g_lp;
    if (locals + ce->nlocals >= locals_stack + LOCALS_MAX) fatal("VM locals overflow");
    g_lp = locals + ce->nlocals;
    if (result) set_real_bits(result, 0);
    pg = code_page(ce->page);
    frames[depth0].pg = pg;
    frames[depth0].code = ci;
    g_vm_depth = depth0 + 1;
    ip = pg->code + ce->off;
    DISPATCH();

    /* ------------------------------------------------------------ constants */
L_NOP:
    NEXT(1);
L_PUSHI8:
    sp--;
    set_real_bits(sp, immtab[I8(1) - IMM_MIN].hi);
    NEXT(2);
L_PUSHI8_2:
    sp -= 2;
    set_real_bits(sp + 1, immtab[I8(1) - IMM_MIN].hi);
    set_real_bits(sp, immtab[I8(2) - IMM_MIN].hi);
    NEXT(3);
L_PUSHI16: {
    int k = I16(1);
    sp--;
    if ((unsigned)(k - IMM_MIN) < IMM_N) set_real_bits(sp, immtab[k - IMM_MIN].hi);
    else set_real_bits(sp, int_dhi(k));
    NEXT(3);
}
L_PUSHC: {
    const DBits *c = (const DBits *)&G.consts[U16(1)];
    sp--;
    RV_LO(sp) = c->w[0];
    RV_HI(sp) = c->w[1];
    sp->type = VT_REAL;
    NEXT(3);
}
L_PUSHS: {
    GMStr *s = pg->strs[U16(1)];
    if ((uintptr_t)s & 1) s = code_string(pg, U16(1));
    sp--;
    sp->s = s;
    sp->type = VT_STR;
    str_ref(s);
    NEXT(3);
}
L_PUSHUNDEF:
    sp--;
    RV_LO(sp) = 0; RV_HI(sp) = 0; sp->type = VT_UNDEF;
    NEXT(1);

    /* ------------------------------------------------------------ variable reads */
L_PUSHL: {
    const RValue *v = &locals[U8(1)];
    sp--;
    rv_set(sp, v);
    val_addref(sp);
    NEXT(2);
}
L_PUSHV: {
    Instance *in = g_self;
    RValue *e;
    sp--;
    if (in) {
        FINDK(in, U16(1), e);
        if (e) {
            rv_set(sp, e);
            val_addref(sp);
            NEXT(3);
        }
    }
    set_real_bits(sp, 0);
    warn_unset(in, VAR_KEY_SLOT(U16(1)));
    NEXT(3);
}
L_PUSHG: {
    const RValue *v = &g_globals[U16(1)];
    sp--;
    rv_set(sp, v);
    val_addref(sp);
    NEXT(3);
}
L_PUSHB: {
    Instance *in = g_self;
    int b = U8(1), off = bv_get[b];
    sp--;
    if ((int16_t)off > 0 && in) {
        const DBits *f = (const DBits *)((const char *)in + off);
        RV_LO(sp) = f->w[0];
        RV_HI(sp) = f->w[1];
        sp->type = VT_REAL;
    } else if (off & 0x8000) {          /* argument<n> */
        if ((off & 0xFF) < g_argc) { rv_set(sp, &g_args[off & 0xFF]); val_addref(sp); }
        else { RV_LO(sp) = 0; RV_HI(sp) = 0; sp->type = VT_UNDEF; }
    } else bvar_get(in, G.bivar_map[b], -1, sp);
    NEXT(2);
}
L_PUSHVO:
    sp--;
    read_var(g_other, U16(1), sp);
    NEXT(3);
L_PUSHBO:
    sp--;
    bvar_get(g_other, G.bivar_map[U8(1)], -1, sp);
    NEXT(2);
L_PUSHV_OBJ: {
    int a = U8(1), b = U16(2), t = I16(4);
    Instance *in = (t == -1) ? g_self : (t == -2) ? g_other : inst_resolve_first(t);
    sp--;
    if (t == -5) rv_copy(sp, &g_globals[b]);
    else if (a & 1) bvar_get(in, G.bivar_map[b], -1, sp);
    else read_var(in, b, sp);
    NEXT(6);
}
L_PUSHV_STK:
    op_pushv_stk(sp, U8(1), U16(2));
    NEXT(4);
L_PUSHV_ARR:
    op_pushv_arr(sp, locals, U8(1), U16(2));
    sp++;
    NEXT(4);

    /* ------------------------------------------------------------ variable writes */
L_POPL:
    val_move(&locals[U8(1)], sp);
    sp++;
    NEXT(2);
L_POPV: {
    Instance *in = g_self;
    RValue *e;
    if (in) {
        FINDK(in, U16(1), e);
        if (!e) e = varmap_add(&in->vars, U16(1));
        val_move(e, sp);
    } else val_release(sp);
    sp++;
    NEXT(3);
}
L_POPG:
    val_move(&g_globals[U16(1)], sp);
    sp++;
    NEXT(3);
L_POPB: {
    Instance *in = g_self;
    int b = U8(1), off = bv_set[b];
    if (in) {
        if (off && sp->type == VT_REAL) {
            DBits *f = (DBits *)((char *)in + off);
            f->w[0] = RV_LO(sp);
            f->w[1] = RV_HI(sp);
        } else {
            bvar_set(in, G.bivar_map[b], -1, sp);
            val_release(sp);
        }
    } else val_release(sp);
    sp++;
    NEXT(2);
}
L_POPVO: {
    Instance *in = g_other;
    if (in) val_move(varmap_get(&in->vars, U16(1)), sp);
    else val_release(sp);
    sp++;
    NEXT(3);
}
L_POPBO:
    if (g_other) bvar_set(g_other, G.bivar_map[U8(1)], -1, sp);
    val_release(sp);
    sp++;
    NEXT(2);
L_POP_OBJ:
    assign_all(I16(4), U8(1), U16(2), sp);
    val_release(sp);
    sp++;
    NEXT(6);
L_POP_STK:
    op_pop_stk(sp, U8(1), U16(2));
    sp += 2;
    NEXT(4);
L_POP_ARR:
    op_pop_arr(sp, locals, U8(1), U16(2));
    sp += 3;
    NEXT(4);
    /* ------------------------------------------------------------ arrays of a known variable */
L_PUSHA_L: {
    int idx = to_int(sp);
    val_release(sp);
    arr_read(&locals[U8(1)], idx, sp);
    NEXT(2);
}
L_PUSHA_G: {
    int idx = to_int(sp);
    val_release(sp);
    arr_read(&g_globals[U16(1)], idx, sp);
    NEXT(3);
}
L_PUSHA_V: {
    Instance *in = g_self;
    RValue *e = NULL;
    int idx = to_int(sp);
    val_release(sp);
    if (in) FINDK(in, U16(1), e);
    arr_read(e, idx, sp);
    NEXT(3);
}
L_PUSHA_B: {
    int idx = to_int(sp);
    val_release(sp);
    if (g_self) bvar_get(g_self, G.bivar_map[U8(1)], idx, sp);
    else *sp = rv_real(0);
    NEXT(2);
}
L_PUSHA_GK:
    sp--;
    arr_read(&g_globals[U16(1)], I16(3), sp);
    NEXT(5);
L_PUSHA_VK: {
    Instance *in = g_self;
    RValue *e = NULL;
    if (in) FINDK(in, U16(1), e);
    sp--;
    arr_read(e, I16(3), sp);
    NEXT(5);
}
L_POPA_L: {
    int idx = to_int(sp);
    val_release(sp);
    arr_write(&locals[U8(1)], idx, &sp[1]);
    sp += 2;
    NEXT(2);
}
L_POPA_G: {
    int idx = to_int(sp);
    val_release(sp);
    arr_write(&g_globals[U16(1)], idx, &sp[1]);
    sp += 2;
    NEXT(3);
}
L_POPA_V: {
    Instance *in = g_self;
    RValue *e;
    int idx = to_int(sp);
    val_release(sp);
    if (in) {
        FINDK(in, U16(1), e);
        if (!e) e = varmap_add(&in->vars, U16(1));
        arr_write(e, idx, &sp[1]);
    } else val_release(&sp[1]);
    sp += 2;
    NEXT(3);
}
L_POPA_B: {
    int idx = to_int(sp);
    val_release(sp);
    if (g_self) bvar_set(g_self, G.bivar_map[U8(1)], idx, &sp[1]);
    val_release(&sp[1]);
    sp += 2;
    NEXT(2);
}
L_POPA_GK:
    arr_write(&g_globals[U16(1)], I16(3), sp);
    sp++;
    NEXT(5);
L_POPA_VK: {
    Instance *in = g_self;
    RValue *e;
    if (in) {
        FINDK(in, U16(1), e);
        if (!e) e = varmap_add(&in->vars, U16(1));
        arr_write(e, I16(3), sp);
    } else val_release(sp);
    sp++;
    NEXT(5);
}
L_SETI_L: {
    RValue *d = &locals[U8(2)];
    val_release(d);
    set_real_bits(d, immtab[I8(1) - IMM_MIN].hi);
    NEXT(3);
}
L_SETI_V: {
    Instance *in = g_self;
    RValue *e;
    if (in) {
        FINDK(in, U16(2), e);
        if (!e) e = varmap_add(&in->vars, U16(2));
        else val_release(e);
        set_real_bits(e, immtab[I8(1) - IMM_MIN].hi);
    }
    NEXT(4);
}
L_SETI_G: {
    RValue *d = &g_globals[U16(2)];
    val_release(d);
    set_real_bits(d, immtab[I8(1) - IMM_MIN].hi);
    NEXT(4);
}
    /* local / self variable += or -= integer (PUSH, ADDI or SUBI, POP of the same variable) */
L_INCL: {
    RValue *d = &locals[U8(1)];
    if (d->type == VT_REAL) { if (!UT_FIXED_PATHS || !add_small(d, I16(2))) d->r += int_dbl(I16(2)); }
    else {
        RValue t;
        rv_copy(&t, d);
        arith_imm(&t, OP_ADD, I16(2));
        val_move(d, &t);
    }
    NEXT(4);
}
L_DECL: {
    RValue *d = &locals[U8(1)];
    if (d->type == VT_REAL) { if (!UT_FIXED_PATHS || !add_small(d, -I16(2))) d->r -= int_dbl(I16(2)); }
    else {
        RValue t;
        rv_copy(&t, d);
        arith_imm(&t, OP_SUB, I16(2));
        val_move(d, &t);
    }
    NEXT(4);
}
L_INCV: L_DECV: {
    Instance *in = g_self;
    RValue *e = NULL;
    RValue t;
    if (in) FINDK(in, U16(1), e);
    if (e && e->type == VT_REAL) {
        if (*ip == OP_INCV) { if (!UT_FIXED_PATHS || !add_small(e, I16(3))) e->r += int_dbl(I16(3)); }
        else if (!UT_FIXED_PATHS || !add_small(e, -I16(3))) e->r -= int_dbl(I16(3));
        NEXT(5);
    }
    if (e) { rv_set(&t, e); val_addref(&t); }
    else { set_real_bits(&t, 0); warn_unset(in, VAR_KEY_SLOT(U16(1))); }
    arith_imm(&t, *ip == OP_INCV ? OP_ADD : OP_SUB, I16(3));
    if (in) {
        if (!e) e = varmap_add(&in->vars, U16(1));
        val_move(e, &t);
    } else val_release(&t);
    NEXT(5);
}
L_POPZ:
    val_release(sp);
    sp++;
    NEXT(1);
L_DUP: {
    int n = U8(1);
    sp -= n;
    for (i = 0; i < n; i++) { rv_set(&sp[i], &sp[i + n]); val_addref(&sp[i]); }
    NEXT(2);
}
L_CONV_I:
    if (sp->type == VT_REAL) real_trunc(sp);
    NEXT(1);
L_CONV_B: {
    int t = truthy(sp);
    val_release(sp);
    set_bool(sp, t);
    NEXT(1);
}

    /* ------------------------------------------------------------ arithmetic */
L_ADD:
    if ((sp[0].type | sp[1].type) == VT_REAL) { sp[1].r += sp[0].r; sp++; NEXT(1); }
    sp = arith2(sp, OP_ADD);
    NEXT(1);
L_SUB:
    if ((sp[0].type | sp[1].type) == VT_REAL) { sp[1].r -= sp[0].r; sp++; NEXT(1); }
    sp = arith2(sp, OP_SUB);
    NEXT(1);
L_MUL:
    if ((sp[0].type | sp[1].type) == VT_REAL) { sp[1].r *= sp[0].r; sp++; NEXT(1); }
    sp = arith2(sp, OP_MUL);
    NEXT(1);
L_DIV:
    if ((sp[0].type | sp[1].type) == VT_REAL) {
        if (RV_LO(sp) | (RV_HI(sp) << 1)) sp[1].r /= sp[0].r;
        else set_real_bits(&sp[1], 0);
        sp++;
        NEXT(1);
    }
    sp = arith2(sp, OP_DIV);
    NEXT(1);
L_REM: L_MOD: L_AND: L_OR: L_XOR: L_SHL: L_SHR:
    sp = arith2(sp, *ip);
    NEXT(1);
L_NEG:
    if (sp->type == VT_REAL) RV_HI(sp) ^= 0x80000000u;
    NEXT(1);
L_NOT_B: {
    int t = !truthy(sp);
    val_release(sp);
    set_bool(sp, t);
    NEXT(1);
}
L_NOT_I:
    if (sp->type == VT_REAL) sp->r = (double)(~(int64_t)sp->r);
    NEXT(1);
L_ADDI:
    if (sp->type == VT_REAL) { if (!UT_FIXED_PATHS || !add_small(sp, I16(1))) sp->r += int_dbl(I16(1)); }
    else arith_imm(sp, OP_ADD, I16(1));
    NEXT(3);
L_SUBI:
    if (sp->type == VT_REAL) { if (!UT_FIXED_PATHS || !add_small(sp, -I16(1))) sp->r -= int_dbl(I16(1)); }
    else arith_imm(sp, OP_SUB, I16(1));
    NEXT(3);
L_MULI:
    if (sp->type == VT_REAL) { if (!UT_FIXED_PATHS || !mul_small(sp, I16(1))) sp->r *= int_dbl(I16(1)); }
    else arith_imm(sp, OP_MUL, I16(1));
    NEXT(3);
L_DIVI:
    /* the divisor is never 0 here (the converter keeps those apart) and is not a compile time
     * constant: a true division, as for DIV */
    if (sp->type == VT_REAL && I16(1)) { if (!UT_FIXED_PATHS || !div_small(sp, I16(1))) sp->r /= int_dbl(I16(1)); }
    else arith_imm(sp, OP_DIV, I16(1));
    NEXT(3);
L_CMP: {
    int res;
    if ((sp[0].type | sp[1].type) == VT_REAL) {
        res = cmp_holds(cmp3_real(&sp[1], &sp[0]), U8(1));
        sp++;
        set_bool(sp, res);
        NEXT(2);
    }
    cmp_values(&sp[1], &sp[0], U8(1));
    val_release(sp);
    sp++;
    NEXT(2);
}

    /* ------------------------------------------------------------ branches */
L_B:
    JUMP(I16(1));
L_BT: {
    int t = truthy(sp);
    val_release(sp);
    sp++;
    if (t) JUMP(I16(1));
    NEXT(3);
}
L_BF: {
    int t = truthy(sp);
    val_release(sp);
    sp++;
    if (!t) JUMP(I16(1));
    NEXT(3);
}
L_B_W:
    JUMP(I32(1));
L_BT_W: {
    int t = truthy(sp);
    val_release(sp);
    sp++;
    if (t) JUMP(I32(1));
    NEXT(5);
}
L_BF_W: {
    int t = truthy(sp);
    val_release(sp);
    sp++;
    if (!t) JUMP(I32(1));
    NEXT(5);
}
    JCI_ALL(V, 3, 5, 7)
    JCI_ALL(G, 3, 5, 7)
    JCI_ALL(L, 2, 4, 6)
    JCI_ALL(B, 2, 4, 6)
    JCI_ALL(T, 1, 3, 5)
    JC_TT(LT, 1) JC_TT(LE, 2) JC_TT(EQ, 3) JC_TT(NE, 4) JC_TT(GE, 5) JC_TT(GT, 6)
L_JCR_V: {
    Instance *in = g_self;
    RValue *e = NULL;
    if (in) FINDK(in, U16(2), e);
    if (!e) e = &g_var_none;
    JCR_BODY(e, 4, 6)
}
L_JCR_G:
    JCR_BODY(&g_globals[U16(2)], 4, 6)
L_JCR_L:
    JCR_BODY(&locals[U8(2)], 3, 5)
L_JCR_B: {
    Instance *in = g_self;
    RValue r;
    int go, off = bv_get[U8(2)];
    if ((int16_t)off > 0 && in) {
        const DBits *f = (const DBits *)((const char *)in + off);
        RV_LO(&r) = f->w[0];
        RV_HI(&r) = f->w[1];
        r.type = VT_REAL;
    } else bvar_get(in, G.bivar_map[U8(2)], -1, &r);
    if ((sp->type | r.type) == VT_REAL) go = (holds_mask[U8(1)] >> (cmp3_real(sp, &r) + 1)) & 1;
    else { go = cmp_general(sp, &r, U8(1)); val_release(&r); }
    sp++;
    if (go) JUMP(I16(3));
    NEXT(5);
}
L_JC_S_EQ: L_JC_S_NE: {
    GMStr *s = pg->strs[U16(1)];
    int eq;
    if ((uintptr_t)s & 1) s = code_string(pg, U16(1));
    if (sp->type == VT_STR) {
        eq = str_same(sp->s->s, s->s);
        str_unref(sp->s);
    } else {
        RValue r;
        r.s = s;
        r.type = VT_STR;
        eq = cmp_general(sp, &r, 3);
    }
    sp++;
    if (eq == (*ip == OP_JC_S_EQ)) JUMP(I16(3));
    NEXT(5);
}
L_JC_LS_EQ: L_JC_LS_NE: {
    const RValue *v = &locals[U8(1)];
    GMStr *s = pg->strs[U16(2)];
    int eq;
    if ((uintptr_t)s & 1) s = code_string(pg, U16(2));
    if (v->type == VT_STR) eq = str_same(v->s->s, s->s);
    else {
        RValue l, r;
        rv_copy(&l, v);
        r.s = s;
        r.type = VT_STR;
        eq = cmp_general(&l, &r, 3);
    }
    if (eq == (*ip == OP_JC_LS_EQ)) JUMP(I16(4));
    NEXT(6);
}
L_JC_S: {
    GMStr *s = pg->strs[U16(2)];
    int go;
    if ((uintptr_t)s & 1) s = code_string(pg, U16(2));
    if (sp->type == VT_STR) {
        go = cmp_holds(strcmp(sp->s->s, s->s), U8(1));
        str_unref(sp->s);
    } else {
        RValue r;
        r.s = s;
        r.type = VT_STR;
        go = cmp_general(sp, &r, U8(1));
    }
    sp++;
    if (go) JUMP(I16(4));
    NEXT(6);
}

    /* ------------------------------------------------------------ with */
L_PUSHENV:
    if (!op_pushenv(sp++)) JUMP(I16(1));
    NEXT(3);
L_PUSHENV_W:
    if (!op_pushenv(sp++)) JUMP(I32(1));
    NEXT(5);
L_POPENV:
    if (nenv > env_base && op_popenv(1)) JUMP(I16(1));
    NEXT(3);
L_POPENV_W:
    if (nenv > env_base && op_popenv(1)) JUMP(I32(1));
    NEXT(5);
L_POPENV_X:
    if (nenv > env_base) op_popenv(0);
    NEXT(1);

    /* ------------------------------------------------------------ calls */
L_CALL_BI: {
    int n = U8(1);
    BuiltinFn fn = G.bifn[U16(2)];
    RValue *ret = sp - 1;           /* the result slot; the arguments are sp[0..n-1] */
    set_real_bits(ret, 0);
    g_sp = ret;
    if (fn) fn(ret, n, sp);
    else call_unimplemented(U16(2));
    for (i = 0; i < n; i++) val_release(&sp[i]);
    sp += n - 1;
    rv_set(sp, ret);
    NEXT(4);
}
L_CALL_BI_Z: {
    int n = U8(1);
    BuiltinFn fn = G.bifn[U16(2)];
    RValue *ret = sp - 1;
    set_real_bits(ret, 0);
    g_sp = ret;
    if (fn) fn(ret, n, sp);
    else call_unimplemented(U16(2));
    val_release(ret);
    for (i = 0; i < n; i++) val_release(&sp[i]);
    sp += n;
    NEXT(4);
}
L_CALL_SCR: L_CALL_SCR_Z: {
    /* a script: its frame goes on top of this one, in this loop (see L_EXIT for the return) */
    int n = U8(1), ci2 = U16(2), d = g_vm_depth;
    RValue *ret = sp - 1;           /* the result slot; the arguments are sp[0..n-1] */
    const CodeEnt *ce2;
    Frame *f;
    set_real_bits(ret, 0);
    if ((unsigned)ci2 >= (unsigned)G.ncode) goto call_returned;
    /* a script done by a C translation (natives3.c; its result is 0, as a script's without return) */
    if (g_native && g_native[ci2] && g_native[ci2](g_self)) goto call_returned;
    if (d >= DEPTH_MAX) fatal("VM recursion too deep in %s", code_name(ci2));
    ce2 = &G.code[ci2];
    f = &frames[d - 1];
    f->ip = ip;
    f->locals = locals;
    f->stack_base = stack_base;
    f->result = result;
    f->args = g_args;
    f->argc = g_argc;
    f->env_base = env_base;
    g_args = sp;
    g_argc = n;
    result = ret;
    sp = stack_base = ret;
    if (sp < stack_enter) fatal("VM stack overflow in %s", code_name(ci2));
    locals = g_lp;
    if (locals + ce2->nlocals >= locals_stack + LOCALS_MAX) fatal("VM locals overflow");
    g_lp = locals + ce2->nlocals;
    env_base = nenv;
    pg = code_page(ce2->page);
    f[1].pg = pg;
    f[1].code = ci2;
    g_vm_depth = d + 1;
    ip = pg->code + ce2->off;
    DISPATCH();
}
L_CHAIN: {
    /* the entry goes on in another page (the frame's page is then that one) */
    CodePage *np = code_page(U16(1)), *old = pg;
    frames[g_vm_depth - 1].pg = np;
    np->big = 1;                /* such pieces are dropped once they have run */
    pg = np;
    ip = np->code;
    code_page_done(old);
    DISPATCH();
}
L_RET:
    if (result) { val_release(result); rv_set(result, sp); }
    else val_release(sp);
    sp++;
    goto done;
L_OVERFLOW:
    fatal("VM stack overflow in %s", vm_cur_code_name());
L_NSKIP: {
    /* a skipped frame: over the region; else the instruction it stands for */
    int op_;
    ip = nsk_go(pg, ip, &op_);
    if (op_ >= 0) goto *disp[op_];
    DISPATCH();
}
L_BAD:
    fatal("bad opcode %d in %s", *ip, vm_cur_code_name());
L_EXIT:
done:
    /* the end of a code entry: values and with blocks it left behind (exit inside them), locals */
    while (sp < stack_base) { val_release(sp); sp++; }
    if (nenv > env_base) {
        g_self = envs[env_base].self;
        g_other = envs[env_base].other;
        do { nenv--; inst_free_list(envs[nenv].list); } while (nenv > env_base);
    }
    {
        /* release the locals and leave their part of the stack at real 0 for the next entry */
        RValue *l = g_lp;
        while (l > locals) {
            l--;
            if (l->type) { val_release(l); l->type = VT_REAL; }
            RV_LO(l) = 0;
            RV_HI(l) = 0;
        }
        g_lp = locals;
    }
    i = --g_vm_depth;
    if (pg->big) code_page_done(pg);
    if (i == depth0) {
        g_sp = stack_base;
        return;
    }
    {
        /* back in the script that called: its state, then the rest of its CALL instruction */
        Frame *f = &frames[i - 1];
        sp = stack_base + 1;            /* the result slot was the base of the frame that ended */
        ip = f->ip;
        pg = f->pg;
        locals = f->locals;
        stack_base = f->stack_base;
        result = f->result;
        g_args = f->args;
        g_argc = f->argc;
        env_base = f->env_base;
    }
call_returned: {
        int n = U8(1);
        RValue *ret = sp - 1;
        for (i = 0; i < n; i++) val_release(&sp[i]);
        if (*ip == OP_CALL_SCR) {
            sp += n - 1;
            rv_set(sp, ret);
        } else {
            val_release(ret);
            sp += n;
        }
        NEXT(4);
    }
}
