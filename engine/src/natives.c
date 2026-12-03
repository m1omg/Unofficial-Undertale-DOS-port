/* natives.c: a few hot GML events translated by hand into C.
 *
 * The three pipe rings of the last Flowey fight (obj_floweypipetest, _2, _3) draw 78 rotated
 * pieces a frame from Draw events that compute five sines and cosines and a dozen variables per
 * piece: in the VM that is two thirds of the fight's script time, on every frame, also on the
 * frames that are skipped (their Draw events run for their game logic).  Here the same event is
 * done by C code that performs the same operations in the same order on the same doubles: the
 * same builtins (sin and cos through the same memo, draw_sprite_ext through its builtin), the
 * same comparisons (GameMaker's 1e-5 tolerance), the same variables written with the same values.
 *
 * A translation is used only when the event's byte code in GAME.DAT is exactly the one it was
 * made from (a hash), and only for the common case: when a ring flashes (the soul segments) or
 * the debug keys are on, or a variable is missing or not a number, the VM runs the event as
 * before.  -nonative turns all of it off (for tests: the game must be the same either way).
 */
#include "gm.h"
#include "gfx.h"
#include "bi.h"
#include "fdsincos.h"

typedef int (*NativeFn)(Instance *self);      /* 1 = done, 0 = let the VM run the event */
NativeFn *g_native;                           /* per code entry; NULL: none (vm.c) */
int g_native_off;                             /* -nonative */
unsigned long g_st_native, g_st_native_vm;
double gm_trig(int fn, double x);             /* bi_core.c: sin (0) / cos (1) through the memo */
void bvar_get(Instance *in, int id, int idx, RValue *out);
void bvar_set(Instance *in, int id, int idx, const RValue *v);
BuiltinFn builtin_lookup(const char *name);

/* GameMaker's comparison of two reals: -1, 0 (within 1e-5), 1; NaN compares as 1 (vm.c cmp3_fpu) */
static inline int cmp3(double a, double b) {
    double d;
    uint64_t bits;
    uint32_t hi, lo, m;
    /* (the same bits, not a NaN: equal - most compares here are of whole numbers that are equal, without the 387's
     * subtraction, a store and a reload) */
    memcpy(&bits, &a, 8);
    {
        uint64_t bb;
        memcpy(&bb, &b, 8);
        if (bits == bb && ((uint32_t)(bits >> 52) & 0x7FF) != 0x7FF) return 0;
    }
    d = a - b;
    memcpy(&bits, &d, 8);
    hi = (uint32_t)(bits >> 32);
    lo = (uint32_t)bits;
    m = hi & 0x7FFFFFFF;
    if (m < 0x3EE4F8B5u || (m == 0x3EE4F8B5u && lo < 0x88E368F1u)) return 0;
    if (m > 0x7FF00000u || (m == 0x7FF00000u && lo)) return 1;
    return (int32_t)hi < 0 ? -1 : 1;
}
/* instance variable by key: the VM's lookup */
static inline RValue *ivar(Instance *in, int key) {
    RValue *e = &in->vars.e[key & in->vars.mask];
    if (e->pad == key) return e;
    return e->pad ? varmap_probe(&in->vars, key) : NULL;
}
/* ivar through a small cache: a variable's entry stays where it is until the instance's table grows (and its mask
 * with it) - the eye shots' outside and collision tests look up memorymode and active for ~70 shots every step, many of
 * them past a collision in the table */
typedef struct { Instance *in; const RValue *e0; int id, key, mask; RValue *v; } IVC;
#define IVC_N 256
static IVC ivc[IVC_N];
static inline __attribute__((always_inline)) RValue *ivar_c(Instance *in, int key) {
    IVC *c = &ivc[(unsigned)(((uintptr_t)in >> 4) ^ ((unsigned)key * 7u)) & (IVC_N - 1)];
    RValue *v;
    if (c->in == in && c->id == in->id && c->key == key && c->e0 == in->vars.e && c->mask == in->vars.mask) return c->v;
    v = ivar(in, key);
    if (v) { c->in = in; c->id = in->id; c->key = key; c->e0 = in->vars.e; c->mask = in->vars.mask; c->v = v; }
    return v;
}
/* ivar through the instance's own three slots (gm.h nv_*): slot s always holds the same key */
static inline __attribute__((always_inline)) RValue *ivar_n(Instance *in, int s, int key) {
    RValue *v;
    if (in->nv_e0 != in->vars.e || in->nv_mask != in->vars.mask) {
        in->nv_e0 = in->vars.e; in->nv_mask = in->vars.mask;
        in->nv_v[0] = in->nv_v[1] = in->nv_v[2] = NULL;
    }
    if ((v = in->nv_v[s]) != NULL) return v;
    return in->nv_v[s] = ivar(in, key);
}
/* store a real as POPV does (the entry exists: checked before) */
static inline void ivar_set(RValue *e, double v) {
    if (e->type == VT_STR || e->type == VT_ARR) rv_release(e);
    e->r = v;
    e->type = VT_REAL;
}

static int k_siner, k_frozen, k_flash, k_op, k_blend2, k_i, k_offx, k_offy, k_offs, k_offx2, k_offy2, k_offs2, k_offv, k_offv2;
static int k_mf1, k_mf2, k_mf3;
static int s_soul_rescue, s_debug;
static BuiltinFn f_dse;
static int bv_x, bv_y, bv_spr, bv_img, bv_blend;

/* draw_sprite_ext through its builtin.  On a frame that is not drawn (frame skipping) the call has
 * no effect at all (the builtin converts its arguments and returns), so it is left out: the
 * arguments that only matter for drawing are not even computed (the callers test g_null_render). */
extern int g_null_render;
static inline void draw_ext(double spr, double img, double x, double y, double xs, double ys, double rot, double col, double alpha) {
    RValue a[9], ret;
    a[0] = rv_real(spr); a[1] = rv_real(img); a[2] = rv_real(x); a[3] = rv_real(y); a[4] = rv_real(xs);
    a[5] = rv_real(ys); a[6] = rv_real(rot); a[7] = rv_real(col); a[8] = rv_real(alpha);
    ret = rv_real(0);
    f_dse(&ret, 9, a);
}
static inline int real_var(Instance *in, int key, RValue **out) {
    RValue *e = ivar(in, key);
    *out = e;
    return e && e->type == VT_REAL;
}

/* the part all three events start with:
 *   if (frozen == 0) siner = siner + 1;  if (flash == 0) { image_blend = c_white; blend2 = c_white; }
 *   if (flash == 1) ...; if (flash == 2) ...  (glowing rings: those two are left to the VM; 99, the
 *   black silhouettes of the intro, takes no branch)
 * Returns 0 (VM) when flash is 1 or 2, debug is 1, or a variable is missing or not a number. */
typedef struct { RValue *siner, *op, *blend2, *i, *a, *b, *c, *a2, *b2, *c2, *v, *v2; double x, y, spr, img; } Ring;
/* a builtin with up to 7 real arguments; its result */
static BuiltinFn f_set_alpha, f_set_color, f_ellipse, f_rgb;
static double call_bi(BuiltinFn f, int n, double a0, double a1, double a2, double a3, double a4, double a5, double a6) {
    RValue a[7], ret;
    a[0] = rv_real(a0); a[1] = rv_real(a1); a[2] = rv_real(a2); a[3] = rv_real(a3); a[4] = rv_real(a4); a[5] = rv_real(a5);
    a[6] = rv_real(a6);
    ret = rv_real(0);
    f(&ret, n, a);
    return ret.r;
}
/* a ring that glows (flash 1: the left ring, 2: the right one; the soul segments): a translucent
 * ellipse behind it (drawn frames only: nothing on a skipped frame) and its colour from siner:
 *   ring 1: draw_set_color(65535) first; 1: ellipse (x - 70, y + 50, x + 30, y - 40, 16776960),
 *           image_blend = rgb(100 - sin(siner / 3) * 100, 230, 255); 2: ellipse ((x + op) + 70, y + 50,
 *           (x + op) - 30, y - 40, 4235519), blend2 = rgb(230, 180, 100 - sin(siner / 3) * 100)
 *   ring 2: 1: ellipse (x - 85, y + 40, x + 85, y - 40, 16711680), image_blend = rgb(120 - sin(siner / 3) / 2 * 100
 *           (twice), 255); 2: ellipse ((x - 105) + op, y + 40, (x + 85) + op, y - 40, 16711935),
 *           blend2 = rgb(230, 100 - sin(siner / 3) * 100, 200)
 *   ring 3: 1: ellipse (x - 45, y + 40, x + 45, y - 40, 32768), image_blend = rgb(100 - sin(siner / 3) * 100, 255,
 *           the same); 2: ellipse ((x - 45) + op, y + 40, (x + 45) + op, y - 40, 65535),
 *           blend2 = rgb(230, 230, 130 - sin(siner / 3) * 120)
 * each with draw_set_alpha(sin(siner / 3) / 2) before the ellipse and draw_set_alpha(1) after */
static void ring_flash(Instance *in, Ring *R_, int ring, int which) {
    double sn = R_->siner->r, x, y, op = R_->op->r, c;
    RValue t;
    bvar_get(in, bv_x, -1, &t); x = t.r;
    bvar_get(in, bv_y, -1, &t); y = t.r;
    if (ring == 1) call_bi(f_set_color, 1, 65535, 0, 0, 0, 0, 0, 0);
    call_bi(f_set_alpha, 1, gm_trig(0, sn / 3) / 2, 0, 0, 0, 0, 0, 0);
    if (!g_null_render) {
        if (ring == 1 && which == 1) call_bi(f_ellipse, 7, x - 70, y + 50, x + 30, y - 40, 16776960, 0, 0);
        if (ring == 1 && which == 2) call_bi(f_ellipse, 7, (x + op) + 70, y + 50, (x + op) - 30, y - 40, 4235519, 0, 0);
        if (ring == 2 && which == 1) call_bi(f_ellipse, 7, x - 85, y + 40, x + 85, y - 40, 16711680, 0, 0);
        if (ring == 2 && which == 2) call_bi(f_ellipse, 7, (x - 105) + op, y + 40, (x + 85) + op, y - 40, 16711935, 0, 0);
        if (ring == 3 && which == 1) call_bi(f_ellipse, 7, x - 45, y + 40, x + 45, y - 40, 32768, 0, 0);
        if (ring == 3 && which == 2) call_bi(f_ellipse, 7, (x - 45) + op, y + 40, (x + 45) + op, y - 40, 65535, 0, 0);
    }
    call_bi(f_set_alpha, 1, 1, 0, 0, 0, 0, 0, 0);
    if (which == 1) {
        if (ring == 1) c = call_bi(f_rgb, 3, 100 - gm_trig(0, sn / 3) * 100, 230, 255, 0, 0, 0, 0);
        else if (ring == 2) c = call_bi(f_rgb, 3, 120 - (gm_trig(0, sn / 3) / 2) * 100, 120 - (gm_trig(0, sn / 3) / 2) * 100, 255, 0, 0, 0, 0);
        else c = call_bi(f_rgb, 3, 100 - gm_trig(0, sn / 3) * 100, 255, 100 - gm_trig(0, sn / 3) * 100, 0, 0, 0, 0);
        t = rv_real(c);
        bvar_set(in, bv_blend, -1, &t);
    } else {
        if (ring == 1) c = call_bi(f_rgb, 3, 230, 180, 100 - gm_trig(0, sn / 3) * 100, 0, 0, 0, 0);
        else if (ring == 2) c = call_bi(f_rgb, 3, 230, 100 - gm_trig(0, sn / 3) * 100, 200, 0, 0, 0, 0);
        else c = call_bi(f_rgb, 3, 230, 230, 130 - gm_trig(0, sn / 3) * 120, 0, 0, 0, 0);
        ivar_set(R_->blend2, c);
    }
}
static int ring_begin(Instance *in, Ring *R_, int has_debug, int has_v, int ring) {
    RValue *frozen, *flash, *g;
    RValue t;
    if (!real_var(in, k_siner, &R_->siner) || !real_var(in, k_frozen, &frozen) || !real_var(in, k_flash, &flash) ||
        !real_var(in, k_op, &R_->op) || !ivar(in, k_blend2) || !(R_->i = ivar(in, k_i)) || !(R_->a = ivar(in, k_offx)) ||
        !(R_->b = ivar(in, k_offy)) || !(R_->c = ivar(in, k_offs)) || !(R_->a2 = ivar(in, k_offx2)) ||
        !(R_->b2 = ivar(in, k_offy2)) || !(R_->c2 = ivar(in, k_offs2))) {
        g_st_native_vm++;
        return 0;
    }
    if (has_v && (!(R_->v = ivar(in, k_offv)) || !(R_->v2 = ivar(in, k_offv2)))) return 0;
    R_->blend2 = ivar(in, k_blend2);
    if ((cmp3(flash->r, 1) == 0 || cmp3(flash->r, 2) == 0) && (!f_set_alpha || !f_set_color || !f_ellipse || !f_rgb)) return 0;
    g = &g_globals[s_soul_rescue];
    if (g->type != VT_REAL) return 0;
    if (has_debug) {
        g = &g_globals[s_debug];
        if (g->type != VT_REAL || cmp3(g->r, 1) == 0) return 0;
    }
    /* from here on the event is done here */
    if (cmp3(frozen->r, 0) == 0) R_->siner->r = R_->siner->r + 1.0;
    if (cmp3(flash->r, 0) == 0) {
        t = rv_real(16777215.0);
        bvar_set(in, bv_blend, -1, &t);
        ivar_set(R_->blend2, 16777215.0);
    }
    if (cmp3(flash->r, 1) == 0) ring_flash(in, R_, ring, 1);
    if (cmp3(flash->r, 2) == 0) ring_flash(in, R_, ring, 2);
    /* the builtin variables the loops read (Draw events do not move the instance meanwhile) */
    bvar_get(in, bv_x, -1, &t); R_->x = t.r;
    bvar_get(in, bv_y, -1, &t); R_->y = t.r;
    bvar_get(in, bv_spr, -1, &t); R_->spr = t.r;
    bvar_get(in, bv_img, -1, &t); R_->img = t.r;
    return 1;
}
static inline double blend_now(Instance *in) { RValue t; bvar_get(in, bv_blend, -1, &t); return t.r; }
/* The loops' counters and siner are whole numbers: sums and products of them are made as integers
 * and turned into doubles from their bits (int_dbl: without a co-processor every double operation is
 * a library call), and what depends on i alone, like sin((i - 34) / 3) * 45, is computed once per i
 * (the same function of the same doubles: the same results).  Any value that is not such a whole
 * number takes the plain double expression. */
static inline int whole(double v, int *out) { return bits_get_int(DBL_HI(&v), DBL_LO(&v), out); }
/* a + b, a * k + b for whole numbers (exact) */
static inline double sum_d(double a, double b) {
    int x, y;
    if (whole(a, &x) && whole(b, &y) && x > -SMALL_INT_MAX / 2 && x < SMALL_INT_MAX / 2 && y > -SMALL_INT_MAX / 2 && y < SMALL_INT_MAX / 2)
        return int_dbl(x + y);
    return a + b;
}
static inline double lin_d(double i, int k, int b) {       /* i * k + b */
    int x;
    if (whole(i, &x) && x > -4096 && x < 4096) return int_dbl(x * k + b);
    return i * k + b;
}
/* offs = sin((siner + i * 4) / 6) * 2; if (offs > 1) offs = (offs - 1) / 3; else offs = 0 */
static inline double puff(RValue *c, double siner, double i) {
    double offs = gm_trig(0, sum_d(siner, lin_d(i, 4, 0)) / 6) * 2;
    ivar_set(c, offs);
    if (cmp3(offs, 1) > 0) offs = (offs - 1) / 3;
    else offs = 0;
    ivar_set(c, offs);
    return offs;
}
/* per-i constants: t[k] = fn(((k + sub) / div)) * mul for k = 0..n-1 */
typedef struct { int ok; double v[16]; } ITab;
static inline double itab(ITab *t, int n, double i, int fn, int sub, double div, double mul) {
    int k;
    if (!t->ok) {
        for (k = 0; k < n; k++) t->v[k] = gm_trig(fn, ((double)k - sub) / div) * mul;
        t->ok = 1;
    }
    if (whole(i, &k) && k >= 0 && k < n) return t->v[k];
    return gm_trig(fn, (i - sub) / div) * mul;
}
static ITab t3a, t3b, t2a, t2b, t2c, t1a, t1b;
/* where the loops over the pieces start.  A piece's variables (offx, offy, offs, ...) depend on its
 * i alone, each piece overwrites the previous one's, and only the drawing reads them in between: on
 * a frame that is not drawn, only the last piece's values are left at the end, so only the last
 * piece is computed (the same values: the same operations on the same doubles; i ends at n as
 * before) */
static int no_draw;              /* this event's pieces are not drawn: a skipped frame */
static inline double loop_start(int n) { return no_draw ? int_dbl(n - 1) : 0; }

