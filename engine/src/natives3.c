/* natives3.c: more GML events done in C (round 7), the same way as natives.c / natives2.c.
 *
 * Each translation performs the event's operations in the event's order on the same doubles: the same builtins
 * (or the function a builtin calls, with the arguments it would pass), random through the game's generator,
 * GameMaker's 1e-5 comparisons, the same variables and array elements written with the same values.  It is used
 * only when the event's byte code in GAME.DAT hashes to the one it was made from, and returns to the VM (before
 * doing anything) when something it reads is missing or not a number.  -nonative turns these off with the others.
 *
 *  - obj_snowfloor Draw: the snow puzzle's floor (room_tundra_snowpuzz and others): each instance holds a 5 x 5 grid
 *    of snow dots in four 2-D arrays and, every frame, draws each dot, tests it against the player (collision_circle)
 *    and moves the dots the player pushes.  16 instances: 400 draw_circle and 400 collision_circle calls a frame;
 *    in the VM that was ~190 ms of a 386DX-40's frame (rig), half of it the interpreter and its array accesses.
 */
#include "gm.h"
#include "bi.h"
#include "gfx.h"
#include "dr.h"
#include "opcodes.h"

typedef int (*NativeFn)(Instance *self);
extern NativeFn *g_native;                    /* natives.c: per code entry */
extern int g_native_off;
extern int g_null_render, g_ffast_on;
double gm_random(double n);
void gm_random_skip(void);
double gm_trig(int fn, double x);
void bvar_get(Instance *in, int id, int idx, RValue *out);
void bvar_set(Instance *in, int id, int idx, const RValue *v);
BuiltinFn builtin_lookup(const char *name);
void prim_circle(double x, double y, double r, uint32_t col, double alpha, int outline);
extern int g_snow_simple, g_lite;

static unsigned long st_n3[22];

/* GameMaker's comparison of two reals: -1, 0 (within 1e-5), 1; NaN compares as 1 (vm.c cmp3_fpu) */
static inline int cmp3(double a, double b) {
    double d = a - b;
    uint64_t bits;
    uint32_t hi, lo, m;
    memcpy(&bits, &d, 8);
    hi = (uint32_t)(bits >> 32);
    lo = (uint32_t)bits;
    m = hi & 0x7FFFFFFF;
    if (m < 0x3EE4F8B5u || (m == 0x3EE4F8B5u && lo < 0x88E368F1u)) return 0;
    if (m > 0x7FF00000u || (m == 0x7FF00000u && lo)) return 1;
    return (int32_t)hi < 0 ? -1 : 1;
}
static inline RValue *ivar(Instance *in, int key) {
    RValue *e = &in->vars.e[key & in->vars.mask];
    if (e->pad == key) return e;
    return e->pad ? varmap_probe(&in->vars, key) : NULL;
}
/* store a real as POPV / POPG do */
static inline void set_real(RValue *e, double v) {
    if (e->type == VT_STR || e->type == VT_ARR) rv_release(e);
    e->r = v;
    e->type = VT_REAL;
}
static int key_of(const char *name) {
    int s = game_var_slot(name);
    return s < 0 ? -1 : VAR_KEY(s);
}
static double call_bi(BuiltinFn f, int n, const double *v) {
    RValue a[8], ret;
    int i;
    for (i = 0; i < n; i++) a[i] = rv_real(v[i]);
    ret = rv_real(0);
    f(&ret, n, a);
    return ret.type == VT_REAL ? ret.r : 0;
}

/* ------------------------------------------------------------ obj_snowfloor Draw
 *   draw_set_color(16777215); yy = 0; xx = 0;
 *   while (yy < 5) {                                         (the arrays are indexed [xx, yy]: row xx, column yy)
 *       if (dodraw[xx, yy] == 1) draw_circle(snowx[xx, yy], snowy[xx, yy], 2.8, 0);
 *       if (collision_circle(snowx[xx, yy], snowy[xx, yy], 2, 1576, 0, 1) != -4) moveme[xx, yy] = floor(random(4)) + 2;
 *       if (moveme[xx, yy] > 1) {
 *           if (1576.moving == 1) {                           (1576 = obj_mainchara: its first instance)
 *               if (room == 57 && global.flag[64] == 0) global.flag[64] = -1;
 *               if (1576.bbox_left > snowx[xx, yy]) snowx[xx, yy] -= moveme[xx, yy];
 *               if (1576.bbox_right < snowx[xx, yy]) snowx[xx, yy] += moveme[xx, yy];
 *               if (1576.bbox_top > snowy[xx, yy]) snowy[xx, yy] -= moveme[xx, yy];
 *               if (1576.bbox_bottom < snowy[xx, yy]) snowy[xx, yy] += moveme[xx, yy];
 *               snowx[xx, yy] += (random(moveme[xx, yy]) - moveme[xx, yy] / 2) / 2;
 *               snowy[xx, yy] += (random(moveme[xx, yy]) - moveme[xx, yy] / 2) / 2;
 *           }
 *           moveme[xx, yy] -= 1;
 *       }
 *       if (xx == 4) { xx = -1; yy += 1; }
 *       xx += 1;
 *   }
 * The common case only: the four variables are arrays of 5 rows of at least 5 reals, held by this instance alone
 * (an array shared with another variable is copied by the VM's first write), xx and yy exist, and obj_mainchara has
 * an instance whose "moving" is a real.  draw_circle is prim_circle with the builtin's arguments (nothing on a frame
 * that is not drawn); collision_circle is the builtin.  Loop variables end as the loop leaves them: xx 0, yy 5. */
static int k_snowx, k_snowy, k_dodraw, k_moveme, k_xx, k_yy, k_moving, s_flag, o_mainchara;
static int bv_room, bv_bl, bv_br, bv_bt, bv_bb;
static BuiltinFn f_setcolor, f_collcircle;

static int arr5x5(const RValue *v) {
    const GMArray *a;
    int r, c;
    if (!v || v->type != VT_ARR) return 0;
    a = v->a;
    if (a->ref != 1 || a->nrows < 5) return 0;
    for (r = 0; r < 5; r++) {
        const ARow *row = &a->rows[r];
        if (row->len < 5) return 0;
        for (c = 0; c < 5; c++) if (row->v[c].type != VT_REAL) return 0;
    }
    return 1;
}
/* global.flag[64] read as the VM's array read: the element, 0 when the array or element is missing; a string element
 * compares unequal to 0 (*is_real = 0) */
static double gflag_read(int idx, int *is_real) {
    RValue *c = &g_globals[s_flag];
    *is_real = 1;
    if (c->type == VT_ARR) {
        const RValue *e = arr_get(c->a, idx / 32000, idx % 32000);
        if (!e) return 0;
        if (e->type != VT_REAL) { *is_real = 0; return 0; }
        return e->r;
    }
    if (idx == 0 && c->type != VT_UNDEF) {
        if (c->type != VT_REAL) { *is_real = 0; return 0; }
        return c->r;
    }
    return 0;
}
/* global.flag[64] = v as the VM's array write (vm.c arr_write: a new array if it is none, a copy if it is shared) */
static void gflag_write(int idx, double v) {
    RValue *c = &g_globals[s_flag], nv;
    if (c->type != VT_ARR) {
        rv_release(c);
        c->a = arr_new();
        c->type = VT_ARR;
    } else if (c->a->ref > 1) {
        GMArray *n = arr_copy(c->a);
        c->a->ref--;
        c->a = n;
    }
    nv = rv_real(v);
    rv_move(arr_slot(c->a, idx / 32000, idx % 32000), &nv);
}
static inline double bvr(Instance *in, int bv) {
    RValue t;
    bvar_get(in, bv, -1, &t);
    return t.type == VT_REAL ? t.r : 0;
}
/* x == 1 (GameMaker's comparison): the bits of 1.0 / of +0.0 decide at once, anything else by cmp3 */
static inline int eq_one(const RValue *v) {
    if (RV_LO(v) == 0 && RV_HI(v) == 0x3FF00000u) return 1;
    if (RV_LO(v) == 0 && RV_HI(v) == 0) return 0;
    return cmp3(v->r, 1) == 0;
}
/* x > 1: a whole number by its bits (whole numbers differ by 1 or more), anything else by cmp3 */
static inline int gt_one(const RValue *v) {
    int n;
    if (dbl_get_int(&v->r, &n)) return n > 1;
    return cmp3(v->r, 1) > 0;
}
/* collide_inst_circle_p (collide.c) after its inst_bbox call, with prec 0 (collision_circle(..., 0, 1) as here: never
 * precise): the same comparisons and products on the same doubles */
static inline int circle_box(const BBox *ba, double cx, double cy, double rad) {
    double qx, qy;
    if (ba->l > cx + rad || cx - rad > ba->r + 1 || ba->t > cy + rad || cy - rad > ba->b + 1) return 0;
    qx = cx < ba->l ? ba->l : cx > ba->r + 1 ? ba->r + 1 : cx;
    qy = cy < ba->t ? ba->t : cy > ba->b + 1 ? ba->b + 1 : cy;
    return (qx - cx) * (qx - cx) + (qy - cy) * (qy - cy) <= rad * rad;
}
#define SNOW_NCAND 4
/* v's integer part toward 0 from its high word alone, for |v| < 2^20 (else 0: not known) - a 386's 64-bit shifts made
 * dfloor_i ~135 clocks; t - 1 < v < t + 1 is all the tests below need */
static inline int trunc_hi(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), a = hi & 0x7FFFFFFFu;
    int r;
    if (a >= 0x41300000u) return 0;
    if (a < 0x3FF00000u) { *out = 0; return 1; }
    r = (int)(((a & 0xFFFFFu) | 0x100000u) >> (0x413u - (a >> 20)));
    *out = (int32_t)hi < 0 ? -r : r;
    return 1;
}
static int nat_snowfloor_draw(Instance *in) {
    RValue *vsx = ivar(in, k_snowx), *vsy = ivar(in, k_snowy), *vdd = ivar(in, k_dodraw), *vmm = ivar(in, k_moveme);
    RValue *vxx = ivar(in, k_xx), *vyy = ivar(in, k_yy), *mv;
    Instance *mc, **cl = NULL;
    BBox cb[SNOW_NCAND];
    int cok[SNOW_NCAND], ncl, i, xi, yi, cull = 0, nd = 0, mok = 0;
    double mbl = 0, mbr = 0, mbt = 0, mbb = 0, mrm = 0;   /* the player's box and the room, read at the first moving dot */
    double dots[2 * 25];
    double arg[1], wx0 = 0, wx1 = 0, wy0 = 0, wy1 = 0;
    if (!vxx || !vyy || !arr5x5(vsx) || !arr5x5(vsy) || !arr5x5(vdd) || !arr5x5(vmm)) return 0;
    mc = inst_resolve_first(o_mainchara);
    if (!mc || !(mv = ivar(mc, k_moving)) || mv->type != VT_REAL) return 0;
    /* collision_circle(x, y, 2, obj_mainchara, 0, 1) = the first of inst_collect(obj_mainchara) other than this
     * instance whose box (inst_bbox; nothing in this event moves an instance or makes or ends one) the circle meets */
    ncl = inst_collect(o_mainchara, &cl);
    if (ncl > SNOW_NCAND) { inst_free_list(cl); return 0; }
    for (i = 0; i < ncl; i++) cok[i] = cl[i] != in && inst_bbox(cl[i], &cb[i]);
    st_n3[0]++;
    arg[0] = 16777215;
    call_bi(f_setcolor, 1, arg);
    if (!g_null_render && g_xs > 0 && g_ys > 0 && g_xo > -1e9 && g_xo < 1e9 && g_yo > -1e9 && g_yo < 1e9) {
        /* the room area whose dots can reach the target: a dot outside it lies more than 16 pixels off every edge
         * (radius 2.8 < 4), where prim_circle draws nothing (prim_ellipse's own test returns there, or its polygon
         * misses every pixel); NaN positions fail no comparison below and go to prim_circle as before */
        wx0 = (-16 - g_xo) / g_xs - 4; wx1 = (T.w + 16 - g_xo) / g_xs + 4;
        wy0 = (-16 - g_yo) / g_ys - 4; wy1 = (T.h + 16 - g_yo) / g_ys + 4;
        cull = 1;
    }
    /* (the same tests decided first on whole numbers where they are clear: a dot's place floored, the area and the
     * boxes widened outward - each double comparison is ~70 clocks of a 387, eight a dot, 400 dots a frame) */
    {
        int iw0 = 0, iw1 = 0, ih0 = 0, ih1 = 0, ib[SNOW_NCAND][4], ibok[SNOW_NCAND];
        int wok = cull && dfloor_i(wx0, &iw0) && dfloor_i(wx1, &iw1) && dfloor_i(wy0, &ih0) && dfloor_i(wy1, &ih1);
        for (i = 0; i < ncl; i++) {
            ibok[i] = cok[i] && dfloor_i(cb[i].l, &ib[i][0]) && dfloor_i(cb[i].r, &ib[i][1]) &&
                      dfloor_i(cb[i].t, &ib[i][2]) && dfloor_i(cb[i].b, &ib[i][3]);
        }
    for (yi = 0; yi < 5; yi++)
        for (xi = 0; xi < 5; xi++) {
            RValue *sx = &vsx->a->rows[xi].v[yi], *sy = &vsy->a->rows[xi].v[yi];
            RValue *dd = &vdd->a->rows[xi].v[yi], *mm = &vmm->a->rows[xi].v[yi];
            int hit = 0, ix = 0, iy = 0, pint = trunc_hi(&sx->r, &ix) && trunc_hi(&sy->r, &iy);
            if (eq_one(dd) && !g_null_render) {
                int out;
                /* (with t = trunc(v), t - 1 < v < t + 1 and L = floor(bound): v < wx0 surely when t < L0; v > wx1
                 * surely when t >= L1 + 2; inside surely when L0 + 2 <= t <= L1 - 1 - else the doubles) */
                if (!cull) out = 0;
                else if (wok && pint && (ix < iw0 || ix >= iw1 + 2 || iy < ih0 || iy >= ih1 + 2)) out = 1;
                else if (wok && pint && ix >= iw0 + 2 && ix <= iw1 - 1 && iy >= ih0 + 2 && iy <= ih1 - 1) out = 0;
                else out = sx->r < wx0 || sx->r > wx1 || sy->r < wy0 || sy->r > wy1;
                if (!out && g_snow_simple) {
                    /* (drawn below; copied as words - a 387 load and store of each double was 2% of a frame) */
                    memcpy(&dots[2 * nd], &sx->r, 8); memcpy(&dots[2 * nd + 1], &sy->r, 8); nd++;
                }
                else if (!out) prim_circle(sx->r, sy->r, 2.8, g_draw_color, g_draw_alpha, 0);
            }
            for (i = 0; i < ncl; i++) {
                if (!cok[i]) continue;
                /* (circle_box's first test, ba->l > cx + 2 || cx - 2 > ba->r + 1 ..., surely true when l's floor is
                 * t + 3 or more, or r's floor t - 5 or less, ...) */
                if (ibok[i] && pint && (ib[i][0] >= ix + 3 || ix >= ib[i][1] + 5 || ib[i][2] >= iy + 3 || iy >= ib[i][3] + 5))
                    continue;
                if (circle_box(&cb[i], sx->r, sy->r, 2)) { hit = 1; break; }
            }
            if (hit) { mm->r = floor(gm_random(4)) + 2; st_n3[1]++; }
            if (gt_one(mm)) {
                if (eq_one(mv)) {
                    /* (the player's box edges and the room as bvar_get reads them: nothing in this event changes them,
                     * so they are read once, at the first dot that moves, instead of five calls a dot) */
                    if (!mok) {
                        mrm = bvr(in, bv_room);
                        mbl = bvr(mc, bv_bl); mbr = bvr(mc, bv_br); mbt = bvr(mc, bv_bt); mbb = bvr(mc, bv_bb);
                        mok = 1;
                    }
                    {
                        int rn;
                        double rm = mrm;
                        if (dbl_get_int(&rm, &rn) ? rn == 57 : cmp3(rm, 57) == 0) {
                            int isr;
                            double f = gflag_read(64, &isr);
                            if (isr && cmp3(f, 0) == 0) gflag_write(64, -1);
                        }
                    }
                    if (cmp3(mbl, sx->r) > 0) sx->r = sx->r - mm->r;
                    if (cmp3(mbr, sx->r) < 0) sx->r = sx->r + mm->r;
                    if (cmp3(mbt, sy->r) > 0) sy->r = sy->r - mm->r;
                    if (cmp3(mbb, sy->r) < 0) sy->r = sy->r + mm->r;
                    {
                        double o = sx->r, r = gm_random(mm->r);
                        sx->r = o + (r - mm->r / 2) / 2;
                    }
                    {
                        double o = sy->r, r = gm_random(mm->r);
                        sy->r = o + (r - mm->r / 2) / 2;
                    }
                }
                mm->r = mm->r - 1;
            }
        }
    }
    if (nd) prim_dots(dots, nd, 2.8, g_draw_color, g_draw_alpha);   /* -snowlite: the field's dots as one op (gfx.c) */
    if (cl) inst_free_list(cl);
    set_real(vxx, 0);
    set_real(vyy, 5);
    return 1;
}

