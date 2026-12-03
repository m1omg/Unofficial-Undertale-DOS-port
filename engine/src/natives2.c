/* natives2.c: more GML events done in C (the True Lab's amalgamate fights), the same way as natives.c.
 *
 * Each translation performs the event's operations in the event's order on the same doubles: the same
 * builtins (sin and cos through the memo, random, collision_rectangle, event_user, instance_destroy and the
 * drawing builtins called as the VM calls them), GameMaker's 1e-5 comparisons, the same variables written
 * with the same values.  It is used only when the event's byte code in GAME.DAT hashes to the one it was
 * made from, and returns to the VM (before doing anything) when a variable it reads is missing or not a
 * number.  -nonative turns these off with the others.
 *
 *  - obj_strangeman_butterfly Step: Reaper Bird's swarm (up to ~70 at once).
 *  - obj_amalgambul_parent End Step: every amalgamate bullet (butterflies, heads, claws, freak bullets'
 *    parents...): the hit test against the heart and the end of the turn.
 *  - obj_memoryhead_body Draw with scr_fx_waver_scanline: the Memoryheads' glitch draws their sprite one
 *    row at a time (49 draw_sprite_part_ext a head and frame, two sines a row).
 */
#include "gm.h"
#include "bi.h"
#include "fixed.h"
#include "gfx.h"
int inst_mask_sprite(Instance *in);