/* gml_Object_obj_floweypipetest_3_Draw_0: two rings of 16 */
static int nat_pipe3(Instance *in) {
    Ring q;
    double i, offs, blend, sr;
    if (!ring_begin(in, &q, 1, 0, 3)) return 0;
    no_draw = g_null_render;
    blend = blend_now(in);
    sr = g_globals[s_soul_rescue].r;
    ivar_set(q.i, loop_start(16));
    for (i = q.i->r; cmp3(i, 16) < 0; i = q.i->r) {
        /* offx = x + sin((i - 34) / 3) * 45; offy = (y + cos((i - 34) / 3) * 40) + cos((i + siner) / 6) * 8 */
        double offx = q.x + itab(&t3a, 16, i, 0, 34, 3, 45);
        double offy;
        ivar_set(q.a, offx);
        offy = (q.y + itab(&t3b, 16, i, 1, 34, 3, 40)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 8;
        ivar_set(q.b, offy);
        offs = puff(q.c, q.siner->r, i);
        if (no_draw) ;
        else if (cmp3(sr, 5) < 0) { double s1 = 1 + offs; draw_ext(q.spr, q.img, offx, offy, s1, s1, lin_d(i, 20, 50), blend, 1); }
        else draw_ext(q.spr, q.img, offx, offy, 1, 1, lin_d(i, 20, 50), 8421504.0, 1);
        ivar_set(q.i, sum_d(i, 1));
    }
    ivar_set(q.i, loop_start(16));
    for (i = q.i->r; cmp3(i, 16) < 0; i = q.i->r) {
        double offx2 = (q.x - itab(&t3a, 16, i, 0, 34, 3, 45)) + q.op->r;
        double offy2;
        ivar_set(q.a2, offx2);
        offy2 = (q.y + itab(&t3b, 16, i, 1, 34, 3, 40)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 8;
        ivar_set(q.b2, offy2);
        offs = puff(q.c2, q.siner->r, i);
        if (no_draw) ;
        else if (cmp3(sr, 6) < 0) { double s1 = 1 + offs; draw_ext(q.spr, q.img, offx2, offy2, s1, s1, lin_d(i, -20, -50), q.blend2->r, 1); }
        else draw_ext(q.spr, q.img, offx2, offy2, 1, 1, lin_d(i, -20, -50), 8421504.0, 1);
        ivar_set(q.i, sum_d(i, 1));
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweypipetest_2_Draw_0: two rings of 13 */
static int nat_pipe2(Instance *in) {
    Ring q;
    double i, offs, blend, sr, offv;
    {
        RValue *m;
        if (!real_var(in, k_mf1, &m) || !real_var(in, k_mf2, &m) || !real_var(in, k_mf3, &m)) return 0;
    }
    if (!ring_begin(in, &q, 1, 1, 2)) return 0;
    no_draw = g_null_render;
    blend = blend_now(in);
    sr = g_globals[s_soul_rescue].r;
    ivar_set(q.i, loop_start(13));
    for (i = q.i->r; cmp3(i, 13) < 0; i = q.i->r) {
        /* offx = x + sin((i - 49) / 3) * 85; offy = (y + cos((i - 3) / 2.2) * 40) + cos((i + siner) / 6) * 8 */
        double offx = q.x + itab(&t2a, 13, i, 0, 49, 3, 85);
        double offy;
        ivar_set(q.a, offx);
        offy = (q.y + itab(&t2b, 13, i, 1, 3, 2.2, 40)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 8;
        ivar_set(q.b, offy);
        offs = puff(q.c, q.siner->r, i);
        offv = lin_d(i, -12, -330);
        ivar_set(q.v, offv);
        if (cmp3(i, 5) > 0) { offv = lin_d(i, -20, -310); ivar_set(q.v, offv); }
        if (cmp3(i, 7) > 0) { offv = lin_d(i, -22, -310); ivar_set(q.v, offv); }
        /* ys = (1 + offs) - sin(i / 5) * 0.3 */
        if (no_draw) ;
        else if (cmp3(sr, 3) < 0) draw_ext(q.spr, q.img, offx, offy, 1 + offs, (1 + offs) - itab(&t2c, 13, i, 0, 0, 5, 0.3), offv, blend, 1);
        else draw_ext(q.spr, q.img, offx, offy, 1, 1, offv, 8421504.0, 1);
        ivar_set(q.i, sum_d(i, 1));
    }
    ivar_set(q.i, loop_start(13));
    for (i = q.i->r; cmp3(i, 13) < 0; i = q.i->r) {
        double offx2 = (q.x - itab(&t2a, 13, i, 0, 49, 3, 85)) + q.op->r;
        double offy2;
        ivar_set(q.a2, offx2);
        offy2 = (q.y + itab(&t2b, 13, i, 1, 3, 2.2, 40)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 8;
        ivar_set(q.b2, offy2);
        offs = puff(q.c2, q.siner->r, i);
        /* offv2 = i * 12 + magicfactor; i > 5: i * 30 + magicfactor2; i > 7: i * 20 + magicfactor3 */
        offv = sum_d(lin_d(i, 12, 0), ivar(in, k_mf1)->r);
        ivar_set(q.v2, offv);
        if (cmp3(i, 5) > 0) { offv = sum_d(lin_d(i, 30, 0), ivar(in, k_mf2)->r); ivar_set(q.v2, offv); }
        if (cmp3(i, 7) > 0) { offv = sum_d(lin_d(i, 20, 0), ivar(in, k_mf3)->r); ivar_set(q.v2, offv); }
        if (no_draw) ;
        else if (cmp3(sr, 4) < 0) draw_ext(q.spr, q.img, offx2, offy2, -1 - offs, (1 + offs) - itab(&t2c, 13, i, 0, 0, 5, 0.3), offv, q.blend2->r, 1);
        else draw_ext(q.spr, q.img, offx2, offy2, -1, 1, offv, 8421504.0, 1);
        ivar_set(q.i, sum_d(i, 1));
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweypipetest_Draw_0: two rings of 10 (no debug keys in this one) */
static int nat_pipe1(Instance *in) {
    Ring q;
    double i, offs, blend, sr;
    if (!ring_begin(in, &q, 0, 0, 1)) return 0;
    no_draw = g_null_render;
    blend = blend_now(in);
    sr = g_globals[s_soul_rescue].r;
    ivar_set(q.i, loop_start(10));
    for (i = q.i->r; cmp3(i, 10) < 0; i = q.i->r) {
        /* offx = (x + sin((i - 45) / 3) * 60) - i * 2; offy = (y + cos((i - 45) / 3) * 50) + cos((i + siner) / 6) * 8 */
        double offx = (q.x + itab(&t1a, 10, i, 0, 45, 3, 60)) - lin_d(i, 2, 0);
        double offy;
        ivar_set(q.a, offx);
        offy = (q.y + itab(&t1b, 10, i, 1, 45, 3, 50)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 8;
        ivar_set(q.b, offy);
        offs = puff(q.c, q.siner->r, i);
        if (no_draw) {
            /* the else branch below also sets offy and offs */
            if (cmp3(sr, 1) >= 0) {
                offy = (q.y + itab(&t1b, 10, i, 1, 45, 3, 50)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 4;
                ivar_set(q.b, offy);
                ivar_set(q.c, 0);
            }
        } else if (cmp3(sr, 1) < 0) { double s1 = 1 + offs; draw_ext(q.spr, q.img, offx, offy, s1, s1, lin_d(i, 20, 30), blend, 1); }
        else {
            offy = (q.y + itab(&t1b, 10, i, 1, 45, 3, 50)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 4;
            ivar_set(q.b, offy);
            ivar_set(q.c, 0);
            draw_ext(q.spr, q.img, offx, offy, 1 + q.c->r, 1 + q.c->r, lin_d(i, 20, 30), 8421504.0, 1);
        }
        ivar_set(q.i, sum_d(i, 1));
    }
    ivar_set(q.i, loop_start(10));
    for (i = q.i->r; cmp3(i, 10) < 0; i = q.i->r) {
        double offx2 = ((q.x - itab(&t1a, 10, i, 0, 45, 3, 60)) + lin_d(i, 2, 0)) + q.op->r;
        double offy2;
        ivar_set(q.a2, offx2);
        offy2 = (q.y + itab(&t1b, 10, i, 1, 45, 3, 50)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 8;
        ivar_set(q.b2, offy2);
        offs = puff(q.c2, q.siner->r, i);
        if (no_draw) {
            /* the else branch below also sets offy2 and offs2 */
            if (cmp3(sr, 2) >= 0) {
                offy2 = (q.y + itab(&t1b, 10, i, 1, 45, 3, 50)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 4;
                ivar_set(q.b2, offy2);
                ivar_set(q.c2, 0);
            }
        } else if (cmp3(sr, 2) < 0) { double s1 = 1 + offs; draw_ext(q.spr, q.img, offx2, offy2, s1, s1, lin_d(i, -20, 150), q.blend2->r, 1); }
        else {
            offy2 = (q.y + itab(&t1b, 10, i, 1, 45, 3, 50)) + gm_trig(1, sum_d(i, q.siner->r) / 6) * 4;
            ivar_set(q.b2, offy2);
            ivar_set(q.c2, 0);
            draw_ext(q.spr, q.img, offx2, offy2, 1 + q.c2->r, 1 + q.c2->r, lin_d(i, -20, 150), 8421504.0, 1);
        }
        ivar_set(q.i, sum_d(i, 1));
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_eyeshot_a_Step_0 (the 73 spinning eye shots of the finale):
 *   image_angle = image_angle + 10; if (size < 1) size = size + 0.1; image_xscale = size; image_yscale = size */
static int k_size, k_memorymode, k_active, o_eyeshot = -1;
/* Lite: an eye shot parked off the screen (memorymode 1: active 0, invisible) - its motion, turning and growth change
 * nothing that is read: a file load sets its position, speed, angle and size back from what it saved, a save
 * destroys it (saved_active 0), its collision and outside events do nothing while it is inactive.  So in Lite it is
 * left where it is (the eye shots keep accelerating once parked: ~70 of them in the eye attack, each a speed, a
 * direction's cosine and sine and a move every step) */
extern int g_flowey_fast, g_flite_exact, g_flite_noapprox;
/* (an eye shot is made invisible only by its outside event, in memorymode 1, together with active = 0; its save / load
 * events set both back together: so in the fight an invisible eye shot is a parked one.  g_flite_park: the eye shot's
 * object index while Lite leaves parked ones alone (ffast.c), else -1) */
int g_flite_park = -1;
static int nat_eyeshot_step(Instance *in) {
    RValue *sz;
    if (!in->visible && in->obj == g_flite_park) { g_st_native++; return 1; }
    sz = ivar_n(in, 2, k_size);
    if (!sz || sz->type != VT_REAL) { g_st_native_vm++; return 0; }
    /* image_angle and the scales are plain fields (bvars.c bvar_field): the VM writes them so too */
    in->image_angle = in->image_angle + 10.0;
    if (cmp3(sz->r, 1) < 0) ivar_set(sz, sz->r + 0.1);
    in->image_xscale = sz->r;
    in->image_yscale = sz->r;
    g_st_native++;
    return 1;
}
/* gml_Object_obj_eyeshot_a_Other_0 (outside the room; fires every step for the shots kept far off):
 *   if (memorymode == 0) instance_destroy(); if (memorymode == 1) { active = 0; visible = 0 }
 * memorymode 0 goes to the VM (it destroys the instance) */
static int nat_eyeshot_outside(Instance *in) {
    RValue *mm = ivar(in, k_memorymode), *ac;
    if (!mm || mm->type != VT_REAL || cmp3(mm->r, 0) == 0) { g_st_native_vm++; return 0; }
    if (cmp3(mm->r, 1) == 0) {
        ac = ivar(in, k_active);
        if (!ac) { g_st_native_vm++; return 0; }
        ivar_set(ac, 0);
        in->visible = 0;                /* bvar_set of visible = 0 */
    }
    g_st_native++;
    return 1;
}

/* ------------------------------------------------------------ the body's breathing layers
 * Their Draw events set a few variables from sines of siner (state: kept exactly, also on skipped
 * frames) and draw with them (drawn frames only).  The same operations on the same doubles as the
 * VM: x, y, image_xscale, image_index are plain fields (bvars.c bvar_field), sprite_index and
 * image_blend come through bvar_get, merge_color through its builtin. */
static int k_growth, k_growth2, k_growth3, k_ssx, k_ssx2, k_ssx3, k_ssy, k_msin, k_msin2, k_msin3, k_ysin, k_ysin2,
           k_ysin3, k_blend3, k_siner2, k_acon, k_desperate, k_xr;
static int bv_bgalpha, bv_bgx;
static BuiltinFn f_merge;
static inline double bv_num(Instance *in, int bv) { RValue t; bvar_get(in, bv, -1, &t); return t.r; }

/* gml_Object_obj_sidestalk_Draw_0:
 *   if (frozen == 0) siner += 1; growth = 1 + cos(siner / 5) * 0.01; ssx = sin(siner / 3) * 2 * image_xscale;
 *   ssy = cos(siner / 3) * 2; if (frozen != 0) image_speed = 1; if (frozen == 0) image_speed = 3;
 *   draw_sprite_ext(sprite_index, image_index, x - ssx, y + ssy, image_xscale, growth, 0, image_blend, 1) */
static int nat_sidestalk(Instance *in) {
    RValue *siner, *frozen, *growth, *ssx, *ssy;
    int fz;
    if (!real_var(in, k_siner, &siner) || !real_var(in, k_frozen, &frozen) || !(growth = ivar(in, k_growth)) ||
        !(ssx = ivar(in, k_ssx)) || !(ssy = ivar(in, k_ssy))) { g_st_native_vm++; return 0; }
    fz = cmp3(frozen->r, 0) == 0;
    if (fz) siner->r = siner->r + 1.0;
    ivar_set(growth, 1.0 + gm_trig(1, siner->r / 5.0) * 0.01);
    ivar_set(ssx, gm_trig(0, siner->r / 3.0) * 2.0 * in->image_xscale);
    ivar_set(ssy, gm_trig(1, siner->r / 3.0) * 2.0);
    if (!fz) in->image_speed = 1.0;
    else in->image_speed = 3.0;
    if (!g_null_render)
        draw_ext(bv_num(in, bv_spr), in->image_index, in->x - ssx->r, in->y + ssy->r, in->image_xscale, growth->r, 0,
                 bv_num(in, bv_blend), 1);
    g_st_native++;
    return 1;
}

/* gml_Object_obj_bgpipe_Draw_0:
 *   if (frozen == 0) siner += 1; msin = sin(siner / 9) * 2; ysin = cos(siner / 8) * 1; growth = sin(siner / 7) * 0.012;
 *   msin2 = sin(siner / 10) * 1.5; ysin2 = cos(siner / 9) * 0.8; growth2 = sin(siner / 8) * 0.01;
 *   msin3 = sin(siner / 11) * 1; ysin3 = cos(siner / 10) * 0.5; growth3 = sin(siner / 9) * 0.005;
 *   blend3 = merge_color(image_blend, 0, 0.4); three draws (the pipes behind, darker) */
static int nat_bgpipe(Instance *in) {
    RValue *siner, *frozen, *msin, *ysin, *growth, *msin2, *ysin2, *growth2, *msin3, *ysin3, *growth3, *blend3, a[3], ret;
    double sn;
    if (!real_var(in, k_siner, &siner) || !real_var(in, k_frozen, &frozen) || !(msin = ivar(in, k_msin)) ||
        !(ysin = ivar(in, k_ysin)) || !(growth = ivar(in, k_growth)) || !(msin2 = ivar(in, k_msin2)) ||
        !(ysin2 = ivar(in, k_ysin2)) || !(growth2 = ivar(in, k_growth2)) || !(msin3 = ivar(in, k_msin3)) ||
        !(ysin3 = ivar(in, k_ysin3)) || !(growth3 = ivar(in, k_growth3)) || !(blend3 = ivar(in, k_blend3))) {
        g_st_native_vm++;
        return 0;
    }
    if (cmp3(frozen->r, 0) == 0) siner->r = siner->r + 1.0;
    sn = siner->r;
    ivar_set(msin, gm_trig(0, sn / 9.0) * 2.0);
    ivar_set(ysin, gm_trig(1, sn / 8.0) * 1.0);
    ivar_set(growth, gm_trig(0, sn / 7.0) * 0.012);
    ivar_set(msin2, gm_trig(0, sn / 10.0) * 1.5);
    ivar_set(ysin2, gm_trig(1, sn / 9.0) * 0.8);
    ivar_set(growth2, gm_trig(0, sn / 8.0) * 0.01);
    ivar_set(msin3, gm_trig(0, sn / 11.0) * 1.0);
    ivar_set(ysin3, gm_trig(1, sn / 10.0) * 0.5);
    ivar_set(growth3, gm_trig(0, sn / 9.0) * 0.005);
    a[0] = rv_real(bv_num(in, bv_blend)); a[1] = rv_real(0); a[2] = rv_real(0.4);
    ret = rv_real(0);
    f_merge(&ret, 3, a);
    ivar_set(blend3, ret.r);
    if (!g_null_render) {
        double spr = bv_num(in, bv_spr), xs = in->image_xscale;
        draw_ext(spr, in->image_index, in->x + (msin3->r - 60.0) * xs, (in->y + ysin3->r) - 20.0, growth3->r + xs, 1, 0, blend3->r, 1);
        draw_ext(spr, in->image_index, in->x + (msin2->r - 40.0) * xs, (in->y + ysin2->r) - 10.0, growth2->r + xs, 1, 0, blend3->r, 1);
        draw_ext(spr, in->image_index, in->x + msin->r * xs, in->y + ysin->r, growth->r + xs, 1, 0, bv_num(in, bv_blend), 1);
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_vines_flowey_Draw_0:
 *   if (frozen == 0) siner += 1; growth = 1 + sin(siner / 6) * 0.05; growth2 = 1 + cos(siner / 6) * 0.05;
 *   growth3 = 1 - sin(siner / 7) * 0.05; ssx = sin(siner / 4) * 2 * image_xscale; ssx2 = sin(siner / 5) * 1 * image_xscale;
 *   ssx3 = cos(siner / 6) * 0.5 * image_xscale; three draws (sprites 2298, 2297, 2296) */
static int nat_vines(Instance *in) {
    RValue *siner, *frozen, *growth, *growth2, *growth3, *ssx, *ssx2, *ssx3;
    double sn, xs;
    if (!real_var(in, k_siner, &siner) || !real_var(in, k_frozen, &frozen) || !(growth = ivar(in, k_growth)) ||
        !(growth2 = ivar(in, k_growth2)) || !(growth3 = ivar(in, k_growth3)) || !(ssx = ivar(in, k_ssx)) ||
        !(ssx2 = ivar(in, k_ssx2)) || !(ssx3 = ivar(in, k_ssx3))) {
        g_st_native_vm++;
        return 0;
    }
    if (cmp3(frozen->r, 0) == 0) siner->r = siner->r + 1.0;
    sn = siner->r;
    xs = in->image_xscale;
    ivar_set(growth, 1.0 + gm_trig(0, sn / 6.0) * 0.05);
    ivar_set(growth2, 1.0 + gm_trig(1, sn / 6.0) * 0.05);
    ivar_set(growth3, 1.0 - gm_trig(0, sn / 7.0) * 0.05);
    ivar_set(ssx, gm_trig(0, sn / 4.0) * 2.0 * xs);
    ivar_set(ssx2, gm_trig(0, sn / 5.0) * 1.0 * xs);
    ivar_set(ssx3, gm_trig(1, sn / 6.0) * 0.5 * xs);
    if (!g_null_render) {
        double img = in->image_index, bl = bv_num(in, bv_blend);
        draw_ext(2298, img, (in->x - ssx3->r) + 20.0, in->y, xs, growth3->r, 0, bl, 1);
        draw_ext(2297, img, (in->x - ssx2->r) - 20.0, in->y, xs, growth2->r, 0, bl, 1);
        draw_ext(2296, img, in->x - ssx->r, in->y, xs, growth->r, 0, bl, 1);
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_flowey_bgdraw_Draw_0 (the moving background):
 *   for (i = 0; i < 8; i += 1) { siner2 = siner + i; background_alpha[i] = 0.5 + sin(siner2 / 8) * 0.4;
 *   background_x[i] = background_x[i] + sin(siner2 / 8) * 1 }  siner += 1
 * (the second sine is the first one's argument again: the same value) */
static int nat_bgdraw(Instance *in) {
    RValue *siner, *i, *siner2, t;
    if (!real_var(in, k_siner, &siner) || !(i = ivar(in, k_i)) || !(siner2 = ivar(in, k_siner2))) { g_st_native_vm++; return 0; }
    ivar_set(i, 0);
    while (cmp3(i->r, 8) < 0) {
        double sv;
        int k = dbl_trunc(&i->r);
        ivar_set(siner2, siner->r + i->r);
        sv = gm_trig(0, siner2->r / 8.0);
        t = rv_real(0.5 + sv * 0.4);
        bvar_set(in, bv_bgalpha, k, &t);
        bvar_get(in, bv_bgx, k, &t);
        t = rv_real(t.r + sv * 1.0);
        bvar_set(in, bv_bgx, k, &t);
        ivar_set(i, i->r + 1.0);
    }
    siner->r = siner->r + 1.0;
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweyarm_Draw_0 while the arm rests (acon == 0; reaching and firing go to the VM):
 *   if (desperate == 0 && acon == 0) { if (frozen == 0) siner += 0.8; growth = 1 + cos(siner / 6) * 0.03;
 *       ssx = sin(siner / 3) * 4 * image_xscale; ssy = cos(siner / 3) * 4; draw (x - ssx, y + ssy) }
 *   if (desperate == 1 && acon == 0) { if (frozen == 0) siner += 1.2; growth = ...; ssx = sin(siner / 3) * 5 * image_xscale;
 *       ssy = cos(siner / 3) * 8; draw (x - ssx, y + ssy + 2) }
 *   xr = -image_xscale  (then the acon == 2 and acon == 1 parts, not taken) */
static int nat_arm(Instance *in) {
    RValue *siner, *frozen, *acon, *desp, *growth, *ssx, *ssy, *xr;
    int d;
    if (!real_var(in, k_siner, &siner) || !real_var(in, k_frozen, &frozen) || !real_var(in, k_acon, &acon) ||
        !real_var(in, k_desperate, &desp) || !(growth = ivar(in, k_growth)) || !(ssx = ivar(in, k_ssx)) ||
        !(ssy = ivar(in, k_ssy)) || !(xr = ivar(in, k_xr))) {
        g_st_native_vm++;
        return 0;
    }
    if (cmp3(acon->r, 0) != 0) return 0;            /* reaching out: the VM */
    for (d = 0; d < 2; d++) {
        if (cmp3(desp->r, d) != 0) continue;
        if (cmp3(frozen->r, 0) == 0) siner->r = siner->r + (d ? 1.2 : 0.8);
        if (g_null_render && g_flite_park >= 0) continue;   /* (Lite: growth, ssx, ssy only for its own picture) */
        ivar_set(growth, 1.0 + gm_trig(1, siner->r / 6.0) * 0.03);
        ivar_set(ssx, gm_trig(0, siner->r / 3.0) * (d ? 5.0 : 4.0) * in->image_xscale);
        ivar_set(ssy, gm_trig(1, siner->r / 3.0) * (d ? 8.0 : 4.0));
        if (!g_null_render)
            draw_ext(bv_num(in, bv_spr), in->image_index, in->x - ssx->r, d ? (in->y + ssy->r) + 2.0 : in->y + ssy->r,
                     in->image_xscale, growth->r, 0, bv_num(in, bv_blend), 1);
    }
    ivar_set(xr, -in->image_xscale);
    g_st_native++;
    return 1;
}

/* ------------------------------------------------------------ the eyes on a skipped frame
 * Long Draw events of the two eyes: a state machine (con), a few variables, two dozen draws.  On
 * a skipped frame in their usual state (con 0, debug keys off) only the variables change: done
 * here; everything else (drawn frames, the other states) goes to the VM. */
static int k_con, k_md, k_rot, k_rotx, k_roty;
double gm_random(double n);
static int debug_on(void) { RValue *g = &g_globals[s_debug]; return g->type != VT_REAL || cmp3(g->r, 1) == 0; }

/* gml_Object_obj_floweyx_lefteye_Draw_0:
 *   if (con == 0) { if (frozen == 0) { siner += 1; if (desperate == 1) siner += 0.1 }
 *                   else if (frozen != 4) x = (xstart + random(6)) - random(6) }
 *   (debug keys; con 1, 3, 4, 5, 6, 10: none in con 0)
 *   rot = sin(siner / 3) * 4; rotx = sin(siner / 4) * 3; roty = cos(siner / 4) * 3
 *   draws - the one for md == 0, desperate == 1 and frozen neither 0 nor 4 takes random(2), then random(3)
 *   (arguments are evaluated last first) - op = 250 between them */
/* Lite, the eyes charging (con 3 or 10: siner2 += 1.2; md = 1; gr, grgr, grgrgr = colours from nine sines - only for
 * the eye's own picture, and a toggle of them when it fires): on a frame that is not drawn the colours are left out
 * (the eye is drawn again only when the body is: its Draw works them out then); with md 1 its draws take no random
 * numbers; rot, rotx, roty: as in Lite's con 0.  flip: the flipping eye's (desperate == 1 && frozen == 0: siner += 0.5,
 * op 126), else the left eye's (op 250) */
static int k_siner2 = -1;
static int eye_charging(Instance *in, int flip) {
    RValue *con, *s2, *md, *op, *frozen, *siner, *desp;
    int c3, c10;
    if (g_flite_park < 0 || debug_on()) return 0;
    if (!real_var(in, k_con, &con) || !real_var(in, k_siner2, &s2) || !(md = ivar(in, k_md)) || !(op = ivar(in, k_op)))
        return 0;
    c3 = cmp3(con->r, 3) == 0;
    c10 = cmp3(con->r, 10) == 0;
    if (!c3 && !c10) return 0;
    if (flip && (!real_var(in, k_frozen, &frozen) || !real_var(in, k_siner, &siner) || !real_var(in, k_desperate, &desp)))
        return 0;
    ivar_set(s2, s2->r + 1.2);
    ivar_set(md, 1.0);
    if (flip && cmp3(desp->r, 1) == 0 && cmp3(frozen->r, 0) == 0) siner->r = siner->r + 0.5;
    ivar_set(op, flip ? 126.0 : 250.0);
    g_st_native++;
    return 1;
}
static int nat_lefteye_null(Instance *in) {
    RValue *con, *frozen, *siner, *desp, *md, *rot, *rotx, *roty, *op;
    if (!g_null_render) return 0;
    if (!real_var(in, k_con, &con) || !real_var(in, k_frozen, &frozen) || !real_var(in, k_siner, &siner) ||
        !real_var(in, k_desperate, &desp) || !real_var(in, k_md, &md) || !(rot = ivar(in, k_rot)) ||
        !(rotx = ivar(in, k_rotx)) || !(roty = ivar(in, k_roty)) || !(op = ivar(in, k_op)) || debug_on())
        return 0;
    if (cmp3(con->r, 0) != 0) return eye_charging(in, 0);
    if (cmp3(frozen->r, 0) == 0) {
        siner->r = siner->r + 1.0;
        if (cmp3(desp->r, 1) == 0) siner->r = siner->r + 0.1;
    } else if (cmp3(frozen->r, 4) != 0) {
        double a = in->xstart + gm_random(6);
        in->x = a - gm_random(6);
    }
    /* (Lite: rot, rotx, roty only place the eye's own picture, and its Draw works them out again when it draws - left
     * out on the frames that are not drawn) */
    if (g_flite_park < 0) {
        ivar_set(rot, gm_trig(0, siner->r / 3.0) * 4.0);
        ivar_set(rotx, gm_trig(0, siner->r / 4.0) * 3.0);
        ivar_set(roty, gm_trig(1, siner->r / 4.0) * 3.0);
    }
    if (cmp3(md->r, 0) == 0 && cmp3(desp->r, 1) == 0 && cmp3(frozen->r, 0) != 0 && cmp3(frozen->r, 4) != 0) {
        gm_random(2);
        gm_random(3);
    }
    ivar_set(op, 250.0);
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweyx_flipeye_Draw_0:
 *   if (con == 0) { if (frozen == 0) siner += 1; else if (frozen != 4) y = (ystart + random(4)) - random(4) }
 *   (con 1, debug keys, con 3, 4, 5, 6, 10: none in con 0)
 *   if (desperate == 1 && frozen == 0) siner += 0.5
 *   draws (no random numbers), op = 126 between them */
static int nat_flipeye_null(Instance *in) {
    RValue *con, *frozen, *siner, *desp, *op;
    if (!g_null_render) return 0;
    if (!real_var(in, k_con, &con) || !real_var(in, k_frozen, &frozen) || !real_var(in, k_siner, &siner) ||
        !real_var(in, k_desperate, &desp) || !(op = ivar(in, k_op)) || debug_on())
        return 0;
    if (cmp3(con->r, 0) != 0) return eye_charging(in, 1);
    if (cmp3(frozen->r, 0) == 0) siner->r = siner->r + 1.0;
    else if (cmp3(frozen->r, 4) != 0) {
        double a = in->ystart + gm_random(4);
        in->y = a - gm_random(4);
    }
    if (cmp3(desp->r, 1) == 0 && cmp3(frozen->r, 0) == 0) siner->r = siner->r + 0.5;
    ivar_set(op, 126.0);
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweyx_tv_Draw_0 on a skipped frame in its usual mode (tvmode 0, no noise burst, no shudder):
 *   draw the static: four random numbers (its position and size jitter)
 *   anim += animspeed; if (anim > animchoice + 1) animspeed = -animspeed; if (anim < animchoice - 1) animspeed = -animspeed
 *   animtimer += 1; if (animtimer > 100) { the noise: five random numbers; animchoice = round(random(100));
 *       anim = animchoice; if (animtimer > 106) animtimer = 0 }
 *   draw the frame (no random numbers); siner += 1
 * (each random() draws one number from the generator whatever its argument; a skipped frame throws them away) */
static int k_tvmode, k_anim, k_animspeed, k_animchoice, k_animtimer, k_overnoiser, k_shudder;
static BuiltinFn f_round;
/* Lite: on a drawn frame too, with the draws of the byte code (1.08):
 *   draw_sprite_ext(2310, anim, (x + 20) + r4, (y + 50) + r3, (size + 0.9) + r2, (size + r1) + 0.4, 0, 16777215, 1)
 *     (r1 .. r4 drawn in that order: the arguments are pushed last first: r1 = random(0.1), r2 = random(0.1),
 *     r3 = random(4), r4 = random(4))
 *   the noise (animtimer > 100): draw_sprite_ext(2309, random(3), (x + 20) + r4, (y + 50) + r3, (size + 0.8) + r2,
 *     (size + r1) + 0.4, 0, 16777215, 1) with r1 .. r4 drawn before the frame's random(3)
 *   draw_sprite(sprite_index, image_index, x, y + sin(siner / 3) * 1) */
extern int g_flowey_fast, g_flite_exact;
static BuiltinFn f_dspr;
static int nat_tv_null(Instance *in) {
    RValue *tvm, *anim, *asp, *ach, *atm, *siner, *ovn, *shu, *sz = NULL, a[1], ret;
    double r1, r2, r3, r4;
    int draw = !g_null_render;
    if (draw && (g_flowey_fast < 2 || g_flite_exact || !f_dse || !f_dspr)) return 0;
    if (!real_var(in, k_tvmode, &tvm) || !real_var(in, k_anim, &anim) || !real_var(in, k_animspeed, &asp) ||
        !real_var(in, k_animchoice, &ach) || !real_var(in, k_animtimer, &atm) || !real_var(in, k_siner, &siner) ||
        !real_var(in, k_overnoiser, &ovn) || !real_var(in, k_shudder, &shu) || !f_round)
        return 0;
    if (draw && !real_var(in, k_size, &sz)) return 0;
    if (cmp3(tvm->r, 0) != 0 || cmp3(ovn->r, 0) > 0 || cmp3(shu->r, 0) > 0) return 0;
    r1 = gm_random(0.1); r2 = gm_random(0.1); r3 = gm_random(4); r4 = gm_random(4);
    if (draw) draw_ext(2310.0, anim->r, (in->x + 20.0) + r4, (in->y + 50.0) + r3, (sz->r + 0.9) + r2, (sz->r + r1) + 0.4, 0.0, 16777215.0, 1.0);
    ivar_set(anim, anim->r + asp->r);
    if (cmp3(anim->r, ach->r + 1.0) > 0) ivar_set(asp, -asp->r);
    if (cmp3(anim->r, ach->r - 1.0) < 0) ivar_set(asp, -asp->r);
    ivar_set(atm, atm->r + 1.0);
    if (cmp3(atm->r, 100) > 0) {
        double fr;
        r1 = gm_random(0.1); r2 = gm_random(0.1); r3 = gm_random(4); r4 = gm_random(4); fr = gm_random(3);
        if (draw) draw_ext(2309.0, fr, (in->x + 20.0) + r4, (in->y + 50.0) + r3, (sz->r + 0.8) + r2, (sz->r + r1) + 0.4, 0.0, 16777215.0, 1.0);
        a[0] = rv_real(gm_random(100));
        ret = rv_real(0);
        f_round(&ret, 1, a);
        ivar_set(ach, ret.r);
        ivar_set(anim, ach->r);
        if (cmp3(atm->r, 106) > 0) ivar_set(atm, 0);
    }
    if (draw) {
        RValue av[4], rr;
        av[0] = rv_real((double)in->sprite_index); av[1] = rv_real(in->image_index); av[2] = rv_real(in->x);
        av[3] = rv_real(in->y + gm_trig(0, siner->r / 3.0) * 1.0);
        rr = rv_real(0);
        f_dspr(&rr, 4, av);
    }
    ivar_set(siner, siner->r + 1.0);
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweyx_mouth_Draw_0 on a skipped frame (con not 3, 5 or 7; debug keys off):
 *   onoff += 1; if (onoff > 3) onoff = 0; draw_set_color(0); (the black fills behind the mouth: nothing)
 *   if (con == 4) cntr += 1 (and a draw); if (frozen == 0) { siner += 1; if (desperate == 1) siner += 0.4; anim += 0.25 }
 *   op = 60; mode 0: rotbonus -= 5 (else 0), xbonus -= 2 (else 0), ybonus: 0;
 *   mode 1: ybonus -= 2 (above -4), xbonus += 2 (below 6), rotbonus += 5 (below 15);
 *   mode 2: ybonus -= 4 (above -8), xbonus += 2 (below 6), rotbonus += 8 (below 24); (the draws)
 *   laugh 1: siner = 0; laughtimer += 1; its pose (rotbonus, xbonus, ybonus) for laughtimer 1..7; 6 -> 1 */
static int k_onoff, k_cntr, k_mode, k_rotbonus, k_xbonus, k_ybonus, k_laugh, k_laughtimer;
static int nat_mouth_null(Instance *in) {
    RValue *onoff, *con, *frozen, *siner, *desp, *anim, *op, *mode, *rb, *xb, *yb, *laugh, *lt, *cntr = NULL;
    if (!g_null_render) return 0;
    if (!real_var(in, k_onoff, &onoff) || !real_var(in, k_con, &con) || !real_var(in, k_frozen, &frozen) ||
        !real_var(in, k_siner, &siner) || !real_var(in, k_desperate, &desp) || !real_var(in, k_anim, &anim) ||
        !(op = ivar(in, k_op)) || !real_var(in, k_mode, &mode) || !real_var(in, k_rotbonus, &rb) ||
        !real_var(in, k_xbonus, &xb) || !real_var(in, k_ybonus, &yb) || !real_var(in, k_laugh, &laugh) ||
        !real_var(in, k_laughtimer, &lt) || debug_on() || !f_set_color ||
        cmp3(con->r, 3) == 0 || cmp3(con->r, 5) == 0 || cmp3(con->r, 7) == 0)
        return 0;
    if (cmp3(con->r, 4) == 0 && !real_var(in, k_cntr, &cntr)) return 0;
    ivar_set(onoff, onoff->r + 1.0);
    if (cmp3(onoff->r, 3) > 0) ivar_set(onoff, 0);
    call_bi(f_set_color, 1, 0, 0, 0, 0, 0, 0, 0);
    if (cntr) ivar_set(cntr, cntr->r + 1.0);
    if (cmp3(frozen->r, 0) == 0) {
        siner->r = siner->r + 1.0;
        if (cmp3(desp->r, 1) == 0) siner->r = siner->r + 0.4;
        ivar_set(anim, anim->r + 0.25);
    }
    ivar_set(op, 60.0);
    if (cmp3(mode->r, 0) == 0) {
        if (cmp3(rb->r, 0) > 0) ivar_set(rb, rb->r - 5.0); else ivar_set(rb, 0);
        if (cmp3(xb->r, 0) > 0) ivar_set(xb, xb->r - 2.0); else ivar_set(xb, 0);
        if (cmp3(yb->r, 0) < 0) ivar_set(yb, yb->r + 2.0); else ivar_set(yb, 0);
        ivar_set(yb, 0);
    }
    if (cmp3(mode->r, 1) == 0) {
        if (cmp3(yb->r, -4) > 0) ivar_set(yb, yb->r - 2.0);
        if (cmp3(xb->r, 6) < 0) ivar_set(xb, xb->r + 2.0);
        if (cmp3(rb->r, 15) < 0) ivar_set(rb, rb->r + 5.0);
    }
    if (cmp3(mode->r, 2) == 0) {
        if (cmp3(yb->r, -8) > 0) ivar_set(yb, yb->r - 4.0);
        if (cmp3(xb->r, 6) < 0) ivar_set(xb, xb->r + 2.0);
        if (cmp3(rb->r, 24) < 0) ivar_set(rb, rb->r + 8.0);
    }
    if (cmp3(laugh->r, 1) == 0) {
        static const double pose[7][3] = {{-3, -1, 0}, {6, 2, -1}, {18, 4, -3}, {20, 6, -4}, {12, 4, -3}, {6, 2, -2}, {0, 0, 0}};
        int t;
        ivar_set(siner, 0);
        ivar_set(lt, lt->r + 1.0);
        for (t = 0; t < 7; t++)
            if (cmp3(lt->r, t + 1) == 0) { ivar_set(rb, pose[t][0]); ivar_set(xb, pose[t][1]); ivar_set(yb, pose[t][2]); }
        if (cmp3(lt->r, 6) == 0) ivar_set(lt, 1.0);
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_floweydmgwriter_Draw_0 (the damage number and HP bar) on a skipped frame:
 *   thisnum = dmg; if (thisnum >= 0) { place = 0; numadd = 10; while (thisnum >= numadd) { place += 1; numadd *= 10 } }
 *   else { thisnum = 0; place = 0 }; thisnum2 = thisnum; for (i = place; i >= 0; i -= 1) {
 *       numnum[i] = floor(thisnum2 / power(10, i)); thisnum2 = thisnum2 - numnum[i] * power(10, i) }
 *   draw_set_color(0), (bar), draw_set_color(4210752), (bar), draw_set_color(65280), (bar if apparenthp > 0)
 *   for (i = place; i >= 0; i -= 1) { draw_set_color(255); (digit) }
 *   if (y > ystart) { y = ystart; vspeed = 0; gravity = 0 }
 * (the bars are a script that sorts its corners into locals and fills: nothing on a skipped frame) */
static int k_dmg, k_thisnum, k_place, k_numadd, k_thisnum2, k_numnum, bv_vspeed;
static BuiltinFn f_floor, f_power;
void vm_popa_v(Instance *in, int key, int idx, RValue *v);
static int nat_dmgwriter_null(Instance *in) {
    RValue *dmg, *tn, *place, *nadd, *tn2, *iv, a[2], ret, t;
    if (!g_null_render || !f_floor || !f_power || !f_set_color || bv_vspeed < 0) return 0;
    if (!real_var(in, k_dmg, &dmg) || !(tn = ivar(in, k_thisnum)) || !(place = ivar(in, k_place)) ||
        !(nadd = ivar(in, k_numadd)) || !(tn2 = ivar(in, k_thisnum2)) || !(iv = ivar(in, k_i)))
        return 0;
    ivar_set(tn, dmg->r);
    if (cmp3(tn->r, 0) >= 0) {
        ivar_set(place, 0);
        ivar_set(nadd, 10);
        while (cmp3(tn->r, nadd->r) >= 0) {
            ivar_set(place, place->r + 1.0);
            ivar_set(nadd, nadd->r * 10.0);
        }
    } else {
        ivar_set(tn, 0);
        ivar_set(place, 0);
    }
    ivar_set(tn2, tn->r);
    ivar_set(iv, place->r);
    while (cmp3(iv->r, 0) >= 0) {
        double p, q, d;
        int idx = dbl_trunc(&iv->r);
        a[0] = rv_real(10); a[1] = rv_real(iv->r); ret = rv_real(0);
        f_power(&ret, 2, a);
        p = ret.r;                                        /* (power has no side effects: the second call is this value) */
        q = (DBL_LO(&p) | (DBL_HI(&p) << 1)) ? tn2->r / p : 0.0;      /* DIV: a divisor of +-0 gives 0 */
        a[0] = rv_real(q); ret = rv_real(0);
        f_floor(&ret, 1, a);
        d = ret.r;
        vm_popa_v(in, k_numnum, idx, &ret);              /* numnum[i] = ...; read back below: the same real */
        ivar_set(tn2, tn2->r - d * p);
        ivar_set(iv, iv->r - 1.0);
    }
    call_bi(f_set_color, 1, 0, 0, 0, 0, 0, 0, 0);
    call_bi(f_set_color, 1, 4210752, 0, 0, 0, 0, 0, 0);
    call_bi(f_set_color, 1, 65280, 0, 0, 0, 0, 0, 0);
    ivar_set(iv, place->r);
    while (cmp3(iv->r, 0) >= 0) {
        call_bi(f_set_color, 1, 255, 0, 0, 0, 0, 0, 0);
        ivar_set(iv, iv->r - 1.0);
    }
    if (cmp3(in->y, in->ystart) > 0) {
        in->y = in->ystart;
        t = rv_real(0);
        bvar_set(in, bv_vspeed, -1, &t);
        in->gravity = 0.0;
    }
    g_st_native++;
    return 1;
}

/* ------------------------------------------------------------ the frying pan (soul 5)
 * gml_Object_obj_6pan_fire_Step_0 (its ~40 flames): if (vspeed > 0) depth = -13; visible = 1;
 *   if (y > room_height) instance_destroy()  - the last one goes to the VM (the whole event there) */
static int nat_6panfire_step(Instance *in) {
    if (cmp3(in->y, (double)R.h) > 0) { g_st_native_vm++; return 0; }
    if (cmp3(in->vspeed, 0) > 0) in->depth = -13.0;      /* (depth, vspeed: plain fields, as POPB / PUSHB) */
    in->visible = 1;                                     /* bvar_set of visible = 1 */
    g_st_native++;
    return 1;
}
/* obj_6knife Step (the knife soul's segment: 42 knives, every one moved each step after the act's place and angle; the
 * byte code was ~11 ms of a 386DX-40's step there - rig 2026-12-03):
 *   if (type == 0 || type == 2) {
 *       if (instance_exists(obj_6knife_act)) { x = relx + obj_6knife_act.x; y = rely + obj_6knife_act.y;
 *                                              image_angle = obj_6knife_act.image_angle + inita; }
 *       if (y > room_height + 60) { y -= sprite_width * 6; rely -= sprite_width * 6; }
 *       if (y < -60) { y += sprite_width * 6; rely += sprite_width * 6; }
 *       if (x > room_width + 60) { x -= sprite_width * 7; relx -= sprite_width * 7; }
 *       if (x < -60) { x += sprite_width * 7; relx += sprite_width * 7; }
 *       if (type == 2) (the shake: random numbers - left to the VM) }
 *   if (type == 1) (homing on the heart: the VM)
 * Here type 0 with relx, rely, inita reals and a sprite (sprite_width as the builtin: its width times image_xscale). */
static int k_relx, k_rely, k_inita, k_ktype, o_knife_act = -1;
/* (6.24: the compares that are clearly false - a knife on the screen - as one 387 compare each, not cmp3's subtraction,
 * store and reload: ~0.6 ms of a 386DX-40's step with 41 knives; type 0 read off its bits) */
static inline int near0_bits(const double *v) {
    uint32_t hi, lo, m;
    memcpy(&lo, v, 4);
    memcpy(&hi, (const char *)v + 4, 4);
    m = hi & 0x7FFFFFFFu;                                 /* |v| < 0.00001 (3EE4F8B5 88E368F1): cmp3(v, 0) == 0 */
    return m < 0x3EE4F8B5u || (m == 0x3EE4F8B5u && lo < 0x88E368F1u);
}
static int nat_6knife_step(Instance *in) {
    RValue *type, *relx, *rely, *inita;
    Instance *act;
    double rh = (double)R.h, rw = (double)R.w;
#define KSW (G.spr[in->sprite_index].w * in->image_xscale)
    if (o_knife_act < 0 || !real_var(in, k_ktype, &type) || !near0_bits(&type->r)) { g_st_native_vm++; return 0; }
    if (!real_var(in, k_relx, &relx) || !real_var(in, k_rely, &rely) || !real_var(in, k_inita, &inita) ||
        in->sprite_index < 0 || in->sprite_index >= G.nspr) { g_st_native_vm++; return 0; }
    if ((act = inst_resolve_first(o_knife_act)) != NULL) {
        in->x = relx->r + act->x;
        in->y = rely->r + act->y;
        in->image_angle = act->image_angle + inita->r;
    }
    /* (y < rh + 59: cmp3(y, rh + 60) is -1; y > -59: cmp3(y, -60) is 1; the same for x) */
    if (!(in->y < rh + 59.0) && cmp3(in->y, rh + 60) > 0) { double sw = KSW; in->y = in->y - sw * 6; rely->r = rely->r - sw * 6; }
    if (!(in->y > -59.0) && cmp3(in->y, -60) < 0) { double sw = KSW; in->y = in->y + sw * 6; rely->r = rely->r + sw * 6; }
    if (!(in->x < rw + 59.0) && cmp3(in->x, rw + 60) > 0) { double sw = KSW; in->x = in->x - sw * 7; relx->r = relx->r - sw * 7; }
    if (!(in->x > -59.0) && cmp3(in->x, -60) < 0) { double sw = KSW; in->x = in->x + sw * 7; relx->r = relx->r + sw * 7; }
#undef KSW
    g_st_native++;
    return 1;
}
/* gml_Object_obj_6book_wordbullet_Draw_0 (the book soul's flying words; its byte code, a word, ~0.4 ms of a 386DX-40's
 * skipped frame - six or so words), the byte code's order kept:
 *   counter += 1; scr_setfont(2) (language not "ja": draw_set_font(2)); width = string_width(word);
 *   factor = 100 / width; draw_set_color(image_blend); draw_text_transformed(x, y, word, factor, 4.2, 0);
 *   if (hspeed > 0 && x > 405) instance_destroy(); if (hspeed < 0 && x < 120) instance_destroy();
 *   if (type == 2) { shake += 0.2; x += random(shake) - random(shake); y += random(shake) - random(shake) }
 * (instance_destroy as from the byte code: its Destroy event now, the event goes on.)  counter, width, factor, type,
 * shake reals and word a string (width and factor are made by the first draw: the VM's), else the VM. */
static int k_wcounter = -2, k_wword, k_wwidth, k_wfactor, k_wtype, k_wshake;
static int s_language;                       /* (defined below, with the master's Draw) */
static int key_of(const char *name);
static BuiltinFn f_setfont, f_idestroy;
static int nat_wordbullet_draw(Instance *in) {
    RValue *cnt, *word, *width, *factor, *type, *shake, *lang, ret, t, bl;
    double w;
    if (k_wcounter == -2) {
        k_wcounter = key_of("counter"); k_wword = key_of("word"); k_wwidth = key_of("width"); k_wfactor = key_of("factor");
        k_wtype = key_of("type"); k_wshake = key_of("shake");
    }
    if (s_language < 0 || !f_setfont || !f_set_color || !f_idestroy || bv_blend < 0) return 0;
    if (!real_var(in, k_wcounter, &cnt) || !(word = ivar(in, k_wword)) || word->type != VT_STR || !word->s ||
        !real_var(in, k_wwidth, &width) || !real_var(in, k_wfactor, &factor) || !real_var(in, k_wtype, &type) ||
        !real_var(in, k_wshake, &shake))
        return 0;
    lang = &g_globals[s_language];
    if (lang->type != VT_STR || !lang->s || (lang->s->len == 2 && lang->s->s[0] == 'j' && lang->s->s[1] == 'a')) return 0;
    cnt->r = cnt->r + 1.0;
    call_bi(f_setfont, 1, 2.0, 0, 0, 0, 0, 0, 0);
    w = text_width(word->s->s);
    width->r = w;
    factor->r = 100.0 / width->r;
    bvar_get(in, bv_blend, -1, &bl);
    call_bi(f_set_color, 1, bl.r, 0, 0, 0, 0, 0, 0);
    if (!g_null_render) draw_text_raw(in->x, in->y, word->s->s, factor->r, 4.2, 0, g_draw_color, g_draw_alpha);
    if (cmp3(in->hspeed, 0) > 0 && cmp3(in->x, 405) > 0) { ret = rv_real(0); f_idestroy(&ret, 0, &t); }
    if (cmp3(in->hspeed, 0) < 0 && cmp3(in->x, 120) < 0) { ret = rv_real(0); f_idestroy(&ret, 0, &t); }
    if (cmp3(type->r, 2) == 0) {
        double r1, r2;
        shake->r = shake->r + 0.2;
        r1 = gm_random(shake->r);
        r2 = gm_random(shake->r);
        in->x = in->x + (r1 - r2);
        r1 = gm_random(shake->r);
        r2 = gm_random(shake->r);
        in->y = in->y + (r1 - r2);
    }
    g_st_native++;
    return 1;
}
/* gml_Object_obj_6book_master_Draw_0 (the book soul's two scrolling columns of pages) with con 0:
 *   i = 0; while (i < 6) { draw_sprite_ext(spr_6book (2329), image_index, 100, -170 + 170 * i + booky, 2, 2, 0, c_white, 1);
 *                          draw_sprite_ext(2329, image_index, 540, 170 * i + booky2, -2, -2, 0, c_white, 1); i += 1 }
 *   booky += 4; booky2 -= 4; if (booky > 170) booky -= 170; if (booky2 < -170) booky2 += 170;
 *   (con 0: none of its sequences)  obj_vsflowey_heart kept in x 245 .. 382, y >= 138 (its first instance read; here
 *   already within: else the VM, decided before anything is written).  i, booky, booky2, con reals, else the VM. */
static int k_booky = -2, k_booky2, k_bcon, o_bheart = -2;
static int nat_book_master_draw(Instance *in) {
    RValue *iv, *by, *by2, *con;
    Instance *h;
    int k;
    /* (find_object once: it is a search by name through ~1700 objects - ~4 ms of a 386's frame, rig 2026-12-03) */
    if (k_booky == -2) { k_booky = key_of("booky"); k_booky2 = key_of("booky2"); k_bcon = key_of("con"); o_bheart = find_object("obj_vsflowey_heart"); }
    if (!f_dse || !(iv = ivar(in, k_i)) || iv->type != VT_REAL || !real_var(in, k_booky, &by) ||
        !real_var(in, k_booky2, &by2) || !real_var(in, k_bcon, &con) || cmp3(con->r, 0) != 0)
        return 0;
    if (o_bheart != 1587 || !(h = inst_resolve_first(1587)) ||
        cmp3(h->x, 245) < 0 || cmp3(h->x, 382) > 0 || cmp3(h->y, 138) < 0)
        return 0;
    if (!g_null_render)
        for (k = 0; k < 6; k++) {
            draw_ext(2329, in->image_index, 100, (-170.0 + 170.0 * k) + by->r, 2, 2, 0, 16777215, 1);
            draw_ext(2329, in->image_index, 540, 170.0 * k + by2->r, -2, -2, 0, 16777215, 1);
        }
    iv->r = 6.0;
    by->r = by->r + 4.0;
    by2->r = by2->r - 4.0;
    if (cmp3(by->r, 170) > 0) by->r = by->r - 170.0;
    if (cmp3(by2->r, -170) < 0) by2->r = by2->r + 170.0;
    g_st_native++;
    return 1;
}
/* obj_6shoe_musicnote Step (the shoe soul's ~30 notes): siner++; x += sin(siner / 3); y += cos(siner / 3).  The two
 * library calls of one argument (a new one every step: the memo finds none) from one reduction, fd_sincos - the same
 * bits; ~270 us a note on a 386DX-40 with the byte code (rig 2026-12-03).  siner a real, else the VM. */
static int nat_musicnote_step(Instance *in) {
    RValue *siner;
    double a, sn, cs;
    if (!real_var(in, k_siner, &siner)) { g_st_native_vm++; return 0; }
    siner->r = siner->r + 1.0;
    a = siner->r / 3.0;
    fd_sincos(a, &sn, &cs);
    in->x = in->x + sn;
    in->y = in->y + cs;
    g_st_native++;
    return 1;
}
/* obj_mouthball_s Step (the trail of the flytrap attack's mouth balls: 30 of them, 5 behind each ball; their byte code was
 * the largest part of that attack's step on a 386DX-40 once its pictures were cheap - rig 2026-12-03), the byte code's
 * order kept:
 *   if (nowsize < size) nowsize += 0.1;  if (nowsize > size) nowsize = size;
 *   image_xscale = nowsize + sin(siner / 6) * 0.1;  image_yscale = (the same);
 *   if (dont == 0) { xprev4 = xprev3; yprev4 = yprev3; xprev3 = xprev2; yprev3 = yprev2; xprev2 = xprevious;
 *                    yprev2 = yprevious; x = parent.xprev4; y = parent.yprev4; }
 *   if (dont == 1) instance_destroy();          (that step: the VM)
 *   siner += 1;
 * Here every named value a real, dont 0 or another value than 1, parent a whole number naming an instance (inst_by_id,
 * as the VM's resolve_target) whose xprev4 and yprev4 are reals. */
static int k_nowsize, k_dont, k_xp2, k_xp3, k_xp4, k_yp2, k_yp3, k_yp4, k_mbparent;
static int nat_mouthball_s_step(Instance *in) {
    RValue *nowsize, *size, *siner, *dont, *xp2, *xp3, *xp4, *yp2, *yp3, *yp4, *par, *pxp4 = NULL, *pyp4 = NULL;
    Instance *p = NULL;
    double sc;
    int dz;
    if (!real_var(in, k_nowsize, &nowsize) || !real_var(in, k_size, &size) || !real_var(in, k_siner, &siner) ||
        !real_var(in, k_dont, &dont) || cmp3(dont->r, 1) == 0) { g_st_native_vm++; return 0; }
    dz = cmp3(dont->r, 0) == 0;
    if (dz) {
        int pid;
        if (!real_var(in, k_xp2, &xp2) || !real_var(in, k_xp3, &xp3) || !real_var(in, k_xp4, &xp4) || !real_var(in, k_yp2, &yp2) ||
            !real_var(in, k_yp3, &yp3) || !real_var(in, k_yp4, &yp4) || !real_var(in, k_mbparent, &par) ||
            !(par->r >= -2147483647.0 && par->r <= 2147483647.0) || (double)(pid = (int)par->r) != par->r ||
            pid < INST_ID_BASE || !(p = inst_by_id(pid)) || !real_var(p, k_xp4, &pxp4) || !real_var(p, k_yp4, &pyp4))
            { g_st_native_vm++; return 0; }
    }
    if (cmp3(nowsize->r, size->r) < 0) nowsize->r = nowsize->r + 0.1;
    if (cmp3(nowsize->r, size->r) > 0) nowsize->r = size->r;
    sc = nowsize->r + gm_trig(0, siner->r / 6) * 0.1;
    in->image_xscale = sc;
    in->image_yscale = nowsize->r + gm_trig(0, siner->r / 6) * 0.1;
    if (dz) {
        double px = pxp4->r, py = pyp4->r;      /* (read before this instance's own writes: p may be this one) */
        xp4->r = xp3->r; yp4->r = yp3->r;
        xp3->r = xp2->r; yp3->r = yp2->r;
        xp2->r = in->xprevious; yp2->r = in->yprevious;
        in->x = p == in ? xp4->r : px;
        in->y = p == in ? yp4->r : py;
    }
    siner->r = siner->r + 1;
    g_st_native++;
    return 1;
}
/* gml_Object_obj_6pan_Draw_0 (the three pans) on a skipped frame, away from the moment it throws its flames:
 *   siner += 1; draw_set_color(0); xox = lengthdir_x(220, rot + 180); yoy = lengthdir_y(220, rot + 180); (triangle)
 *   if (ss == 1) { x += sin(siner / 3) * 5; y += cos(siner / 2) * 2 }; (the pan); counter += 1;
 *   57 < counter < 60: rot += 2; (60 < counter < 62: the flames - the VM); 63 <= counter < 67: rot -= 3;
 *   63 <= counter < 72: ss = 0; 70 < counter < 72: rot += 6;
 *   counter >= 72: image_index = 0; rot += 5; if (rot > 3) { ss = 1; rot = 0; counter = 50; if (num == 12) counter = -20 } */
static int k_xox, k_yoy, k_ss, k_counter, k_num;
static BuiltinFn f_ldx, f_ldy;
static int nat_6pan_null(Instance *in) {
    RValue *siner, *xox, *yoy, *ss, *rot, *counter, *num, a[2], ret;
    double c;
    if (!g_null_render || !f_ldx || !f_ldy || !f_set_color) return 0;
    if (!real_var(in, k_siner, &siner) || !(xox = ivar(in, k_xox)) || !(yoy = ivar(in, k_yoy)) || !real_var(in, k_ss, &ss) ||
        !real_var(in, k_rot, &rot) || !real_var(in, k_counter, &counter) || !real_var(in, k_num, &num))
        return 0;
    c = counter->r + 1.0;
    if (cmp3(c, 60) > 0 && cmp3(c, 62) < 0) return 0;       /* the flames: the VM */
    siner->r = siner->r + 1.0;
    call_bi(f_set_color, 1, 0, 0, 0, 0, 0, 0, 0);
    a[0] = rv_real(220); a[1] = rv_real(rot->r + 180.0); ret = rv_real(0);
    f_ldx(&ret, 2, a);
    ivar_set(xox, ret.r);
    a[0] = rv_real(220); a[1] = rv_real(rot->r + 180.0); ret = rv_real(0);
    f_ldy(&ret, 2, a);
    ivar_set(yoy, ret.r);
    if (cmp3(ss->r, 1) == 0) {
        in->x = in->x + gm_trig(0, siner->r / 3.0) * 5.0;
        in->y = in->y + gm_trig(1, siner->r / 2.0) * 2.0;
    }
    counter->r = c;
    if (cmp3(c, 57) > 0 && cmp3(c, 60) < 0) rot->r = rot->r + 2.0;
    if (cmp3(c, 63) >= 0 && cmp3(c, 67) < 0) rot->r = rot->r - 3.0;
    if (cmp3(c, 63) >= 0 && cmp3(c, 72) < 0) ivar_set(ss, 0);
    if (cmp3(c, 70) > 0 && cmp3(c, 72) < 0) rot->r = rot->r + 6.0;
    if (cmp3(c, 72) >= 0) {
        in->image_index = 0.0;
        rot->r = rot->r + 5.0;
        if (cmp3(rot->r, 3) > 0) {
            ivar_set(ss, 1.0);
            ivar_set(rot, 0);
            ivar_set(counter, 50.0);
            if (cmp3(num->r, 12) == 0) ivar_set(counter, -20.0);
        }
    }
    g_st_native++;
    return 1;
}

/* ------------------------------------------------------------ the glove soul's ring bosses
 * gml_Object_obj_6glove_boss_Step_0 (a dozen bosses with 7 gloves going round each):
 *   angspeed = 1.1 + sin(siner / 6) * 0.5; radius += sin(siner / 12) * 3; siner += 1;
 *   for (i = 0; i < maxnum; i += 1) if (instance_exists(glove[i])) { gloveang[i] += angspeed;
 *       glove[i].x = x + lengthdir_x(radius, gloveang[i] + ourang); glove[i].y = y + lengthdir_y(radius, gloveang[i] + ourang);
 *       glove[i].image_angle = gloveang[i] + ourang }
 *   if (x < 0) hspeed = -hspeed; if (x > room_width) hspeed = -hspeed; if (slower == 1) { if (speed > 0) speed -= 0.05; else speed = 0 }
 *   if (y > 1000 && spec == 0) instance_destroy(); if (y > room_height && spec == 1 && vspeed > 0)
 *   obj_6glove_boss.vspeed = -abs(vspeed); if (y < 0 && spec == 1 && vspeed < 0) obj_6glove_boss.vspeed = abs(vspeed)
 *   (the boss's y does not change in the event: the last two are left to the VM).  The gloves must be
 *   instance ids and their angles numbers, looked at first, else the VM. */
static int k_angspeed, k_radius, k_maxnum, k_glove, k_gloveang, k_ourang, k_slower, k_spec;
static int bv_hspeed, bv_speed;
static BuiltinFn f_idestroy;
extern int g_flowey_fast, g_flite_exact;
#define GL_TAB 1024
#define GL_ND 32
static double gl_d[GL_ND], gl_sd[GL_ND], gl_cd[GL_ND];
/* (Lite: sin(siner / 6) and sin(siner / 12) by a whole siner - made at the first use, 6.24: the fight's only, 17 KB an
 * 8 MB PC keeps for the rest of the game) */
static struct GlTab { double s6[GL_TAB], s12[GL_TAB]; uint8_t ok[GL_TAB]; } *gl_t;
static uint8_t gl_dok[GL_ND];
static int32_t gl_icd[GL_ND], gl_isd[GL_ND];   /* (the same in 2.30 fixed point) */
/* Lite: sin and cos of an angle in degrees from a table (2048 steps a turn, linear between them: within ~1.2e-6, a
 * glove ~2e-4 pixel from where the library's would put it) - fd_sincos is ~86 us on a 386DX-40, a ring's first glove
 * needed it every step */
#define GLT 2048
static double *glt_s;             /* [GLT + 1], made at the first use (6.24: 16 KB an 8 MB PC keeps elsewhere) */
static void gl_sincos(double deg, double *sn, double *cs) {
    double t, f;
    int i, ic;
    if (!glt_s) {
        if (!(glt_s = (double *)malloc(sizeof(double) * (GLT + 1)))) { fd_sincos(deg * M_PI / 180.0, sn, cs); return; }
        for (i = 0; i <= GLT; i++) glt_s[i] = sin(i * (2 * M_PI / GLT));
    }
    t = deg * (GLT / 360.0);
    if (!(t > -1e9 && t < 1e9)) { fd_sincos(deg * M_PI / 180.0, sn, cs); return; }
    f = floor(t);
    i = (int)(f - floor(f / GLT) * GLT);
    if (i < 0) i += GLT;
    if (i >= GLT) i -= GLT;
    t -= f;                                     /* 0 <= t < 1 */
    *sn = glt_s[i] + (glt_s[i + 1] - glt_s[i]) * t;
    ic = i + GLT / 4;                           /* cos x = sin(x + 90 degrees) */
    if (ic >= GLT) ic -= GLT;
    *cs = glt_s[ic] + (glt_s[ic + 1] - glt_s[ic]) * t;
}
int g_flite_noapprox;           /* -litenoapprox (test): Lite without its numeric shortcuts (the gloves' turning) */
static int nat_glove_boss_step(Instance *in) {
    RValue *angspeed, *radius, *siner, *iv, *maxnum, *glove, *gloveang, *ourang, *slower, *spec, *gl, *ga, ret, t;
    int n, k, k0, lite = g_flowey_fast >= 2 && !g_flite_exact && !g_flite_noapprox, fx = 0;
    double a0 = 0, s0 = 0, c0 = 1;
    int32_t rc = 0, rs = 0, bx = 0, by = 0;
    if (!(angspeed = ivar(in, k_angspeed)) || !real_var(in, k_radius, &radius) || !real_var(in, k_siner, &siner) ||
        !(iv = ivar(in, k_i)) || !real_var(in, k_maxnum, &maxnum) || !(glove = ivar(in, k_glove)) ||
        !(gloveang = ivar(in, k_gloveang)) || !real_var(in, k_ourang, &ourang) || !real_var(in, k_slower, &slower) ||
        !real_var(in, k_spec, &spec) || glove->type != VT_ARR || gloveang->type != VT_ARR || !f_idestroy ||
        bv_hspeed < 0 || bv_speed < 0)
        return 0;
    /* the special boss turning round at an edge (the test input never gets there): the VM */
    if (cmp3(spec->r, 1) == 0 && (cmp3(in->y, (double)R.h) > 0 || cmp3(in->y, 0) < 0)) return 0;
    /* the gloves: maxnum a small whole number, glove[0 .. maxnum - 1] instance ids, gloveang[..] numbers in an
     * array of its own (written in place: what the VM's element store does then) */
    if (!whole(maxnum->r, &n) || n < 0 || n > 64) return 0;
    if (glove->a->nrows < 1 || glove->a->rows[0].len < n || gloveang->a->nrows < 1 || gloveang->a->rows[0].len < n ||
        gloveang->a->ref != 1)
        return 0;
    gl = glove->a->rows[0].v;
    ga = gloveang->a->rows[0].v;
    for (k = 0; k < n; k++) {
        int id;
        if (gl[k].type != VT_REAL || ga[k].type != VT_REAL || !dbl_get_int(&gl[k].r, &id) || id < INST_ID_BASE) return 0;
    }
    {
        /* Lite: sin(siner / 6) and sin(siner / 12) for a whole siner from a table (the same values: made by gm_trig
         * of the same doubles the first time) */
        int si;
        if (lite && whole(siner->r, &si) && si >= 0 && si < GL_TAB &&
            (gl_t || (gl_t = (struct GlTab *)calloc(1, sizeof *gl_t)) != NULL)) {
            if (!gl_t->ok[si]) { gl_t->s6[si] = gm_trig(0, siner->r / 6.0); gl_t->s12[si] = gm_trig(0, siner->r / 12.0); gl_t->ok[si] = 1; }
            ivar_set(angspeed, 1.1 + gl_t->s6[si] * 0.5);
            radius->r = radius->r + gl_t->s12[si] * 3.0;
        } else {
            ivar_set(angspeed, 1.1 + gm_trig(0, siner->r / 6.0) * 0.5);
            radius->r = radius->r + gm_trig(0, siner->r / 12.0) * 3.0;
        }
    }
    siner->r = siner->r + 1.0;
    k0 = -1;
    for (k = 0; k < n; k++) {                             /* i = 0 .. maxnum - 1 */
        int tg;
        double ang, sn, cs;
        Instance *gi;
        dbl_get_int(&gl[k].r, &tg);           /* (from memory: no 387 load and store of the id) */
        if (!(gi = inst_by_id(tg))) continue;             /* instance_exists(glove[i]) */
        ga[k].r = ga[k].r + angspeed->r;
        ang = ga[k].r + ourang->r;                        /* gloveang[i] (as just set) + ourang */
        /* lengthdir_x (bi_core.c): radius * cos(ang * pi / 180), lengthdir_y: -radius * sin(...): both from one
         * reduction (fdsincos.h); the gloves' x, y and image_angle set as a pop to the instance does (vm.c,
         * bvars.c: plain stores) */
        if (lite && k0 >= 0) {
            /* Lite: the gloves of a ring keep their angles apart (all turn by angspeed): this one's sine and cosine
             * from the first glove's, turned by the difference (whose sine and cosine are kept: 7 differences in the
             * fight).  Within ~1e-15 of the library's: a glove sits ~1e-13 pixel from where it would */
            double d = ang - a0, cd, sd, e;
            int q;
            /* (the differences drift in their last bits as each glove's angle adds angspeed with its own rounding: a
             * difference within 1e-7 degree of a kept one takes its sine and cosine - 1e-7 pixel at the ring's radius) */
            /* (kept per glove index: the rings' gloves keep the same differences, k * 360 / 7) */
            q = k & (GL_ND - 1);
            e = gl_d[q] - d;
            if (!gl_dok[q] || !(e < 1e-7 && e > -1e-7)) {
                fd_sincos(d * M_PI / 180.0, &gl_sd[q], &gl_cd[q]);
                gl_d[q] = d;
                gl_dok[q] = 1;
                gl_icd[q] = (int32_t)floor(gl_cd[q] * 1073741824.0 + 0.5);
                gl_isd[q] = (int32_t)floor(gl_sd[q] * 1073741824.0 + 0.5);
            }
            if (fx) {
                /* (the ring's other gloves in 16.16 fixed point from the first one's radius vector: the 387 work of a
                 * glove a third of what it was - ~60 us a glove on a 386DX-40, 56 of them every step; within 2^-15
                 * pixel) */
                int64_t px = (int64_t)rc * gl_icd[q] - (int64_t)rs * gl_isd[q];
                int64_t py = (int64_t)rs * gl_icd[q] + (int64_t)rc * gl_isd[q];
                gi->x = (double)(bx + (int32_t)(px >> 30)) * (1.0 / 65536.0);
                gi->y = (double)(by - (int32_t)(py >> 30)) * (1.0 / 65536.0);
                gi->image_angle = ang;
                continue;
            }
            if (q >= 0) {
                cd = gl_cd[q]; sd = gl_sd[q];
                cs = c0 * cd - s0 * sd;
                sn = s0 * cd + c0 * sd;
            } else fd_sincos(ang * M_PI / 180.0, &sn, &cs);
        } else {
            if (lite) gl_sincos(ang, &sn, &cs);
            else fd_sincos(ang * M_PI / 180.0, &sn, &cs);
            if (lite) {
                double r = radius->r;
                k0 = k; a0 = ang; s0 = sn; c0 = cs;
                /* (fixed point for the others when the ring and its radius are within +-16000 pixels: the sums stay
                 * within 32000) */
                fx = r > -16000.0 && r < 16000.0 && in->x > -16000.0 && in->x < 16000.0 && in->y > -16000.0 && in->y < 16000.0;
                if (fx) {
                    rc = (int32_t)floor(r * cs * 65536.0 + 0.5);
                    rs = (int32_t)floor(r * sn * 65536.0 + 0.5);
                    bx = (int32_t)floor(in->x * 65536.0 + 0.5);
                    by = (int32_t)floor(in->y * 65536.0 + 0.5);
                }
            }
        }
        gi->x = in->x + radius->r * cs;
        gi->y = in->y + -radius->r * sn;
        gi->image_angle = ang;
    }
    ivar_set(iv, (double)n);
    if (cmp3(in->x, 0) < 0) { t = rv_real(-in->hspeed); bvar_set(in, bv_hspeed, -1, &t); }
    if (cmp3(in->x, (double)R.w) > 0) { t = rv_real(-in->hspeed); bvar_set(in, bv_hspeed, -1, &t); }
    if (cmp3(slower->r, 1) == 0) {
        RValue sp;
        bvar_get(in, bv_speed, -1, &sp);
        t = rv_real(cmp3(sp.r, 0) > 0 ? sp.r - 0.05 : 0.0);
        bvar_set(in, bv_speed, -1, &t);
    }
    if (cmp3(in->y, 1000) > 0 && cmp3(spec->r, 0) == 0) {
        ret = rv_real(0);
        f_idestroy(&ret, 0, &t);                          /* (its Destroy event runs here, as from the VM) */
    }
    g_st_native++;
    return 1;
}

/* gml_Object_obj_6glove_part_Step_0: if (shakeboy == 1) { shake += 0.2; x += random(shake) - random(shake);
 * y += ... }: nothing to do otherwise (the shaking: the VM) */
static int k_shakeboy;
static int nat_glovepart_step(Instance *in) {
    RValue *sb;
    if (!real_var(in, k_shakeboy, &sb) || cmp3(sb->r, 1) == 0) return 0;
    g_st_native++;
    return 1;
}

/* ------------------------------------------------------------ the shoe soul's line of stars, skipped frames
 * gml_Object_obj_6shoe_master_Draw_0: siner += 1; type 0: starx -= 8, wrapping at -80 (ioff += 2); type 2:
 * stsp -= 0.2 (not below 0), starx -= stsp; types 0 and 2: 30 stars drawn (i = 0 .. 30), then
 * if (collision_line(-20, yl, room_width + 20, yl, obj_vsflowey_heart, 0, 1)) event_user(1) and the heart
 * kept below the line (yl = stary + sin(siner / 9) * 10).  A hit or a heart above the line (never in the
 * test input): the VM (both looked at first: neither depends on what the event changes before them). */
static int k_stype, k_starx, k_stary, k_ioff, k_stsp, o_heart;
static BuiltinFn f_colline;
static int nat_shoe_null(Instance *in) {
    RValue *siner, *type, *starx, *stary, *ioff, *stsp, *iv;
    Instance *h;
    int stars;
    if (!g_null_render || !f_colline || o_heart != 1587) return 0;
    if (!real_var(in, k_siner, &siner) || !real_var(in, k_stype, &type) || !real_var(in, k_starx, &starx) ||
        !real_var(in, k_stary, &stary) || !real_var(in, k_ioff, &ioff) || !real_var(in, k_stsp, &stsp) ||
        !(iv = ivar(in, k_i)))
        return 0;
    stars = cmp3(type->r, 0) == 0 || cmp3(type->r, 2) == 0;
    if (stars) {
        double yl = stary->r + gm_trig(0, (siner->r + 1.0) / 9.0) * 10.0;
        if (!(h = inst_resolve_first(o_heart)) || cmp3(h->y, yl) < 0) return 0;
        if (call_bi(f_colline, 7, -20, yl, (double)R.w + 20.0, yl, 1587, 0, 1) > 0.5) return 0;
    }
    siner->r = siner->r + 1.0;
    if (cmp3(type->r, 0) == 0) {
        starx->r = starx->r - 8.0;
        if (cmp3(starx->r, -80) < 0) { starx->r = starx->r + 80.0; ioff->r = ioff->r + 2.0; }
    }
    if (cmp3(type->r, 2) == 0) {
        stsp->r = stsp->r - 0.2;
        if (cmp3(stsp->r, 0) < 0) stsp->r = 0.0;
        starx->r = starx->r - stsp->r;
    }
    if (stars) ivar_set(iv, 30);
    g_st_native++;
    return 1;
}

/* ------------------------------------------------------------ events that would change nothing
 * In the last Flowey fight most eye shots fly on far off, inactive and invisible (memorymode 1).
 * For them two events of every step change nothing: the engine may leave out the tests that would
 * run them (step.c do_outside, do_collisions; what those tests make, boxes, is a cache).  Exact by
 * the event's code (guarded by its hash like the translations):
 *   obj_eyeshot_a Other_0 (outside): if (memorymode == 0) instance_destroy(); if (memorymode == 1) { active = 0;
 *       visible = 0 }   - nothing when memorymode is neither 0 nor 1, or is 1 and active is real +0, visible 0
 *   obj_eyeshot_a Collision_1587 (the heart): if (active == 1 && image_alpha > 0.3) event_inherited()
 *       - nothing while active is a number that is not 1 */
static int ci_eyeout = -1, ci_eyecol = -1, ci_vinecol = -1, ci_parcol = -1, ci_eyecol_par, s_myinv = -1;
/* The bullets' collision events with the heart, by their code (natives_init): what makes each do nothing now.  The
 * parents' own code (flowey bullets: 6B9A897F, the souls' bullets: 67FE1B13) does all it does under
 * if (global.my_inv < 0) - nothing while the heart is invulnerable after a hit. */
enum { NK_NONE, NK_EMPTY, NK_ALPHA, NK_FLAME, NK_TYPEHEAL, NK_TYPE, NK_PARENT };
static uint8_t *noopk;
static inline int inv_now(void) {                 /* global.my_inv >= 0 (a whole number: from its sign) */
    int mi;
    if (s_myinv < 0 || g_globals[s_myinv].type != VT_REAL) return -1;
    return whole(g_globals[s_myinv].r, &mi) ? mi >= 0 : cmp3(g_globals[s_myinv].r, 0) >= 0;
}
static inline int eqk(const RValue *v, int k, int *res) {   /* v == k as the VM compares; 0 = not a number */
    int w;
    if (!v || v->type != VT_REAL) return 0;
    *res = whole(v->r, &w) ? w == k : cmp3(v->r, (double)k) == 0;
    return 1;
}
/* step.c, the outside pass: a parked eye shot (invisible: inactive) whose memorymode is exactly 1 - its outside event
 * (memorymode 1: active = 0, visible = 0) changes nothing; with memorymode set back to 0 (the eyes' attack 21) it
 * destroys the shot: the usual test then */
int flite_parked_stays(Instance *in) {
    RValue *mm = ivar_n(in, 0, k_memorymode);
    return mm && mm->type == VT_REAL && DBL_HI(&mm->r) == 0x3FF00000u && !DBL_LO(&mm->r);
}
int native_noop(int ci, Instance *in) {
    RValue *v;
    if (ci < 0) return 0;
    if (noopk && ci < G.ncode && noopk[ci] >= NK_EMPTY && noopk[ci] != NK_ALPHA) {
        int inv, e;
        switch (noopk[ci]) {
        case NK_EMPTY: return 1;
        case NK_PARENT: return inv_now() == 1;
        case NK_FLAME:      /* if (image_index >= 3 && image_index <= 18) event_inherited() */
            if (cmp3(in->image_index, 3) < 0 || cmp3(in->image_index, 18) > 0) return 1;
            return inv_now() == 1;
        case NK_TYPE:       /* if (type == 0) event_inherited() */
            if (!eqk(ivar_c(in, k_stype), 0, &e)) return 0;
            if (!e) return 1;
            return inv_now() == 1;
        case NK_TYPEHEAL:   /* if (type == 0) event_inherited(); if (type == 1) { the heal } */
            if (!eqk(ivar_c(in, k_stype), 0, &e)) return 0;
            if (e) return inv_now() == 1;
            if (!eqk(ivar_c(in, k_stype), 1, &e)) return 0;
            return !e;
        }
        (void)inv;
    }
    if (ci == ci_eyeout) {
        RValue *mm = ivar_n(in, 0, k_memorymode);
        if (!mm || mm->type != VT_REAL) return 0;
        /* (memorymode exactly 1: the comparisons' answers without double arithmetic) */
        if (dbits(mm->r) != 0x3FF0000000000000ull) {
            if (cmp3(mm->r, 0) == 0) return 0;
            if (cmp3(mm->r, 1) != 0) return 1;
        }
        if (in->visible) return 0;
        /* (Lite: an invisible eye shot is a parked one, inactive - see g_flite_park) */
        if (in->obj == g_flite_park) return 1;
        v = ivar_n(in, 1, k_active);
        return v && v->type == VT_REAL && dbits(v->r) == 0;
    }
    if (ci == ci_eyecol || ci == ci_vinecol) {
        int r;
        v = ivar_n(in, 1, k_active);
        if (!v || v->type != VT_REAL) return 0;
        if (dbits(v->r) == 0) return 1;                     /* 0 is not 1 */
        r = cmp3(v->r, 1) != 0;
        if (r) return 1;
        /* active: if (image_alpha > 0.3) event_inherited() - the bullets' parent's collision (ci_parcol), which does
         * all it does under if (global.my_inv < 0): nothing while the heart is invulnerable after a hit (exact: the same
         * compares) */
        if (ci_parcol < 0 || s_myinv < 0 || (ci == ci_eyecol && !ci_eyecol_par)) return 0;
        if (g_globals[s_myinv].type != VT_REAL) return 0;
        {
            /* (my_inv a whole number - it counts 20 down to -1: >= 0 from its sign alone; else the compare) */
            int mi;
            if (whole(g_globals[s_myinv].r, &mi) ? mi < 0 : cmp3(g_globals[s_myinv].r, 0) < 0) {
                /* vulnerable: the event runs if image_alpha > 0.3 (exactly 1: yes) */
                if (DBL_HI(&in->image_alpha) == 0x3FF00000u && !DBL_LO(&in->image_alpha)) return 0;
                return cmp3(in->image_alpha, 0.3) <= 0;
            }
            return 1;
        }
    }
    if (ci == ci_parcol && ci >= 0)                         /* (a bullet that inherits the parent's collision as it is) */
        return s_myinv >= 0 && g_globals[s_myinv].type == VT_REAL && cmp3(g_globals[s_myinv].r, 0) >= 0;
    return 0;
}

/* ------------------------------------------------------------ registration */
static uint32_t code_hash(int ci) {
    const CodeEnt *ce = &G.code[ci];
    CodePage *pg = code_page(ce->page);
    uint32_t end = ((const uint32_t *)(pg + 1))[0], h = 2166136261u, k;
    int j;
    for (j = 0; j < G.ncode; j++)
        if (G.code[j].page == ce->page && G.code[j].off > ce->off && G.code[j].off < end) end = G.code[j].off;
    for (k = ce->off; k < end; k++) h = (h ^ pg->code[k]) * 16777619u;
    return h;
}
static int event_code(const char *obj, int slot) {
    int o = find_object(obj);
    Handler *h;
    if (o < 0) return -1;
    h = obj_handler(o, slot);
    if (!h || h->n != 1 || h->obj != o) return -1;
    return h->code;
}
/* ------------------------------------------------------------ Lite's Flowey fight: the vine attack
 * gml_Object_obj_gigavine_Step_0 and gml_Object_obj_gigavine_preview_Draw_0, as the byte code does them (the VM's
 * compares, the same builtins for colours, lengthdir and the lines).  Lite only (floweyfast=lite): the Lite check
 * (chk/lchk.sh) compares the game state with Exact, which runs the byte code. */
extern int g_flowey_fast, g_flite_exact;
static int k_xxl, k_yyl, k_nowtime, k_maxtime, k_gv, bv_dir, o_gigavine;
static BuiltinFn f_dlw, f_icreate;
/* if (active == 1) { if (image_xscale < 1) { image_xscale += 0.08; if (image_xscale > 0.2) visible = 1 }
 *   else if (con == 0) { image_xscale = 1; con = 2; alarm[4] = 10 }
 *   if (con == 3) { con = 4; alarm[4] = 3 }  if (con == 4) image_blend = make_color_rgb(255, 160 + alarm[4] * 23.33.., same)
 *   if (con == 5) { image_alpha -= 0.2; if (memorymode == 0 && image_alpha < 0.1) instance_destroy();
 *                   if (memorymode == 1 && image_alpha < 0.1) { visible = 0; active = 0 } } } */
static int nat_gigavine_step(Instance *in) {
    RValue *active, *con, *mm, ret, t;
    if (g_flowey_fast < 2 || g_flite_exact) return 0;
    if (!real_var(in, k_active, &active) || !real_var(in, k_con, &con) || !real_var(in, k_memorymode, &mm) || !f_rgb ||
        !f_idestroy)
        return 0;
    /* (a grown vine waiting - active exactly 1, image_xscale exactly 1, con exactly 2: every test below is false) */
    if (DBL_HI(&active->r) == 0x3FF00000u && !DBL_LO(&active->r) && DBL_HI(&in->image_xscale) == 0x3FF00000u &&
        !DBL_LO(&in->image_xscale) && DBL_HI(&con->r) == 0x40000000u && !DBL_LO(&con->r)) { g_st_native++; return 1; }
    if (cmp3(active->r, 1) == 0) {
        if (cmp3(in->image_xscale, 1) < 0) {
            in->image_xscale = in->image_xscale + 0.08;
            if (cmp3(in->image_xscale, 0.2) > 0) in->visible = 1;
        } else if (cmp3(con->r, 0) == 0) {
            in->image_xscale = 1.0;
            ivar_set(con, 2.0);
            in->alarm[4] = 10.0;
            in->alarm_mask |= 1 << 4;
        }
        if (cmp3(con->r, 3) == 0) {
            ivar_set(con, 4.0);
            in->alarm[4] = 3.0;
            in->alarm_mask |= 1 << 4;
        }
        if (cmp3(con->r, 4) == 0) {
            double g = in->alarm[4] * 23.333333333333332 + 160.0, c = call_bi(f_rgb, 3, 255.0, g, g, 0, 0, 0, 0);
            in->image_blend = dbl_trunc(&c);
        }
        if (cmp3(con->r, 5) == 0) {
            in->image_alpha = in->image_alpha - 0.2;
            if (cmp3(mm->r, 0) == 0 && cmp3(in->image_alpha, 0.1) < 0) { ret = rv_real(0); f_idestroy(&ret, 0, &t); }
            if (cmp3(mm->r, 1) == 0 && cmp3(in->image_alpha, 0.1) < 0) { in->visible = 0; ivar_set(active, 0.0); }
        }
    }
    g_st_native++;
    return 1;
}
/* if (active == 1) { onoff += 1; if (onoff > 2) onoff = 0; draw_set_color(255 / 4235519 / 65535 for onoff 0 / 1 / 2);
 *   xxl = lengthdir_x(600, direction); yyl = lengthdir_y(600, direction);
 *   draw_line_width(x - 8, y, (x + xxl) - 8, y + yyl, 2); draw_line_width(x + 8, y, (x + xxl) + 8, y + yyl, 2);
 *   nowtime += 1; if (nowtime > maxtime) { ... the vine made: the VM (once per warning) } } */
static int nat_vwarn_draw(Instance *in) {
    RValue *active, *onoff, *xxl, *yyl, *nowtime, *maxtime, dir;
    double o, lx, ly, x, y;
    if (g_flowey_fast < 2 || g_flite_exact) return 0;
    if (!real_var(in, k_active, &active) || !real_var(in, k_onoff, &onoff) || !real_var(in, k_xxl, &xxl) ||
        !real_var(in, k_yyl, &yyl) || !real_var(in, k_nowtime, &nowtime) || !real_var(in, k_maxtime, &maxtime) ||
        !f_set_color || !f_ldx || !f_ldy || !f_dlw || bv_dir < 0)
        return 0;
    if (cmp3(active->r, 1) != 0) { g_st_native++; return 1; }
    /* the vine is made this time: all of it by the VM (nothing changed yet) */
    if (cmp3(nowtime->r + 1.0, maxtime->r) > 0) return 0;
    o = onoff->r + 1.0;
    ivar_set(onoff, o);
    if (cmp3(o, 2) > 0) { o = 0.0; ivar_set(onoff, 0.0); }
    if (cmp3(o, 0) == 0) call_bi(f_set_color, 1, 255.0, 0, 0, 0, 0, 0, 0);
    if (cmp3(o, 1) == 0) call_bi(f_set_color, 1, 4235519.0, 0, 0, 0, 0, 0, 0);
    if (cmp3(o, 2) == 0) call_bi(f_set_color, 1, 65535.0, 0, 0, 0, 0, 0, 0);
    bvar_get(in, bv_dir, -1, &dir);
    lx = call_bi(f_ldx, 2, 600.0, dir.r, 0, 0, 0, 0, 0);
    ivar_set(xxl, lx);
    ly = call_bi(f_ldy, 2, 600.0, dir.r, 0, 0, 0, 0, 0);
    ivar_set(yyl, ly);
    x = in->x;
    y = in->y;
    if (!g_null_render) {
        call_bi(f_dlw, 5, x - 8.0, y, (x + lx) - 8.0, y + ly, 2.0, 0, 0);
        call_bi(f_dlw, 5, x + 8.0, y, (x + lx) + 8.0, y + ly, 2.0, 0, 0);
    }
    ivar_set(nowtime, nowtime->r + 1.0);
    g_st_native++;
    return 1;
}

/* gml_Object_obj_flowey_master_Draw_0 (the fight's controller: 2200 instructions of byte code, most of them its
 * sequences) in its quiet state - Lite only:
 *   draw_set_color(16777215); scr_setfont(2) (language not "ja": draw_set_font(2)); textscale = 3 (a local);
 *   savetimer -= 1; loadtimer -= 1;  (both now <= 0: no "FILE SAVED / LOADED" text)  darkmode 0, or 2 (the soul
 *   segments' dark: draw_set_color(0); ossafe_fill_rectangle(-20, -20, 700, 500) at the alpha as it is - 6.24: it was the
 *   VM's there, ~1 ms of a 386DX-40's every frame);  draw_set_alpha(1); pd not 1; if (drawhp == 1) { draw_set_color(128); ossafe_fill_rectangle(295, 450, 345, 470);
 *   draw_set_color(65535); if (global.my_hp > 0) ossafe_fill_rectangle(295, 450, 295 + global.my_hp, 470) }
 *   dcon <= 0, introcon <= 0 (so turnturn's test is false), global.debug not 1.
 * Anything else - decided before anything is written or drawn - the VM. ossafe_fill_rectangle: the corners in order,
 * draw_rectangle (os_type 0), as natives3.c's battle controller does it. */
static int k_savetimer, k_loadtimer, k_darkmode, k_pd, k_drawhp, k_dcon, k_introcon, k_turnturn, s_language = -1, s_myhp = -1;
static BuiltinFn f_setfont;
static void ms_osrect(double x1, double y1, double x2, double y2) {
    double q;
    if (cmp3(x1, x2) > 0) { q = x1; x1 = x2; x2 = q; }
    if (cmp3(y1, y2) > 0) { q = y1; y1 = y2; y2 = q; }
    prim_rect(x1, y1, x2, y2, g_draw_color, g_draw_alpha, 0);
}
static int nat_master_draw(Instance *in) {
    RValue *st, *lt, *dm, *pd, *dh, *dc, *ic, *tt, *lang, *dbg, *hp = NULL;
    double s1, l1;
    if (g_flowey_fast < 2 || g_flite_exact || s_language < 0 || s_myhp < 0 || s_debug < 0 || !f_setfont || !f_set_color || !f_set_alpha)
        return 0;
    if (!real_var(in, k_savetimer, &st) || !real_var(in, k_loadtimer, &lt) || !real_var(in, k_darkmode, &dm) ||
        !real_var(in, k_pd, &pd) || !real_var(in, k_drawhp, &dh) || !real_var(in, k_dcon, &dc) ||
        !real_var(in, k_introcon, &ic) || !real_var(in, k_turnturn, &tt))
        return 0;
    lang = &g_globals[s_language];
    if (lang->type != VT_STR || !lang->s || (lang->s->len == 2 && lang->s->s[0] == 'j' && lang->s->s[1] == 'a')) return 0;
    dbg = &g_globals[s_debug];
    if (dbg->type != VT_REAL || cmp3(dbg->r, 1) == 0) return 0;
    s1 = st->r - 1.0;
    l1 = lt->r - 1.0;
    if (cmp3(s1, 0) > 0 || cmp3(l1, 0) > 0 || (cmp3(dm->r, 0) != 0 && cmp3(dm->r, 2) != 0) || cmp3(pd->r, 1) == 0 ||
        cmp3(dc->r, 0) > 0 || cmp3(ic->r, 0) > 0)
        return 0;
    if (cmp3(dh->r, 1) == 0) {
        hp = &g_globals[s_myhp];
        if (hp->type != VT_REAL) return 0;
    }
    call_bi(f_set_color, 1, 16777215.0, 0, 0, 0, 0, 0, 0);
    call_bi(f_setfont, 1, 2.0, 0, 0, 0, 0, 0, 0);
    ivar_set(st, s1);
    ivar_set(lt, l1);
    if (cmp3(dm->r, 0) > 0) {                             /* (darkmode 2) */
        call_bi(f_set_color, 1, 0.0, 0, 0, 0, 0, 0, 0);
        ms_osrect(-20.0, -20.0, 700.0, 500.0);             /* (on a skipped frame too: prim_rect tells ffast.c of the cover) */
    }
    call_bi(f_set_alpha, 1, 1.0, 0, 0, 0, 0, 0, 0);
    if (hp) {
        call_bi(f_set_color, 1, 128.0, 0, 0, 0, 0, 0, 0);
        if (!g_null_render) ms_osrect(295.0, 450.0, 345.0, 470.0);
        call_bi(f_set_color, 1, 65535.0, 0, 0, 0, 0, 0, 0);
        if (cmp3(hp->r, 0) > 0 && !g_null_render) ms_osrect(295.0, 450.0, 295.0 + hp->r, 470.0);
    }
    g_st_native++;
    return 1;
}

/* obj_6glove_act Draw. The two tooltip strings have no substitutions in the
 * usual text maps. Read the live map and fall back before any writes if a
 * string needs scr_gettext's substitution logic. Save and cleanup transitions
 * (con 3 before rescue is recorded, and 3.1) also go through the VM. */
int ffast_fight_room(void);
static int ga_text_en, ga_text_ja, ga_msg, ga_typer;
static int ga_slower, ga_shakeboy, ga_type;
static BuiltinFn ga_map_find;
static GMStr *ga_text_id[2];

static int glove_text(int map_slot, int i, RValue *ret) {
    RValue args[2];
    if (g_globals[map_slot].type != VT_REAL) return 0;
    args[0] = g_globals[map_slot];
    args[1] = rv_str(ga_text_id[i]);
    ga_map_find(ret, 2, args);
    return ret->type == VT_STR || ret->type == VT_UNDEF;
}

static void glove_user5(int obj, int slot) {
    Instance *in;
    RValue one = rv_real(1);
    /* Registration checks that the object has no descendants and that User 5
     * is a single assignment. No instances are created or removed here. */
    for (in = G.obj[obj].first; in; in = in->onext)
        if (!in->marked && in->active) var_set(varmap_get(&in->vars, slot), &one);
}

static int nat_glove_act_draw(Instance *in) {
    RValue *con, *type, *lang, *msg, text[2];
    double c;
    int i, ja, show_text;
    if (g_flowey_fast < 2 || g_flite_exact || !ffast_fight_room() ||
        !real_var(in, k_con, &con)) return 0;
    c = con->r;
    if (c != 0 && c != 1 && c != 2 && c != 2.1 && c != 3) return 0;
    if (c == 3 && (g_globals[s_soul_rescue].type != VT_REAL ||
                   cmp3(g_globals[s_soul_rescue].r, 2) != 0)) return 0;
    if (c == 2 && !real_var(in, VAR_KEY(ga_type), &type)) return 0;
    show_text = c > 0 && c < 3;
    if (show_text) {
        if (!inst_resolve_first(1604)) return 0;  /* the writer creation and its events */
        lang = &g_globals[s_language];
        if (lang->type != VT_STR) return 0;
        ja = lang->s->len == 2 && !memcmp(lang->s->s, "ja", 2);
        msg = &g_globals[ga_msg];
        text[0] = rv_undef();
        text[1] = rv_undef();
        for (i = 0; i < 2; i++) {
            if (!glove_text(ga_text_en, i, &text[i])) goto fallback;
            if (ja) {
                RValue translated = rv_undef();
                if (!glove_text(ga_text_ja, i, &translated)) { rv_release(&translated); goto fallback; }
                if (translated.type == VT_STR) rv_move(&text[i], &translated);
            }
            if (text[i].type == VT_UNDEF) {
                str_ref(g_empty_str);
                text[i] = rv_str(g_empty_str);
            }
            if (strstr(text[i].s->s, "\\[")) goto fallback;
        }
    }

    if (!g_null_render)
        draw_ext(in->sprite_index, in->image_index, in->x, in->y, 1, 1, in->image_angle, 16777215, in->image_alpha);
    if (show_text) {
        glove_user5(1623, ga_slower);
        in->image_alpha = in->image_alpha - 0.02;
        g_draw_color = 16777215;
        if (!g_null_render) prim_rect(106, 146, 534, 204, g_draw_color, g_draw_alpha, 0);
        g_draw_color = 0;
        if (!g_null_render) prim_rect(110, 150, 530, 200, g_draw_color, g_draw_alpha, 0);
        g_draw_color = 16777215;
        g_draw_font = ja ? 14 : 2;
        ivar_set(&g_globals[ga_typer], 113);
        /* The VM's two global array stores grow the array and copy it if shared. */
        if (msg->type != VT_ARR) {
            rv_release(msg);
            *msg = rv_undef();
            msg->type = VT_ARR;
            msg->a = arr_new();
        } else if (msg->a->ref > 1) {
            GMArray *copy = arr_copy(msg->a);
            arr_unref(msg->a);
            msg->a = copy;
        }
        for (i = 0; i < 2; i++) rv_move(arr_slot(msg->a, 0, i), &text[i]);
    }
    if (c == 2) {
        Instance **list;
        int n;
        ivar_set(type, 1);
        glove_user5(1621, ga_shakeboy);
        ivar_set(con, 2.1);
        n = inst_collect(1591, &list);
        for (i = 0; i < n; i++) ivar_set(varmap_get(&list[i]->vars, VAR_KEY_SLOT(k_pd)), 1);
        inst_free_list(list);
        in->alarm[4] = 50;
        in->alarm_mask |= 1 << 4;
    }
    /* The test for 2.1 follows the transition, hence both User 5 calls at con 2. */
    if (c == 2 || c == 2.1) glove_user5(1621, ga_shakeboy);
    if (c == 3) {
        Instance **list;
        int n = inst_collect(1621, &list);
        for (i = 0; i < n; i++)
            if (!list[i]->marked && list[i]->active)
                event_perform(list[i], in, EV_OTHER(OTHER_USER0 + 4), 0);
        inst_free_list(list);
    }
    g_st_native++;
    return 1;

fallback:
    rv_release(&text[0]);
    rv_release(&text[1]);
    return 0;
}

static int glove_act_setup(void) {
    static const struct { const char *name; uint32_t hash; } scripts[] = {
        {"scr_gettext", 0xD8BEC3D2u}, {"ossafe_fill_rectangle", 0x35C38ABBu}, {"scr_setfont", 0xE4CC76D6u}
    };
    int i, j;
    if (find_object("obj_flowey_master") != 1591 || find_object("obj_flowey_writer") != 1604 ||
        find_object("obj_6glove_part") != 1621 || find_object("obj_6glove_boss") != 1623 ||
        G.obj[1621].pre != G.obj[1621].post || G.obj[1623].pre != G.obj[1623].post) return 0;
    i = event_code("obj_6glove_boss", EV_OTHER(OTHER_USER0 + 5));
    j = event_code("obj_6glove_part", EV_OTHER(OTHER_USER0 + 5));
    if (i < 0 || j < 0 || code_hash(i) != 0xD3DF620Bu || code_hash(j) != 0x31438A4Eu) return 0;
    for (i = 0; i < (int)(sizeof scripts / sizeof scripts[0]); i++) {
        for (j = 0; j < G.nscripts; j++)
            if (G.script_names[j] && !strcmp(G.script_names[j]->s, scripts[i].name)) break;
        if (j == G.nscripts || G.script_code[j] < 0 || code_hash(G.script_code[j]) != scripts[i].hash) return 0;
    }
    ga_text_en = game_var_slot("text_data_en");
    ga_text_ja = game_var_slot("text_data_ja");
    ga_msg = game_var_slot("msg");
    ga_typer = game_var_slot("typer");
    ga_slower = game_var_slot("slower");
    ga_shakeboy = game_var_slot("shakeboy");
    ga_type = game_var_slot("type");
    ga_map_find = builtin_lookup("ds_map_find_value");
    if (ga_text_en < 0 || ga_text_ja < 0 || ga_msg < 0 || ga_typer < 0 ||
        ga_slower < 0 || ga_shakeboy < 0 || ga_type < 0 || s_language < 0 || s_soul_rescue < 0 ||
        k_con < 0 || k_pd < 0 || !ga_map_find || !f_dse) return 0;
    ga_text_id[0] = str_newz("obj_6glove_act_148");
    ga_text_id[1] = str_newz("obj_6glove_act_149");
    return 1;
}

/* gml_Object_obj_fx_bgen_Step_0 (the attack generator: one branch per attack, each counting) - Lite only.  Done here:
 * every branch's counting, and attack 3's vine warning (instance_create(110 + random(400), 200, obj_gigavine_preview),
 * its value thrown away); any frame on which a branch would do anything else (an eye's, the mouth's or an arm's user
 * event, other instances, the heart's position, a global) - decided before anything is changed - the VM.
 *   1: c += 1; c == 10, c == 20: VM; c >= 22: c = 16          2: c += 1; c == 14: VM; c >= 16: c = 13
 *   3: c += 1; c2 += 1; c > 20: the warning; c > 40: c = 0; c2 == 90: VM
 *   4: c += 1; c2 += 1; c2 < 90 && c == 8: VM; c >= 16: c = -5
 *   5: c += 1; c2 += 1; c2 < 100: { c == 10, 12, 14: VM; c >= 18: c = 9 }
 *   6: c += 1; c == 12, 24, 36: VM                             7: c2 += 1; c += 1; c < 100: { c == 16: VM; c >= 20: c = 15 }
 *   8: c += 1; c == 2: VM                                      9: c += 1; c == 18: VM; c >= 93: VM
 *   20: c += 1; c2 += 1; c > 20: VM; c > 40: c = 0; c2 == 30, 70: VM
 *   21: c2 == 15: VM; c += 1; c2 += 1; c2 < 40: { c == 14: VM; c >= 16: c = 13 }; c2 == 40, 45, 70, 50 < c2 < 69: VM
 *   22: c += 1; c2 += 1; c2 < 70: { c == 32: VM; c >= 36: c = 31 }
 *   23: c += 2; c == 30: VM; c == 40 && c2 < 80: VM; c >= 42: c = 32        99: c += 1; c == 2: VM
 *   anything else: nothing */
static int k_attack, k_counter, k_counter2, o_vwarn = -1;
#define Q(v, k) (cmp3((v), (double)(k)) == 0)
static int nat_bgen_step(Instance *in) {
    RValue *at, *cr, *c2r;
    double a, c, c2, nc, nc2;
    int k, warn = 0;
    if (g_flowey_fast < 2 || g_flite_exact || o_vwarn < 0 || !f_icreate) return 0;
    if (!real_var(in, k_attack, &at) || !real_var(in, k_counter, &cr) || !real_var(in, k_counter2, &c2r)) return 0;
    a = at->r; c = cr->r; c2 = c2r->r;
    nc = c; nc2 = c2;
    if (!whole(a, &k)) return 0;                  /* (an attack that is not a whole number: the VM) */
    switch (k) {
    case 1: nc = c + 1; if (Q(nc, 10) || Q(nc, 20)) return 0; if (cmp3(nc, 22) >= 0) nc = 16; break;
    case 2: nc = c + 1; if (Q(nc, 14)) return 0; if (cmp3(nc, 16) >= 0) nc = 13; break;
    case 3: nc = c + 1; nc2 = c2 + 1; if (Q(nc2, 90)) return 0; warn = cmp3(nc, 20) > 0; break;
    case 4: nc = c + 1; nc2 = c2 + 1; if (cmp3(nc2, 90) < 0 && Q(nc, 8)) return 0; if (cmp3(nc, 16) >= 0) nc = -5; break;
    case 5: nc = c + 1; nc2 = c2 + 1;
        if (cmp3(nc2, 100) < 0) { if (Q(nc, 10) || Q(nc, 12) || Q(nc, 14)) return 0; if (cmp3(nc, 18) >= 0) nc = 9; }
        break;
    case 6: nc = c + 1; if (Q(nc, 12) || Q(nc, 24) || Q(nc, 36)) return 0; break;
    case 7: nc2 = c2 + 1; nc = c + 1; if (cmp3(nc, 100) < 0) { if (Q(nc, 16)) return 0; if (cmp3(nc, 20) >= 0) nc = 15; } break;
    case 8: nc = c + 1; if (Q(nc, 2)) return 0; break;
    case 9: nc = c + 1; if (Q(nc, 18) || cmp3(nc, 93) >= 0) return 0; break;
    case 20: nc = c + 1; nc2 = c2 + 1; if (cmp3(nc, 20) > 0 || Q(nc2, 30) || Q(nc2, 70)) return 0; if (cmp3(nc, 40) > 0) nc = 0; break;
    case 21:
        if (Q(c2, 15)) return 0;
        nc = c + 1; nc2 = c2 + 1;
        if (cmp3(nc2, 40) < 0) { if (Q(nc, 14)) return 0; if (cmp3(nc, 16) >= 0) nc = 13; }
        if (Q(nc2, 40) || Q(nc2, 45) || Q(nc2, 70) || (cmp3(nc2, 50) > 0 && cmp3(nc2, 69) < 0)) return 0;
        break;
    case 22: nc = c + 1; nc2 = c2 + 1; if (cmp3(nc2, 70) < 0) { if (Q(nc, 32)) return 0; if (cmp3(nc, 36) >= 0) nc = 31; } break;
    case 23: nc = (c + 1) + 1; if (Q(nc, 30) || (Q(nc, 40) && cmp3(c2, 80) < 0)) return 0; if (cmp3(nc, 42) >= 0) nc = 32; break;
    case 99: nc = c + 1; if (Q(nc, 2)) return 0; break;
    default: g_st_native++; return 1;
    }
    ivar_set(cr, nc);
    if (nc2 != c2 || k == 3 || k == 4 || k == 5 || k == 7 || k == 20 || k == 21 || k == 22) ivar_set(c2r, nc2);
    if (warn) {
        double x = 110.0 + gm_random(400.0);
        call_bi(f_icreate, 3, x, 200.0, (double)o_vwarn, 0, 0, 0, 0);
        if (cmp3(cr->r, 40) > 0) ivar_set(cr, 0.0);
    } else if (k == 3 && cmp3(cr->r, 40) > 0) ivar_set(cr, 0.0);
    g_st_native++;
    return 1;
}
#undef Q

/* gml_Object_obj_time_Step_1 (the input object's Begin Step, every room; 1.08 byte code, 1607 words, with the
 * script control_update and three control_check calls: ~500 VM instructions a step, 1.3 ms on a 386DX-40) - Lite's
 * fight only, in its usual state: started > 0, no joystick (j_ch 0 - the DOS program has none: joystick_exists and
 * the gamepad functions return 0), global.debug not 1; the frames that would do more (F4, Esc while canquit, the
 * text skip of control_check(2) with flag[28]) are the VM's, decided before anything is written.  The same values in
 * the same variables as the byte code: booleans as 1 / 0 (pop.v.b), the key functions as their builtins
 * (keyboard_check and keyboard_check_direct: key_down), the control arrays written in place (their own, as the VM's
 * element store leaves an array that is not shared). */
extern uint8_t *g_flite_vis;
int key_down(int k); int key_pressed(int k); int key_released(int k);
static int kt_started, kt_paused, kt_time, kt_jt, kt_jch, kt_up, kt_down, kt_left, kt_right, kt_tup, kt_tdown, kt_tright,
    kt_tleft, kt_idle, kt_idletime, kt_canquit, kt_debugr, kt_spec, kt_quit;
static int st_osflavor = -1, st_cns = -1, st_cstate = -1, st_cpressed = -1, st_flag = -1, bv_curtime = -1;
static BuiltinFn f_iexists;
static inline int tru(const RValue *v) { return v->type == VT_REAL && v->r > 0.5; }
static inline RValue *g_arr3(int slot) {            /* a global array of its own with three or more reals in row 0 */
    RValue *g = &g_globals[slot];
    int i;
    if (g->type != VT_ARR || g->a->ref != 1 || g->a->nrows < 1 || g->a->rows[0].len < 3) return NULL;
    for (i = 0; i < 3; i++) if (g->a->rows[0].v[i].type != VT_REAL) return NULL;
    return g->a->rows[0].v;
}
/* obj_time's variables: one instance, kept in a table of their own (the shared cache above lost them to the eye
 * shots' lookups every step) */
static Instance *tc_in;
static int tc_id, tc_mask;
static const RValue *tc_e0;
static RValue *tc_v[19];
static inline RValue *ivar_t(Instance *in, int s, int key) {
    if (tc_in != in || tc_id != in->id || tc_e0 != in->vars.e || tc_mask != in->vars.mask) {
        tc_in = in; tc_id = in->id; tc_e0 = in->vars.e; tc_mask = in->vars.mask;
        memset(tc_v, 0, sizeof tc_v);
    }
    if (!tc_v[s]) tc_v[s] = ivar(in, key);
    return tc_v[s];
}
static int nat_time_bstep(Instance *in) {
    RValue *started, *paused, *tm, *jt, *jch, *up, *down, *left, *right, *tu, *td, *tr, *tl, *idle, *idlet, *canq, *dbr,
        *spec, *quit, *osf, *dbg, *cns, *cst, *cpr, ct;
    double nup, ndown, nleft, nright, ntu, ntd, ntr, ntl, ns[3], npr[3];
    int i, now_idle, k;
    if (!g_flite_vis || g_flowey_fast < 2 || g_flite_exact || st_osflavor < 0 || st_cns < 0 || st_cstate < 0 ||
        st_cpressed < 0 || st_flag < 0 || s_debug < 0 || bv_curtime < 0 || !f_iexists)
        return 0;
    if (!(started = ivar_t(in, 0, kt_started)) || !(paused = ivar_t(in, 1, kt_paused)) || !(tm = ivar_t(in, 2, kt_time)) ||
        !(jt = ivar_t(in, 3, kt_jt)) || !(jch = ivar_t(in, 4, kt_jch)) || !(up = ivar_t(in, 5, kt_up)) || !(down = ivar_t(in, 6, kt_down)) ||
        !(left = ivar_t(in, 7, kt_left)) || !(right = ivar_t(in, 8, kt_right)) || !(tu = ivar_t(in, 9, kt_tup)) ||
        !(td = ivar_t(in, 10, kt_tdown)) || !(tr = ivar_t(in, 11, kt_tright)) || !(tl = ivar_t(in, 12, kt_tleft)) ||
        !(idle = ivar_t(in, 13, kt_idle)) || !(idlet = ivar_t(in, 14, kt_idletime)) || !(canq = ivar_t(in, 15, kt_canquit)))
        return 0;
    if (started->type != VT_REAL || paused->type != VT_REAL || tm->type != VT_REAL || jt->type != VT_REAL ||
        jch->type != VT_REAL || tu->type != VT_REAL || td->type != VT_REAL || tr->type != VT_REAL || tl->type != VT_REAL ||
        idle->type != VT_REAL || canq->type != VT_REAL)
        return 0;
    osf = &g_globals[st_osflavor];
    dbg = &g_globals[s_debug];
    if (osf->type != VT_REAL || dbg->type != VT_REAL || cmp3(dbg->r, 1) == 0) return 0;
    if (cmp3(started->r, 0) <= 0 || cmp3(jch->r, 0) != 0) return 0;          /* (start-up; a joystick) */
    if (!(cns = g_arr3(st_cns)) || !(cst = g_arr3(st_cstate)) || !(cpr = g_arr3(st_cpressed))) return 0;
    /* control_update: new_state = keyboard_check(90) || keyboard_check(13), (88, 16), (67, 17) - the gamepad's
     * (osflavor >= 4) adds nothing (0); then pressed[i] = !state[i] && new[i], state[i] = new[i] */
    ns[0] = key_down(90) || key_down(13);
    ns[1] = key_down(88) || key_down(16);
    ns[2] = key_down(67) || key_down(17);
    /* (the text skip: control_check(2) - the state just set - && flag[28] == 1 && instance_exists(784) && !(785)) */
    if (ns[2] > 0.5) {
        RValue *fl = &g_globals[st_flag], a1, r1;
        if (fl->type != VT_ARR || fl->a->nrows < 1) return 0;
        if (fl->a->rows[0].len > 28) {
            const RValue *f28 = &fl->a->rows[0].v[28];
            if (f28->type != VT_REAL) return 0;
            if (cmp3(f28->r, 1) == 0) {
                a1 = rv_real(784.0); r1 = rv_real(0); f_iexists(&r1, 1, &a1);
                if (r1.r > 0.5) return 0;                                         /* (perhaps the skip: the VM) */
            }
        }
    }
    if (key_pressed(115)) return 0;                                             /* (F4: the full-screen toggle) */
    if (cmp3(canq->r, 1) == 0) {
        if (!(dbr = ivar_t(in, 16, kt_debugr)) || !(spec = ivar_t(in, 17, kt_spec)) || !(quit = ivar_t(in, 18, kt_quit)) ||
            spec->type != VT_REAL || key_down(27))
            return 0;                                                           /* (Esc: quitting) */
    } else dbr = spec = quit = NULL;
    for (i = 0; i < 3; i++) npr[i] = (!tru(&cst[i]) && ns[i] > 0.5) ? 1.0 : 0.0;
    /* the arrows: try_x set by keyboard_check, cleared by keyboard_check_released; x = keyboard_check(x) when tried
     * (keyboard_check_direct where osflavor == 1: the same key state), cleared when released */
    ntu = tu->r; ntd = td->r; ntr = tr->r; ntl = tl->r;
    if (key_down(38)) ntu = 1;
    if (key_released(38)) ntu = 0;
    if (key_down(40)) ntd = 1;
    if (key_released(40)) ntd = 0;
    if (key_down(39)) ntr = 1;
    if (key_released(39)) ntr = 0;
    if (key_down(37)) ntl = 1;
    if (key_released(37)) ntl = 0;
    nup = ndown = nleft = nright = 0;
    if (ntu > 0.5) nup = key_down(38);
    if (ntd > 0.5) ndown = key_down(40);
    if (ntl > 0.5) nleft = key_down(37);
    if (ntr > 0.5) nright = key_down(39);
    if (key_released(38)) nup = 0;
    if (key_released(40)) ndown = 0;
    if (key_released(37)) nleft = 0;
    if (key_released(39)) nright = 0;
    now_idle = !(nup > 0.5 || ndown > 0.5 || nleft > 0.5 || nright > 0.5 || ns[0] > 0.5 || ns[1] > 0.5 || ns[2] > 0.5);
    if (idlet->type == VT_STR || idlet->type == VT_ARR) return 0;          /* (idle_time not a number: the VM) */
    /* --- from here on the event is done here --- */
    if (!tru(paused)) ivar_set(tm, tm->r + 1.0);
    if (cmp3(osf->r, 2) <= 0) {
        /* (jt == 0 / 4 with no joystick and j_ch 0: nothing) */
        double j = jt->r + 1.0;
        ivar_set(jt, j);
        if (cmp3(j, 8) >= 0) ivar_set(jt, 0.0);
    }
    for (k = 0; k < 3; k++) { cns[k].r = ns[k]; cpr[k].r = npr[k]; cst[k].r = ns[k]; }
    ivar_set(tu, ntu); ivar_set(td, ntd); ivar_set(tr, ntr); ivar_set(tl, ntl);
    ivar_set(up, nup); ivar_set(down, ndown); ivar_set(left, nleft); ivar_set(right, nright);
    if (now_idle && !tru(idle)) {
        /* idle_time = current_time (a real: its value and type into the entry - its pad is the variable's key) */
        bvar_get(in, bv_curtime, -1, &ct);
        if (ct.type == VT_REAL) ivar_set(idlet, ct.r);
        else rv_release(&ct);
    }
    ivar_set(idle, now_idle ? 1.0 : 0.0);
    if (spec) {
        double sp = spec->r + 1.0;
        ivar_set(spec, sp);
        if (cmp3(sp, 6) >= 0) ivar_set(dbr, 0.0);
        ivar_set(quit, 0.0);
    }
    g_st_native++;
    return 1;
}

static int key_of(const char *name) {
    int s = game_var_slot(name);
    return s < 0 ? -1 : VAR_KEY(s);
}
void natives_init(void) {
    static const struct { const char *obj; int slot; uint32_t hash; NativeFn fn; } tab[] = {
        {"obj_floweypipetest", EV_DRAW, 0xC34F9BA1u, nat_pipe1},
        {"obj_floweypipetest_2", EV_DRAW, 0x951CC1C2u, nat_pipe2},
        {"obj_floweypipetest_3", EV_DRAW, 0xD1B6633Du, nat_pipe3},
        {"obj_eyeshot_a", EV_STEP, 0x0B170562u, nat_eyeshot_step},
        {"obj_eyeshot_a", EV_OTHER(OTHER_OUTSIDE), 0x3DC13DA3u, nat_eyeshot_outside},
        {"obj_sidestalk", EV_DRAW, 0x753751DAu, nat_sidestalk},
        {"obj_bgpipe", EV_DRAW, 0xE08A7EC3u, nat_bgpipe},
        {"obj_vines_flowey", EV_DRAW, 0xDF455730u, nat_vines},
        {"obj_flowey_bgdraw", EV_DRAW, 0x1238B288u, nat_bgdraw},
        {"obj_floweyarm", EV_DRAW, 0xCA89FD09u, nat_arm},
        {"obj_floweyx_lefteye", EV_DRAW, 0x33E334F4u, nat_lefteye_null},
        {"obj_floweyx_flipeye", EV_DRAW, 0x79D41901u, nat_flipeye_null},
        {"obj_floweyx_tv", EV_DRAW, 0x3E537DBAu, nat_tv_null},
        {"obj_floweyx_mouth", EV_DRAW, 0x12F70D45u, nat_mouth_null},
        {"obj_floweydmgwriter", EV_DRAW, 0xC1181F76u, nat_dmgwriter_null},
        {"obj_6pan_fire", EV_STEP, 0xE8D9E935u, nat_6panfire_step},
        {"obj_6knife", EV_STEP, 0x6DA89279u, nat_6knife_step},
        {"obj_6shoe_musicnote", EV_STEP, 0x03BC12D8u, nat_musicnote_step},
        {"obj_6book_wordbullet", EV_DRAW, 0xCDF5D21Du, nat_wordbullet_draw},
        {"obj_6book_master", EV_DRAW, 0x58A5D8D6u, nat_book_master_draw},
        {"obj_mouthball_s", EV_STEP, 0xA8932B6Bu, nat_mouthball_s_step},
        {"obj_6pan", EV_DRAW, 0xB47FEFF0u, nat_6pan_null},
        {"obj_6glove_act", EV_DRAW, 0x6B61F15Au, nat_glove_act_draw},
        {"obj_6glove_boss", EV_STEP, 0x7FCA8AC3u, nat_glove_boss_step},
        {"obj_6shoe_master", EV_DRAW, 0x10FF0C42u, nat_shoe_null},
        {"obj_6glove_part", EV_STEP, 0xAAA2D78Bu, nat_glovepart_step},
        {"obj_gigavine", EV_STEP, 0x58FAE163u, nat_gigavine_step},
        {"obj_gigavine_preview", EV_DRAW, 0x40F50CC9u, nat_vwarn_draw},
        {"obj_flowey_master", EV_DRAW, 0xAE690A9Eu, nat_master_draw},
        {"obj_fx_bgen", EV_STEP, 0xEA8824A5u, nat_bgen_step},
        {"obj_time", EV_STEP_BEGIN, 0x1DD916E5u, nat_time_bstep},
    };
    int i;
    const char *dbg = getenv("UT_NATIVE_HASH");
    if (g_native_off) return;
    f_dse = builtin_lookup("draw_sprite_ext");
    k_siner = key_of("siner"); k_frozen = key_of("frozen"); k_flash = key_of("flash"); k_op = key_of("op");
    k_blend2 = key_of("blend2"); k_i = key_of("i"); k_offx = key_of("offx"); k_offy = key_of("offy");
    k_offs = key_of("offs"); k_offx2 = key_of("offx2"); k_offy2 = key_of("offy2"); k_offs2 = key_of("offs2");
    k_offv = key_of("offv"); k_offv2 = key_of("offv2");
    k_mf1 = key_of("magicfactor"); k_mf2 = key_of("magicfactor2"); k_mf3 = key_of("magicfactor3");
    s_soul_rescue = game_var_slot("soul_rescue");
    s_debug = game_var_slot("debug");
    bv_x = bvar_lookup("x"); bv_y = bvar_lookup("y"); bv_spr = bvar_lookup("sprite_index");
    bv_img = bvar_lookup("image_index"); bv_blend = bvar_lookup("image_blend");
    o_eyeshot = find_object("obj_eyeshot_a");
    k_size = key_of("size"); k_memorymode = key_of("memorymode"); k_active = key_of("active");
    k_growth = key_of("growth"); k_growth2 = key_of("growth2"); k_growth3 = key_of("growth3");
    k_ssx = key_of("ssx"); k_ssx2 = key_of("ssx2"); k_ssx3 = key_of("ssx3"); k_ssy = key_of("ssy");
    k_msin = key_of("msin"); k_msin2 = key_of("msin2"); k_msin3 = key_of("msin3");
    k_ysin = key_of("ysin"); k_ysin2 = key_of("ysin2"); k_ysin3 = key_of("ysin3"); k_blend3 = key_of("blend3");
    k_siner2 = key_of("siner2"); k_acon = key_of("acon"); k_desperate = key_of("desperate"); k_xr = key_of("xr");
    bv_bgalpha = bvar_lookup("background_alpha"); bv_bgx = bvar_lookup("background_x");
    f_merge = builtin_lookup("merge_color");
    k_con = key_of("con"); k_md = key_of("md"); k_rot = key_of("rot"); k_rotx = key_of("rotx"); k_roty = key_of("roty");
    k_tvmode = key_of("tvmode"); k_anim = key_of("anim"); k_animspeed = key_of("animspeed"); k_animchoice = key_of("animchoice");
    k_animtimer = key_of("animtimer"); k_overnoiser = key_of("overnoiser"); k_shudder = key_of("shudder");
    f_round = builtin_lookup("round");
    k_onoff = key_of("onoff"); k_cntr = key_of("cntr"); k_mode = key_of("mode"); k_rotbonus = key_of("rotbonus");
    k_xbonus = key_of("xbonus"); k_ybonus = key_of("ybonus"); k_laugh = key_of("laugh"); k_laughtimer = key_of("laughtimer");
    k_dmg = key_of("dmg"); k_thisnum = key_of("thisnum"); k_place = key_of("place"); k_numadd = key_of("numadd");
    k_thisnum2 = key_of("thisnum2"); k_numnum = key_of("numnum"); bv_vspeed = bvar_lookup("vspeed");
    f_floor = builtin_lookup("floor"); f_power = builtin_lookup("power");
    k_xox = key_of("xox"); k_yoy = key_of("yoy"); k_ss = key_of("ss"); k_counter = key_of("counter"); k_num = key_of("num");
    f_ldx = builtin_lookup("lengthdir_x"); f_ldy = builtin_lookup("lengthdir_y");
    k_con = key_of("con"); k_onoff = key_of("onoff"); k_xxl = key_of("xxl"); k_yyl = key_of("yyl"); k_nowtime = key_of("nowtime");
    k_maxtime = key_of("maxtime"); k_gv = key_of("gv"); bv_dir = bvar_lookup("direction"); o_gigavine = find_object("obj_gigavine");
    f_dlw = builtin_lookup("draw_line_width"); f_icreate = builtin_lookup("instance_create");
    k_savetimer = key_of("savetimer"); k_loadtimer = key_of("loadtimer"); k_darkmode = key_of("darkmode"); k_pd = key_of("pd");
    k_drawhp = key_of("drawhp"); k_dcon = key_of("dcon"); k_introcon = key_of("introcon"); k_turnturn = key_of("turnturn");
    f_dspr = builtin_lookup("draw_sprite");
    k_siner2 = key_of("siner2");
    kt_started = key_of("started"); kt_paused = key_of("paused"); kt_time = key_of("time"); kt_jt = key_of("jt");
    kt_jch = key_of("j_ch"); kt_up = key_of("up"); kt_down = key_of("down"); kt_left = key_of("left"); kt_right = key_of("right");
    kt_tup = key_of("try_up"); kt_tdown = key_of("try_down"); kt_tright = key_of("try_right"); kt_tleft = key_of("try_left");
    kt_idle = key_of("idle"); kt_idletime = key_of("idle_time"); kt_canquit = key_of("canquit"); kt_debugr = key_of("debug_r");
    kt_spec = key_of("spec_rtimer"); kt_quit = key_of("quit");
    st_osflavor = game_var_slot("osflavor"); st_cns = game_var_slot("control_new_state"); st_cstate = game_var_slot("control_state");
    st_cpressed = game_var_slot("control_pressed"); st_flag = game_var_slot("flag"); bv_curtime = bvar_lookup("current_time");
    f_iexists = builtin_lookup("instance_exists");
    k_attack = key_of("attack"); k_counter = key_of("counter"); k_counter2 = key_of("counter2");
    o_vwarn = find_object("obj_gigavine_preview"); if (o_vwarn != 1644) o_vwarn = -1;   /* (the byte code's number) */
    s_language = game_var_slot("language"); s_myhp = game_var_slot("my_hp"); f_setfont = builtin_lookup("draw_set_font");
    k_angspeed = key_of("angspeed"); k_radius = key_of("radius"); k_maxnum = key_of("maxnum"); k_glove = key_of("glove");
    k_gloveang = key_of("gloveang"); k_ourang = key_of("ourang"); k_slower = key_of("slower");
    bv_hspeed = bvar_lookup("hspeed"); bv_speed = bvar_lookup("speed");
    k_spec = key_of("spec"); f_idestroy = builtin_lookup("instance_destroy");
    k_relx = key_of("relx"); k_rely = key_of("rely"); k_inita = key_of("inita"); k_ktype = key_of("type");
    k_nowsize = key_of("nowsize"); k_dont = key_of("dont"); k_xp2 = key_of("xprev2"); k_xp3 = key_of("xprev3");
    k_xp4 = key_of("xprev4"); k_yp2 = key_of("yprev2"); k_yp3 = key_of("yprev3"); k_yp4 = key_of("yprev4");
    k_mbparent = key_of("parent");
    o_knife_act = find_object("obj_6knife_act");
    k_stype = key_of("type"); k_starx = key_of("starx"); k_stary = key_of("stary"); k_ioff = key_of("ioff"); k_stsp = key_of("stsp");
    o_heart = find_object("obj_vsflowey_heart"); f_colline = builtin_lookup("collision_line"); k_shakeboy = key_of("shakeboy");
    f_set_alpha = builtin_lookup("draw_set_alpha"); f_set_color = builtin_lookup("draw_set_color");
    f_ellipse = builtin_lookup("draw_ellipse_color"); f_rgb = builtin_lookup("make_color_rgb");
    if (k_growth3 < 0 || k_ssx3 < 0 || k_ysin3 < 0 || k_blend3 < 0 || k_xr < 0 || k_desperate < 0 || bv_bgalpha < 0 ||
        bv_bgx < 0 || !f_merge) return;
    if (!f_dse || s_soul_rescue < 0 || s_debug < 0 || k_siner < 0 || k_offv2 < 0 || k_mf3 < 0 || bv_x < 0 || bv_blend < 0) return;
    {
        /* the events that can be left out (above): their code exactly as analysed */
        int o = find_object("obj_eyeshot_a"), ci;
        Handler *hh = o >= 0 ? find_sub_handler(o, SUB_COLLISION, find_object("obj_vsflowey_heart")) : NULL;
        ci = event_code("obj_eyeshot_a", EV_OTHER(OTHER_OUTSIDE));
        if (ci >= 0 && code_hash(ci) == 0x3DC13DA3u) ci_eyeout = ci;
        ci = hh && hh->n == 1 && hh->obj == o ? hh->code : -1;
        if (dbg && ci >= 0) fprintf(stderr, "[native] obj_eyeshot_a collision: code %d hash %08X\n", ci, (unsigned)code_hash(ci));
        if (ci >= 0 && code_hash(ci) == 0x732F2836u) ci_eyecol = ci;
        {
            /* the vines' collision with the heart (the eye shots' code: the same test) and the bullets' parent's
             * (if (global.my_inv < 0) { the hit }) */
            int ov = find_object("obj_gigavine"), op = find_object("obj_floweybullet_parent"), hrt = find_object("obj_vsflowey_heart");
            Handler *hv = ov >= 0 ? find_sub_handler(ov, SUB_COLLISION, hrt) : NULL;
            Handler *hp = op >= 0 ? find_sub_handler(op, SUB_COLLISION, hrt) : NULL;
            int cv = hv && hv->n == 1 && hv->obj == ov ? hv->code : -1, cp = hp && hp->n == 1 && hp->obj == op ? hp->code : -1;
            if (dbg && cv >= 0) fprintf(stderr, "[native] obj_gigavine collision: code %d hash %08X\n", cv, (unsigned)code_hash(cv));
            if (dbg && cp >= 0) fprintf(stderr, "[native] obj_floweybullet_parent collision: code %d hash %08X\n", cp, (unsigned)code_hash(cp));
            if (cv >= 0 && code_hash(cv) == 0x732F2836u && G.obj[ov].parent == op) ci_vinecol = cv;
            if (cp >= 0 && code_hash(cp) == 0x6B9A897Fu) ci_parcol = cp;
            if (ci_eyecol >= 0 && G.obj[o].parent != op) ci_eyecol_par = 0; else ci_eyecol_par = 1;
            s_myinv = game_var_slot("my_inv");
        }
        {
            /* every collision event with the heart: its kind by its code (above), its parent's code checked */
            int ob, hrt = find_object("obj_vsflowey_heart"), p1 = find_object("obj_floweybullet_parent"), p6 = find_object("obj_6bparent");
            Handler *h1 = p1 >= 0 ? find_sub_handler(p1, SUB_COLLISION, hrt) : NULL, *h6 = p6 >= 0 ? find_sub_handler(p6, SUB_COLLISION, hrt) : NULL;
            int ok1 = h1 && h1->n == 1 && h1->obj == p1 && code_hash(h1->code) == 0x6B9A897Fu;
            int ok6 = h6 && h6->n == 1 && h6->obj == p6 && code_hash(h6->code) == 0x67FE1B13u;
            noopk = (uint8_t *)xcalloc((size_t)G.ncode, 1);
            for (ob = 0; ob < G.nobj; ob++) {
                Handler *hc = find_sub_handler(ob, SUB_COLLISION, hrt);
                uint32_t hs;
                int par = G.obj[ob].parent, k = NK_NONE;
                if (!hc || hc->n != 1 || hc->code < 0 || hc->code >= G.ncode) continue;
                hs = code_hash(hc->code);
                if (hs == 0x850B939Fu) k = NK_EMPTY;
                else if (hc->obj == ob && hs == 0x732F2836u && par == p1 && ok1) k = NK_ALPHA;
                else if (hc->obj == ob && hs == 0x90B2FA2Eu && par == p1 && ok1) k = NK_FLAME;
                else if (hc->obj == ob && hs == 0x3338752Fu && par == p6 && ok6) k = NK_TYPEHEAL;
                else if (hc->obj == ob && hs == 0x332A499Cu && par == p6 && ok6) k = NK_TYPE;
                else if ((hs == 0x6B9A897Fu && ok1) || (hs == 0x67FE1B13u && ok6)) k = NK_PARENT;
                if (k != NK_NONE && noopk[hc->code] == NK_NONE) noopk[hc->code] = (uint8_t)k;
            }
        }
        if (dbg) {
            /* (UT_NATIVE_HASH: every collision event with the heart, for the table below) */
            int ob, hrt = find_object("obj_vsflowey_heart");
            for (ob = 0; ob < G.nobj; ob++) {
                Handler *hc = find_sub_handler(ob, SUB_COLLISION, hrt);
                if (hc && hc->n == 1 && hc->obj == ob)
                    fprintf(stderr, "[native] collision with the heart: %s (parent %s) code %d hash %08X\n", G.obj[ob].name->s,
                            G.obj[ob].parent >= 0 ? G.obj[G.obj[ob].parent].name->s : "-", (int)hc->code, (unsigned)code_hash(hc->code));
            }
        }
    }
    for (i = 0; i < (int)(sizeof tab / sizeof tab[0]); i++) {
        int ci = event_code(tab[i].obj, tab[i].slot);
        uint32_t h;
        if (ci < 0) continue;
        h = code_hash(ci);
        if (dbg) fprintf(stderr, "[native] %s: code %d hash %08X\n", tab[i].obj, ci, (unsigned)h);
        if (h != tab[i].hash && !(dbg && atoi(dbg) == 2)) continue;
        if (tab[i].fn == nat_glove_act_draw && (h != tab[i].hash || !glove_act_setup())) continue;
        if (!g_native) g_native = (NativeFn *)xcalloc((size_t)G.ncode, sizeof(NativeFn));
        g_native[ci] = tab[i].fn;
    }
}