/* ------------------------------------------------------------ obj_waterfall_waterfall Draw
 * Waterfall's falling water: a grid of 20 x 20 animated pieces, image_xscale x image_yscale of them, each a draw_sprite
 * through the VM (room_water3: ~26 ms of a 386DX-40's frame, rig -objprof).  The byte code, in its order:
 *   siner += 1;  (sub = siner / 5 below, the same value in every call)
 *   if (xs == 1) draw_sprite(1034, sub, x, y);
 *   if (xs > 1) { draw_sprite(1033, sub, x, y); i = 1;
 *       while (i < xs + 1) { if (i < xs) { draw_sprite(1032, sub, x + i * 20, y); i += 1; }
 *                            else { draw_sprite(1035, sub, x + i * 20 - 20, y); break; } } }
 *   if (ys > 1 && xs == 1) { i = 1; while (i <= ys) { draw_sprite(1030, sub, x, y + i * 20); i += 1; } }
 *   if (ys > 1 && xs > 1) { j = 1; while (j <= ys) {
 *       if (j < ys) draw_sprite(1029, sub, x, y + j * 20);
 *       if (j == ys) draw_sprite(1026, sub, x, y + j * 20 - 20);
 *       i = 1; while (i <= xs) {
 *           if (j < ys) { if (i == xs) draw_sprite(1031, sub, x + i * 20 - 20, y + j * 20);
 *                         else draw_sprite(1030, sub, x + i * 20, y + j * 20); }
 *           if (j == ys) { if (i == xs) draw_sprite(1028, sub, x + i * 20 - 20, y + j * 20 - 20);
 *                          else draw_sprite(1027, sub, x + i * 20, y + j * 20 - 20); }
 *           i += 1; }
 *       j += 1; } }
 * (xs, ys = image_xscale, image_yscale; x, y the instance's; the comparisons GameMaker's, with the 1e-5 tolerance.)
 * draw_sprite is draw_sprite_ext with the builtin's arguments (nothing on a frame that is not drawn).  Only when siner,
 * i and j are reals already (the VM makes them on its first run) and the scales are below a million. */