typedef int (*NativeFn)(Instance *self);
extern NativeFn *g_native;                    /* natives.c: per code entry */
extern int g_native_off;
extern unsigned long g_st_native, g_st_native_vm;
extern int g_null_render;
double gm_trig(int fn, double x);
double gm_random(double n);
void gm_random_skip(void);
void bvar_get(Instance *in, int id, int idx, RValue *out);
void bvar_set(Instance *in, int id, int idx, const RValue *v);
BuiltinFn builtin_lookup(const char *name);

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
/* the VM's truth of a value (vm.c truthy): a real above 0.5 or +inf */
static inline int truthy(const RValue *v) {
    uint32_t hi, lo;
    if (v->type != VT_REAL) return 0;
    hi = RV_HI(v); lo = RV_LO(v);
    if ((int32_t)hi < 0x3FE00000) return 0;
    if (hi < 0x7FF00000u) return hi > 0x3FE00000u || lo != 0;
    return hi == 0x7FF00000u && lo == 0;
}
static inline RValue *ivar(Instance *in, int key) {
    RValue *e = &in->vars.e[key & in->vars.mask];
    if (e->pad == key) return e;
    return e->pad ? varmap_probe(&in->vars, key) : NULL;
}
static inline int real_var(Instance *in, int key, RValue **out) {
    RValue *e = key >= 0 ? ivar(in, key) : NULL;
    *out = e;
    return e && e->type == VT_REAL;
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

static BuiltinFn f_collrect, f_evuser, f_destroy, f_dse, f_dspe;   /* f_dspe: only checked */
static int k_siner, k_bb, k_cc, k_dd, k_on, k_mega, k_a, k_b, k_c, k_d, k_i;
static int s_turntimer, s_mnfight, s_b, s_c, s_d, s_i;
static int bv_bl, bv_bt, bv_br, bv_bb, bv_alarm, bv_spr, bv_img, bv_sw, bv_sh, bv_x, bv_y;
static unsigned long st_n2[5];

/* ---- gml_Object_obj_strangeman_butterfly_Step_0
 *   image_angle = direction; x = x + sin(siner / 2) * 2; y = y + cos(siner / 2) * 2; siner = siner + random(2) */
static int nat_bfly_step(Instance *in) {
    RValue *siner;
    if (!real_var(in, k_siner, &siner)) { g_st_native_vm++; return 0; }
    in->image_angle = *inst_direction(in);
    in->x = in->x + gm_trig(0, siner->r / 2) * 2;
    in->y = in->y + gm_trig(1, siner->r / 2) * 2;
    siner->r = siner->r + gm_random(2);
    st_n2[0]++;
    return 1;
}

/* ---- gml_Object_obj_amalgambul_parent_Step_2
 *   if (collision_rectangle(bbox_left, bbox_top, bbox_right, bbox_bottom, 744, 0, 1)) event_user(6)
 *   if (global.turntimer <= 0) { global.turntimer = -1; global.mnfight = 3; instance_destroy() } */
/* 1 if collision_rectangle(bbox of in, 744, 0, 1) certainly finds nothing, without making in's box: for a
 * scale of +-1, every corner of the rotated box lies within DX + DY of (x, y) (DX, DY: the largest
 * distances of the sprite box's edges from the origin), so the box is within [ix - R, ix + R] with
 * ix = floor(x), R = DX + DY + 2 (y alike).  A heart box beyond that square fails the builtin's overlap
 * test (box.l > x2 || x1 > box.r + 1 || ...) for any rectangle inside it.  The hearts' boxes are made as
 * the builtin makes them (inst_bbox_cached); the instance's own box is only a cache. */
static int far_from_hearts(Instance *in) {
    const Object *o = &G.obj[744];
    const Sprite *sp;
    Instance *h;
    int si = inst_mask_sprite(in), ix, iy, dxa, dxb, dya, dyb, R, Ry;
    uint64_t kx = dbits(in->image_xscale) & 0x7FFFFFFFFFFFFFFFull, ky = dbits(in->image_yscale) & 0x7FFFFFFFFFFFFFFFull;
    if (si < 0 || o->pre != o->post || kx != 0x3FF0000000000000ull || ky != 0x3FF0000000000000ull) return 0;
    if (!dfloor_i(in->x, &ix) || !dfloor_i(in->y, &iy) || ix < -1000000 || ix > 1000000 || iy < -1000000 || iy > 1000000) return 0;
    sp = &G.spr[si];
    dxa = sp->bl - sp->ox; dxb = sp->br + 1 - sp->ox; dya = sp->bt - sp->oy; dyb = sp->bb + 1 - sp->oy;
    if (dxa < 0) dxa = -dxa;
    if (dxb < 0) dxb = -dxb;
    if (dya < 0) dya = -dya;
    if (dyb < 0) dyb = -dyb;
    R = (dxa > dxb ? dxa : dxb) + (dya > dyb ? dya : dyb) + 2;
    if (R > 100000) return 0;
    Ry = R;
    for (h = o->first; h; h = h->onext) {
        if (h->marked || !h->active || h == in) continue;
        if (!inst_bbox_cached(h)) continue;             /* the builtin: no box, no hit */
        if (!h->bi_ok) return 0;
        if (!(h->bi_l > ix + R + 1 || ix - R > h->bi_r + 1 || h->bi_t > iy + Ry + 1 || iy - Ry > h->bi_b + 1)) return 0;
    }
    return 1;
}
static int nat_amalbul_end(Instance *in) {
    RValue a[7], ret;
    RValue *tt;
    int le;
    if (!far_from_hearts(in)) {
        bvar_get(in, bv_bl, -1, &a[0]);
        bvar_get(in, bv_bt, -1, &a[1]);
        bvar_get(in, bv_br, -1, &a[2]);
        bvar_get(in, bv_bb, -1, &a[3]);
        a[4] = rv_real(744);
        a[5] = rv_real(0);
        a[6] = rv_real(1);
        ret = rv_real(0);
        f_collrect(&ret, 7, a);
        if (truthy(&ret)) {
            RValue u = rv_real(6), r2 = rv_real(0);
            f_evuser(&r2, 1, &u);
            rv_release(&r2);
        }
        rv_release(&ret);
    }
    /* read now (event_user may have changed it), compared as the VM does: a real with the tolerance, any
     * other value against the real 0 by the order of the types (vm.c cmp_values) */
    tt = &g_globals[s_turntimer];
    if (tt->type == VT_REAL) le = cmp3(tt->r, 0) <= 0;
    else le = tt->type < VT_REAL;
    if (le) {
        RValue r2 = rv_real(0);
        set_real(&g_globals[s_turntimer], -1);
        set_real(&g_globals[s_mnfight], 3);
        f_destroy(&r2, 0, NULL);
    }
    st_n2[1]++;
    return 1;
}

/* ---- gml_Object_obj_memoryhead_body_Draw_0 with gml_Script_scr_fx_waver_scanline
 *   if (bb == 0) bb = 1; if (cc == 0) cc = 1; if (dd == 0) dd = 1
 *   if (on == 1) scr_fx_waver_scanline(bb, cc, dd) else draw_sprite_ext(sprite_index, image_index, x, y, 2, 2, 0, c_white, 1)
 *   if (mega == 1) { cc = cc + 1; image_alpha = image_alpha - 0.03; if (image_alpha <= 0) mega = 4 }
 *   if (mega == 2) { if (cc > 1) cc = cc - 1; if (image_alpha < 1) image_alpha = image_alpha + 0.03;
 *                    if (cc <= 1) { mega = 0; on = 0; alarm[2] = -1; alarm[1] = 90 } }
 * scr_fx_waver_scanline(b, c, d): b = argument0; c = argument1; d = argument2; a = a + 1;
 *   for (i = 0; i < sprite_height; i = i + 1) { a = a + 1;
 *     draw_sprite_part_ext(sprite_index, image_index, 0, i, sprite_width, (1 * sin(a)) * d, x + sin(a / b) * c,
 *                          y + i * 2, 2, 2, c_white, image_alpha) } */
static int nat_mhead_draw(Instance *in) {
    RValue *bb, *cc, *dd, *on, *mega, *a;
    RValue t;
    if (!real_var(in, k_bb, &bb) || !real_var(in, k_cc, &cc) || !real_var(in, k_dd, &dd) || !real_var(in, k_on, &on) ||
        !real_var(in, k_mega, &mega) || !real_var(in, k_a, &a)) { g_st_native_vm++; return 0; }
    if (cmp3(bb->r, 0) == 0) set_real(bb, 1);
    if (cmp3(cc->r, 0) == 0) set_real(cc, 1);
    if (cmp3(dd->r, 0) == 0) set_real(dd, 1);
    if (cmp3(on->r, 1) == 0) {
        /* the script: its arguments are the values now; b, c, d, i are created where missing in the order
         * the script assigns them (a map entry can move when one is added: the pointers are fetched after) */
        double b0 = bb->r, c0 = cc->r, d0 = dd->r, i, img, sw, sh, x, y, alpha;
        RValue *vb, *vc, *vd, *vi;
        vb = varmap_get(&in->vars, s_b); set_real(vb, b0);
        vc = varmap_get(&in->vars, s_c); set_real(vc, c0);
        vd = varmap_get(&in->vars, s_d); set_real(vd, d0);
        a = ivar(in, k_a);
        set_real(a, a->r + 1);
        vi = varmap_get(&in->vars, s_i); set_real(vi, 0);
        a = ivar(in, k_a);
        /* builtin values the loop reads (drawing does not change them) */
        bvar_get(in, bv_sh, -1, &t); sh = t.r;
        bvar_get(in, bv_img, -1, &t); img = t.r;
        bvar_get(in, bv_sw, -1, &t); sw = t.r;
        x = in->x; y = in->y; alpha = in->image_alpha;
        for (i = vi->r; cmp3(i, sh) < 0; i = vi->r) {
            set_real(a, a->r + 1);
            if (!g_null_render) {
                /* 1 * sin(a) is sin(a) exactly (IEEE: x * 1 == x); a / b as the VM's division (0 for b = 0) */
                double s = gm_trig(0, a->r), q = b0 != 0 ? a->r / b0 : 0;
                /* the builtin's own call (bi_draw.c draw_sprite_part_ext) with its argument conversions done:
                 * AI(sprite_index) is the sprite, sub_of(image_index) the index (a negative one would be
                 * replaced by the same instance's image_index), ucol(c_white) 0xFFFFFF */
                draw_sprite_general(in->sprite_index, img, 0, i, sw, s * d0, x + gm_trig(0, q) * c0, y + i * 2, 0, i, 2, 2, 0,
                                    0xFFFFFF, alpha);
            }
            set_real(vi, i + 1);
        }
    } else {
        RValue ar[9], ret;
        bvar_get(in, bv_spr, -1, &ar[0]);
        bvar_get(in, bv_img, -1, &ar[1]);
        bvar_get(in, bv_x, -1, &ar[2]);
        bvar_get(in, bv_y, -1, &ar[3]);
        ar[4] = rv_real(2); ar[5] = rv_real(2); ar[6] = rv_real(0); ar[7] = rv_real(16777215.0); ar[8] = rv_real(1);
        ret = rv_real(0);
        f_dse(&ret, 9, ar);
    }
    /* (the script may have added variables: fetch again) */
    cc = ivar(in, k_cc); mega = ivar(in, k_mega); on = ivar(in, k_on);
    if (mega->type == VT_REAL && cmp3(mega->r, 1) == 0) {
        set_real(cc, cc->r + 1);
        in->image_alpha = in->image_alpha - 0.03;
        if (cmp3(in->image_alpha, 0) <= 0) set_real(mega, 4);
    }
    if (mega->type == VT_REAL && cmp3(mega->r, 2) == 0) {
        if (cmp3(cc->r, 1) > 0) set_real(cc, cc->r - 1);
        if (cmp3(in->image_alpha, 1) < 0) in->image_alpha = in->image_alpha + 0.03;
        if (cmp3(cc->r, 1) <= 0) {
            set_real(mega, 0);
            set_real(on, 0);
            t = rv_real(-1); bvar_set(in, bv_alarm, 2, &t);
            t = rv_real(90); bvar_set(in, bv_alarm, 1, &t);
        }
    }
    st_n2[2]++;
    return 1;
}


/* ---- gml_Object_obj_base_writer_Draw_0 (every dialogue box: OBJ_WRITER and its kin), with the two scripts
 * it calls inlined (SCR_NEWLINE, scr_setfont).  Every frame it walks the message up to stringpos and draws
 * each letter typed so far: about 3.7K instructions of VM work a letter.  Here the same walk:
 *   myx = writingx; myy = writingy; for (n = 1; n <= stringpos; n++) { ch = char n:
 *     '^' + not '0': skip both; '\' + code: colours, \E \F faces, \S; '&': SCR_NEWLINE; '/': halt, end;
 *     a letter: SCR_NEWLINE past writingxend; letterx = myx; Papyrus's (typer 18) shifts; scr_setfont(myfont);
 *     draw_set_color(mycolor); offsetx/offsety = 0 + (random(shake) - shake / 2); display_scale =
 *     surface_get_width(application_surface) / view_wview[view_current]; draw_text_transformed(
 *     round((letterx + offsetx) * display_scale) / display_scale, the same for myy + offsety, letter,
 *     htextscale, vtextscale, 0); letterx += spacing; comic sans' and papyrus' letter spacings; myx = letterx }
 * Sums, roundings and comparisons of whole numbers are made as integers (the same doubles); the random calls
 * are the same calls (the generator moves as before).  Left to the VM, decided before anything is done (the
 * walk is first made dry): vertical text, a language other than English, a non-ASCII message, shake above 38
 * (the waving effects), and the rarer codes \C \M \T \z \* \> and '%' before the walk ends. */
static int k_vtext, k_wxe, k_vsp, k_myx, k_wx, k_wy, k_myy, k_spos, k_ostr, k_mycol, k_shake, k_mfont, k_halt, k_hts, k_vts, k_spc;
static int s_faceemo, s_facecho, s_facechg, s_typer, s_lang;
static int bv_vcur, bv_wview, bv_appsurf;
static BuiltinFn f_real_, f_sca;
static inline int whole(double v, int *out) { return bits_get_int(DBL_HI(&v), DBL_LO(&v), out); }
/* a + b: the same double, from the integers when both are small whole numbers */
static inline double add_d(double a, double b) {
    int x, y;
    if (UT_FIXED_PATHS && whole(a, &x) && whole(b, &y) && (unsigned)(x + y + SMALL_INT_MAX) <= 2u * SMALL_INT_MAX) return int_dbl(x + y);
    return a + b;                        /* (the x87 program: its double arithmetic is the cheaper way) */
}
/* GameMaker's comparison; for whole numbers as integers (vm.c cmp3_slow does the same) */
static inline int cmpw(double a, double b) {
    int x, y;
    if (UT_FIXED_PATHS && whole(a, &x) && whole(b, &y)) return x < y ? -1 : x > y;
    return cmp3(a, b);
}
/* bi_draw.c ucol: a colour value as 0xBBGGRR */
static inline uint32_t ucol_d(double v) {
    int k;
    if (UT_FIXED_PATHS && dint(v, &k)) return (uint32_t)k & 0xFFFFFF;
    return (uint32_t)(int64_t)v & 0xFFFFFF;
}
/* BI(round): floor(v + 0.5) */
static inline double round_d(double v) {
    int x;
    if (UT_FIXED_PATHS && whole(v, &x)) return v;          /* floor(x + 0.5) = x for a whole number */
    return floor(v + 0.5);
}
/* GameMaker's real() of the one-character string at position n (as the VM: string_char_at, then real) */
static double real_char(RValue *ostr, int n) {
    RValue a[2], c, r;
    a[0] = *ostr;
    a[1] = rv_real(n);
    c = rv_real(0);
    f_sca(&c, 2, a);
    r = rv_real(0);
    f_real_(&r, 1, &c);
    rv_release(&c);
    return r.r;
}
/* Faster typing (-fasttext N, set-up "Typing"): when a writer's letter step (its Alarm 0) has run and set the next
 * one textspeed steps away - no pause (^n), no halt - the step is run again at once: once more (N = 1, two letters a
 * tick) or until the page's end or a pause (N = 2, a page at once; at the end Alarm 0 returns without setting
 * itself again).  The extra steps neither play nor stop a sound (bi_sys.c g_snd_mute: each letter does
 * snd_stop(txtsound); snd_play(txtsound)), so the first letter's blip plays as before.  The game's timing changes
 * (text done sooner): an option for slow PCs, off by default. */
int g_text_fast;
extern int g_snd_mute;
static int o_bwriter = -2, k_tspeed = -1, k_whalt = -1;
void writer_more(Instance *in) {
    int k, n = g_text_fast == 1 ? 1 : 2000;
    if (o_bwriter == -2) { o_bwriter = find_object("obj_base_writer"); k_tspeed = key_of("textspeed"); k_whalt = key_of("halt"); }
    if (o_bwriter < 0 || k_tspeed < 0 || k_whalt < 0 || !obj_is_a(in->obj, o_bwriter)) return;
    for (k = 0; k < n && !in->marked; k++) {
        RValue *ht, *ts;
        if (!real_var(in, k_whalt, &ht) || !real_var(in, k_tspeed, &ts)) return;
        if (ht->r != 0 || !(in->alarm_mask & 1) || in->alarm[0] != ts->r || !(ts->r > 0)) return;
        /* (as do_alarms fires it) */
        in->alarm[0] = -1;
        in->alarm_mask &= ~1;
        g_snd_mute++;
        event_perform(in, in, EV_ALARM0, 0);
        g_snd_mute--;
    }
}
/* The writer's letters kept.  A writer whose text stands still (a battle's "* Knight Knight blocks the way!" while the
 * player chooses, a finished dialogue page) draws the same letters at the same places every frame: ~3 ms of a 386's
 * frame for 34 letters.  When everything the event reads is as it was in the last two frames - the string and its
 * position, the writer's numbers, the font, colour and alpha, the view's transform and target, the text entry and the
 * display scale - and the frame is recorded plainly (dr.c, shake 0), the event's work is done from the copy kept the
 * second time: the recorded ops appended as they were (dr_run_put), the variables set to the values the event left,
 * the random generator moved as many times (two a letter).  UT_WRCHECK=1: the event computed anyway and compared. */
#include <stddef.h>
#include "dr.h"
#define WM_STR 256
#define WM_N 4
typedef struct {
    int id, sp, len, is18, tw, th, ab, ha, va, dith, glyph, still, lr;   /* lr: the low-res fonts' state (6.24) */
    const void *tpix, *dtext;
    uint32_t d[32];                      /* the doubles' bits: wx wy vsp wxe mycol mfont hts vts spc alpha ds xo yo xs ys sh */
    char str[WM_STR];
} WKey;
typedef struct {
    WKey k;
    int have, valid, nlet, set_halt, set_emo, set_cho, font;
    unsigned use;
    uint32_t color;
    double myx, myy, mycol, halt, emo, cho;
    DrRun *run;
} WMemo;
static WMemo wm[WM_N];
static unsigned wm_clock;
static unsigned long wm_hits;
static int wm_check = -1;
int g_wr_memo = 1;                       /* -nowrmemo (test) */
extern int g_w200_glyph, g_dither_alpha;
static inline void wm_d(uint32_t *d, const double *v) { d[0] = DBL_LO(v); d[1] = DBL_HI(v); }
static WMemo *wm_slot(int id) {
    int i, j = 0;
    for (i = 0; i < WM_N; i++) if (wm[i].have && wm[i].k.id == id) return &wm[i];
    for (i = 1; i < WM_N; i++) if (!wm[i].have || wm[i].use < wm[j].use) { j = i; if (!wm[i].have) break; }
    wm[j].have = wm[j].valid = 0;
    return &wm[j];
}
static size_t wm_klen(const WKey *k) { return offsetof(WKey, str) + (size_t)k->len; }
static int nat_writer_draw(Instance *in) {
    RValue *vt, *wxe, *vsp, *myx, *wx, *wy, *myy, *spos, *ostr, *mycol, *shk, *mfont, *halt, *hts, *vts, *spc, *lang, *g;
    const unsigned char *str;
    int len, n, sp, font_i, is18, f8, f9, shake0, still, ds1 = 0;
    double ds = 0, sh;
    int memo = 0, hit = 0, n0 = 0, nlet = 0, set_halt = 0, set_emo = 0, set_cho = 0, at_base = 1;
    uint32_t u0 = 0;
    WKey key;
    WMemo *m = NULL;
    {
        /* (a still writer's motion read as 0, natives2/vm.c below, is for its own Draw event: the VM runs it right
         * after this returns, and the next writer - or the frame's end, draw.c - puts the plain reads back) */
        extern Instance *g_wr_still_inst;
        extern void vm_still_motion(int on);
        if (g_wr_still_inst) { g_wr_still_inst = NULL; vm_still_motion(0); }
    }
    if (!real_var(in, k_vtext, &vt) || !real_var(in, k_wxe, &wxe) || !real_var(in, k_vsp, &vsp) || !real_var(in, k_myx, &myx) ||
        !real_var(in, k_wx, &wx) || !real_var(in, k_wy, &wy) || !real_var(in, k_myy, &myy) || !real_var(in, k_spos, &spos) ||
        !real_var(in, k_mycol, &mycol) || !real_var(in, k_shake, &shk) || !real_var(in, k_mfont, &mfont) ||
        !real_var(in, k_halt, &halt) || !real_var(in, k_hts, &hts) || !real_var(in, k_vts, &vts) || !real_var(in, k_spc, &spc)) {
        g_st_native_vm++;
        return 0;
    }
    ostr = ivar(in, k_ostr);
    lang = &g_globals[s_lang];
    /* (shake above 38: the waving offsets of the special effects, without random calls; left to the VM) */
    if (!ostr || ostr->type != VT_STR || lang->type != VT_STR || strcmp(lang->s->s, "en") || truthy(vt) || !whole(spos->r, &sp) ||
        cmp3(shk->r, 38) > 0) {
        /* The wobbling text (shake 39-43: the monsters' speech bubbles, ...) is the VM's: each letter is offset by the
         * writer's motion (hspeed, vspeed, its direction turned per letter and back).  With the still text option the
         * VM's Draw event reads that motion as 0 (bvars.c): the letters on their pens, the event's own changes - the
         * direction it turns and turns back - made as before, so the game goes on the same. */
        extern Instance *g_wr_still_inst;
        extern int g_lite;
        if ((g_lite || (g_text_still && (g_text_still == 2 || gfx_room_battle()))) && cmp3(shk->r, 38) > 0) {
            extern void vm_still_motion(int on);
            g_wr_still_inst = in;
            vm_still_motion(1);
        }
        return 0;
    }
    str = (const unsigned char *)ostr->s->s;
    len = ostr->s->len;
    for (n = 0; n < len; n++) if (str[n] >= 128) return 0;
#define CH(k) ((k) >= 1 && (k) <= len ? str[(k) - 1] : 0)
    /* the walk, dry: only what is translated may come up */
    for (n = 1; n <= sp; n++) {
        int ch = CH(n);
        if (ch == '^' && CH(n + 1) != '0') { n++; continue; }
        if (ch == '\\') {
            n++;
            ch = CH(n);
            if (ch && strchr("CMTz*>", ch)) return 0;
            if (ch == 'E' || ch == 'F' || ch == 'S') n++;
            continue;
        }
        if (ch == '&') continue;
        if (ch == '/') break;
        if (ch == '%') return 0;
        if (ch == '^') n++;
    }
    g = &g_globals[s_typer];
    is18 = g->type == VT_REAL && cmp3(g->r, 18) == 0;
    f8 = cmpw(mfont->r, 8) == 0;
    f9 = cmpw(mfont->r, 9) == 0;
    font_i = dbl_trunc(&mfont->r);
    sh = shk->r;
    shake0 = DBL_HI(&sh) == 0 && DBL_LO(&sh) == 0;        /* +0: random(0) is +0, and so are the offsets */
    /* The still text (-stilltext, set-up "Shaky text"): the shaking letters drawn plain - in battles only (1) or
     * everywhere (2).  The two random calls of a letter are still made (gm_random_skip moves the generator as
     * gm_random(sh) does), so the game goes on the same; only the picture differs.  (The 286 build's -lite.) */
    /* (only the letters' offsets use it: the kept-letters memo below goes by the writer's own shake, so a copy kept
     * while the option was on is never one the shake would have drawn differently - review 2026-11-28) */
    {
        extern int g_lite;
        still = shake0 || g_lite || (g_text_still && (g_text_still == 2 || gfx_room_battle()));
    }
    if (wm_check < 0) { const char *e = getenv("UT_WRCHECK"); wm_check = e && *e == '1'; }
    memo = g_wr_memo && dr_rec == 1 && !g_null_render && (still || (sh > 0 && sh <= 1)) && T.pix == g_screen.pix &&
           (g_draw_text == draw_text_plain || g_w200_glyph == 1 || g_w200_glyph == 2) && len < WM_STR;
    if (memo) {
        /* (the display scale as the letters' code below finds it: read now, the same reads) */
        RValue t;
        double sw, vw;
        int vc, kk, ng;
        bvar_get(in, bv_appsurf, -1, &t);
        sw = (double)surface_w(dbl_trunc(&t.r));
        bvar_get(in, bv_vcur, -1, &t);
        vc = dbl_trunc(&t.r);
        bvar_get(in, bv_wview, vc, &t);
        vw = t.r;
        ds = (DBL_LO(&vw) | (DBL_HI(&vw) << 1)) ? sw / vw : 0;
        ds1 = UT_FIXED_PATHS && dpow2(ds, &kk, &ng) && !ng && kk >= 0 ? 2 : 1;
        memset(&key, 0, sizeof key);
        key.id = in->id; key.sp = sp; key.len = len; key.is18 = is18;
        key.tw = T.w; key.th = T.h; key.ab = g_alphablend; key.ha = g_halign; key.va = g_valign; key.dith = g_dither_alpha;
        key.glyph = g_w200_glyph; key.still = still; key.tpix = T.pix; key.dtext = (const void *)g_draw_text;
        {
            /* (the speech-bubble letters are laid out by gfx.c as they are drawn: a copy kept with other font
             * settings would bring back other letters) */
            extern int g_lr_text;
            key.lr = g_lr_text | g_lr_bubble << 1;
        }
        wm_d(key.d + 0, &wx->r); wm_d(key.d + 2, &wy->r); wm_d(key.d + 4, &vsp->r); wm_d(key.d + 6, &wxe->r);
        wm_d(key.d + 8, &mycol->r); wm_d(key.d + 10, &mfont->r); wm_d(key.d + 12, &hts->r); wm_d(key.d + 14, &vts->r);
        wm_d(key.d + 16, &spc->r); wm_d(key.d + 18, &g_draw_alpha); wm_d(key.d + 20, &ds); wm_d(key.d + 22, &g_xo);
        wm_d(key.d + 24, &g_yo); wm_d(key.d + 26, &g_xs); wm_d(key.d + 28, &g_ys); wm_d(key.d + 30, &sh);
        memcpy(key.str, str, (size_t)len);
        m = wm_slot(in->id);
        m->use = ++wm_clock;
        if (m->valid && !memcmp(&m->k, &key, wm_klen(&key))) {
            if (!wm_check && dr_run_put(m->run)) {
                int k;
                for (k = 0; k < 2 * m->nlet; k++) gm_random_skip();
                set_real(myx, m->myx);
                set_real(myy, m->myy);
                set_real(mycol, m->mycol);
                if (m->set_halt) set_real(halt, m->halt);
                if (m->set_emo) set_real(&g_globals[s_faceemo], m->emo);
                if (m->set_cho) { set_real(&g_globals[s_facecho], m->cho); set_real(&g_globals[s_facechg], 1); }
                if (m->nlet) { g_draw_font = m->font; g_draw_color = m->color; }
                st_n2[3]++;
                if (++wm_hits % 100 == 0 && getenv("UT_WRSTAT")) fprintf(stderr, "WRMEMO hits %lu frame %u\n", wm_hits, (unsigned)g_frame);
                return 1;
            }
            hit = 1;
        }
        dr_pos(&n0, &u0);
    }
    /* the event */
    set_real(myx, wx->r);
    set_real(myy, wy->r);
    for (n = 1; n <= sp; n++) {
        int ch = CH(n);
        double letterx, offx, offy;
        if (ch == '^' && CH(n + 1) != '0') { n++; continue; }
        if (ch == '\\') {
            n++;
            switch (CH(n)) {
            case 'R': set_real(mycol, 255); break;
            case 'G': set_real(mycol, 65280); break;
            case 'W': set_real(mycol, 16777215); break;
            case 'Y': set_real(mycol, 65535); break;
            case 'X': set_real(mycol, 0); break;
            case 'B': set_real(mycol, 16711680); break;
            case 'O': set_real(mycol, 4235519); break;
            case 'L': set_real(mycol, 16629774); break;
            case 'P': set_real(mycol, 16711935); break;
            case 'p': set_real(mycol, 13941759); break;
            case 'E': n++; set_real(&g_globals[s_faceemo], real_char(ostr, n)); set_emo = 1; break;
            case 'F': n++; set_real(&g_globals[s_facecho], real_char(ostr, n)); set_real(&g_globals[s_facechg], 1); set_cho = 1; break;
            case 'S': n++; break;
            default: break;
            }
            continue;
        }
        if (ch == '&') {                    /* SCR_NEWLINE (not vtext) */
            set_real(myx, wx->r);
            set_real(myy, add_d(myy->r, vsp->r));
            continue;
        }
        if (ch == '/') {
            int nx = CH(n + 1);
            set_halt = 1;
            set_real(halt, 1);
            if (nx == '%') set_real(halt, 2);
            else if (nx == '^' && CH(n + 2) != '0') set_real(halt, 4);
            else if (nx == '*') set_real(halt, 6);
            break;
        }
        /* a letter (ch 0: past the end, the empty string) */
        if (ch == '^') n++;
        if (cmpw(myx->r, wxe->r) > 0) {
            set_real(myx, wx->r);
            set_real(myy, add_d(myy->r, vsp->r));
        }
        letterx = myx->r;
        if (is18) {
            switch (ch) {
            case 'l': case 'i': case 'I': case '!': case '.': case '?': letterx = add_d(letterx, 2); break;
            case 'S': case 'D': case 'A': case '\'': letterx = add_d(letterx, 1); break;
            }
        }
        g_draw_font = font_i;                            /* scr_setfont (English) */
        g_draw_color = ucol_d(mycol->r);
        nlet++;
        if (still) {
            gm_random_skip();
            gm_random_skip();
            offx = offy = 0;
        } else {
            double r1 = gm_random(sh);
            offx = 0 + (r1 - sh / 2);
            r1 = gm_random(sh);
            offy = 0 + (r1 - sh / 2);
        }
        if (!g_null_render) {
            double fx, fy;
            char buf[2];
            if (!ds1) {
                RValue t;
                double sw, vw;
                int vc;
                bvar_get(in, bv_appsurf, -1, &t);
                sw = (double)surface_w(dbl_trunc(&t.r));
                bvar_get(in, bv_vcur, -1, &t);
                vc = dbl_trunc(&t.r);
                bvar_get(in, bv_wview, vc, &t);
                vw = t.r;
                ds = (DBL_LO(&vw) | (DBL_HI(&vw) << 1)) ? sw / vw : 0;
                {
                    int kk, ng;
                    ds1 = UT_FIXED_PATHS && dpow2(ds, &kk, &ng) && !ng && kk >= 0 ? 2 : 1;
                }
            }
            if (ds1 == 2) {
                /* display_scale 1, 2 or 4: a whole number times it is a whole number (exact), its round is
                 * itself, and the quotient is the number again */
                int w1, w2;
                fx = add_d(letterx, offx);
                fy = add_d(myy->r, offy);
                if (!whole(fx, &w1) || !whole(fy, &w2)) {
                    fx = round_d((letterx + offx) * ds) / ds;
                    fy = round_d((myy->r + offy) * ds) / ds;
                }
            } else {
                fx = round_d((letterx + offx) * ds);
                fx = ds != 0 ? fx / ds : 0;
                fy = round_d((myy->r + offy) * ds);
                fy = ds != 0 ? fy / ds : 0;
            }
            buf[0] = (char)ch;
            buf[1] = 0;
            if (memo && at_base) {
                /* (the letter where its pen is, whole numbers below 2^20: see the save below) */
                int w1, w2;
                at_base = whole(letterx, &w1) && whole(myy->r, &w2) && w1 > -(1 << 20) && w1 < (1 << 20) &&
                          w2 > -(1 << 20) && w2 < (1 << 20) && !memcmp(&fx, &letterx, 8) && !memcmp(&fy, &myy->r, 8);
            }
            draw_text_raw(fx, fy, buf, hts->r, vts->r, 0, g_draw_color, g_draw_alpha);
        }
        letterx = add_d(letterx, spc->r);
        if (f8) {
            switch (ch) {
            case 'w': case 'm': letterx = add_d(letterx, 2); break;
            case 'i': case 'l': letterx = add_d(letterx, -2); break;
            case 's': case 'j': letterx = add_d(letterx, -1); break;
            }
        } else if (f9) {
            switch (ch) {
            case 'D': case 'M': case 'C': case 'A': case 'H': case 'B': case 'G': letterx = add_d(letterx, 1); break;
            case 'Q': letterx = add_d(letterx, 3); break;
            case 'L': case 'K': case 'T': case 'F': case 'J': letterx = add_d(letterx, -1); break;
            case '.': case '!': case '?': letterx = add_d(letterx, -3); break;
            case 'O': case 'W': letterx = add_d(letterx, 2); break;
            case 'I': case '\'': letterx = add_d(letterx, -6); break;
            case 'P': case 'R': letterx = add_d(letterx, -2); break;
            }
        }
        set_real(myx, letterx);
    }
#undef CH
    if (memo) {
        int same_out = m->nlet == nlet && m->set_halt == set_halt && m->set_emo == set_emo && m->set_cho == set_cho &&
                       !memcmp(&m->myx, &myx->r, 8) && !memcmp(&m->myy, &myy->r, 8) && !memcmp(&m->mycol, &mycol->r, 8) &&
                       (!set_halt || !memcmp(&m->halt, &halt->r, 8)) &&
                       (!nlet || (m->font == g_draw_font && m->color == g_draw_color));
        if (hit) {
            /* (UT_WRCHECK: the kept copy against the event's work) */
            if (wm_check && (!same_out || !dr_run_same(m->run, n0, u0)))
                fprintf(stderr, "WRCHECK frame %u writer %d: the kept letters differ (out %d)\n", (unsigned)g_frame, in->id, same_out);
        } else if (m->have && dr_rec == 1 && !memcmp(&m->k, &key, wm_klen(&key)) &&
                   (still || (DBL_HI(&ds) == 0x3FF00000u && !DBL_LO(&ds) && at_base))) {
            /* (dr_rec still 1: a list that overflowed during the letters stopped recording them - a run saved then
             * held only the first ones, and its replays cut the text off; review 2026-11-18) */
            /* the same as the last frame: kept from this one on.  With a shake of (0, 1] the letters move by
             * random(shake) - shake / 2, within [-1/2, 1/2): at display scale 1 and whole pens (below 2^20: the sums
             * exact) round() puts every letter on its pen whatever the draws - the copy holds for any of them */
            m->run = dr_run_save(m->run, n0, u0);
            m->nlet = nlet; m->set_halt = set_halt; m->set_emo = set_emo; m->set_cho = set_cho;
            m->myx = myx->r; m->myy = myy->r; m->mycol = mycol->r;
            if (set_halt) m->halt = halt->r;
            if (set_emo) m->emo = g_globals[s_faceemo].r;
            if (set_cho) m->cho = g_globals[s_facecho].r;
            m->font = g_draw_font; m->color = g_draw_color;
            m->valid = 1;
        } else {
            memcpy(&m->k, &key, sizeof key);
            m->have = 1;
            m->valid = 0;
        }
    }
    st_n2[3]++;
    return 1;
}


/* ---- gml_Object_obj_ct_fallobj_Step_0: the settings screen's falling leaves (about 120)
 *   if (y > 250) instance_destroy(); siner = siner + 1; x = x + sin(siner / 5) * sinerfactor;
 *   y = y + cos(siner / 6) * sinerfactor; image_angle = image_angle + rotspeed
 * (the event goes on after instance_destroy, as in the VM) */
static int k_sinerf, k_rotspeed;
static int nat_leaf_step(Instance *in) {
    RValue *siner, *sf, *rs;
    if (!real_var(in, k_siner, &siner) || !real_var(in, k_sinerf, &sf) || !real_var(in, k_rotspeed, &rs)) {
        g_st_native_vm++;
        return 0;
    }
    if (cmpw(in->y, 250) > 0) {
        RValue r = rv_real(0);
        f_destroy(&r, 0, NULL);
        rv_release(&r);
        if (!real_var(in, k_siner, &siner) || !real_var(in, k_sinerf, &sf) || !real_var(in, k_rotspeed, &rs))
            fatal("natives2: a leaf lost its variables in its Destroy event");
    }
    siner->r = add_d(siner->r, 1);
    in->x = in->x + gm_trig(0, siner->r / 5) * sf->r;
    in->y = in->y + gm_trig(1, siner->r / 6) * sf->r;
    in->image_angle = in->image_angle + rs->r;
    st_n2[4]++;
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
/* the code entry of an event the object itself defines (one entry), -1 if none */
static int event_code(const char *obj, int slot) {
    int o = find_object(obj);
    Handler *h;
    if (o < 0) return -1;
    h = obj_handler(o, slot);
    if (!h || h->n != 1 || h->obj != o) return -1;
    return h->code;
}
/* the hash of a script's code (-1 if there is no such script) */
static int64_t script_hash(const char *name) {
    int i;
    for (i = 0; i < G.nscripts; i++)
        if (G.script_names[i] && !strcmp(G.script_names[i]->s, name) && G.script_code[i] >= 0 && G.script_code[i] < G.ncode)
            return (int64_t)code_hash(G.script_code[i]);
    return -1;
}
/* ---- a text writer's letters for gfx.c's speech-bubble layout (lr_bubble_letter): the whole text walked as the
 * writer's Draw event walks the part typed so far (gml_Object_OBJ_WRITER_Draw_0, the GameMaker code: the checks of an
 * iteration in its order - '&' then '^' then '\' then '/' or '%' or a letter - and the line breaks of SCR_NEWLINE and
 * of myx > writingxend), every letter with the pen myx, myy it is drawn at.  Only what the walk follows: a vertical
 * text, a language other than English, a non-ASCII text, the codes \C \M \T \z \* \> or a '%' before the end give
 * NULL (gfx.c then draws as 6.23).  Kept per writer while its text and numbers stay the same. */
static int wt_k[11] = {-2};          /* vtext writingxend vspacing writingx writingy spacing myfont originalstring myx myy shake */
static int wt_obj = -2;
static WrText *wt_c;                  /* [2], made at the first writer looked at (6.24: ~10 KB an 8 MB PC keeps elsewhere) */
static struct { int have, len, is18, id; uint32_t d[16]; char str[WT_MAX]; } wt_key[2];
static unsigned wt_serial, wt_use[2], wt_clock;
static int wt_fast_slot = -1, wt_fast_id, wt_fast_len;  /* the last call's writer, frame, string object, slot */
static uint32_t wt_fast_frame;
static const void *wt_fast_s;
const WrText *writer_text(Instance *in) {
    static const char *const names[11] = {"vtext", "writingxend", "vspacing", "writingx", "writingy", "spacing", "myfont",
                                          "originalstring", "myx", "myy", "shake"};
    RValue *v[7], *ostr, *g, *shk;
    const unsigned char *str;
    int i, len, is18, slot, n, nskip;
    uint32_t d[16];
    double myx, myy;
    WrText *t;
    static int sl = -2, sty = -2;
    if (wt_k[0] == -2) for (i = 0; i < 11; i++) wt_k[i] = key_of(names[i]);
    if (wt_obj == -2) { wt_obj = find_object("obj_base_writer"); sl = game_var_slot("language"); sty = game_var_slot("typer"); }
    if (sl < 0 || sty < 0) return NULL;
    if (wt_obj < 0 || !in || !obj_is_a(in->obj, wt_obj)) return NULL;
    for (i = 0; i < 7; i++) if (!real_var(in, wt_k[i], &v[i])) return NULL;
    if (!real_var(in, wt_k[10], &shk)) return NULL;
    ostr = ivar(in, wt_k[7]);
    if (!ostr || ostr->type != VT_STR || truthy(v[0])) return NULL;
    g = &g_globals[sl];
    if (g->type != VT_STR || strcmp(g->s->s, "en")) return NULL;
    str = (const unsigned char *)ostr->s->s;
    len = ostr->s->len;
    if (len >= WT_MAX) return NULL;
    if (!wt_c && !(wt_c = (WrText *)calloc(2, sizeof(WrText)))) return NULL;
    /* (the letters of one Draw event: the same writer, frame and string object as the last call - its answer, without
     * comparing the text again for every letter) */
    if (wt_fast_slot >= 0 && in->id == wt_fast_id && g_frame == wt_fast_frame && (const void *)ostr->s == wt_fast_s &&
        len == wt_fast_len && wt_key[wt_fast_slot].have && wt_key[wt_fast_slot].id == in->id)
        return wt_c[wt_fast_slot].n >= 0 ? &wt_c[wt_fast_slot] : NULL;
    wt_fast_slot = -1;
    wt_fast_id = in->id; wt_fast_frame = g_frame; wt_fast_s = (const void *)ostr->s; wt_fast_len = len;
    g = &g_globals[sty];
    is18 = g->type == VT_REAL && cmp3(g->r, 18) == 0;
    for (i = 1; i < 7; i++) { d[2 * i] = DBL_LO(&v[i]->r); d[2 * i + 1] = DBL_HI(&v[i]->r); }
    d[0] = d[1] = 0;
    d[14] = DBL_LO(&shk->r); d[15] = DBL_HI(&shk->r);
    for (slot = 0; slot < 2; slot++)
        if (wt_key[slot].have && wt_key[slot].id == in->id && wt_key[slot].len == len && wt_key[slot].is18 == is18 &&
            !memcmp(wt_key[slot].d, d, sizeof d) && !memcmp(wt_key[slot].str, str, (size_t)len)) {
            wt_use[slot] = ++wt_clock;
            wt_fast_slot = slot;
            return wt_c[slot].n >= 0 ? &wt_c[slot] : NULL;
        }
    slot = wt_use[0] <= wt_use[1] ? 0 : 1;
    wt_use[slot] = ++wt_clock;
    wt_key[slot].have = 1; wt_key[slot].id = in->id; wt_key[slot].len = len; wt_key[slot].is18 = is18;
    memcpy(wt_key[slot].d, d, sizeof d);
    memcpy(wt_key[slot].str, str, (size_t)len);
    t = &wt_c[slot];
    wt_fast_slot = slot;                                 /* (its answer below, NULL until the walk is done) */
    t->serial = ++wt_serial;
    t->id = in->id;
    t->n = -1;                                           /* (not followed, until the walk is done) */
    t->spc = v[5]->r;
    t->xoff = cmp3(shk->r, 43) == 0 ? 10 : 0;            /* (shake 43 draws a letter at myx + hspeed * 0.7 + 10) */
    {
        int nl = 0, cnt = 0, f8 = cmpw(v[6]->r, 8) == 0, f9 = cmpw(v[6]->r, 9) == 0;
#define WCH(k) ((k) >= 1 && (k) <= len ? str[(k) - 1] : 0)
        myx = v[3]->r;
        myy = v[4]->r;
        for (n = 0; n < len; n++) if (str[n] >= 128) return NULL;
        for (n = 1; n <= len;) {
            int ch;
            nskip = 0;
            if (WCH(n) == '&') { myx = v[3]->r; myy = add_d(myy, v[2]->r); nl++; n++; }
            if (WCH(n) == '^') {
                if (WCH(n + 1) == '0') nskip = 1;
                else n += 2;
            }
            if (WCH(n) == '\\') {
                ch = WCH(n + 1);
                if (ch && strchr("CMTz*>", ch)) return NULL;
                if (ch == 'E' || ch == 'F') n++;
                n += 2;
            }
            ch = WCH(n);
            if (ch == '/') break;
            if (ch == '%') return NULL;
            if (n > len) break;                          /* (past the end: the event draws "" there) */
            if (cmpw(myx, v[1]->r) > 0) { myx = v[3]->r; myy = add_d(myy, v[2]->r); nl++; }
            if (is18) {
                switch (ch) {
                case 'l': case 'i': case 'I': case '!': case '.': case '?': myx = add_d(myx, 2); break;
                case 'S': case 'D': case 'A': case '\'': myx = add_d(myx, 1); break;
                }
            }
            if (cnt >= WT_MAX || nl >= 255) return NULL;
            t->ch[cnt] = (unsigned char)ch;
            t->line[cnt] = (unsigned char)nl;
            t->x[cnt] = myx;
            t->y[cnt] = myy;
            cnt++;
            myx = add_d(myx, v[5]->r);
            if (f8) {
                switch (ch) {
                case 'w': case 'm': myx = add_d(myx, 2); break;
                case 'i': case 'l': myx = add_d(myx, -2); break;
                case 's': case 'j': myx = add_d(myx, -1); break;
                }
            } else if (f9) {
                switch (ch) {
                case 'D': case 'M': case 'C': case 'A': case 'H': case 'B': case 'G': myx = add_d(myx, 1); break;
                case 'Q': myx = add_d(myx, 3); break;
                case 'L': case 'K': case 'T': case 'F': case 'J': myx = add_d(myx, -1); break;
                case '.': case '!': case '?': myx = add_d(myx, -3); break;
                case 'O': case 'W': myx = add_d(myx, 2); break;
                case 'I': case '\'': myx = add_d(myx, -6); break;
                case 'P': case 'R': myx = add_d(myx, -2); break;
                }
            }
            n += nskip;
            n++;
        }
#undef WCH
        t->n = cnt;
        t->nlines = nl + 1;
    }
    return t;
}
/* the writer's pen now (its Draw event draws a letter at myx, myy plus the shake) */
int writer_pen(Instance *in, double *x, double *y) {
    RValue *a, *b;
    if (wt_k[0] == -2 || !real_var(in, wt_k[8], &a) || !real_var(in, wt_k[9], &b)) return 0;
    *x = a->r;
    *y = b->r;
    return 1;
}
unsigned long natives2_count(int k) { return k >= 0 && k < 5 ? st_n2[k] : 0; }
void natives2_init(void) {
    static const struct { const char *obj; int slot; uint32_t hash; NativeFn fn; } tab[] = {
        {"obj_strangeman_butterfly", EV_STEP, 0x40C1DCF2u, nat_bfly_step},
        {"obj_amalgambul_parent", EV_STEP_END, 0x06315CD3u, nat_amalbul_end},
        {"obj_memoryhead_body", EV_DRAW, 0xA7522C1Du, nat_mhead_draw},
        {"obj_base_writer", EV_DRAW, 0xD181EED5u, nat_writer_draw},
        {"obj_ct_fallobj", EV_STEP, 0x7F9D8AEEu, nat_leaf_step},
    };
    int i;
    const char *dbg = getenv("UT_NATIVE_HASH");
    if (g_native_off) return;
    f_collrect = builtin_lookup("collision_rectangle"); f_evuser = builtin_lookup("event_user");
    f_destroy = builtin_lookup("instance_destroy"); f_dse = builtin_lookup("draw_sprite_ext");
    f_dspe = builtin_lookup("draw_sprite_part_ext");
    k_siner = key_of("siner"); k_bb = key_of("bb"); k_cc = key_of("cc"); k_dd = key_of("dd"); k_on = key_of("on");
    k_mega = key_of("mega"); k_a = key_of("a"); k_b = key_of("b"); k_c = key_of("c"); k_d = key_of("d"); k_i = key_of("i");
    s_turntimer = game_var_slot("turntimer"); s_mnfight = game_var_slot("mnfight");
    s_b = game_var_slot("b"); s_c = game_var_slot("c"); s_d = game_var_slot("d"); s_i = game_var_slot("i");
    bv_bl = bvar_lookup("bbox_left"); bv_bt = bvar_lookup("bbox_top"); bv_br = bvar_lookup("bbox_right");
    bv_bb = bvar_lookup("bbox_bottom"); bv_alarm = bvar_lookup("alarm"); bv_spr = bvar_lookup("sprite_index");
    bv_img = bvar_lookup("image_index"); bv_sw = bvar_lookup("sprite_width"); bv_sh = bvar_lookup("sprite_height");
    bv_x = bvar_lookup("x"); bv_y = bvar_lookup("y");
    k_vtext = key_of("vtext"); k_wxe = key_of("writingxend"); k_vsp = key_of("vspacing"); k_myx = key_of("myx");
    k_wx = key_of("writingx"); k_wy = key_of("writingy"); k_myy = key_of("myy"); k_spos = key_of("stringpos");
    k_ostr = key_of("originalstring"); k_mycol = key_of("mycolor"); k_shake = key_of("shake"); k_mfont = key_of("myfont");
    k_halt = key_of("halt"); k_hts = key_of("htextscale"); k_vts = key_of("vtextscale"); k_spc = key_of("spacing");
    s_faceemo = game_var_slot("faceemotion"); s_facecho = game_var_slot("facechoice"); s_facechg = game_var_slot("facechange");
    s_typer = game_var_slot("typer"); s_lang = game_var_slot("language");
    bv_vcur = bvar_lookup("view_current"); bv_wview = bvar_lookup("view_wview"); bv_appsurf = bvar_lookup("application_surface");
    f_real_ = builtin_lookup("real"); f_sca = builtin_lookup("string_char_at");
    k_sinerf = key_of("sinerfactor"); k_rotspeed = key_of("rotspeed");
    for (i = 0; i < (int)(sizeof tab / sizeof tab[0]); i++) {
        int ci = event_code(tab[i].obj, tab[i].slot);
        uint32_t h;
        if (ci < 0) continue;
        h = code_hash(ci);
        if (dbg) fprintf(stderr, "[native2] %s slot %d: code %d hash %08X\n", tab[i].obj, tab[i].slot, ci, (unsigned)h);
        if (h != tab[i].hash && !(dbg && atoi(dbg) == 2)) continue;
        if (i == 2) {
            /* the Draw event calls this script, translated with it */
            int64_t hs = script_hash("scr_fx_waver_scanline");
            if (dbg) fprintf(stderr, "[native2] scr_fx_waver_scanline: hash %08X\n", (unsigned)hs);
            if (hs != (int64_t)0x1A78925Bu && !(dbg && atoi(dbg) == 2)) continue;
        }
        if (i == 3) {
            /* the scripts the writer calls, translated with it */
            int64_t h1 = script_hash("SCR_NEWLINE"), h2 = script_hash("scr_setfont");
            if (dbg) fprintf(stderr, "[native2] SCR_NEWLINE: hash %08X, scr_setfont: hash %08X\n", (unsigned)h1, (unsigned)h2);
            if ((h1 != (int64_t)0x0DD49B20u || h2 != (int64_t)0xE4CC76D6u) && !(dbg && atoi(dbg) == 2)) continue;
            if (k_vtext < 0 || k_wxe < 0 || k_vsp < 0 || k_myx < 0 || k_wx < 0 || k_wy < 0 || k_myy < 0 || k_spos < 0 || k_ostr < 0 ||
                k_mycol < 0 || k_shake < 0 || k_mfont < 0 || k_halt < 0 || k_hts < 0 || k_vts < 0 || k_spc < 0 || s_faceemo < 0 ||
                s_facecho < 0 || s_facechg < 0 || s_typer < 0 || s_lang < 0 || bv_vcur < 0 || bv_wview < 0 || bv_appsurf < 0 ||
                !f_real_ || !f_sca)
                continue;
        }
        if (i == 0 && k_siner < 0) continue;
        if (i == 1 && (!f_collrect || !f_evuser || !f_destroy || s_turntimer < 0 || s_mnfight < 0 || bv_bl < 0 || bv_bt < 0 ||
                       bv_br < 0 || bv_bb < 0)) continue;
        if (i == 2 && (!f_dse || !f_dspe || k_bb < 0 || k_cc < 0 || k_dd < 0 || k_on < 0 || k_mega < 0 || k_a < 0 ||
                       s_b < 0 || s_c < 0 || s_d < 0 || s_i < 0 || bv_alarm < 0 || bv_sw < 0 || bv_sh < 0)) continue;
        if (i == 4 && (k_siner < 0 || k_sinerf < 0 || k_rotspeed < 0 || !f_destroy)) continue;
        if (!g_native) g_native = (NativeFn *)xcalloc((size_t)G.ncode, sizeof(NativeFn));
        g_native[ci] = tab[i].fn;
    }
}