static int k_wsiner, k_wi, k_wj;
static int g_wf_xo, g_wf_yo;
static inline void wf_draw(Instance *in, int spr, double sub, double x, double y) {
    if (g_null_render) return;
    if (gc_on && g_xs > 0 && g_ys > 0) {
        /* (dr.c draws the fall again within a rectangle: a piece whose box misses it draws no pixel there) */
        const Sprite *sp = &G.spr[spr];
        double X0 = (x - sp->ox) * g_xs + g_xo, Y0 = (y - sp->oy) * g_ys + g_yo;
        if (X0 >= gc_x1 + 1 || X0 + sp->w * g_xs <= gc_x0 - 1 || Y0 >= gc_y1 + 1 || Y0 + sp->h * g_ys <= gc_y0 - 1) return;
    }
    if (sub < 0 && in) sub = in->image_index;  /* bi_draw.c sub_of (-0 and NaN are not below 0) */
    draw_sprite_ext(spr, sub, x, y, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
}
/* the fall's pieces (the Draw event's loops; i and j as they end), drawn when draw (in: wf_draw's sub < 0 case) */
static void wf_grid(Instance *in, double x, double y, double xs, double ys, double sub, int draw, double *pi, double *pj);
/* dr.c (DR_WFALL): the pieces again, as the event drew them (the instance's sub is not below 0: see nat_waterfall_draw) */
void wf_grid_draw(double x, double y, double xs, double ys, double sub, double alpha) {
    double i = 0, j = 0, sa = g_draw_alpha;
    g_draw_alpha = alpha;
    wf_grid(NULL, x, y, xs, ys, sub, 1, &i, &j);
    g_draw_alpha = sa;
}
static int nat_waterfall_draw(Instance *in) {
    RValue *vs = ivar(in, k_wsiner), *vi = ivar(in, k_wi), *vj = ivar(in, k_wj);
    double xs = in->image_xscale, ys = in->image_yscale, x = in->x, y = in->y, sub, i, j;
    if (!vs || !vi || !vj || vs->type != VT_REAL || vi->type != VT_REAL || vj->type != VT_REAL) return 0;
    if (!(xs > -1e6 && xs < 1e6 && ys > -1e6 && ys < 1e6)) return 0;
    st_n3[2]++;
    vs->r = vs->r + 1;
    sub = vs->r / 5;
    i = vi->r;
    j = vj->r;
    /* (-lite: the fall's picture moves on once a second; i, j and siner go on as before) */
    if (g_lite && sub >= 0) sub = floor(vs->r / 30) * 6;
    /* (recording the retained frame: the fall as one op - its pieces drawn by wf_grid_draw - when its frame is not
     * below 0, where wf_draw would read the instance) */
    if (dr_rec && T.pix == g_screen.pix && !g_null_render && sub >= 0 && xs <= 64 && ys <= 64) {
        dr_op_wfall(x, y, xs, ys, sub, g_draw_alpha);
        wf_grid(in, x, y, xs, ys, sub, 0, &i, &j);
    } else wf_grid(in, x, y, xs, ys, sub, 1, &i, &j);
    vi->r = i;
    vj->r = j;
    return 1;
}
/* At whole-pixel places, draw each row of equal pieces through one blit_srow.  This is the same picture and loop order
 * as draw_sprite_ext; cases outside these exact preconditions continue through the original loops below. */
int blit_srow(int spr, int gid, int cx, int step, int k0, int k1, int cy, int a256);
static int wf_gid(int spr, int f) {
    const Sprite *sp = &G.spr[spr];
    if (sp->nframes <= 0) return -1;
    f %= sp->nframes;
    return sp->frames[f];
}
static void wf_row(int spr, int f, double sub, int X, int Y, int k0, int k1) {
    const Sprite *sp = &G.spr[spr];
    int gid = wf_gid(spr, f), k;
    if (k0 >= k1) return;
    if (gid >= 0 && blit_srow(spr, gid, X - sp->ox + g_wf_xo, 20, k0, k1, Y - sp->oy + g_wf_yo, 256)) return;
    for (k = k0; k < k1; k++) wf_draw(NULL, spr, sub, int_dbl(X + 20 * k), int_dbl(Y));
}
static int wf_grid_int(double x, double y, double xs, double ys, double sub, double *pi, double *pj) {
    int X, Y, ix, iy, f, j;
    if (g_null_render || (dr_rec && T.pix == g_screen.pix) || g_ffast_active) return 0;
    if (DBL_HI(&g_draw_alpha) != 0x3FF00000u || DBL_LO(&g_draw_alpha)) return 0;
    if (DBL_HI(&g_xs) != 0x3FF00000u || DBL_LO(&g_xs) || DBL_HI(&g_ys) != 0x3FF00000u || DBL_LO(&g_ys)) return 0;
    if (!dfloor_i(g_xo, &g_wf_xo) || int_dbl(g_wf_xo) != g_xo || !dfloor_i(g_yo, &g_wf_yo) || int_dbl(g_wf_yo) != g_yo) return 0;
    if (g_wf_xo < -100000 || g_wf_xo > 100000 || g_wf_yo < -100000 || g_wf_yo > 100000) return 0;
    if (!dfloor_i(x, &X) || int_dbl(X) != x || !dfloor_i(y, &Y) || int_dbl(Y) != y) return 0;
    if (X < -100000 || X > 100000 || Y < -100000 || Y > 100000) return 0;
    if (!dfloor_i(xs, &ix) || int_dbl(ix) != xs || !dfloor_i(ys, &iy) || int_dbl(iy) != ys) return 0;
    if (ix < 1 || iy < 1 || ix > 64 || iy > 64) return 0;
    if (!(sub >= 0) || !dfloor_i(sub, &f) || f >= (1 << 20)) return 0;
    if (ix == 1) wf_row(1034, f, sub, X, Y, 0, 1);
    if (ix > 1) {
        wf_row(1033, f, sub, X, Y, 0, 1);
        wf_row(1032, f, sub, X, Y, 1, ix);
        wf_row(1035, f, sub, X, Y, ix - 1, ix);
    }
    if (iy > 1 && ix == 1) {
        int k;
        for (k = 1; k <= iy; k++) wf_row(1030, f, sub, X, Y + 20 * k, 0, 1);
    }
    if (iy > 1 && ix > 1) {
        for (j = 1; j <= iy; j++) {
            if (j < iy) {
                wf_row(1029, f, sub, X, Y + 20 * j, 0, 1);
                wf_row(1030, f, sub, X, Y + 20 * j, 1, ix);
                wf_row(1031, f, sub, X, Y + 20 * j, ix - 1, ix);
            } else {
                wf_row(1026, f, sub, X, Y + 20 * j - 20, 0, 1);
                wf_row(1027, f, sub, X, Y + 20 * j - 20, 1, ix);
                wf_row(1028, f, sub, X, Y + 20 * j - 20, ix - 1, ix);
            }
        }
    }
    st_n3[10]++;
    if (ix > 1) *pi = ix;
    if (iy > 1 && ix == 1) *pi = iy + 1;
    if (iy > 1 && ix > 1) { *pj = iy + 1; *pi = ix + 1; }
    return 1;
}
static void wf_grid(Instance *in, double x, double y, double xs, double ys, double sub, int draw, double *pi, double *pj) {
    double i = *pi, j = *pj;
    int ix, iy;
    if (!draw && dfloor_i(xs, &ix) && dfloor_i(ys, &iy) && (double)ix == xs && (double)iy == ys && ix >= 1 && iy >= 1 &&
        ix <= 64 && iy <= 64) {
        /* (nothing drawn - the retained frame records the fall as one op: only where the loops leave i and j.  With
         * whole scales the comparisons are exact: xs > 1 leaves i = xs; ys > 1 then i = ys + 1 (xs 1) or j = ys + 1,
         * i = xs + 1 - each loop's compares with the 1e-5 tolerance cost a 386 ~0.4 ms a fall a frame) */
        if (ix > 1) i = ix;
        if (iy > 1 && ix == 1) i = iy + 1;
        if (iy > 1 && ix > 1) { j = iy + 1; i = ix + 1; }
        static int wfc = -1;
        if (wfc < 0) wfc = getenv("UT_WFCHECK") != NULL;
        if (wfc) {
            /* (test) the loops' answer */
            static int calls;
            double li = *pi, lj = *pj;
            *pi = li; *pj = lj;
            {
                double a = *pi, b = *pj;
                double xi;
                (void)xi;
                if (cmp3(xs, 1) > 0) { a = 1; while (cmp3(a, xs + 1) < 0) { if (cmp3(a, xs) < 0) a = a + 1; else break; } }
                if (cmp3(ys, 1) > 0 && cmp3(xs, 1) == 0) { a = 1; while (cmp3(a, ys) <= 0) a = a + 1; }
                if (cmp3(ys, 1) > 0 && cmp3(xs, 1) > 0) { b = 1; while (cmp3(b, ys) <= 0) { a = 1; while (cmp3(a, xs) <= 0) a = a + 1; b = b + 1; } }
                if (a != i || b != j) fprintf(stderr, "[wfcheck] xs %g ys %g: loops %g %g closed %g %g\n", xs, ys, a, b, i, j);
                else if (++calls % 500 == 1) fprintf(stderr, "[wfcheck] xs %g ys %g: %g %g same\n", xs, ys, i, j);
            }
        }
        *pi = i;
        *pj = j;
        return;
    }
    if (draw && wf_grid_int(x, y, xs, ys, sub, pi, pj)) return;
#define wf_draw(in, spr, sub, x, y) do { if (draw) wf_draw(in, spr, sub, x, y); } while (0)
    if (cmp3(xs, 1) == 0) wf_draw(in, 1034, sub, x, y);
    if (cmp3(xs, 1) > 0) {
        wf_draw(in, 1033, sub, x, y);
        i = 1;
        while (cmp3(i, xs + 1) < 0) {
            if (cmp3(i, xs) < 0) { wf_draw(in, 1032, sub, x + i * 20, y); i = i + 1; }
            else { wf_draw(in, 1035, sub, (x + i * 20) - 20, y); break; }
        }
    }
    if (cmp3(ys, 1) > 0 && cmp3(xs, 1) == 0) {
        i = 1;
        while (cmp3(i, ys) <= 0) { wf_draw(in, 1030, sub, x, y + i * 20); i = i + 1; }
    }
    if (cmp3(ys, 1) > 0 && cmp3(xs, 1) > 0) {
        j = 1;
        while (cmp3(j, ys) <= 0) {
            int jl = cmp3(j, ys) < 0, je = cmp3(j, ys) == 0;
            double yj = y + j * 20;
            if (jl) wf_draw(in, 1029, sub, x, yj);
            if (je) wf_draw(in, 1026, sub, x, yj - 20);
            i = 1;
            while (cmp3(i, xs) <= 0) {
                int ie = cmp3(i, xs) == 0;
                double xi = x + i * 20;
                if (jl) { if (ie) wf_draw(in, 1031, sub, xi - 20, yj); else wf_draw(in, 1030, sub, xi, yj); }
                if (je) { if (ie) wf_draw(in, 1028, sub, xi - 20, yj - 20); else wf_draw(in, 1027, sub, xi, yj - 20); }
                i = i + 1;
            }
            j = j + 1;
        }
    }
#undef wf_draw
    *pi = i;
    *pj = j;
}

/* ------------------------------------------------------------ the NPCs' scripts and Snowdin's snow divots
 * Every NPC, sign and readable thing (obj_readablesolid's children) runs scr_depth(0, 0, 0, 0, 0) and scr_npc_anim()
 * in its Begin Step: in Snowdin's town ~15 of them, ~0.2 ms each a frame on a 386DX-40 (rig -objprof), the VM's script
 * call and a dozen instructions.  vm.c's script call takes these when they are registered here (the result: 0, as a
 * script without return). */
static int bv_y, bv_sprh, bv_depth, k_tt, k_myint, k_siner2, k_sinerf, bv_rw;
/* scr_depth: depth = 50000 - (y * 10 + sprite_height * 10)   (the byte code's order; its arguments are not read) */
/* ---- gml_Script_textdata_ja: global.text_data_ja = ds_map_create(); then 16,455 ds_map_add(global.text_data_ja, key,
 * text) - here the map is made (the same id) and its entries left to its first use (bi_ds.c: the script is run then).
 * -nolazytext: as the game does it. */
int g_nolazytext;
static int s_tdja = -1, ci_tdja = -1;
static int nat_textdata_ja(Instance *in) {
    extern int g_lazy_vm;
    extern int ds_map_create_c(void);
    extern void ds_map_set_lazy(int id, int ci, int gslot);
    int id;
    RValue v, old;
    (void)in;
    if (g_lazy_vm || s_tdja < 0 || ci_tdja < 0) return 0;
    id = ds_map_create_c();
    v = rv_real((double)id);
    old = g_globals[s_tdja];
    rv_set(&g_globals[s_tdja], &v);
    if (old.type == VT_STR || old.type == VT_ARR) rv_release(&old);
    ds_map_set_lazy(id, ci_tdja, s_tdja);
    return 1;
}
static int nat_scr_depth(Instance *in) {
    RValue sh, d;
    if (!in) return 0;
    bvar_get(in, bv_sprh, -1, &sh);
    d = rv_real(50000 - (in->y * 10 + (sh.type == VT_REAL ? sh.r : 0) * 10));
    bvar_set(in, bv_depth, -1, &d);
    st_n3[3]++;
    return 1;
}
/* scr_npc_anim: tt = 0; if (myinteract == 3) {...}; if (tt == 1) { image_speed = 0; image_index = 0; }
 * done here only when myinteract is a real other than 3 (then tt stays 0 and nothing else happens) */
static int nat_scr_npc_anim(Instance *in) {
    RValue *tt, *mi;
    if (!in || !(tt = ivar(in, k_tt)) || !(mi = ivar(in, k_myint)) || mi->type != VT_REAL || cmp3(mi->r, 3) == 0) return 0;
    set_real(tt, 0);
    st_n3[4]++;
    return 1;
}
/* the Begin Step of ~50 objects (NPCs, signs: obj_readable*'s children), 17 bytes of byte code:
 *   scr_depth(0, 0, 0, 0, 0); scr_npc_anim();
 * both translations without the VM's event, its five pushes and two script calls (~5000 clocks of a 386 an NPC a frame,
 * rig -objprof: ~2 ms of Snowdin's town).  Only where scr_npc_anim's translation is taken (else the VM runs the event,
 * nothing done before: scr_depth does not touch what that one reads) */
static int nat_npc_step(Instance *in) {
    RValue *tt, *mi;
    if (!in || !(tt = ivar(in, k_tt)) || !(mi = ivar(in, k_myint)) || mi->type != VT_REAL || cmp3(mi->r, 3) == 0) return 0;
    nat_scr_depth(in);
    set_real(tt, 0);
    st_n3[4]++;
    st_n3[7]++;
    return 1;
}
/* obj_readable / obj_readablesolid Step (every NPC, sign, box and mailbox of the overworld without a Step of its own: a dozen
 * in Snowdin's town, each a VM event every step):
 *   if (myinteract == 1) { global.interact = 1; alarm[0] = 1; myinteract = 2; }
 *   if (myinteract == 3 && !instance_exists(mydialoguer)) { global.interact = 0; myinteract = 0; }
 * nothing happens unless myinteract is 1 or 3: then (or when it is not a real) the VM runs it */
static int nat_readable_step(Instance *in) {
    RValue *mi;
    if (!in || !(mi = ivar(in, k_myint)) || mi->type != VT_REAL || cmp3(mi->r, 1) == 0 || cmp3(mi->r, 3) == 0) return 0;
    st_n3[8]++;
    return 1;
}
/* obj_time End Step: if (canquit == 1 && quit > 20) game_end();  - nothing unless canquit is 1 (or not a real) */
static int k_canquit;
static int nat_time_estep(Instance *in) {
    RValue *cq;
    if (!in || !(cq = ivar(in, k_canquit)) || cq->type != VT_REAL || cmp3(cq->r, 1) == 0) return 0;
    st_n3[8]++;
    return 1;
}
/* obj_waterdivot_test Step (Snowdin's drifting snow divots), the part outside room 82 (there the VM runs it all):
 *   x = x + sin(siner / 6) * sinerfactor; siner = siner + 1; if (x > room_width) { x = -10; if (room == 68) x = 2300; }
 * sin through the game's memo (gm_trig), as the builtin */
double gm_trig(int fn, double x);
/* Reduced scenery effects (g_lite): the divots' sway from a table of 256 sines a turn instead of sin() - on a 386
 * without a 387 sin() costs ~5000 clocks (software, with its range reduction), 13 divots a step in Snowdin's town:
 * ~4% of the town's time (rig 2026-12-03).  The divots only drift (nothing reads where they are), so only their
 * picture moves a little differently. */
static double divot_tab[256];
static int divot_tab_ok;
static double divot_sin(double siner) {
    int32_t k;
    double u;
    if (!divot_tab_ok) {
        for (k = 0; k < 256; k++) divot_tab[k] = gm_trig(0, k * (6.283185307179586 / 256));
        divot_tab_ok = 1;
    }
    u = siner * (256 / (6 * 6.283185307179586));          /* turns of siner / 6, in 256ths */
    if (!(u > -1e9 && u < 1e9)) return gm_trig(0, siner / 6);
    k = (int32_t)(u >= 0 ? u + 0.5 : u - 0.5);
    return divot_tab[k & 255];
}
static int nat_divot_step(Instance *in) {
    RValue *sn, *sf, t;
    double room;
    if (!(sn = ivar(in, k_siner2)) || !(sf = ivar(in, k_sinerf)) || sn->type != VT_REAL || sf->type != VT_REAL) return 0;
    bvar_get(in, bv_room, -1, &t);
    room = t.type == VT_REAL ? t.r : 0;
    if (cmp3(room, 82) == 0) return 0;
    if (__builtin_expect(g_lite != 0, 0)) in->x = in->x + divot_sin(sn->r) * sf->r;
    else in->x = in->x + gm_trig(0, sn->r / 6) * sf->r;
    sn->r = sn->r + 1;
    bvar_get(in, bv_rw, -1, &t);
    if (cmp3(in->x, t.type == VT_REAL ? t.r : 0) > 0) {
        in->x = -10;
        if (cmp3(room, 68) == 0) in->x = 2300;
    }
    st_n3[5]++;
    return 1;
}

/* ------------------------------------------------------------ obj_hotlandparalava Draw
 * Hotland's lava (room_fire2 and others): five rows of 20 px lava pieces across the whole room, drawn every frame
 * (~66 a row in room_fire2, most of them outside the view): ~82 ms of a 386DX-40's frame (rig -objprof).
 *   maximum = room_width / 20;
 *   for each row (k, speed, dy, alpha) = (4, 0.25, 80, 0.5 ext) (3, 0.5, 68, 0.75 ext) (2, 0.8, 54) (1, 0.9, 38) (0, 1, 20):
 *       xx[k] += speed; i = -1;
 *       while (i < maximum + 1) { draw (1966, 0, i * 20 + xx[k], room_height - dy [, 1, 1, 0, c_white, alpha]);
 *                                 lastx = i * 20 + xx[k]; i += 1; }
 *       if (xx[k] >= 20) xx[k] -= 20;
 * the first two rows draw_sprite_ext, the others draw_sprite (alpha: draw_get_alpha); both are draw_sprite_ext with
 * the builtins' arguments, nothing on a frame that is not drawn, and nothing for a piece whose 20 x 20 box lies more
 * than 4 pixels outside the target (there it draws no pixel; the 4 of 5 pieces of a row outside the view cost the
 * blit set-up in doubles each: positions step by 0.25).  Only when xx is an array of this instance alone with reals at
 * 0..4 and i / lastx / maximum exist (the VM's first run makes them). */
static int k_lmax, k_lxx, k_li, k_llast, bv_rh;
static int nat_lava_draw(Instance *in) {
    static const struct { int k; double speed, dy, alpha; int ext; } rows[5] = {
        {4, 0.25, 80, 0.5, 1}, {3, 0.5, 68, 0.75, 1}, {2, 0.8, 54, 0, 0}, {1, 0.9, 38, 0, 0}, {0, 1, 20, 0, 0}};
    RValue *vmax = ivar(in, k_lmax), *vxx = ivar(in, k_lxx), *vi = ivar(in, k_li), *vl = ivar(in, k_llast), t;
    double rw, rh, maximum, i = 0, last = 0, cx0 = 0, cx1 = 0, cy0 = 0, cy1 = 0;
    int r, any = 0, cull = 0;
    ARow *row;
    if (!vmax || !vi || !vl || !vxx || vxx->type != VT_ARR || vxx->a->ref != 1 || vxx->a->nrows < 1) return 0;
    row = &vxx->a->rows[0];
    if (row->len < 5) return 0;
    for (r = 0; r < 5; r++) if (row->v[r].type != VT_REAL) return 0;
    bvar_get(in, bv_rw, -1, &t);
    if (t.type != VT_REAL) return 0;
    rw = t.r;
    bvar_get(in, bv_rh, -1, &t);
    if (t.type != VT_REAL) return 0;
    rh = t.r;
    maximum = rw / 20;
    if (!(maximum > -1e6 && maximum < 1e6)) return 0;
    st_n3[6]++;
    set_real(vmax, maximum);
    if (!g_null_render && 1966 < G.nspr && g_xs > 0 && g_ys > 0 && g_xo > -1e9 && g_xo < 1e9 && g_yo > -1e9 && g_yo < 1e9) {
        /* the room area of the target with 4 pixels to spare, for the pieces' boxes [X - ox, X - ox + w) x ... */
        const Sprite *sp = &G.spr[1966];
        cx0 = (-4 - g_xo) / g_xs + sp->ox - sp->w; cx1 = (T.w + 4 - g_xo) / g_xs + sp->ox;
        cy0 = (-4 - g_yo) / g_ys + sp->oy - sp->h; cy1 = (T.h + 4 - g_yo) / g_ys + sp->oy;
        cull = 1;
    }
    for (r = 0; r < 5; r++) {
        double *x = &row->v[rows[r].k].r, y = rh - rows[r].dy;
        int yout = cull && (y < cy0 || y > cy1);
        /* (recording the retained frame: the row's pieces drawn - a run of i, X growing with it - as one op) */
        int rec = dr_rec && T.pix == g_screen.pix && !g_null_render, ri0 = 0, rn = 0;
        *x = *x + rows[r].speed;
        i = -1;
        if (__builtin_expect(g_lite != 0, 0)) {
            double xd = (double)((long)((g_frame / 30u) * (uint32_t)(r + 1)) % 20L);
            while (cmp3(i, maximum + 1) < 0) {
                double X = i * 20 + *x, Xd = i * 20 + xd;
                if (!g_null_render && !(cull && (yout || Xd < cx0 || Xd > cx1))) {
                    if (!rec) draw_sprite_ext(1966, 0, Xd, y, 1, 1, 0, 0xFFFFFF, rows[r].ext ? rows[r].alpha : g_draw_alpha);
                    else if (rn && (int)i != ri0 + rn) {
                        dr_op_srow(1966, 0, xd, ri0, rn, 20, y, 0xFFFFFF, rows[r].ext ? rows[r].alpha : g_draw_alpha);
                        ri0 = (int)i; rn = 1;
                    } else { if (!rn) ri0 = (int)i; rn++; }
                }
                last = X;
                any = 1;
                i = i + 1;
            }
            if (rn) dr_op_srow(1966, 0, xd, ri0, rn, 20, y, 0xFFFFFF, rows[r].ext ? rows[r].alpha : g_draw_alpha);
        } else {
            while (cmp3(i, maximum + 1) < 0) {
                double X = i * 20 + *x;
                if (!g_null_render && !(cull && (yout || X < cx0 || X > cx1))) {
                    if (!rec) draw_sprite_ext(1966, 0, X, y, 1, 1, 0, 0xFFFFFF, rows[r].ext ? rows[r].alpha : g_draw_alpha);
                    else if (rn && (int)i != ri0 + rn) {
                        /* (not one run after all: the pieces so far, then this one on) */
                        dr_op_srow(1966, 0, *x, ri0, rn, 20, y, 0xFFFFFF, rows[r].ext ? rows[r].alpha : g_draw_alpha);
                        ri0 = (int)i; rn = 1;
                    } else { if (!rn) ri0 = (int)i; rn++; }
                }
                last = X;
                any = 1;
                i = i + 1;
            }
            if (rn) dr_op_srow(1966, 0, *x, ri0, rn, 20, y, 0xFFFFFF, rows[r].ext ? rows[r].alpha : g_draw_alpha);
        }
        if (cmp3(*x, 20) >= 0) *x = *x - 20;
    }
    set_real(vi, i);
    if (any) set_real(vl, last);
    return 1;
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
static int k_size = -1, s_lang = -1, bv_imgi = -1, bv_x = -1, bv_imgal = -1;
static BuiltinFn f_instex, f_abs3, f_round3;
static int cmp3k(double a, int k) { return cmp3(a, (double)k); }
static double addk(double a, int k) { return a + (double)k; }
#define IW_X(in) ((in)->x)
#define IW_Y(in) ((in)->y)
#define IW_XSCALE(in) ((in)->image_xscale)
#define IW_YSCALE(in) ((in)->image_yscale)

/* ------------------------------------------------------------ the bullet board's borders (every fight)
 * obj_lborder Step_2, obj_rborder Step_2, obj_uborder Step_0, obj_dborder Step_0: 89 VM instructions a frame between
 * them.  With G = global.idealborder, U = obj_uborder, D = obj_dborder (their first instances) and
 *   T(v, g):  if (v != g) { if (abs(v - g) <= 15) v = g; else { if (v > g) v -= 15; else v += 15; } }
 *   S(s, k):  if (s != size) { if (abs(size - s) <= k) s = size; if (s > size) s -= k; if (s < size) s += k; }
 * the scripts are
 *   l: T(x, G[0]); [y and image_yscale worked out from G - both are assigned again below, so only this remains:]
 *      size = round((G[2] - G[3]) / 5); y = D.y; image_yscale = (U.y - D.y) / 5;
 *      if (instaborder == 1) { x = G[0]; y = G[2]; image_yscale = (G[3] - G[2]) / 5; }
 *   r: T(x, G[1]); size = ceil((G[2] - G[3]) / 5); y = D.y; image_yscale = (U.y - D.y) / 5;
 *      if (instaborder == 1) { x = G[1]; y = G[3]; image_yscale = (G[2] - G[3]) / 5; }
 *   u: T(x, G[0]); if ((x == G[0] || y < G[2]) && y != G[2]) T(y, G[2]);
 *      size = round((G[1] - G[0]) / 5); S(image_xscale, 6); if (instant == 1) y = G[2];
 *      if (instaborder == 1) { x = G[0]; y = G[2]; image_xscale = (G[1] - G[0]) / 5; }
 *   d: T(x, G[0]); T(y, G[3]); size = round((G[1] - G[0]) / 5) + 1; S(image_xscale, 6);
 *      if (instaborder == 1) { x = G[0]; y = G[3]; image_xscale = 1 + (G[1] - G[0]) / 5; }
 * (l and r: the left-out lines read and compare only - x, y, image_yscale, size, G and the other borders' y - and
 * write nothing but y and image_yscale.)  Declined before anything is written: G not an array of four reals, size /
 * instaborder / instant missing or not reals, no U or D. */
static int s_idealborder = -1, o_uborder = -1, o_dborder = -1, k_instaborder = -1, k_instant = -1;
static BuiltinFn f_ceil3;
static int bd_g(double *g) {
    const RValue *c = &g_globals[s_idealborder];
    int i;
    if (c->type != VT_ARR) return 0;
    for (i = 0; i < 4; i++) {
        const RValue *e = arr_get(c->a, 0, i);
        if (!e || e->type != VT_REAL) return 0;
        g[i] = e->r;
    }
    return 1;
}
static double bd_abs(double v) { double a[1]; a[0] = v; return call_bi(f_abs3, 1, a); }
static double bd_round(double v) { double a[1]; a[0] = v; return call_bi(f_round3, 1, a); }
/* ---- gml_Script_draw_self_border (6.24): draw_self_border_true(0, 0) - most battle bullets draw themselves with it, every
 * frame, drawn or not (its ten variables are the game's: the byte code was a large part of a 386DX-40's battle step):
 *   l = 0; t = 0; w = sprite_width; h = sprite_height; offx = argument0; offy = argument1;
 *   ll = obj_lborder.x - x + 1 - offx; tt = global.idealborder[2] - y + 1 - offy;
 *   ww = x + w - obj_rborder.x - 1; hh = y + h - global.idealborder[3] - 1;
 *   if (ll > 0) l += ll; if (tt > 0) t += tt; if (ww > 0) w -= ww; if (hh > 0) h -= hh;
 *   w = round(w); h = round(h); l = round(l); t = round(t);
 *   if (w + offx > 0 && h + offy > 0 && l < w && t < h)
 *       draw_sprite_part(sprite_index, image_index, l, t, w - l + offx, h - t + offy, x + l - offx, y + t - offy)
 * (the byte code's operations in its order; obj_lborder (759) and obj_rborder (761): their first instances).  The ten
 * variables reals on the instance (its first call makes them: the VM's), global.idealborder four reals, both borders
 * there - else the VM, decided before anything is written. */
static int k_dsb[10] = {-2};          /* l t w h offx offy ll tt ww hh */
static int bv_sprw3 = -1, bv_imgi3 = -1;
static BuiltinFn f_dsprpart;
static int nat_draw_self_border(Instance *in) {
    static const char *const nm[10] = {"l", "t", "w", "h", "offx", "offy", "ll", "tt", "ww", "hh"};
    RValue *v[10], t, ret, a[8];
    double g[4], w, h, l, tp, ll, tt, ww, hh, offx = 0.0, offy = 0.0;
    Instance *lb, *rb;
    int i;
    if (k_dsb[0] == -2) for (i = 0; i < 10; i++) k_dsb[i] = key_of(nm[i]);
    if (!in || s_idealborder < 0 || bv_sprw3 < 0 || bv_sprh < 0 || bv_imgi3 < 0 || !f_round3 || !f_dsprpart) return 0;
    for (i = 0; i < 10; i++) {
        if (k_dsb[i] < 0) return 0;
        v[i] = ivar(in, k_dsb[i]);
        if (!v[i] || v[i]->type != VT_REAL) return 0;
    }
    if (!bd_g(g) || !(lb = inst_resolve_first(759)) || !(rb = inst_resolve_first(761))) return 0;
    bvar_get(in, bv_sprw3, -1, &t); w = t.r;
    bvar_get(in, bv_sprh, -1, &t); h = t.r;
    l = 0.0; tp = 0.0;
    ll = ((lb->x - in->x) + 1.0) - offx;
    tt = ((g[2] - in->y) + 1.0) - offy;
    ww = ((in->x + w) - rb->x) - 1.0;
    hh = ((in->y + h) - g[3]) - 1.0;
    if (cmp3(ll, 0) > 0) l = l + ll;
    if (cmp3(tt, 0) > 0) tp = tp + tt;
    if (cmp3(ww, 0) > 0) w = w - ww;
    if (cmp3(hh, 0) > 0) h = h - hh;
    w = bd_round(w); h = bd_round(h); l = bd_round(l); tp = bd_round(tp);
    v[0]->r = l; v[1]->r = tp; v[2]->r = w; v[3]->r = h; v[4]->r = offx; v[5]->r = offy;
    v[6]->r = ll; v[7]->r = tt; v[8]->r = ww; v[9]->r = hh;
    if (cmp3(w + offx, 0) > 0 && cmp3(h + offy, 0) > 0 && cmp3(l, w) < 0 && cmp3(tp, h) < 0) {
        /* (the builtin as the byte code calls it, on a skipped frame too) */
        a[0] = rv_real((double)in->sprite_index);
        bvar_get(in, bv_imgi3, -1, &a[1]);
        a[2] = rv_real(l); a[3] = rv_real(tp); a[4] = rv_real((w - l) + offx); a[5] = rv_real((h - tp) + offy);
        a[6] = rv_real((in->x + l) - offx); a[7] = rv_real((in->y + tp) - offy);
        ret = rv_real(0);
        f_dsprpart(&ret, 8, a);
    }
    return 1;
}
/* T(v, g): 1 when v is assigned (*v its new value) */
static int bd_toward(double *v, double g) {
    if (cmp3(*v, g) == 0) return 0;
    if (cmp3(bd_abs(*v - g), 15) <= 0) *v = g;
    else if (cmp3(*v, g) > 0) *v = addk(*v, -15);
    else *v = addk(*v, 15);
    return 1;
}
/* S(s, k) on image_xscale */
static void bd_xscale(Instance *in, double size, int k) {
    double s = in->image_xscale;
    if (cmp3(s, size) == 0) return;
    if (cmp3(bd_abs(size - s), k) <= 0) s = size;
    if (cmp3(s, size) > 0) s = addk(s, -k);
    if (cmp3(s, size) < 0) s = addk(s, k);
    IW_XSCALE(in) = s;
}
static int nat_lrborder_step2(Instance *in, int right) {
    RValue *vsize, *vinsta;
    Instance *u, *d;
    double g[4], x, uy, dy;
    if (!in || !bd_g(g) || !(vsize = ivar(in, k_size)) || !(vinsta = ivar(in, k_instaborder)) || vinsta->type != VT_REAL ||
        (vsize->type != VT_REAL && vsize->type != VT_UNDEF) || !(u = inst_resolve_first(o_uborder)) ||
        !(d = inst_resolve_first(o_dborder)))
        return 0;
    uy = u->y; dy = d->y;
    x = in->x;
    if (bd_toward(&x, g[right])) IW_X(in) = x;
    if (right) { double a[1]; a[0] = (g[2] - g[3]) / 5; set_real(vsize, call_bi(f_ceil3, 1, a)); }
    else set_real(vsize, bd_round((g[2] - g[3]) / 5));
    IW_Y(in) = dy;
    IW_YSCALE(in) = (uy - dy) / 5;
    if (cmp3k(vinsta->r, 1) == 0) {
        IW_X(in) = g[right];
        IW_Y(in) = right ? g[3] : g[2];
        IW_YSCALE(in) = right ? (g[2] - g[3]) / 5 : (g[3] - g[2]) / 5;
    }
    return 1;
}
static int nat_lborder_step2(Instance *in) { return nat_lrborder_step2(in, 0); }
static int nat_rborder_step2(Instance *in) { return nat_lrborder_step2(in, 1); }
static int nat_udborder_step(Instance *in, int down) {
    RValue *vsize, *vinsta, *vinstant = NULL;
    double g[4], x, y, size;
    if (!in || !bd_g(g) || !(vsize = ivar(in, k_size)) || !(vinsta = ivar(in, k_instaborder)) || vinsta->type != VT_REAL ||
        (vsize->type != VT_REAL && vsize->type != VT_UNDEF))
        return 0;
    if (!down && (!(vinstant = ivar(in, k_instant)) || vinstant->type != VT_REAL)) return 0;
    x = in->x;
    if (bd_toward(&x, g[0])) IW_X(in) = x;
    y = in->y;
    if (down) { if (bd_toward(&y, g[3])) IW_Y(in) = y; }
    else if ((cmp3(x, g[0]) == 0 || cmp3(y, g[2]) < 0) && cmp3(y, g[2]) != 0) { if (bd_toward(&y, g[2])) IW_Y(in) = y; }
    size = bd_round((g[1] - g[0]) / 5);
    if (down) size = addk(size, 1);
    set_real(vsize, size);
    bd_xscale(in, size, 6);
    if (!down && cmp3k(vinstant->r, 1) == 0) IW_Y(in) = g[2];
    if (cmp3k(vinsta->r, 1) == 0) {
        IW_X(in) = g[0];
        IW_Y(in) = down ? g[3] : g[2];
        IW_XSCALE(in) = down ? addk((g[1] - g[0]) / 5, 1) : (g[1] - g[0]) / 5;
    }
    return 1;
}
static int nat_uborder_step(Instance *in) { return nat_udborder_step(in, 0); }
static int nat_dborder_step(Instance *in) { return nat_udborder_step(in, 1); }

/* obj_strangetangle Alarm 0 / Draw: thirty rectangles in Papyrus's fight, from the installed bytecode.
 * Declined before any write unless every named value is a real and each array has thirty real elements;
 * the Alarm additionally requires unshared arrays because its stores then match the VM's copy-on-write stores. */
static int k_tactive = -1, k_too = -1, k_w3 = -1, k_th = -1, k_tx1 = -1, k_tx2 = -1, k_ty1 = -1, k_ty2 = -1;
static int k_lw_siner = -1, bv_alarm3 = -1;
static int tangle_arr(RValue *v, int write) {
    int i;
    if (!v || v->type != VT_ARR || (write && v->a->ref != 1)) return 0;
    for (i = 0; i < 30; i++) {
        const RValue *e = arr_get(v->a, 0, i);
        if (!e || e->type != VT_REAL) return 0;
    }
    return 1;
}
static int nat_tangle_alarm(Instance *in) {
    RValue *va, *vi, *vw, *vh, *vx1, *vx2, *vy1, *vy2, tv;
    int i;
    if (!in || !(va = ivar(in, k_tactive)) || !(vi = ivar(in, k_li)) || !(vw = ivar(in, k_w3)) || !(vh = ivar(in, k_th)) ||
        !(vx1 = ivar(in, k_tx1)) || !(vx2 = ivar(in, k_tx2)) || !(vy1 = ivar(in, k_ty1)) || !(vy2 = ivar(in, k_ty2)) ||
        va->type != VT_REAL || vi->type != VT_REAL || vw->type != VT_REAL || vh->type != VT_REAL ||
        !tangle_arr(vx1, 1) || !tangle_arr(vx2, 1) || !tangle_arr(vy1, 1) || !tangle_arr(vy2, 1))
        return 0;
    st_n3[21]++;
    set_real(va, 1); set_real(vi, 0);
    for (i = 0; i < 30; i++) {
        double r1, r2;
        r1 = gm_random(vw->r); r2 = gm_random(vw->r);
        set_real(arr_slot(vx1->a, 0, i), in->x + r1 - r2);
        r1 = gm_random(vw->r); r2 = gm_random(vw->r);
        set_real(arr_slot(vx2->a, 0, i), in->x + r1 - r2);
        r1 = gm_random(vh->r); r2 = gm_random(vh->r);
        set_real(arr_slot(vy1->a, 0, i), in->y + r1 - r2);
        r1 = gm_random(vh->r); r2 = gm_random(vh->r);
        set_real(arr_slot(vy2->a, 0, i), in->y + r1 - r2);
        set_real(vi, int_dbl(i + 1));
    }
    tv = rv_real(4); bvar_set(in, bv_alarm3, 0, &tv);
    return 1;
}
static int nat_tangle_draw(Instance *in) {
    RValue *va, *vi, *vo, *vw, *vh, *vs, *vx, *vy;
    int i, oo;
    double w, h;
    if (!in || !(va = ivar(in, k_tactive)) || !(vi = ivar(in, k_li)) || !(vo = ivar(in, k_too)) ||
        !(vw = ivar(in, k_w3)) || !(vh = ivar(in, k_th)) || !(vs = ivar(in, k_lw_siner)) ||
        !(vx = ivar(in, k_tx1)) || !(vy = ivar(in, k_ty1)) || va->type != VT_REAL || vi->type != VT_REAL ||
        vo->type != VT_REAL || vw->type != VT_REAL || vh->type != VT_REAL || vs->type != VT_REAL ||
        !tangle_arr(vx, 0) || !tangle_arr(vy, 0))
        return 0;
    st_n3[20]++;
    if (cmp3k(va->r, 1) == 0) {
        g_draw_alpha = in->image_alpha;
        set_real(vo, 0); set_real(vi, 0);
        oo = 0;
        for (i = 0; i < 30; i++) {
            const RValue *ex = arr_get(vx->a, 0, i), *ey = arr_get(vy->a, 0, i);
            double x1 = ex->r, y1 = ey->r, x2 = addk(x1, 16), y2 = addk(y1, 16), q;
            if (!oo) g_draw_color = 16777215;
            /* (prim_rect tells the Flowey fight's cover test about the box before its skipped-frame return) */
            if (!g_null_render || g_ffast_on) {
                if (cmp3(x1, x2) > 0) { q = x1; x1 = x2; x2 = q; }
                if (cmp3(y1, y2) > 0) { q = y1; y1 = y2; y2 = q; }
                prim_rect(x1, y1, x2, y2, g_draw_color, g_draw_alpha, 0);
            }
            oo = !oo;
            set_real(vo, int_dbl(oo)); set_real(vi, int_dbl(i + 1));
        }
        g_draw_alpha = 1;
    }
    set_real(vs, addk(vs->r, 1));
    w = vw->r + gm_trig(0, vs->r / 5) * 2;
    set_real(vw, w);
    h = vh->r + gm_trig(0, vs->r / 5) * 2;
    set_real(vh, h);
    return 1;
}

/* ------------------------------------------------------------ obj_battlecontroller Draw (every fight: 250 VM
 * instructions a frame, most of them scr_binfowrite's - the name line and the HP bar).  From the byte code of the
 * installed game (1.08: the readable reference in dos_port_ref is an older version, other script numbers and no
 * Japanese):
 *   if (global.turntimer > 0) { depth = -1000; draw_set_color(255); global.turntimer -= 1; }
 *   if (instance_exists(760)) {                                             (760 obj_uborder, 761 r, 762 d)
 *       depth = 5; draw_set_color(0);
 *       if (drawrect == 1) ossafe_fill_rectangle(obj_uborder.x + 5, obj_uborder.y + 5, obj_rborder.x, obj_dborder.y);
 *   }
 *   if (background_color != 16777215 && drawbinfo == 1) script_execute(170);     (170 = scr_binfowrite)
 *   if (global.bmenuno == 1 && global.myfight == 0 && global.mnfight == 0) { the target menu's HP bars }
 *   if (global.language == "ja" && global.bmenuno >= 3 && ...) { the Japanese item menu }
 * scr_binfowrite:
 *   draw_set_color(16777215); namex = 30; namey = 400;
 *   namewidth = scr_draw_name_curs(namex, namey);
 *   draw_set_font(7); draw_text(namex + namewidth, 400, "   LV " + string(global.lv));
 *   if (global.flag[271] == 0) {
 *       draw_set_color(255);   ossafe_fill_rectangle(275, 400, 275 + global.maxhp * 1.2, 420);
 *       draw_set_color(65535); ossafe_fill_rectangle(275, 400, 275 + global.hp * 1.2, 420);
 *       draw_set_color(16777215); draw_set_font(7);
 *       hpwrite = string(global.hp);
 *       if (global.hp < 10) hpwrite = "0" + string(global.hp);
 *       if (global.hp < 0) hpwrite = "0";
 *       if (global.flag[509] == 1) hpwrite = "00.001";   (2, 3, 4 alike)
 *       draw_text(290 + global.maxhp * 1.2, 400, hpwrite + " / " + string(global.maxhp));
 *   } else { the KR bar }
 * scr_draw_name_curs(xx, yy), with global.language not "ja" and a name of plain ASCII (its loop over the name's
 * characters then finds none from 12288 up and changes nothing):
 *   draw_set_font(7); draw_text(xx, yy, global.charname); return string_width(global.charname);
 * ossafe_fill_rectangle: as above (the corners in order, draw_rectangle; os_type is 0 here).
 * Left to the VM, decided before anything is written or drawn: the target menu; language "ja" or not a string; a
 * name that is not a string of ASCII; flag[271] (KR); flag[509] not 0 and a negative hp (hpwrite then becomes a
 * literal of the game's code); a variable missing or of another type; texts too long for the buffers.
 * draw_rectangle is prim_rect, draw_text draw_text_raw, string_width text_width, as the builtins call them; string()
 * is rv_tostr. */
#define D_1_2 1.2
#define H_BINFOWRITE 0xB0B95EE7u
#define H_DRAWNAMECURS 0xF8DA50FFu
static int s_turntimer = -1, s_bmenuno = -1, s_myfight = -1, s_mnfight = -1, s_hp = -1, s_maxhp = -1, s_lv = -1, s_charname = -1;
static int k_drawrect = -1, k_drawbinfo = -1, k_hpwrite = -1, o_rborder = -1, bv_bgcolor = -1;
static void bc_osrect(double x1, double y1, double x2, double y2) {
    double q;
    if (cmp3(x1, x2) > 0) { q = x1; x1 = x2; x2 = q; }
    if (cmp3(y1, y2) > 0) { q = y1; y1 = y2; y2 = q; }
    prim_rect(x1, y1, x2, y2, g_draw_color, g_draw_alpha, 0);
}
static int nat_bc_draw(Instance *in) {
    RValue *tt = &g_globals[s_turntimer], *bm = &g_globals[s_bmenuno], *mf = &g_globals[s_myfight], *mn = &g_globals[s_mnfight];
    RValue *lang = &g_globals[s_lang], *vdr, *vdb, *vhp = NULL, bg, dv;
    const RValue *nm = &g_globals[s_charname];
    Instance *u = NULL, *r = NULL, *d = NULL;
    GMStr *hw = NULL, *ns = NULL;
    char t1[64], t2[40];
    double a1[1], mhp = 0, hp = 0;
    int ex, binfo, isr;
    if (!in || tt->type != VT_REAL || bm->type != VT_REAL || mf->type != VT_REAL || mn->type != VT_REAL) return 0;
    if (lang->type != VT_STR || !strcmp(lang->s->s, "ja")) return 0;
    if (!(vdr = ivar(in, k_drawrect)) || !(vdb = ivar(in, k_drawbinfo)) || vdr->type != VT_REAL || vdb->type != VT_REAL) return 0;
    if (cmp3k(bm->r, 1) == 0 && cmp3k(mf->r, 0) == 0 && cmp3k(mn->r, 0) == 0) return 0;
    a1[0] = o_uborder;
    ex = cmp3(call_bi(f_instex, 1, a1), 0.5) > 0;
    if (ex && cmp3k(vdr->r, 1) == 0 &&
        (!(u = inst_resolve_first(o_uborder)) || !(r = inst_resolve_first(o_rborder)) || !(d = inst_resolve_first(o_dborder))))
        return 0;
    bvar_get(in, bv_bgcolor, -1, &bg);
    if (bg.type != VT_REAL) return 0;
    binfo = cmp3(bg.r, 16777215.0) != 0 && cmp3k(vdb->r, 1) == 0;
    if (binfo) {
        const RValue *ghp = &g_globals[s_hp], *gmx = &g_globals[s_maxhp], *glv = &g_globals[s_lv];
        GMStr *sh, *sm, *sl;
        double f;
        int ok, k;
        f = gflag_read(271, &isr);
        if (!isr || cmp3k(f, 0) != 0) return 0;
        f = gflag_read(509, &isr);
        if (!isr || cmp3k(f, 0) != 0) return 0;
        if (ghp->type != VT_REAL || gmx->type != VT_REAL || glv->type != VT_REAL || cmp3k(ghp->r, 0) < 0) return 0;
        if (!(vhp = ivar(in, k_hpwrite))) return 0;
        /* (the name as draw_text, string_width and string_char_at take it: a string, or a number's text - a game
         * warped to by a test has no name yet) */
        if (nm->type != VT_STR && nm->type != VT_REAL) return 0;
        ns = rv_tostr(nm);
        for (k = 0; k < ns->len; k++) if ((unsigned char)ns->s[k] >= 128) { str_unref(ns); return 0; }
        hp = ghp->r; mhp = gmx->r;
        sh = rv_tostr(ghp);
        if (cmp3k(hp, 10) < 0) {
            hw = str_alloc(1 + sh->len);
            hw->s[0] = '0';
            memcpy(hw->s + 1, sh->s, (size_t)sh->len);
            str_unref(sh);
        } else hw = sh;
        sm = rv_tostr(gmx);
        sl = rv_tostr(glv);
        ok = hw->len + 3 + sm->len < (int)sizeof t1 && 6 + sl->len < (int)sizeof t2;
        if (ok) {
            memcpy(t1, hw->s, (size_t)hw->len); memcpy(t1 + hw->len, " / ", 3);
            memcpy(t1 + hw->len + 3, sm->s, (size_t)sm->len); t1[hw->len + 3 + sm->len] = 0;
            memcpy(t2, "   LV ", 6); memcpy(t2 + 6, sl->s, (size_t)sl->len); t2[6 + sl->len] = 0;
        }
        str_unref(sm); str_unref(sl);
        if (!ok) { str_unref(hw); str_unref(ns); return 0; }
    }
    /* ---- from here on as the script */
    if (cmp3k(tt->r, 0) > 0) {
        dv = rv_real(-1000);
        bvar_set(in, bv_depth, -1, &dv);
        g_draw_color = 255;
        set_real(tt, addk(tt->r, -1));
    }
    if (ex) {
        dv = rv_real(5);
        bvar_set(in, bv_depth, -1, &dv);
        g_draw_color = 0;
        if (cmp3k(vdr->r, 1) == 0) bc_osrect(addk(u->x, 5), addk(u->y, 5), r->x, d->y);
    }
    if (binfo) {
        double nw;
        g_draw_color = 16777215;
        g_draw_font = 7;
        draw_text_raw(30, 400, ns->s, 1, 1, 0, g_draw_color, g_draw_alpha);
        nw = text_width(ns->s);
        str_unref(ns);
        g_draw_font = 7;
        draw_text_raw(30 + nw, 400, t2, 1, 1, 0, g_draw_color, g_draw_alpha);
        g_draw_color = 255;
        bc_osrect(275, 400, 275 + mhp * D_1_2, 420);
        g_draw_color = 65535;
        bc_osrect(275, 400, 275 + hp * D_1_2, 420);
        g_draw_color = 16777215;
        g_draw_font = 7;
        if (vhp->type == VT_STR || vhp->type == VT_ARR) rv_release(vhp);
        vhp->r = 0;
        vhp->s = hw;
        vhp->type = VT_STR;
        draw_text_raw(290 + mhp * D_1_2, 400, t1, 1, 1, 0, g_draw_color, g_draw_alpha);
    }
    return 1;
}

/* ------------------------------------------------------------ the fight's four buttons and the HP label
 * obj_fightbt / obj_talkbt / obj_itembt / obj_sparebt Step_0 (K = 0, 1, 2, 3):
 *   image_index = 0;
 *   if (global.bmenucoord[0] == K) {
 *       if (global.myfight == 0 && global.mnfight == 0) image_index = 1;
 *       if (global.bmenuno == 0) { obj_heart.x = x + 8; obj_heart.y = y + 14; }     (744: every instance of obj_heart)
 *   }
 *   talkbt only: if (spec == 1) { spec_x += 1; image_blend = make_color_hsv(spec_x * 12, 160, 255); }  (left to the VM)
 * obj_hpname Step_0:  if (instance_exists(155)) depth = obj_battlecontroller.depth;         (155 = obj_battlecontroller) */
static int s_bmenucoord = -1, o_heart3 = -1, o_bc = -1, k_spec = -1;
static int nat_bt_step(Instance *in, int k) {
    const RValue *c = &g_globals[s_bmenucoord], *e, *mf = &g_globals[s_myfight], *mn = &g_globals[s_mnfight], *bm = &g_globals[s_bmenuno];
    RValue v;
    if (!in || c->type != VT_ARR || !(e = arr_get(c->a, 0, 0)) || e->type != VT_REAL || mf->type != VT_REAL ||
        mn->type != VT_REAL || bm->type != VT_REAL)
        return 0;
    if (k == 1) {
        const RValue *sp = ivar(in, k_spec);
        if (!sp || sp->type != VT_REAL || cmp3k(sp->r, 1) == 0) return 0;
    }
    v = rv_real(0);
    bvar_set(in, bv_imgi, -1, &v);
    if (cmp3k(e->r, k) == 0) {
        if (cmp3k(mf->r, 0) == 0 && cmp3k(mn->r, 0) == 0) { v = rv_real(1); bvar_set(in, bv_imgi, -1, &v); }
        if (cmp3k(bm->r, 0) == 0) {
            Instance **list;
            int n, i;
            v = rv_real(addk(in->x, 8));
            n = inst_collect(o_heart3, &list);
            for (i = 0; i < n; i++) bvar_set(list[i], bv_x, -1, &v);
            inst_free_list(list);
            v = rv_real(addk(in->y, 14));
            n = inst_collect(o_heart3, &list);
            for (i = 0; i < n; i++) bvar_set(list[i], bv_y, -1, &v);
            inst_free_list(list);
        }
    }
    return 1;
}
static int nat_fightbt_step(Instance *in) { return nat_bt_step(in, 0); }
static int nat_talkbt_step(Instance *in) { return nat_bt_step(in, 1); }
static int nat_itembt_step(Instance *in) { return nat_bt_step(in, 2); }
static int nat_sparebt_step(Instance *in) { return nat_bt_step(in, 3); }
static int nat_hpname_step(Instance *in) {
    Instance *b;
    RValue v;
    double a1[1];
    if (!in) return 0;
    a1[0] = o_bc;
    if (cmp3(call_bi(f_instex, 1, a1), 0.5) > 0) {
        if (!(b = inst_resolve_first(o_bc))) return 0;
        v = rv_real(0);
        bvar_get(b, bv_depth, -1, &v);
        if (v.type != VT_REAL) return 0;
        bvar_set(in, bv_depth, -1, &v);
    }
    return 1;
}


static int event_code(const char *obj, int slot) {
    int o = find_object(obj);
    Handler *h;
    if (o < 0) return -1;
    h = obj_handler(o, slot);
    if (!h || h->n != 1 || h->obj != o) return -1;
    return h->code;
}
unsigned long natives3_count(int k) { return k >= 0 && k < 22 ? st_n3[k] : 0; }
/* nat_npc_step for every code entry that is the byte code of obj_townnpc_bunboy's Begin Step (when that one has the hash
 * it was made from and both scripts are translated): its 17 bytes end with the exit, so the same bytes are the same
 * event.  Each event's code is looked at when it first runs (vm.c vm_run_event: its page is there then), not here:
 * reading ~150 pages at the start would cost a 386's disk seconds */
static uint8_t npc_tmpl[17];
static uint8_t *code_seen;               /* a bit per code entry: looked at */
int g_native_scan;                       /* vm.c: call native_first_run for code entries not looked at yet */
void native_first_run(int ci) {
    const CodeEnt *c;
    CodePage *pg;
    if ((unsigned)ci >= (unsigned)G.ncode || (code_seen[ci >> 3] & (1u << (ci & 7)))) return;
    code_seen[ci >> 3] |= (uint8_t)(1u << (ci & 7));
    if (g_native[ci]) return;
    c = &G.code[ci];
    pg = code_page(c->page);
    if (c->off + 17 > ((const uint32_t *)(pg + 1))[0] || memcmp(pg->code + c->off, npc_tmpl, 17)) return;
    g_native[ci] = nat_npc_step;
}
int native_seen(int ci) { return (code_seen[ci >> 3] >> (ci & 7)) & 1; }
static void npc_step_init(void) {
    int t = find_object("obj_townnpc_bunboy"), s_depth = -1, s_anim = -1, s;
    Handler *h;
    const CodeEnt *ce;
    const uint8_t *tb;
    if (t < 0 || !(h = obj_handler(t, EV_STEP_BEGIN)) || h->n != 1 || h->obj != t || code_hash(h->code) != 0xF4D5CD0Cu) return;
    for (s = 0; s < G.nscripts; s++) {
        if (!G.script_names[s]) continue;
        if (!strcmp(G.script_names[s]->s, "scr_depth")) s_depth = s;
        if (!strcmp(G.script_names[s]->s, "scr_npc_anim")) s_anim = s;
    }
    /* (the byte code calls code entries 116 and 111: those scripts' codes, done by their translations) */
    if (s_depth < 0 || s_anim < 0 || G.script_code[s_depth] != 116 || G.script_code[s_anim] != 111 || !g_native ||
        116 >= G.ncode || g_native[116] != nat_scr_depth || g_native[111] != nat_scr_npc_anim)
        return;
    ce = &G.code[h->code];
    tb = code_page(ce->page)->code + ce->off;
    if (tb[16] != OP_EXIT) return;
    memcpy(npc_tmpl, tb, 17);
    code_seen = (uint8_t *)xcalloc((size_t)(G.ncode + 7) / 8, 1);
    g_native[h->code] = nat_npc_step;
    g_native_scan = 1;
}
/* ---- -lite scenery natives (only active when g_lite != 0; off leaves everything to the VM) */
static BuiltinFn f_setalpha, f_rect, f_ds_find;
static int s_tden = -1, s_cprs = -1;
static int k_naming = -1, k_nsq = -1, k_nsr = -1, k_rows = -1, k_cols = -1;
static int k_xmap = -1, k_ymap = -1, k_charmap = -1, k_srow = -1, k_scol = -1;
static int k_menuy = -1, k_mx0 = -1, k_mx1 = -1, k_mx2 = -1;
static int k_bksf = -1, k_chname = -1, k_namex = -1, k_namey = -1, k_titley = -1;
static int ci_drawtext_centered = -1;
static GMStr *ns_keys[4];
static int ns_lookup_str(int idx, RValue *out) {
    RValue a2[2];
    a2[0] = g_globals[s_tden];
    a2[1].s = ns_keys[idx]; a2[1].type = VT_STR; a2[1].pad = 0;
    *out = rv_real(0);
    f_ds_find(out, 2, a2);
    if (out->type == VT_UNDEF) { out->s = g_empty_str; out->type = VT_STR; return 1; }
    if (out->type != VT_STR || (out->s->len >= 4 && memchr(out->s->s, '[', (size_t)out->s->len))) {
        rv_release(out);
        return 0;
    }
    return 1;
}
static int arr3_real(const RValue *a) {
    return a && a->type == VT_ARR && a->a->nrows >= 1 && a->a->rows[0].len >= 3 &&
           a->a->rows[0].v[0].type == VT_REAL && a->a->rows[0].v[1].type == VT_REAL && a->a->rows[0].v[2].type == VT_REAL;
}
static int nat_scr_namingscreen(Instance *in) {
    RValue *vnam, *vq, *vr, *vrows, *vcols, *vxmap, *vymap, *vcm, *vsr, *vsc;
    RValue *vmy, *vmx0, *vmx1, *vmx2, *vbks, *vcn, *vnx, *vny, *vty, *lang;
    RValue txt[4], args3[3];
    int nrows, ncols, srow, scol, i, j;
    const RValue *xv, *yv;
    if (!g_lite || !in || ci_drawtext_centered < 0 || s_tden < 0 || s_lang < 0 || s_cprs < 0 || !f_ds_find) return 0;
    if (!(vnam = ivar(in, k_naming)) || vnam->type != VT_REAL ||
        DBL_LO(&vnam->r) || DBL_HI(&vnam->r) != 0x3FF00000u) return 0;
    lang = &g_globals[s_lang];
    if (lang->type != VT_STR || !strcmp(lang->s->s, "ja")) return 0;
    if (key_pressed(37) || key_pressed(38) || key_pressed(39) || key_pressed(40)) return 0;
    if (!arr3_real(&g_globals[s_cprs])) return 0;
    {
        const RValue *cp = g_globals[s_cprs].a->rows[0].v;
        if (cp[0].r > 0.5 || cp[1].r > 0.5) return 0;
    }
    if (!(vq = ivar(in, k_nsq)) || vq->type != VT_REAL) return 0;
    if (!(vr = ivar(in, k_nsr)) || vr->type != VT_REAL) return 0;
    if (!(vrows = ivar(in, k_rows)) || vrows->type != VT_REAL || !dbl_get_int(&vrows->r, &nrows) || nrows < 1 || nrows > 16) return 0;
    if (!(vcols = ivar(in, k_cols)) || vcols->type != VT_REAL || !dbl_get_int(&vcols->r, &ncols) || ncols < 1 || ncols > 16) return 0;
    if (!(vsr = ivar(in, k_srow)) || vsr->type != VT_REAL || !dbl_get_int(&vsr->r, &srow)) return 0;
    if (!(vsc = ivar(in, k_scol)) || vsc->type != VT_REAL || !dbl_get_int(&vsc->r, &scol)) return 0;
    if (!(vxmap = ivar(in, k_xmap)) || vxmap->type != VT_ARR || vxmap->a->nrows < 1 || vxmap->a->rows[0].len < ncols) return 0;
    if (!(vymap = ivar(in, k_ymap)) || vymap->type != VT_ARR || vymap->a->nrows < 1 || vymap->a->rows[0].len < nrows) return 0;
    if (!(vcm = ivar(in, k_charmap)) || vcm->type != VT_ARR || vcm->a->nrows < nrows) return 0;
    xv = vxmap->a->rows[0].v; yv = vymap->a->rows[0].v;
    for (j = 0; j < ncols; j++) if (xv[j].type != VT_REAL) return 0;
    for (i = 0; i < nrows; i++) {
        if (yv[i].type != VT_REAL || vcm->a->rows[i].len < ncols) return 0;
        for (j = 0; j < ncols; j++) if (vcm->a->rows[i].v[j].type != VT_STR) return 0;
    }
    if (srow >= 0 && scol >= 0) {
        if (srow >= nrows || scol >= ncols || vcm->a->rows[srow].v[scol].s->len <= 0) return 0;
    }
    if (!(vmy = ivar(in, k_menuy)) || vmy->type != VT_REAL) return 0;
    if (!(vmx0 = ivar(in, k_mx0)) || vmx0->type != VT_REAL) return 0;
    if (!(vmx1 = ivar(in, k_mx1)) || vmx1->type != VT_REAL) return 0;
    if (!(vmx2 = ivar(in, k_mx2)) || vmx2->type != VT_REAL) return 0;
    if (!(vbks = ivar(in, k_bksf)) || vbks->type != VT_REAL) return 0;
    if (!(vcn = ivar(in, k_chname)) || vcn->type != VT_STR) return 0;
    if (!(vnx = ivar(in, k_namex)) || vnx->type != VT_REAL) return 0;
    if (!(vny = ivar(in, k_namey)) || vny->type != VT_REAL) return 0;
    if (!(vty = ivar(in, k_titley)) || vty->type != VT_REAL) return 0;
    if (!ns_keys[0]) {
        ns_keys[0] = str_newz("name_entry_quit");
        ns_keys[1] = str_newz("name_entry_backspace");
        ns_keys[2] = str_newz("name_entry_done");
        ns_keys[3] = str_newz("name_entry_title");
    }
    for (i = 0; i < 4; i++) {
        if (!ns_lookup_str(i, &txt[i])) {
            while (--i >= 0) rv_release(&txt[i]);
            return 0;
        }
    }
    g_draw_color = 0xFFFFFFu;
    g_draw_font = 2;
    vq->r = 0;
    vr->r = 0.5;
    for (i = 0; i < nrows; i++) {
        double yy = yv[i].r;
        const RValue *crow = vcm->a->rows[i].v;
        for (j = 0; j < ncols; j++) {
            g_draw_color = (srow == i && scol == j) ? 0x00FFFFu : 0xFFFFFFu;
            gm_random_skip();
            gm_random_skip();
            if (!g_null_render) draw_text_raw(xv[j].r, yy, crow[j].s->s, 1, 1, 0, g_draw_color, g_draw_alpha);
        }
    }
    g_draw_color = (srow == -1 && scol == 0) ? 0x00FFFFu : 0xFFFFFFu;
    if (!g_null_render) draw_text_raw(vmx0->r, vmy->r, txt[0].s->s, 1, 1, 0, g_draw_color, g_draw_alpha);
    g_draw_color = (srow == -1 && scol == 1) ? 0x00FFFFu : 0xFFFFFFu;
    if (!g_null_render) draw_text_raw(vmx1->r, vmy->r, txt[1].s->s, 1, 1, 0, g_draw_color, g_draw_alpha);
    g_draw_color = (srow == -1 && scol == 2) ? 0x00FFFFu : 0xFFFFFFu;
    if (!g_null_render) draw_text_raw(vmx2->r, vmy->r, txt[2].s->s, 1, 1, 0, g_draw_color, g_draw_alpha);
    vbks->r = 0;
    g_draw_color = 0xFFFFFFu;
    if (!g_null_render) draw_text_raw(vnx->r, vny->r, vcn->s->s, 1, 1, 0, g_draw_color, g_draw_alpha);
    args3[0] = rv_real(160.0);
    args3[1] = rv_real(vty->r);
    args3[2] = txt[3];
    vm_run(ci_drawtext_centered, in, g_other, 3, args3, NULL);
    for (i = 0; i < 4; i++) rv_release(&txt[i]);
    return 1;
}
/* obj_hotlandrock_bg Draw (only in -lite): steady 0.3 shade instead of pulsing sin(siner / 15) * 0.1 */
static int nat_rockbg_draw(Instance *in) {
    RValue *vs = ivar(in, k_wsiner), *vmax = ivar(in, k_lmax), *vi = ivar(in, k_li), t;
    double rw, rh, maximum, i, v[5];
    if (!g_lite || !vs || !vmax || !vi || vs->type != VT_REAL || !f_setalpha || !f_rect || !f_setcolor) return 0;
    bvar_get(in, bv_rw, -1, &t);
    if (t.type != VT_REAL) return 0;
    rw = t.r;
    bvar_get(in, bv_rh, -1, &t);
    if (t.type != VT_REAL) return 0;
    rh = t.r;
    vs->r = addk(vs->r, 1);
    v[0] = 0;
    call_bi(f_setcolor, 1, v);
    maximum = rh / 40;
    set_real(vmax, maximum);
    v[0] = 0.3;
    call_bi(f_setalpha, 1, v);
    v[0] = -10; v[1] = -10; v[2] = rw + 10; v[3] = rh + 10; v[4] = 0;
    call_bi(f_rect, 5, v);
    for (i = 0; cmp3(i, maximum) < 0; i = i + 1) {
        v[0] = i / maximum;
        call_bi(f_setalpha, 1, v);
        v[0] = -10; v[1] = i * 40; v[2] = rw + 10; v[3] = i * 40 + 40; v[4] = 0;
        call_bi(f_rect, 5, v);
    }
    set_real(vi, i);
    v[0] = 1;
    call_bi(f_setalpha, 1, v);
    return 1;
}
/* obj_true_lavawaver Draw (only in -lite): wave steps once a second, heat shade steady 0.5 */
static int k_lw_coff = -1, k_lw_boff = -1, k_lw_a = -1, bv_sprw = -1, lw_scripts_ok;
void lwave_draw(int spr, double sub, double x, double y, double w, double a, double b, double c, double alpha) {
    int i, g, f, cull = 0, yi = 0, wi = 0, l0 = 0, t0 = 0, l1 = 0, t1 = 0;
    if (g_null_render) return;
    {
        int xo, yo;
        static const double one = 1.0;
        if (UT_FIXED_PATHS && dbl_same(&g_xs, &one) && dbl_same(&g_ys, &one) && dbl_get_int(&g_xo, &xo) && dbl_get_int(&g_yo, &yo) &&
            dbl_get_int(&y, &yi) && dbl_get_int(&w, &wi) && yi > -1000000 && yi < 1000000 && wi >= 0) {
            l0 = -4 - xo; t0 = -4 - yo; l1 = T.w + 4 - xo; t1 = T.h + 4 - yo;
            if (gc_on) {
                if (gc_x0 - 4 - xo > l0) l0 = gc_x0 - 4 - xo;
                if (gc_y0 - 4 - yo > t0) t0 = gc_y0 - 4 - yo;
                if (gc_x1 + 4 - xo < l1) l1 = gc_x1 + 4 - xo;
                if (gc_y1 + 4 - yo < t1) t1 = gc_y1 + 4 - yo;
            }
            cull = 1;
        }
    }
    {
        static const double one = 1.0;
        const Sprite *sp = spr >= 0 && spr < G.nspr ? &G.spr[spr] : NULL;
        int xo, yo, fi, gid, done_all = 0;
        if (g_lite && cull && sp && wi == sp->w && sp->nframes > 0 && dbl_same(&alpha, &one) && dbl_floor_int(&sub, &fi) && fi >= 0 &&
            dbl_get_int(&g_xo, &xo) && dbl_get_int(&g_yo, &yo) && (gid = sp->frames[fi % sp->nframes]) >= 0) {
            int s_on = gc_on, s_x0 = gc_x0, s_y0 = gc_y0, s_x1 = gc_x1, s_y1 = gc_y1;
            int by0 = s_on ? s_y0 : 0, by1 = s_on ? s_y1 : T.h;
            double aa = a;
            if (by0 < 0) by0 = 0;
            if (by1 > T.h) by1 = T.h;
            if (!s_on) { gc_x0 = 0; gc_x1 = T.w; }
            gc_on = 1;
            done_all = 1;
            for (i = 0; i < 40 && done_all; i += 2) {
                double xx, xr;
                int xi;
                aa = addk(aa, 1);
                xx = x + gm_trig(0, aa / b) * c;
                xr = xx + 0.5;
                if (!dbl_floor_int(&xr, &xi)) { done_all = 0; break; }
                for (f = 0; f < 8; f++) {
                    int ty = yi + i + 40 * f + yo;
                    if (ty + 2 <= by0 || ty >= by1) continue;
                    gc_y0 = ty > by0 ? ty : by0;
                    gc_y1 = ty + 2 < by1 ? ty + 2 : by1;
                    if (!blit_srow(spr, gid, xi + xo, 100, 0, 4, ty - i, 256)) { done_all = 0; break; }
                }
            }
            gc_on = s_on; gc_x0 = s_x0; gc_y0 = s_y0; gc_x1 = s_x1; gc_y1 = s_y1;
            if (done_all) return;
        }
    }
    for (i = 0; i < 40; i += 2) {
        double xx;
        a = addk(a, 1);
        xx = x + gm_trig(0, a / b) * c;
        for (g = 0; g < 4; g++) {
            int xf = 0, xok = cull && dbl_floor_int(&xx, &xf);
            if (!(xok && (xf + 1 + wi < l0 || xf > l1))) {
                for (f = 0; f < 8; f++) {
                    int Y = yi + i + 40 * f;
                    if (cull) {
                        if (Y + 2 < t0 || Y > t1) continue;
                        draw_sprite_general(spr, sub, 0, int_dbl(i), w, 2, xx, int_dbl(Y), 0, int_dbl(i), 1, 1, 0, 0xFFFFFF, alpha);
                    } else {
                        double yy = y + i;
                        int q;
                        for (q = 0; q < f; q++) yy = yy + 40;
                        draw_sprite_general(spr, sub, 0, (double)i, w, 2, xx, yy, 0, (double)i, 1, 1, 0, 0xFFFFFF, alpha);
                    }
                }
            }
            xx = xx + 100;
        }
    }
}
static int nat_lavawaver_draw(Instance *in) {
    RValue *vs, *vc, *vb, *va, t;
    double a, a_draw, b, c, w, sub, x1, y1, x2, y2;
    int spr, k;
    if (!g_lite || !in || !lw_scripts_ok || !(vs = ivar(in, k_lw_siner)) || !(vc = ivar(in, k_lw_coff)) || !(vb = ivar(in, k_lw_boff)) ||
        !(va = ivar(in, k_lw_a)) || vs->type != VT_REAL || vc->type != VT_REAL || vb->type != VT_REAL || va->type != VT_REAL)
        return 0;
    b = vb->r; c = vc->r;
    if (!(DBL_LO(&b) | (DBL_HI(&b) << 1))) return 0;
    vs->r = addk(vs->r, 1);
    a = addk(va->r, 3);
    a_draw = a;
    {
        int ai, back = 23 * (int)(g_frame % 30u);
        if (dbl_get_int(&a, &ai) && ai - back > -2000000) a_draw = addk(a, -back);
    }
    spr = in->sprite_index;
    sub = in->image_index;
    bvar_get(in, bv_sprw, -1, &t);
    w = t.type == VT_REAL ? t.r : 0;
    if (dr_rec && T.pix == g_screen.pix && !g_null_render && spr >= 0 && spr < G.nspr)
        dr_op_lwave(spr, sub, in->x, in->y, w, a_draw, b, c, g_draw_alpha);
    else if (!g_null_render) lwave_draw(spr, sub, in->x, in->y, w, a_draw, b, c, g_draw_alpha);
    for (k = 0; k < 20; k++) a = addk(a, 1);
    va->r = a;
    g_draw_alpha = 0.5;
    g_draw_color = 0;
    x1 = addk(R.view[0].x, -10); y1 = addk(R.view[0].y, -10);
    x2 = addk(R.view[0].x, 330); y2 = addk(R.view[0].y, 250);
    prim_rect(x1, y1, x2, y2, g_draw_color, g_draw_alpha, 0);
    g_draw_alpha = 1;
    return 1;
}
/* obj_true_antiwaver Draw (only in -lite): bands at steady middle strength 0.5 */
static int nat_antiwaver_draw(Instance *in) {
    RValue *vs, *vi;
    double x1, x2, y16, y20;
    int i;
    if (!g_lite || !in || !lw_scripts_ok || !(vs = ivar(in, k_lw_siner)) || !(vi = ivar(in, k_li)) || vs->type != VT_REAL) return 0;
    vs->r = addk(vs->r, 1);
    {
        static const double one = 1.0;
        int xo, yo, xi, yi, wi;
        if (UT_FIXED_PATHS && dbl_same(&g_xs, &one) && dbl_same(&g_ys, &one) && dbl_get_int(&g_xo, &xo) && dbl_get_int(&g_yo, &yo) &&
            dbl_get_int(&in->x, &xi) && dbl_get_int(&in->y, &yi) && dbl_get_int(&in->image_xscale, &wi) && wi >= 0 && wi < 10000 &&
            (xi + 20 * wi + xo < -4 || xi + xo > T.w + 4 || yi + 20 + yo < -4 || yi - 19 + yo > T.h + 4)) {
            g_draw_color = 0;
            g_draw_alpha = 1;
            set_real(vi, 8);
            return 1;
        }
    }
    x1 = in->x;
    x2 = in->x + 20 * in->image_xscale;
    y16 = addk(in->y, 16);
    y20 = addk(in->y, 20);
    for (i = 0; i < 8; i++) {
        static const double eighth[8] = {1.0, 0.875, 0.75, 0.625, 0.5, 0.375, 0.25, 0.125};
        double a = x1, b = x2, t = addk(y16, -5 * i), u = addk(y20, -5 * i), q;
        g_draw_alpha = 0.5 * eighth[i];
        g_draw_color = 0;
        if (cmp3(a, b) > 0) { q = a; a = b; b = q; }
        if (cmp3(t, u) > 0) { q = t; t = u; u = q; }
        prim_rect(a, t, b, u, g_draw_color, g_draw_alpha, 0);
        g_draw_alpha = 1;
    }
    set_real(vi, 8);
    return 1;
}
/* obj_hotland_bottomedge Draw (only in -lite): frame steps once a second */
static int nat_bottomedge_draw(Instance *in) {
    RValue *vs, *vi;
    double sub, xs, x, y;
    int i, si, rec, i0 = 0, n = 0;
    if (!g_lite || !in || !(vs = ivar(in, k_lw_siner)) || !(vi = ivar(in, k_li)) || vs->type != VT_REAL) return 0;
    if (!dbl_get_int(&vs->r, &si) || si < 0 || si > 1000000) return 0;
    si++;
    vs->r = int_dbl(si);
    sub = int_dbl(15 * (si / 30));
    xs = in->image_xscale; x = in->x; y = in->y;
    rec = dr_rec && T.pix == g_screen.pix && !g_null_render;
    if (cmp3k(xs, 0) >= 0) {
        double last = addk(xs, -1);
        for (i = 0; cmp3(int_dbl(i), xs) < 0 && i < 100000; i++) {
            int spr = i == 0 ? 980 : cmp3(int_dbl(i), last) == 0 ? 983 : 979;
            if (spr == 979 && rec) { if (!n) i0 = i; n++; continue; }
            if (n) { dr_op_srow(979, sub, x, i0, n, 20, y, 0xFFFFFF, g_draw_alpha); n = 0; }
            if (!g_null_render) draw_sprite_ext(spr, sub, i ? addk(x, i * 20) : x, y, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
        }
        if (n) dr_op_srow(979, sub, x, i0, n, 20, y, 0xFFFFFF, g_draw_alpha);
        g_draw_color = 0;
        if (R.index == 171 && !g_null_render) draw_sprite_ext(978, 0, x, addk(y, 19), 20 * xs, 1, 0, 16777215, 1);
    } else {
        double lim = -xs;
        if (!g_null_render) draw_sprite_ext(983, sub, addk(x, -20), y, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
        for (i = 1; cmp3(int_dbl(i), lim) < 0 && i < 100000; i++)
            if (!g_null_render) draw_sprite_ext(979, sub, addk(addk(x, -i * 20), -20), y, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
    }
    set_real(vi, int_dbl(i));
    return 1;
}
/* obj_fogmaker Draw (only in -lite): the fog before the Papyrus fight (room_fogroom).  The game's code draws 3 x 13
 * pieces of spr_tundrafog (80 x 80, from x = fog_r of the 160-wide sprite) at alpha fog_alpha = the player's x / 440 -
 * a new strength every frame of a walk - and slides the texture a pixel every 4 frames: on a 386DX-40 without a 387
 * ~215 ms a frame (the blend, and a screen update of every pixel).  Here the state is what the byte code leaves
 * (dr, fog_r, fog_alpha, i, j), but the fog shown has its strength in steps of 1/8 and keeps its texture where it was
 * until the step changes - static textures switched as you walk along (the user's request); with the 386 quality
 * dithered and fixed to the room (gfx.c), a walk sends little more than the scroll to the screen. */
static int k_fdr = -1, k_fogr = -1, k_fogal = -1, k_fogs = -1, s_plot = -1;
static double fog_shown_r;
static int fog_step = -1;
static uint32_t fog_inst;
static int nat_fogmaker_draw(Instance *in) {
    RValue *vdr, *vr, *va, *vs, *vi, *vj;
    const RValue *pl;
    Instance *mc = NULL;
    int step, i, j;
    if (!g_lite || !in) return 0;
    if (!(vdr = ivar(in, k_fdr)) || !(vr = ivar(in, k_fogr)) || !(va = ivar(in, k_fogal)) || !(vs = ivar(in, k_fogs)) ||
        !(vi = ivar(in, k_wi)) || !(vj = ivar(in, k_wj)))
        return 0;
    if (vdr->type != VT_REAL || vr->type != VT_REAL || va->type != VT_REAL || vs->type != VT_REAL) return 0;
    pl = &g_globals[s_plot];
    if (pl->type != VT_REAL) return 0;
    if (cmp3k(vs->r, 0) == 0 && !(mc = inst_resolve_first(o_mainchara))) return 0;   /* (no player: the byte code's case) */
    /* dr += 1; if (dr > 3) { fog_r += 1; dr = 0; } */
    set_real(vdr, vdr->r + 1);
    if (cmp3k(vdr->r, 3) > 0) { set_real(vr, vr->r + 1); set_real(vdr, 0); }
    /* if (s == 0) fog_alpha = obj_mainchara.x / 440;  if (fog_alpha > 1 && s == 0 && global.plot > 99) fog_alpha = 1 + (1 - fog_alpha) */
    if (cmp3k(vs->r, 0) == 0) set_real(va, mc->x / 440.0);
    if (cmp3k(va->r, 1) > 0 && cmp3k(vs->r, 0) == 0 && cmp3k(pl->r, 99) > 0) set_real(va, 1.0 + (1.0 - va->r));
    /* the strength shown: eighths; the texture held while it stays */
    if (!(va->r > 0)) step = 0;
    else if (va->r >= 1) step = 8;
    else if (!dfloor_i(va->r * 8 + 0.5, &step)) step = 0;     /* (the nearest eighth) */
    if (step < 0) step = 0;
    if (step > 8) step = 8;
    if (fog_inst != in->id || fog_step != step) { fog_inst = in->id; fog_step = step; fog_shown_r = vr->r; }
    if (step > 0 && !g_null_render) {
        double al = step == 8 ? 1.0 : int_dbl(step) * 0.125;
        int sab = g_alphablend;
        /* blended, not dithered (DITHER_ALPHA): the same fog moved by a scroll is then the same picture moved, and only
         * the strip the scroll uncovers is drawn again (dithered, each scroll by other than 4 pixels redrew all) */
        if (sab) g_alphablend = sab | 2;
        for (j = 0; j < 3; j++)
            for (i = 0; i < 13; i++)
                draw_sprite_general(2032, 0, fog_shown_r, 0, 80, 80, int_dbl(i * 80), int_dbl(j * 80), fog_shown_r, 0, 1, 1, 0,
                                    0xFFFFFF, al);
        g_alphablend = sab;
    }
    /* the loops leave i = 0, j = 3; then if (fog_r >= 80) fog_r -= 80 */
    set_real(vi, 0);
    set_real(vj, 3);
    if (cmp3k(vr->r, 80) >= 0) set_real(vr, vr->r - 80);
    return 1;
}
/* obj_hotland_rededge / obj_hotland_rededge_x Draw (only in -lite): steady alpha, fast null-render when held */
static int edge_draw(Instance *in, int wobble) {
    extern uint8_t *g_lite_alpha;
    RValue *vs, *vi;
    double ys, al = 1;
    int i, steady;
    if (!g_lite || !in || !(vs = ivar(in, k_lw_siner)) || !(vi = ivar(in, k_li)) || vs->type != VT_REAL) return 0;
    set_real(vs, addk(vs->r, 1));
    ys = in->image_yscale;
    steady = g_lite_alpha && (unsigned)in->obj < (unsigned)G.nobj && g_lite_alpha[in->obj];
    if (!g_null_render && !wobble && !steady) al = fabs(gm_trig(0, vs->r / 16));
    for (i = 0; cmp3(int_dbl(i), ys) < 0 && i < 100000; i++) {
        double x = in->x;
        if (g_null_render) continue;
        if (wobble) {
            if (!steady) al = fabs(gm_trig(0, int_dbl(i) / 2 - vs->r / 12));
            x = in->x + gm_trig(1, (vs->r + int_dbl(i) * 4) / 12) * 10;
        }
        draw_sprite_ext(i == 0 ? 982 : in->sprite_index, in->image_index, x, addk(in->y, i * 40), 1, 1, 0, 16777215, al);
    }
    set_real(vi, int_dbl(i));
    return 1;
}
static int nat_rededge_draw(Instance *in) { return edge_draw(in, 0); }
static int nat_rededge_x_draw(Instance *in) { return edge_draw(in, 1); }

static int fight_ready(NativeFn fn) {
    if (fn == nat_rockbg_draw) return k_wsiner >= 0 && k_lmax >= 0 && k_li >= 0 && bv_rw >= 0 && bv_rh >= 0 && f_setalpha && f_rect && f_setcolor;
    if (fn == nat_lavawaver_draw) return k_lw_siner >= 0 && k_lw_coff >= 0 && k_lw_boff >= 0 && k_lw_a >= 0 && bv_sprw >= 0;
    if (fn == nat_antiwaver_draw) return k_lw_siner >= 0 && k_li >= 0;
    if (fn == nat_bottomedge_draw) return k_lw_siner >= 0 && k_li >= 0 && 983 < G.nspr;
    if (fn == nat_fogmaker_draw)
        return k_fdr >= 0 && k_fogr >= 0 && k_fogal >= 0 && k_fogs >= 0 && k_wi >= 0 && k_wj >= 0 && s_plot >= 0 &&
               o_mainchara == 1576 && 2032 < G.nspr && G.spr[2032].name && !strcmp(G.spr[2032].name->s, "spr_tundrafog");
    if (fn == nat_rededge_draw || fn == nat_rededge_x_draw) return k_lw_siner >= 0 && k_li >= 0 && 982 < G.nspr;
    if (fn == nat_lborder_step2 || fn == nat_rborder_step2 || fn == nat_dborder_step)
        return s_idealborder >= 0 && o_uborder >= 0 && o_dborder >= 0 && k_instaborder >= 0 && k_size >= 0 && f_abs3 && f_round3 && f_ceil3;
    if (fn == nat_fightbt_step || fn == nat_talkbt_step || fn == nat_itembt_step || fn == nat_sparebt_step)
        return s_bmenucoord >= 0 && s_myfight >= 0 && s_mnfight >= 0 && s_bmenuno >= 0 && o_heart3 == 744 && bv_imgi >= 0 &&
               bv_x >= 0 && bv_y >= 0 && k_spec >= 0;
    if (fn == nat_hpname_step) return o_bc == 155 && bv_depth >= 0 && f_instex;
    if (fn == nat_bc_draw) {
        int ci = 170 < G.nscripts && G.script_names[170] && !strcmp(G.script_names[170]->s, "scr_binfowrite") ? G.script_code[170] : -1;
        int cn = -1, co = -1, s;
        const char *dbg = getenv("UT_NATIVE_HASH");
        for (s = 0; s < G.nscripts; s++) {
            if (G.script_names[s] && !strcmp(G.script_names[s]->s, "scr_draw_name_curs")) cn = G.script_code[s];
            if (G.script_names[s] && !strcmp(G.script_names[s]->s, "ossafe_fill_rectangle")) co = G.script_code[s];
        }
        if (dbg) fprintf(stderr, "[native3] script 170 %s: hash %08X; scr_draw_name_curs %08X\n",
                         170 < G.nscripts && G.script_names[170] ? G.script_names[170]->s : "-",
                         ci >= 0 && ci < G.ncode ? (unsigned)code_hash(ci) : 0u, cn >= 0 && cn < G.ncode ? (unsigned)code_hash(cn) : 0u);
        if (ci < 0 || ci >= G.ncode || cn < 0 || cn >= G.ncode || co < 0 || co >= G.ncode) return 0;
        if (!(dbg && atoi(dbg) == 2) && (code_hash(ci) != H_BINFOWRITE || code_hash(cn) != H_DRAWNAMECURS || code_hash(co) != 0x35C38ABBu)) return 0;
        return s_turntimer >= 0 && s_bmenuno >= 0 && s_myfight >= 0 && s_mnfight >= 0 && s_hp >= 0 && s_maxhp >= 0 && s_lv >= 0 &&
               s_charname >= 0 && s_flag >= 0 && s_lang >= 0 && k_drawrect >= 0 && k_drawbinfo >= 0 && k_hpwrite >= 0 &&
               o_uborder == 760 && o_rborder == 761 && o_dborder == 762 && bv_bgcolor >= 0 && bv_depth >= 0 && f_instex;
    }
    if (fn == nat_uborder_step)
        return s_idealborder >= 0 && k_instaborder >= 0 && k_instant >= 0 && k_size >= 0 && f_abs3 && f_round3;
    if (fn == nat_tangle_alarm || fn == nat_tangle_draw) {
        int s, co = -1;
        for (s = 0; s < G.nscripts; s++)
            if (G.script_names[s] && !strcmp(G.script_names[s]->s, "ossafe_fill_rectangle")) co = G.script_code[s];
        return co >= 0 && co < G.ncode && code_hash(co) == 0x35C38ABBu && k_tactive >= 0 && k_li >= 0 && k_w3 >= 0 &&
               k_th >= 0 && k_tx1 >= 0 && k_ty1 >= 0 && k_lw_siner >= 0 && bv_imgal >= 0 &&
               (fn != nat_tangle_alarm || (k_tx2 >= 0 && k_ty2 >= 0 && bv_alarm3 >= 0));
    }
    return 1;
}

void natives3_init(void) {
    static const struct { const char *obj; int slot; uint32_t hash; NativeFn fn; } tab[] = {
        {"obj_snowfloor", EV_DRAW, 0xE6F90CE7u, nat_snowfloor_draw},
        {"obj_waterfall_waterfall", EV_DRAW, 0x206A8ECCu, nat_waterfall_draw},
        {"obj_waterdivot_test", EV_STEP, 0xC61CC5D6u, nat_divot_step},
        {"obj_hotlandparalava", EV_DRAW, 0x968FA8E5u, nat_lava_draw},
        {"obj_lborder", EV_STEP_END, 0xBE144C5Bu, nat_lborder_step2},
        {"obj_rborder", EV_STEP_END, 0x62351B4Au, nat_rborder_step2},
        {"obj_uborder", EV_STEP, 0x4DA44138u, nat_uborder_step},
        {"obj_dborder", EV_STEP, 0xF9868016u, nat_dborder_step},
        {"obj_battlecontroller", EV_DRAW, 0x6C2801A4u, nat_bc_draw},
        {"obj_fightbt", EV_STEP, 0xDDDEE6BCu, nat_fightbt_step},
        {"obj_talkbt", EV_STEP, 0x45749297u, nat_talkbt_step},
        {"obj_itembt", EV_STEP, 0x7C3B595Cu, nat_itembt_step},
        {"obj_sparebt", EV_STEP, 0x3EC2D46Cu, nat_sparebt_step},
        {"obj_hpname", EV_STEP, 0x5072F087u, nat_hpname_step},
        {"obj_strangetangle", EV_DRAW, 0xD1F8128Fu, nat_tangle_draw},
        {"obj_strangetangle", EV_ALARM0, 0xE0ED1F42u, nat_tangle_alarm},
        {"obj_hotlandrock_bg", EV_DRAW, 0x70C6202Du, nat_rockbg_draw},
        {"obj_true_lavawaver", EV_DRAW, 0xF2727EBEu, nat_lavawaver_draw},
        {"obj_true_antiwaver", EV_DRAW, 0x9D9E718Bu, nat_antiwaver_draw},
        {"obj_hotland_bottomedge", EV_DRAW, 0x47DEB345u, nat_bottomedge_draw},
        {"obj_hotland_rededge", EV_DRAW, 0x63FBCC4Du, nat_rededge_draw},
        {"obj_hotland_rededge_x", EV_DRAW, 0x7ABC7B7Fu, nat_rededge_x_draw},
        {"obj_fogmaker", EV_DRAW, 0xD3EE17D6u, nat_fogmaker_draw},
        /* (6.23; new entries go at the end: some above are checked by their place, i == 0..3) */
        {"obj_readable", EV_STEP, 0x231B3BB1u, nat_readable_step},
        {"obj_readablesolid", EV_STEP, 0x231B3BB1u, nat_readable_step},
        {"obj_time", EV_STEP_END, 0x0ECE57D3u, nat_time_estep},
    };
    static const struct { const char *name; uint32_t hash; NativeFn fn; } stab[] = {
        {"scr_depth", 0xF5733189u, nat_scr_depth},
        {"scr_npc_anim", 0xE18628EEu, nat_scr_npc_anim},
        {"textdata_ja", 0xD6DA3E36u, nat_textdata_ja},
        {"scr_namingscreen", 0x9083B38Eu, nat_scr_namingscreen},
        {"draw_self_border", 0xA03D379Du, nat_draw_self_border},
    };
    int i;
    const char *dbg = getenv("UT_NATIVE_HASH");
    if (g_native_off) return;
    k_snowx = key_of("snowx"); k_snowy = key_of("snowy"); k_dodraw = key_of("dodraw"); k_moveme = key_of("moveme");
    k_xx = key_of("xx"); k_yy = key_of("yy"); k_moving = key_of("moving"); s_flag = game_var_slot("flag");
    o_mainchara = find_object("obj_mainchara");
    bv_room = bvar_lookup("room"); bv_bl = bvar_lookup("bbox_left"); bv_br = bvar_lookup("bbox_right");
    bv_bt = bvar_lookup("bbox_top"); bv_bb = bvar_lookup("bbox_bottom");
    f_setcolor = builtin_lookup("draw_set_color"); f_collcircle = builtin_lookup("collision_circle");
    k_wsiner = key_of("siner"); k_wi = key_of("i"); k_wj = key_of("j");
    bv_y = bvar_lookup("y"); bv_sprh = bvar_lookup("sprite_height"); bv_depth = bvar_lookup("depth"); bv_rw = bvar_lookup("room_width");
    k_lmax = key_of("maximum"); k_lxx = key_of("xx"); k_li = key_of("i"); k_llast = key_of("lastx"); bv_rh = bvar_lookup("room_height");
    k_canquit = key_of("canquit");
    k_tt = key_of("tt"); k_myint = key_of("myinteract"); k_siner2 = key_of("siner"); k_sinerf = key_of("sinerfactor");
    s_idealborder = game_var_slot("idealborder"); o_uborder = find_object("obj_uborder"); o_dborder = find_object("obj_dborder");
    k_instaborder = key_of("instaborder"); k_instant = key_of("instant"); f_ceil3 = builtin_lookup("ceil");
    s_turntimer = game_var_slot("turntimer"); s_bmenuno = game_var_slot("bmenuno"); s_myfight = game_var_slot("myfight");
    s_mnfight = game_var_slot("mnfight"); s_hp = game_var_slot("hp"); s_maxhp = game_var_slot("maxhp"); s_lv = game_var_slot("lv");
    {
        extern int game_var_slot_n(const char *name, int n);
        s_charname = game_var_slot_n("charname", 1);
    }
    k_drawrect = key_of("drawrect"); k_drawbinfo = key_of("drawbinfo");
    k_hpwrite = key_of("hpwrite"); o_rborder = find_object("obj_rborder"); bv_bgcolor = bvar_lookup("background_color");
    s_bmenucoord = game_var_slot("bmenucoord"); o_heart3 = find_object("obj_heart"); o_bc = find_object("obj_battlecontroller");
    k_spec = key_of("spec"); f_instex = builtin_lookup("instance_exists");
    f_abs3 = builtin_lookup("abs"); f_round3 = builtin_lookup("round");
    bv_sprw3 = bvar_lookup("sprite_width"); bv_imgi3 = bvar_lookup("image_index"); f_dsprpart = builtin_lookup("draw_sprite_part");
    bv_imgi = bvar_lookup("image_index"); bv_x = bvar_lookup("x"); s_lang = game_var_slot("language");
    bv_imgal = bvar_lookup("image_alpha"); k_lw_siner = key_of("siner");
    k_tactive = key_of("active"); k_too = key_of("oo"); k_w3 = key_of("w"); k_th = key_of("h");
    k_tx1 = key_of("x1"); k_tx2 = key_of("x2"); k_ty1 = key_of("y1"); k_ty2 = key_of("y2");
    bv_alarm3 = bvar_lookup("alarm");
    f_setalpha = builtin_lookup("draw_set_alpha"); f_rect = builtin_lookup("draw_rectangle");
    f_ds_find = builtin_lookup("ds_map_find_value");
    s_tden = game_var_slot("text_data_en"); s_cprs = game_var_slot("control_pressed");
    k_lw_coff = key_of("coff"); k_lw_boff = key_of("boff"); k_lw_a = key_of("a"); bv_sprw = bvar_lookup("sprite_width");
    k_fdr = key_of("dr"); k_fogr = key_of("fog_r"); k_fogal = key_of("fog_alpha"); k_fogs = key_of("s"); s_plot = game_var_slot("plot");
    k_naming = key_of("naming"); k_nsq = key_of("q"); k_nsr = key_of("r");
    k_rows = key_of("rows"); k_cols = key_of("cols");
    k_xmap = key_of("xmap"); k_ymap = key_of("ymap"); k_charmap = key_of("charmap");
    k_srow = key_of("selected_row"); k_scol = key_of("selected_col");
    k_menuy = key_of("menu_y"); k_mx0 = key_of("menu_x0"); k_mx1 = key_of("menu_x1"); k_mx2 = key_of("menu_x2");
    k_bksf = key_of("bks_f"); k_chname = key_of("charname");
    k_namex = key_of("name_x"); k_namey = key_of("name_y"); k_titley = key_of("title_y");
    {
        int s, lw = -1, of = -1;
        for (s = 0; s < G.nscripts; s++) {
            if (!G.script_names[s]) continue;
            if (!strcmp(G.script_names[s]->s, "scr_drawtext_centered")) ci_drawtext_centered = G.script_code[s];
            if (!strcmp(G.script_names[s]->s, "scr_true_lavawaver")) lw = G.script_code[s];
            if (!strcmp(G.script_names[s]->s, "ossafe_fill_rectangle")) of = G.script_code[s];
        }
        if (lw >= 0 && of >= 0 && lw < G.ncode && of < G.ncode && code_hash(lw) == 0x197B8EBFu && code_hash(of) == 0x35C38ABBu)
            lw_scripts_ok = 1;
    }

    if (getenv("UT_NATIVE_SCAN")) {
        /* (test) the Begin Step codes of every object and their hashes */
        int o;
        for (o = 0; o < G.nobj; o++) {
            Handler *h = obj_handler(o, EV_STEP_BEGIN);
            if (!h || h->n != 1 || h->obj != o) continue;
            fprintf(stderr, "[scan] %s begin step code %d hash %08X\n", G.obj[o].name->s, (int)h->code, (unsigned)code_hash(h->code));
        }
    }
    for (i = 0; i < (int)(sizeof tab / sizeof tab[0]); i++) {
        int ci = event_code(tab[i].obj, tab[i].slot);
        uint32_t h;
        if (ci < 0) continue;
        h = code_hash(ci);
        if (dbg) fprintf(stderr, "[native3] %s slot %d: code %d hash %08X\n", tab[i].obj, tab[i].slot, ci, (unsigned)h);
        if (h != tab[i].hash && !(dbg && atoi(dbg) == 2)) continue;
        if (i == 0 && (k_snowx < 0 || k_snowy < 0 || k_dodraw < 0 || k_moveme < 0 || k_xx < 0 || k_yy < 0 || k_moving < 0 ||
                       s_flag < 0 || o_mainchara != 1576 || bv_room < 0 || bv_bl < 0 || bv_br < 0 || bv_bt < 0 ||
                       bv_bb < 0 || !f_setcolor || !f_collcircle)) continue;
        if (i == 1 && (k_wsiner < 0 || k_wi < 0 || k_wj < 0)) continue;
        if (i == 2 && (k_siner2 < 0 || k_sinerf < 0 || bv_room < 0 || bv_rw < 0)) continue;
        if (i == 3 && (k_lmax < 0 || k_lxx < 0 || k_li < 0 || k_llast < 0 || bv_rw < 0 || bv_rh < 0)) continue;
        if (!fight_ready(tab[i].fn)) continue;
        if (!g_native) g_native = (NativeFn *)xcalloc((size_t)G.ncode, sizeof(NativeFn));
        g_native[ci] = tab[i].fn;
    }
    for (i = 0; i < (int)(sizeof stab / sizeof stab[0]); i++) {
        int s, ci = -1;
        uint32_t h;
        for (s = 0; s < G.nscripts; s++)
            if (G.script_names[s] && !strcmp(G.script_names[s]->s, stab[i].name)) { ci = G.script_code[s]; break; }
        if (ci < 0 || ci >= G.ncode) continue;
        h = code_hash(ci);
        if (dbg) fprintf(stderr, "[native3] script %s: code %d hash %08X\n", stab[i].name, ci, (unsigned)h);
        if (h != stab[i].hash && !(dbg && atoi(dbg) == 2)) continue;
        if (i == 0 && (bv_sprh < 0 || bv_depth < 0)) continue;
        if (i == 1 && (k_tt < 0 || k_myint < 0)) continue;
        if (i == 2) { if ((s_tdja = game_var_slot("text_data_ja")) < 0 || g_nolazytext) continue; ci_tdja = ci; }
        if (stab[i].fn == nat_draw_self_border) {
            /* (the script it calls, translated with it) */
            int s2, c2 = -1;
            for (s2 = 0; s2 < G.nscripts; s2++)
                if (G.script_names[s2] && !strcmp(G.script_names[s2]->s, "draw_self_border_true")) { c2 = G.script_code[s2]; break; }
            if (dbg && c2 >= 0 && c2 < G.ncode) fprintf(stderr, "[native3] script draw_self_border_true: code %d hash %08X\n", c2, (unsigned)code_hash(c2));
            if (c2 < 0 || c2 >= G.ncode || (code_hash(c2) != 0x0304040Du && !(dbg && atoi(dbg) == 2))) continue;
            if (find_object("obj_lborder") != 759 || find_object("obj_rborder") != 761) continue;
        }
        if (!g_native) g_native = (NativeFn *)xcalloc((size_t)G.ncode, sizeof(NativeFn));
        g_native[ci] = stab[i].fn;
    }
    npc_step_init();
}
