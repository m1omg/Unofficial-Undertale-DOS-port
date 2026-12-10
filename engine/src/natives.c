/* natives.c: game events done in C ("handlers"), and what installs them.
 *
 * A handler takes the place of one object's event, or of one script, and does exactly what that event's byte code
 * in GAME.DAT does: the same results (the same doubles), the same variables written, the same builtins called in
 * the same order, the same random numbers drawn.  It is installed only when the event's byte code hashes (code_hash)
 * to the value it was written for, so any other version of the game runs its own code in the VM.  A handler returns
 * 1 when it has done the event, or 0 to let the VM run the event instead (it must not have changed anything then).
 * -nonative installs none: every event runs in the VM, which is the reference behaviour.
 *
 * The tables in natives_init are empty in this tree: every event runs in the VM.  To add a handler, write its
 * function and add a line to tab[] (an object's event) or stab[] (a script).  UT_NATIVE_HASH=1 prints the code
 * entry and hash of every table entry found; UT_NATIVE_HASH=2 also installs entries whose hash differs (only for
 * finding a hash: the game is then not the game).
 */
#include "gm.h"
#include "gfx.h"
#include "bi.h"
#include "dr.h"
#include "vmnum.h"
#include "opcodes.h"
#include "fdsincos.h"

typedef int (*NativeFn)(Instance *self);      /* 1 = done, 0 = let the VM run the event */
NativeFn *g_native;                           /* per code entry; NULL: none (vm.c) */
int g_native_off;                             /* -nonative */
unsigned long g_st_native, g_st_native_vm;    /* (-debug: events run in C, and left to the VM) */

/* an instance variable by key: the VM's lookup */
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
/* ---- variable names.  The names table of GAME.DAT (44 KB) is read when a name is looked up and dropped at the end of
 * that frame (data.c): so every name the handlers use is looked up once, at start-up, in one pass over the table
 * (vnames_init).  vnames: every name key_of and global_slot are asked for, in strcmp order.  A name that is missing
 * here is still found, the slow way (UT_NATIVE_HASH=1 says which). */
void game_var_slots(const char *const *names, int n, int (*slots)[3]);      /* data.c */
static const char *const vnames[] = {
    "a", "aa", "ac", "acon", "active", "aligncon", "alpha", "amt", "ang", "angspeed", "anim", "animchoice",
    "animspeed", "animtimer", "ano", "answer", "answered", "ar_shake", "arf", "arm", "arm1", "arm2", "arm_v", "arml",
    "armlsprite", "armory", "armr", "armrot", "armrsprite", "arms", "armx", "army", "atext", "atext2", "b", "bb",
    "bbsiner", "bcon", "beam", "blend2", "blend3", "blk", "bmenuno", "boastmode", "bodyfader", "bodyimg", "bodyopen",
    "bodypic", "boff", "booky", "booky2", "bt", "btimer", "burston", "c", "canquit", "cc", "centerx", "centery",
    "charname", "checkhp", "cl", "cntr", "coff", "col", "col_o", "color", "con", "control_new_state",
    "control_pressed", "control_state", "correct", "counter", "cry", "curgr", "curtype", "curx", "d", "dark",
    "darkamt", "darker", "darker_x", "darkmode", "dcon", "dd", "debug", "debug_r", "desperate", "disappear", "dn",
    "dodraw", "down", "dr", "drawbinfo", "drawhp", "drawrect", "ds1", "ds2", "dsf", "edge", "endface", "eye",
    "eyetimer", "face", "face_set", "facechange", "facechoice", "faceemotion", "faceno", "facetype", "factor", "fade",
    "fadewhite", "fakeanim", "fall", "falpha", "finishedreading", "flag", "flash", "fog_alpha", "fog_r", "frozen",
    "ftimer", "gen", "gg", "glove", "gloveang", "goalsize", "gold", "graze", "grchange", "grgr", "growth", "growth2",
    "growth3", "h", "h0", "hairrot", "halt", "hand", "hand1pic", "hand2pic", "headpic", "heady", "heartdead", "heel",
    "hh", "hp", "hpwrite", "ht_a", "ht_b", "ht_c", "htextscale", "hue", "huer", "hurt", "hurtface", "i", "idealborder",
    "idealrot", "idealx", "idealy", "idle", "idle_time", "image", "inita", "introcon", "ioff", "j", "j_ch", "jt", "l",
    "language", "lastx", "laugh", "laughtimer", "left", "legh", "legl", "leglh", "leglsprite", "legmode", "legr",
    "legrh", "legrsprite", "line", "ll", "loadtimer", "lside", "lsin", "lv", "magicfactor", "magicfactor2",
    "magicfactor3", "maxhp", "maximum", "maxnum", "md", "mega", "memorymode", "mettamt", "mnfight", "mode", "moveme",
    "movetype", "moving", "msg", "msin", "msin2", "msin3", "my_hp", "my_inv", "myalpha", "myblend", "mychar",
    "mycolor", "mydata", "myfight", "myfont", "myinteract", "myread", "myvapor", "myx", "myy", "noarm", "noleg",
    "novel_armor", "nowy", "num", "nx_factor", "ny_factor", "o_o", "o_ob", "offangle", "offs", "offs2", "offv",
    "offv2", "offx", "offx2", "offy", "offy2", "on", "onoff", "oo", "op", "originalstring", "osflavor", "ourang",
    "overnoiser", "pantsy", "parent", "part", "partx", "party", "pause", "paused", "pauser", "pd", "phase", "plot",
    "pour", "prevgr", "ps", "psfx", "purple", "purple2", "purpletime", "qno", "quit", "r", "r_al", "r_break",
    "r_siner", "radi", "radi_s", "radius", "ratings", "ratingsy", "relx", "rely", "right", "rot", "rotbonus",
    "rotspeed", "rotto", "rotx", "roty", "rp", "rpy", "rq", "rq_s", "rq_v", "rr", "rr2", "rside", "rsin", "rspeed",
    "rx", "ry", "s", "s_f", "s_f2", "s_f3", "savetimer", "sf", "shake", "shakeboy", "shaker", "shakify", "shoesy",
    "shudder", "side", "siner", "siner2", "sinerfactor", "sineron", "sinert", "sinvalue", "size", "sizefactor", "skip",
    "slower", "snowx", "snowy", "soul_rescue", "spacing", "spec", "spec_rtimer", "specialnormal", "ss", "ssx", "ssx2",
    "ssx3", "ssy", "started", "starx", "stary", "stringpos", "stsp", "sv", "t", "target", "terminal", "text_data_en",
    "text_data_ja", "textspeed", "thiscolor", "thisv", "time", "timeloss", "trail", "try_down", "try_left",
    "try_right", "try_up", "tt", "turns", "turntimer", "turnturn", "tvmode", "txtsize", "type", "typer", "u_gen",
    "ucon", "up", "vspacing", "vtext", "vtextscale", "vv", "w", "w0", "wd", "width", "word", "wp", "writingx",
    "writingxend", "writingy", "ww", "x1", "x2", "x_color", "xbonus", "xnow", "xoffl", "xoffr", "xox", "xprev", "xr",
    "xx", "xxa", "xxb", "xxx", "y1", "y2", "ybonus", "ynow", "yoff", "yoff2", "yoffl", "yoffr", "yoy", "yprev", "ysin",
    "ysin2", "ysin3", "yy", "yya", "yyb", "yyy",
};
#define NVNAMES ((int)(sizeof vnames / sizeof vnames[0]))
static int vslots[NVNAMES][3];
static int vnames_ok;
static void vnames_init(void) {
    int k;
    if (vnames_ok) return;
    for (k = 1; k < NVNAMES; k++)
        if (strcmp(vnames[k - 1], vnames[k]) >= 0) fatal("natives.c vnames: %s is out of order", vnames[k]);
    game_var_slots(vnames, NVNAMES, vslots);
    vnames_ok = 1;
}
/* the slots of a name (up to three; -1: none), NULL if the name is not in vnames */
static const int *vname_slots(const char *name) {
    int lo = 0, hi = NVNAMES - 1;
    if (!vnames_ok) vnames_init();
    while (lo <= hi) {
        int m = (lo + hi) >> 1, c = strcmp(name, vnames[m]);
        if (!c) return vslots[m];
        if (c < 0) hi = m - 1; else lo = m + 1;
    }
    if (getenv("UT_NATIVE_HASH")) fprintf(stderr, "[native] variable name %s is not in vnames\n", name);
    return NULL;
}
/* the variable key of a game variable name (its first slot's), -1 if the game has none */
static int key_of(const char *name) {
    const int *v = vname_slots(name);
    int s = v ? v[0] : game_var_slot(name);
    return s < 0 ? -1 : VAR_KEY(s);
}
/* The slot of the global variable `name`, -1 if the game has none or it cannot be told yet.  A name the game uses both
 * for a global and for an instance variable has a slot for each (charname, hp, lv ..): the global's is the one whose
 * global holds a value.  (So: asked when the game runs, not at start-up.) */
int game_var_slot_n(const char *name, int n);       /* data.c */
static int global_slot(const char *name) {
    const int *v = vname_slots(name);
    int k, s, first = -1, found = -1, n = 0;
    for (k = 0; k < 3 && (s = v ? v[k] : game_var_slot_n(name, k)) >= 0; k++) {
        if (first < 0) first = s;
        n++;
        if (g_globals[s].type != VT_UNDEF) { if (found >= 0) return -1; found = s; }
    }
    return n == 1 ? first : found;
}

/* ------------------------------------------------------------ faster typing (an option, off by default)
 * -fasttext N, set-up "Typing": when a writer's letter step (its Alarm 0) has run and set the next one textspeed
 * steps away - no pause, no halt - the step is run again at once: once more (N = 1, two letters a tick) or until the
 * page's end or a pause (N = 2, a page at once; at the end Alarm 0 returns without setting itself again).  The extra
 * steps neither play nor stop a sound (bi_sys.c g_snd_mute), so the first letter's blip plays as before.  The game's
 * timing changes (text done sooner): an option for slow PCs.  The writer's own event does the work. */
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

/* ------------------------------------------------------------ what the handlers share */
/* (tests) -DUT_NATIVE_PLAIN: the handlers draw call by call - no ops of their own in the frame record, no row blits,
 * nothing left out for being off the target: the pictures must be the same */
#ifdef UT_NATIVE_PLAIN
#define NATIVE_OPS 0
#else
#define NATIVE_OPS 1
#endif
int collide_inst_circle_p(Instance *a, double cx, double cy, double rad, int prec);    /* collide.c */
int inst_far_apart(Instance *a, Instance *b);                                          /* collide.c */
void vm_arr_set_real(RValue *c, int idx, double d);                                    /* vm.c */

static const double d_zero = 0.0, d_one = 1.0;
#define INL static inline __attribute__((always_inline))
/* two numbers as the VM compares them */
INL int num_eq(const double *v, const double *k) { return cmp3_d(v, k) == 0; }
INL int num_gt(const double *v, const double *k) { return cmp3_d(v, k) > 0; }
INL int num_lt(const double *v, const double *k) { return cmp3_d(v, k) < 0; }
/* (double)n, from the bits when small (gm.h int_dbl): a conversion is a library call of the no-FPU program */
#if UT_INT_DBLOPS
INL double tx_dbl(int n) { return (unsigned)(n + SMALL_INT_MAX) <= 2u * SMALL_INT_MAX ? int_dbl(n) : (double)n; }
#else
INL double tx_dbl(int n) { return (double)n; }
#endif
/* v == 1 and v > 1 so: the exact 0 and 1, which most such variables hold, decided at once */
INL int num_is1(const double *v) {
    uint32_t hi = DBL_HI(v);
    if (!DBL_LO(v)) { if (hi == 0x3FF00000u) return 1; if (!hi) return 0; }
    return cmp3_d(v, &d_one) == 0;
}
INL int num_gt1(const double *v) {
    uint32_t hi = DBL_HI(v);
    if (!DBL_LO(v) && (hi == 0x3FF00000u || !hi)) return 0;
    return cmp3_d(v, &d_one) > 0;
}
/* v == 0 so: the exact 0 and 1 decided at once */
INL int num_is0(const double *v) {
    uint32_t hi = DBL_HI(v);
    if (!DBL_LO(v)) { if (!hi) return 1; if (hi == 0x3FF00000u) return 0; }
    return cmp3_d(v, &d_zero) == 0;
}
/* the first instance of object obj (an index below G.nobj), as inst_resolve_first gives it: mostly the head of the
 * object's own list */
INL Instance *first_of(int obj) {
    const Object *o = &G.obj[obj];
    Instance *in = o->first;
    if (o->pre == o->post && in && !in->marked && in->active) return in;
    return inst_resolve_first(obj);
}
/* The instances a collision function tests for object obj, as inst_collect lists them.  Mostly an object has one
 * instance and no child objects: then *one is that instance (NULL if it is destroyed or deactivated: nothing to
 * test), the result is -1 and there is no list.  Else the result is inst_collect's count and *list its list (to be
 * freed with inst_free_list). */
static int coll_list(int obj, Instance **one, Instance ***list) {
    const Object *o = &G.obj[obj];
    *list = NULL;
    if (o->pre == o->post && o->first == o->last) {
        Instance *in = o->first;
        *one = in && !in->marked && in->active ? in : NULL;
        return -1;
    }
    *one = NULL;
    return inst_collect(obj, list);
}
/* a variable's entry = the number d (what it held is released; its key stays) */
static inline void var_num(RValue *e, double d) {
    if (e->type != VT_REAL) { rv_release(e); e->type = VT_REAL; }
    e->r = d;
}

/* a family's variables looked up for an instance (gm.h nv_ok): nk keys, -1 = the game has no such name */
static void nv_fill(Instance *in, int who, const int *keys, int nk) {
    int k;
    for (k = 0; k < 4; k++) in->nv_v[k] = k < nk && keys[k] >= 0 ? ivar(in, keys[k]) : NULL;
    in->nv_e0 = in->vars.e;
    in->nv_tag = NV_TAG(who, in);
}

/* a loop "for (n = n0; n < lim; n += 1)" as the VM runs it: the first n for which n < lim is false (lim within
 * +-1e6; the comparison's tolerance decides next to a whole number) */
static int loop_end(int n0, double lim) {
    int n = (int)ceil(lim);
    for (;;) { double t = n; if (cmp3_d(&t, &lim) < 0) n++; else break; }
    while (n > n0) { double t = n - 1; if (cmp3_d(&t, &lim) < 0) break; n--; }
    return n < n0 ? n0 : n;
}

/* What a draw call can leave out: the room rectangle outside which something that reaches at most `reach` room units
 * from a point draws nothing on the current target, with `margin` target pixels to spare (0: not known - the scale is
 * not a plain positive one, or it is the Flowey fight, whose own picture follows every call).  A point with a NaN is in no rectangle's
 * outside: the tests are written so that it is drawn. */
extern int g_lcell_on, g_ffast_on, g_null_render;
static int view_room_box(double margin, double reach, double *x0, double *y0, double *x1, double *y1) {
#ifdef UT_NATIVE_PLAIN
    return 0;
#endif
    if (g_lcell_on || g_ffast_on || !(g_xs > 0.01 && g_xs < 100 && g_ys > 0.01 && g_ys < 100)) return 0;
    if (!(g_xo > -1e7 && g_xo < 1e7 && g_yo > -1e7 && g_yo < 1e7)) return 0;
    *x0 = (-margin - g_xo) / g_xs - reach;
    *x1 = (T.w + margin - g_xo) / g_xs + reach;
    *y0 = (-margin - g_yo) / g_ys - reach;
    *y1 = (T.h + margin - g_yo) / g_ys + reach;
    return 1;
}

/* the variable with this key is an array of at least nr rows of nc numbers each, held by this variable alone: its
 * rows (row[i] = the first index i), else 0 */
static int num_rows(Instance *in, int key, int nr, int nc, RValue **row) {
    RValue *e = key >= 0 ? ivar(in, key) : NULL;
    GMArray *a;
    int i, j, t = 0;
    if (!e || e->type != VT_ARR) return 0;
    a = e->a;
    if (a->ref != 1 || a->nrows < nr) return 0;
    for (i = 0; i < nr; i++) {
        const RValue *v = a->rows[i].v;
        if (a->rows[i].len < nc) return 0;
        for (j = 0; j < nc; j++) t |= v[j].type;
        row[i] = a->rows[i].v;
    }
    return t == VT_REAL;
}

/* ------------------------------------------------------------ spec 037: obj_snowfloor, Draw (the snow puzzle's dots)
 * 25 dots a field: each drawn, tested against the player and, once hit, pushed away from the player for a few frames.
 * The player's instances and boxes are the same for all 25 (nothing moves here); a dot wholly off the target, or on
 * a skipped frame, draws nothing and gets no draw call.  With the simple snow (g_snow_simple) a field's dots are one
 * prim_dots call. */
static struct { int init, mainchara, snowx, snowy, dodraw, moveme, xx, yy, moving, flag; } sf;
static int native_snowfloor_draw(Instance *self) {
    RValue *sx[5], *sy[5], *dd[5], *mm[5], *xx, *yy, *mv, *fl, *f64;
    Instance *pl, *one, **list;
    double dots[50], bl = 0, br = 0, bt = 0, bb = 0, plx0 = 0, plx1 = 0, ply0 = 0, ply1 = 0;
    double vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0;
    int i, j, n, nd = 0, moving, simple = g_snow_simple, cull, draw = !g_null_render;
    if (!sf.init) {
        sf.init = 1;
        sf.mainchara = find_object("obj_mainchara");
        sf.snowx = key_of("snowx"); sf.snowy = key_of("snowy"); sf.dodraw = key_of("dodraw"); sf.moveme = key_of("moveme");
        sf.xx = key_of("xx"); sf.yy = key_of("yy"); sf.moving = key_of("moving");
        sf.flag = global_slot("flag");
    }
    if (sf.mainchara < 0 || sf.flag < 0 || sf.xx < 0 || sf.yy < 0) return 0;
    if (!num_rows(self, sf.snowx, 5, 5, sx) || !num_rows(self, sf.snowy, 5, 5, sy) ||
        !num_rows(self, sf.dodraw, 5, 5, dd) || !num_rows(self, sf.moveme, 5, 5, mm)) return 0;
    xx = ivar(self, sf.xx); yy = ivar(self, sf.yy);
    if (!xx || !yy) return 0;
    pl = inst_resolve_first(sf.mainchara);
    if (!pl || !real_var(pl, sf.moving, &mv)) return 0;
    fl = &g_globals[sf.flag];
    if (fl->type != VT_ARR || fl->a->nrows < 1 || fl->a->rows[0].len <= 64 || fl->a->rows[0].v[64].type != VT_REAL) return 0;
    moving = num_is1(&mv->r);
    if (moving) {
        /* the player's box, as bbox_left .. bbox_bottom read it */
        BBox b;
        if (inst_bbox(pl, &b)) { bl = b.l; br = b.r; bt = b.t; bb = b.b; }
        else { bl = br = pl->x; bt = bb = pl->y; }
    }
    /* collision_circle's instances: the same over the whole event (nothing is created or destroyed here) */
    n = coll_list(sf.mainchara, &one, &list);
    if (n < 0 && one && (one == self || !inst_bbox_cached(one))) one = NULL;      /* (not tested, or it has no box: no hit) */
    if (one) {
        /* one player with a box: a dot more than its radius and a pixel away from the box misses it */
        inst_bc_dbl(one);
        plx0 = one->bc_l - 4; plx1 = one->bc_r + 5; ply0 = one->bc_t - 4; ply1 = one->bc_b + 5;
    }

    g_draw_color = 16777215u;
    cull = view_room_box(8, 4, &vx0, &vy0, &vx1, &vy1);
    for (j = 0; j < 5; j++)
        for (i = 0; i < 5; i++) {
            double *X = &sx[i][j].r, *Y = &sy[i][j].r, *M = &mm[i][j].r;
            int hit = 0, k;
            /* (a dot that is wholly off the target draws nothing: left out) */
            if (draw && num_is1(&dd[i][j].r) && (!cull || !(*X < vx0 || *X > vx1 || *Y < vy0 || *Y > vy1))) {
                if (simple) { dots[2 * nd] = *X; dots[2 * nd + 1] = *Y; nd++; }
                else prim_circle(*X, *Y, 2.8, g_draw_color, g_draw_alpha, 0);
            }
            if (n < 0) {
                if (one && *X > plx0 && *X < plx1 && *Y > ply0 && *Y < ply1) hit = collide_inst_circle_p(one, *X, *Y, 2, 0);
            } else
                for (k = 0; k < n && !hit; k++)
                    if (list[k] != self) hit = collide_inst_circle_p(list[k], *X, *Y, 2, 0);
            if (hit) *M = floor(gm_random(4)) + 2;
            if (num_gt1(M)) {
                if (moving) {
                    double x = *X, y = *Y, m = *M, r;
                    if (R.index == 57) {
                        /* (global.flag is looked at again: the write below may have copied a shared array) */
                        f64 = &fl->a->rows[0].v[64];
                        if (f64->type == VT_REAL && num_eq(&f64->r, &d_zero)) vm_arr_set_real(fl, 64, -1);
                    }
                    if (num_gt(&bl, &x)) x = x - m;
                    if (num_lt(&br, &x)) x = x + m;
                    if (num_gt(&bt, &y)) y = y - m;
                    if (num_lt(&bb, &y)) y = y + m;
                    r = gm_random(m);
                    x = x + ((r - (m / 2)) / 2);
                    r = gm_random(m);
                    y = y + ((r - (m / 2)) / 2);
                    *X = x; *Y = y;
                }
                *M = *M - 1;
            }
        }
    if (list) inst_free_list(list);
    if (simple && nd) prim_dots(dots, nd, 2.8, g_draw_color, g_draw_alpha);
    var_num(xx, 0);
    var_num(yy, 5);
    return 1;
}

/* ------------------------------------------------------------ spec 059: obj_fogmaker, Draw (the fog room), Scenery: Reduced
 * The game's fog is 39 translucent pieces at a strength that follows the player's x: every pixel of the view blended
 * anew on every frame of a walk.  With Scenery: Reduced the fog is shown at a strength in eighths and its texture stays
 * while that strength stays: mostly a frame's fog is the last frame's.  The game's variables change as always. */
extern int g_lite;
static struct { int init, mainchara, dr, fog_r, fog_alpha, s, i, j, plot; int have, id, e; double r; } fg;
static int native_fogmaker_draw(Instance *self) {
    static const double d3 = 3, d80 = 80, d99 = 99;
    RValue *dr, *fr, *fa, *sv, *vi, *vj, *plot;
    Instance *pl = NULL;
    double fog_r1;
    int e, s0;
    if (!g_lite) return 0;
    if (!fg.init) {
        fg.init = 1;
        fg.mainchara = find_object("obj_mainchara");
        fg.dr = key_of("dr"); fg.fog_r = key_of("fog_r"); fg.fog_alpha = key_of("fog_alpha"); fg.s = key_of("s");
        fg.i = key_of("i"); fg.j = key_of("j");
        fg.plot = global_slot("plot");
    }
    if (fg.mainchara < 0 || fg.plot < 0 || fg.i < 0 || fg.j < 0) return 0;
    if (!real_var(self, fg.dr, &dr) || !real_var(self, fg.fog_r, &fr) || !real_var(self, fg.fog_alpha, &fa) ||
        !real_var(self, fg.s, &sv)) return 0;
    vi = ivar(self, fg.i); vj = ivar(self, fg.j);
    plot = &g_globals[fg.plot];
    if (!vi || !vj || plot->type != VT_REAL) return 0;
    s0 = num_eq(&sv->r, &d_zero);
    if (s0 && !(pl = inst_resolve_first(fg.mainchara))) return 0;

    dr->r = dr->r + 1;
    if (num_gt(&dr->r, &d3)) { fr->r = fr->r + 1; dr->r = 0; }
    if (s0) fa->r = pl->x / 440;
    if (num_gt(&fa->r, &d_one) && s0 && num_gt(&plot->r, &d99)) fa->r = 1 + (1 - fa->r);
    fog_r1 = fr->r;

    /* the strength in eighths, and the texture offset it keeps */
    if (!(fa->r > 0)) e = 0;
    else if (fa->r >= 1) e = 8;
    else {
        e = (int)floor(fa->r * 8 + 0.5);
        if (e < 0) e = 0;
        if (e > 8) e = 8;
    }
    if (!fg.have || fg.id != self->id || fg.e != e) { fg.have = 1; fg.id = self->id; fg.e = e; fg.r = fog_r1; }
    if (e > 0 && !g_null_render) {
        double alpha = e == 8 ? 1.0 : e * 0.125, vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0;
        int ab = g_alphablend, i, j, cull = view_room_box(8, 0, &vx0, &vy0, &vx1, &vy1);
        if (ab) g_alphablend = ab | 2;      /* blended, not dithered (gfx.h DITHER_ALPHA) */
        for (j = 0; j < 3; j++) {
            if (cull && (j * 80 + 80 < vy0 || j * 80 > vy1)) continue;      /* (a piece wholly off the target: nothing) */
            for (i = 0; i < 13; i++) {
                if (cull && (i * 80 + 80 < vx0 || i * 80 > vx1)) continue;
                draw_sprite_general(2032, 0, fg.r, 0, 80, 80, i * 80, j * 80, fg.r, 0, 1, 1, 0, 0xFFFFFF, alpha);
            }
        }
        g_alphablend = ab;
    }
    var_num(vi, 0);
    var_num(vj, 3);
    if (cmp3_d(&fr->r, &d80) >= 0) fr->r = fr->r - 80;
    return 1;
}

/* ------------------------------------------------------------ spec 040: obj_hotlandparalava, Draw (Hotland's lava)
 * Five rows of 20-pixel pieces across the whole room, each row moving at its own speed.  The rows' counters change as
 * the event changes them; of the pieces only those that can reach the target are drawn, and while the frame is
 * recorded a row is one op (dr.c dr_op_srow).  Scenery: Reduced: the rows are drawn where they were at the start of
 * the second (the state is the same). */
extern Instance *g_draw_inst;
extern uint8_t *g_lite_alpha;
/* (gfx.c draw_sprite_ext: -lite draws some objects' sprites at a steady alpha) */
static inline int lite_alpha_plain(void) {
    return !g_lite_alpha || !g_draw_inst || (unsigned)g_draw_inst->obj >= (unsigned)G.nobj || !g_lite_alpha[g_draw_inst->obj];
}
#define SPR_HOTLANDLAVA 1966
static struct { int init, xx, maximum, i, lastx; } hl;
static int native_paralava_draw(Instance *self) {
    static const double spd[5] = {0.25, 0.5, 0.8, 0.9, 1}, dep[5] = {80, 68, 54, 38, 20}, d20 = 20;
    RValue *xa, *vmax, *vi, *vlast, *xv;
    double maximum, max1, lastx = 0, vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0;
    int r, nend, cull, draw = !g_null_render && SPR_HOTLANDLAVA < G.nspr, rec, sw = 0, sh = 0, sox = 0, soy = 0;
    if (!hl.init) {
        hl.init = 1;
        hl.xx = key_of("xx"); hl.maximum = key_of("maximum"); hl.i = key_of("i"); hl.lastx = key_of("lastx");
    }
    if (hl.xx < 0 || hl.maximum < 0 || hl.i < 0 || hl.lastx < 0) return 0;
    vmax = ivar(self, hl.maximum); vi = ivar(self, hl.i); vlast = ivar(self, hl.lastx); xa = ivar(self, hl.xx);
    if (!vmax || !vi || !vlast || !xa || xa->type != VT_ARR || xa->a->ref != 1 || xa->a->nrows < 1 || xa->a->rows[0].len < 5)
        return 0;
    xv = xa->a->rows[0].v;
    if ((xv[0].type | xv[1].type | xv[2].type | xv[3].type | xv[4].type) != VT_REAL) return 0;
    maximum = (double)R.w / 20;
    if (!(maximum > -1e6 && maximum < 1e6)) return 0;

    var_num(vmax, maximum);
    max1 = maximum + 1;
    /* the pieces are n = -1, 0, 1 .. while n < maximum + 1 as the VM compares: nend = the first n that is not */
    nend = loop_end(-1, max1);
    cull = draw && view_room_box(8, 0, &vx0, &vy0, &vx1, &vy1);
    rec = NATIVE_OPS && dr_rec && T.pix == g_screen.pix && lite_alpha_plain();
    if (draw) { const Sprite *sp = &G.spr[SPR_HOTLANDLAVA]; sw = sp->w; sh = sp->h; sox = sp->ox; soy = sp->oy; }
    for (r = 0; r < 5; r++) {
        RValue *x = &xv[4 - r];
        double xk, y = (double)R.h - dep[r];
        x->r = x->r + spd[r];
        xk = x->r;
        if (nend > -1) lastx = (double)(nend - 1) * 20 + xk;
        if (draw && nend > -1 && !(cull && (y - soy + sh < vy0 || y - soy > vy1))) {
            /* -lite: where the row was at the start of this second */
            double xq = g_lite ? (double)((int)((g_frame / 30) * (uint32_t)(r + 1) % 20)) : xk;
            double a = r == 0 ? 0.5 : r == 1 ? 0.75 : g_draw_alpha;
            int na = -1, nb = nend, n;
            if (cull) {
                /* piece n's box is [n * 20 + xq - ox, .. + w): the n whose box can reach the target, one to spare */
                double fa = (vx0 + sox - sw - xq) / 20, fb = (vx1 + sox - xq) / 20;
                if (fa > -1e7 && fa < 1e7 && fb > -1e7 && fb < 1e7) {
                    int ia = (int)floor(fa) - 1, ib = (int)floor(fb) + 2;
                    if (ia > na) na = ia;
                    if (ib < nb) nb = ib;
                }
            }
            if (nb > na) {
                if (rec) dr_op_srow(SPR_HOTLANDLAVA, 0, xq, na, nb - na, 20, y, 0xFFFFFF, a);
                else for (n = na; n < nb; n++) draw_sprite_ext(SPR_HOTLANDLAVA, 0, (double)n * 20 + xq, y, 1, 1, 0, 0xFFFFFF, a);
            }
        }
        if (cmp3_d(&x->r, &d20) >= 0) x->r = x->r - 20;
    }
    var_num(vi, (double)nend);
    if (nend > -1) var_num(vlast, lastx);
    return 1;
}

/* ------------------------------------------------------------ spec 054: obj_true_lavawaver, Draw, Scenery: Reduced
 * Hotland's wavy lava: the sprite as 20 strips of 2 rows, each shifted by a sine and repeated in a 4 x 8 grid (640 sprite
 * parts), and a shade over the view.  With Scenery: Reduced the waves stand still for 30 frames and the shade is
 * steady; the 640 parts are one op of the frame record (dr.c dr_op_user), drawn again only when the waves move on or
 * something crosses them. */
double gm_trig(int fn, double x);                   /* bi_core.c: the builtins' sin (0) and cos (1) */
static uint32_t code_hash(int ci);
static int script_code(const char *name);
static int script_is(const char *name, uint32_t hash) {
    int ci = script_code(name);
    return ci >= 0 && code_hash(ci) == hash;
}
typedef struct { int spr, pad; double sub, x, y, sw, A, boff, coff, P; } WaveKey;
static void lavawaver_paint(const void *key) {
    const WaveKey *k = (const WaveKey *)key;
    const Sprite *sp;
    double A = k->A, vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0;
    int cull, fast = 0, iy = 0, ixo = 0, iyo = 0, isw, gid = -1, r, g, f;
    if (g_null_render || k->spr < 0 || k->spr >= G.nspr) return;
    sp = &G.spr[k->spr];
    cull = view_room_box(8, 0, &vx0, &vy0, &vx1, &vy1);
    /* whole pixels at view scale 1, opaque: a strip's four copies are one row of sprite copies (gfx.c blit_srow), the
     * whole sprite cut to the strip's two rows */
    if (UT_FIXED_PATHS && DBL_HI(&g_xs) == 0x3FF00000u && !DBL_LO(&g_xs) && DBL_HI(&g_ys) == 0x3FF00000u && !DBL_LO(&g_ys) &&
        dbl_get_int(&g_xo, &ixo) && dbl_get_int(&g_yo, &iyo) && dbl_get_int(&k->y, &iy) && dbl_get_int(&k->sw, &isw) &&
        isw == sp->w && DBL_HI(&k->P) == 0x3FF00000u && !DBL_LO(&k->P) && sp->nframes > 0 && k->sub >= 0 && k->sub < 1048576.0) {
        gid = sp->frames[(int)floor(k->sub) % sp->nframes];
        fast = gid >= 0;
    }
#ifdef UT_NATIVE_PLAIN
    fast = 0;
#endif
    for (r = 0; r < 40; r += 2) {
        double X, Xg, yy;
        int ix;
        A = A + 1;
        X = k->x + gm_trig(0, A / k->boff) * k->coff;
        if (fast && dbl_round_guard_any(&X, &ix) && ix > -100000 && ix < 100000) {
            int ok = 1, sv_on = gc_on, sv_x0 = gc_x0, sv_y0 = gc_y0, sv_x1 = gc_x1, sv_y1 = gc_y1;
            int cy0 = sv_on && sv_y0 > 0 ? sv_y0 : 0, cy1 = sv_on && sv_y1 < T.h ? sv_y1 : T.h;
            if (!sv_on) { gc_x0 = 0; gc_x1 = T.w; }
            gc_on = 1;
            for (f = 0; f < 8 && ok; f++) {
                int cy = iy + 40 * f + iyo, top = cy + r;
                gc_y0 = top > cy0 ? top : cy0;
                gc_y1 = top + 2 < cy1 ? top + 2 : cy1;
                if (gc_y0 >= gc_y1) continue;
                ok = blit_srow(k->spr, gid, ix + ixo, 100, 0, 4, cy, 256);
            }
            gc_on = sv_on; gc_x0 = sv_x0; gc_y0 = sv_y0; gc_x1 = sv_x1; gc_y1 = sv_y1;
            if (ok) continue;
            fast = 0;       /* (not a graphic blit_srow draws - it drew nothing: the parts one by one, from this strip on) */
        }
        for (g = 0, Xg = X; g < 4; g++, Xg = Xg + 100) {
            if (cull && (Xg + k->sw < vx0 || Xg > vx1)) continue;
            for (f = 0, yy = k->y + r; f < 8; f++, yy = yy + 40) {
                if (cull && (yy + 2 < vy0 || yy > vy1)) continue;
                draw_sprite_general(k->spr, k->sub, 0, r, k->sw, 2, Xg, yy, 0, r, 1, 1, 0, 0xFFFFFF, k->P);
            }
        }
    }
}
static struct { int init, ok, siner, coff, boff, a; } lw;
static int native_lavawaver_draw(Instance *self) {
    RValue *siner, *coff, *boff, *av;
    double A0, A, P = g_draw_alpha, vx, vy;
    int n;
    if (!g_lite) return 0;
    if (!lw.init) {
        lw.init = 1;
        lw.siner = key_of("siner"); lw.coff = key_of("coff"); lw.boff = key_of("boff"); lw.a = key_of("a");
        lw.ok = script_is("scr_true_lavawaver", 0x197B8EBFu) && script_is("ossafe_fill_rectangle", 0x35C38ABBu);
    }
    if (!lw.ok) return 0;
    if (!real_var(self, lw.siner, &siner) || !real_var(self, lw.coff, &coff) || !real_var(self, lw.boff, &boff) ||
        !real_var(self, lw.a, &av)) return 0;
    if (!dbl_nonzero(&boff->r)) return 0;

    siner->r = siner->r + 1;
    A0 = av->r + 3;
    av->r = A0;
    for (n = 0; n < 20; n++) av->r = av->r + 1;
    /* the phase drawn: held for 30 frames (it grows by 23 a frame) */
    A = A0;
    if (A0 >= -2147483648.0 && A0 <= 2147483647.0 && A0 == floor(A0)) {
        int back = 23 * (int)(g_frame % 30);
        if (A0 - back > -2000000) A = A0 + (double)(-back);
    }
    if (!g_null_render) {
        WaveKey k;
        memset(&k, 0, sizeof k);
        k.spr = self->sprite_index;
        k.sub = self->image_index;
        k.x = self->x; k.y = self->y;
        {
            RValue w = rv_real(0);
            bvar_get(self, BV_sprite_width, -1, &w);
            k.sw = w.r;
        }
        k.A = A; k.boff = boff->r; k.coff = coff->r; k.P = P;
        if (NATIVE_OPS && dr_rec && T.pix == g_screen.pix && k.spr >= 0 && k.spr < G.nspr) {
            double c = fabs(k.coff), bx0 = k.x - c, bx1 = k.x + c + 300 + fabs(k.sw), by1 = k.y + 320;
            double vx0, vy0, vx1, vy1;
            /* (wholly off the target: nothing to record) */
            if (!(view_room_box(8, 0, &vx0, &vy0, &vx1, &vy1) && (bx1 < vx0 || bx0 > vx1 || by1 < vy0 || k.y > vy1)))
                dr_op_user(lavawaver_paint, &k, (int)sizeof k, bx0, k.y, bx1, by1, DRU_CLIP | (P >= 1.0 ? 0 : DRU_BLEND));
        } else lavawaver_paint(&k);
    }
    /* the heat shade, steady */
    vx = R.view[0].x; vy = R.view[0].y;
    prim_rect(vx - 10, vy - 10, vx + 330, vy + 250, 0, 0.5, 0);
    g_draw_alpha = 1;
    g_draw_color = 0;
    return 1;
}

/* ------------------------------------------------------------ spec 055: obj_true_antiwaver, Draw, Scenery: Reduced
 * The dark bands along Hotland's lava edges: eight translucent black rectangles an instance.  With Scenery: Reduced
 * their strengths are steady (the game's change with siner), so a frame's bands are the last frame's. */
static struct { int init, ok, siner, i; } aw;
static int native_antiwaver_draw(Instance *self) {
    RValue *siner, *vi;
    double x1, x2, vx0, vy0, vx1, vy1;
    int k;
    if (!g_lite) return 0;
    if (!aw.init) {
        aw.init = 1;
        aw.siner = key_of("siner"); aw.i = key_of("i");
        aw.ok = script_is("scr_true_lavawaver", 0x197B8EBFu) && script_is("ossafe_fill_rectangle", 0x35C38ABBu);
    }
    if (!aw.ok || aw.i < 0) return 0;
    if (!real_var(self, aw.siner, &siner) || !(vi = ivar(self, aw.i))) return 0;

    siner->r = siner->r + 1;
    var_num(vi, 8);
    x1 = self->x;
    x2 = self->x + 20 * self->image_xscale;
    if (num_gt(&x1, &x2)) { double t = x1; x1 = x2; x2 = t; }
    /* (an instance wholly off the target draws nothing) */
    if (!g_null_render &&
        !(view_room_box(8, 2, &vx0, &vy0, &vx1, &vy1) && (x2 < vx0 || x1 > vx1 || self->y + 20 < vy0 || self->y - 19 > vy1))) {
        for (k = 0; k < 8; k++) {
            double y1 = (self->y + 16) - 5 * k, y2 = (self->y + 20) - 5 * k;
            if (num_gt(&y1, &y2)) { double t = y1; y1 = y2; y2 = t; }
            prim_rect(x1, y1, x2, y2, 0, 0.5 * (8 - k) / 8, 0);
        }
    }
    g_draw_color = 0;
    g_draw_alpha = 1;
    return 1;
}

/* ------------------------------------------------------------ spec 053: obj_hotlandrock_bg, Draw, Scenery: Reduced
 * Hotland's dark shade over the rock: one black rectangle over the room and a band every 40 rows, each darker than the
 * one above.  With Scenery: Reduced the first is a steady 0.3 (the game's pulses with siner), so the shade of a frame
 * is the last frame's.  A band wholly off the target draws nothing. */
static struct { int init, siner, maximum, i; } hr;
static int native_hotlandrock_draw(Instance *self) {
    RValue *siner, *vmax, *vi;
    double maximum, vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0, w10;
    int n, nend, cull;
    if (!g_lite) return 0;
    if (!hr.init) { hr.init = 1; hr.siner = key_of("siner"); hr.maximum = key_of("maximum"); hr.i = key_of("i"); }
    if (hr.maximum < 0 || hr.i < 0) return 0;
    if (!real_var(self, hr.siner, &siner) || !(vmax = ivar(self, hr.maximum)) || !(vi = ivar(self, hr.i))) return 0;
    maximum = (double)R.h / 40;
    if (!(maximum > -1e6 && maximum < 1e6)) return 0;

    siner->r = siner->r + 1;
    g_draw_color = 0;
    var_num(vmax, maximum);
    w10 = (double)R.w + 10;
    g_draw_alpha = 0.3;
    prim_rect(-10, -10, w10, (double)R.h + 10, g_draw_color, g_draw_alpha, 0);
    nend = loop_end(0, maximum);
    cull = !g_null_render && view_room_box(8, 2, &vx0, &vy0, &vx1, &vy1);
    for (n = 0; n < nend; n++) {
        double y1 = (double)n * 40, y2 = (double)n * 40 + 40;
        g_draw_alpha = (double)n / maximum;
        if (cull && (y2 < vy0 || y1 > vy1)) continue;
        prim_rect(-10, y1, w10, y2, g_draw_color, g_draw_alpha, 0);
    }
    var_num(vi, (double)nend);
    g_draw_alpha = 1;
    return 1;
}

/* ------------------------------------------------------------ spec 035: obj_base_writer, Draw (every text box's letters)
 * The event reads the writer's text up to the letter typed last, one code at a time: colours, the face, new lines,
 * the end of a page - and each letter drawn where the pen is, shaken by two random numbers.
 * The still text option (-stilltext, and Scenery: Reduced) draws the letters without the shake; the random numbers
 * are drawn all the same, so the game goes on as before. */
extern Instance *g_wr_still_inst;               /* bvars.c */
void vm_still_motion(int on);                   /* vm.c */
enum { W_VTEXT, W_WRITINGX, W_WRITINGY, W_WRITINGXEND, W_VSPACING, W_MYX, W_MYY, W_STRINGPOS, W_MYCOLOR, W_SHAKE,
       W_MYFONT, W_HALT, W_HTEXTSCALE, W_VTEXTSCALE, W_SPACING, W_N };
static struct { int init, ok, k[W_N], ostr, language, typer, faceemotion, facechoice, facechange; } wr;
/* the still text option applies to a writer in this room */
static int wr_still_opt(void) { return g_lite || g_text_still == 2 || (g_text_still == 1 && gfx_room_battle()); }
static inline uint32_t wr_col(double v) {                  /* (draw_set_color's) */
    int n;
    if (UT_FIXED_PATHS && dbl_get_int(&v, &n)) return (uint32_t)n & 0xFFFFFF;            /* (a whole number: the same) */
    return (uint32_t)(int64_t)v & 0xFFFFFF;
}
/* v / 2 for a double: the exponent one less for a normal number that stays normal (exact), else the division */
static inline double dhalf(double v) {
    uint64_t b = dbits(v);
    const unsigned e = (unsigned)(b >> 52) & 0x7FF;
    if (UT_FIXED_PATHS && e > 1u && e < 0x7FFu) { b -= 1ull << 52; memcpy(&v, &b, 8); return v; }
    return v / 2;
}
/* 0 + v: v, but +0 for a -0 */
static inline double zero_plus(double v) {
    if (UT_FIXED_PATHS) return dbits(v) == 0x8000000000000000ull ? 0.0 : v;
    return 0 + v;
}
/* floor(v d + 0.5) / d for d = 1 or 2 (dpow12): the rounding of v d to a whole number from its bits (dbl_round_int: also
 * where the double sum + 0.5 rounds up), the quotient exact; else the doubles */
static inline double wr_pen(double v, double d, int dpow12) {
    int n;
    if (UT_FIXED_PATHS && dpow12) {
        const int one = dbits(d) == 0x3FF0000000000000ull;          /* d 1, else 2 */
        uint64_t b = dbits(v);
        const unsigned e = (unsigned)(b >> 52) & 0x7FF;
        double w = v;
        if (!one) {                                                  /* v * 2: the exponent one more (exact) */
            if (!(e > 0u && e < 0x7FEu)) return floor(v * d + 0.5) / d;
            b += 1ull << 52;
            memcpy(&w, &b, 8);
        }
        if (dbl_round_int(&w, &n)) {
            const double r = one ? tx_dbl(n) : dhalf(tx_dbl(n));
            SELFCHECK(dbl_same(&r, &(double){floor(v * d + 0.5) / d}), "shaken pen");
            return r;
        }
    }
    return floor(v * d + 0.5) / d;
}
/* a + b: whole numbers below 2^21 (no -0: bits_get_int) added as integers - the double sum is the same number, a 0
 * +0 in both - else the double sum (a waving letter's pen and turn: soft float without a 387) */
static inline double add_whole(double a, double b) {
    int x, y;
    if (UT_FIXED_PATHS && dbl_get_int(&a, &x) && dbl_get_int(&b, &y)) {
        SELFCHECK(dbl_same(&(double){a + b}, &(double){tx_dbl(x + y)}), "whole sum");
        return tx_dbl(x + y);
    }
    return a + b;
}
static void wr_global_num(int slot, double d) {
    RValue t = rv_real(d);
    rv_assign(&g_globals[slot], &t);
}
/* ---- kept letters.  A text that stands still records the same ops every frame.  When a writer's event has run twice
 * with everything it reads the same (WrKey, the text), the ops of the second run are kept with the event's results;
 * from then on, while all of it stays the same, they are appended again (dr.c dr_run_put), the generator moved by the
 * calls the letters would make, and the results set.  Only when the frame is recorded plainly, and the letters land
 * where later frames would put them too: drawn still, or shaken by at most half a pixel about whole pens at d = 1
 * (the offsets then round away). */
void gm_random_skipn(unsigned n);                       /* value.c */
void gm_random_skip(void);
typedef struct {
    Instance *in; const uint8_t *tpix;
    void (*drawfn)(double, double, const char *, double, double, double, uint32_t, double);
    double writingx, writingy, vspacing, writingxend, mycolor, myfont, hts, vts, spacing, shake, alpha, d, xo, yo, xs, ys;
    int id, P, len, papyrus, still, tw, th, ablend, dither, halign, valign, glyph, lrtext, thin, bubble, room;
} WrKey;
typedef struct {
    int valid, saved;               /* a key is here; the run and the results are */
    uint32_t used;                  /* the frame it was last looked at */
    WrKey k;
    unsigned char S[256];
    DrRun *run;
    int nletters, nsigns, halt_set, fe_set, fc_set, font;
    uint32_t col;
    double myx, myy, mycolor, halt, fe, fc;
} WrKeep;
#define WR_KEEP 4
static WrKeep wr_keep[WR_KEEP];
extern int g_lr_text, g_thin_text, g_w200_glyph, g_dither_alpha;
static WrKeep *wr_keep_find(Instance *in, int make) {
    WrKeep *old = &wr_keep[0];
    int i;
    for (i = 0; i < WR_KEEP; i++) {
        if (wr_keep[i].valid && wr_keep[i].k.in == in && wr_keep[i].k.id == in->id) return &wr_keep[i];
        if (!wr_keep[i].valid || (old->valid && wr_keep[i].used < old->used)) old = &wr_keep[i];
    }
    if (!make) return NULL;
    old->valid = old->saved = 0;
    return old;
}
static int native_writer_draw(Instance *self) {
    static const char *const nm[W_N] = {"vtext", "writingx", "writingy", "writingxend", "vspacing", "myx", "myy", "stringpos",
        "mycolor", "shake", "myfont", "halt", "htextscale", "vtextscale", "spacing"};
    static const double d38 = 38, d18 = 18, d8 = 8, d9 = 9;
    RValue *v[W_N], *os, *lang, *typer;
    const unsigned char *S;
    double shake, d, vw, wx, wxe, vsp, spc, hts, vts;
    int i, n, P, len, still, papyrus, font, keepable, landed = 1, nletters = 0, nsigns = 0, halt_set = 0, fe_set = 0, fc_set = 0;
    int n0 = 0;
    int wave;
    int dpow12;
    double fe = 0, fc = 0;
    uint32_t u0 = 0;
    WrKey key;
    WrKeep *kp = NULL;
    if (g_wr_still_inst) { g_wr_still_inst = NULL; vm_still_motion(0); }
    if (!wr.init) {
        wr.init = 1;
        wr.ok = script_is("SCR_NEWLINE", 0x0DD49B20u) && script_is("scr_setfont", 0xE4CC76D6u);
        for (i = 0; i < W_N; i++) if ((wr.k[i] = key_of(nm[i])) < 0) wr.ok = 0;
        wr.ostr = key_of("originalstring");
        wr.language = global_slot("language"); wr.typer = global_slot("typer");
        wr.faceemotion = global_slot("faceemotion"); wr.facechoice = global_slot("facechoice");
        wr.facechange = global_slot("facechange");
        if (wr.ostr < 0 || wr.language < 0 || wr.typer < 0 || wr.faceemotion < 0 || wr.facechoice < 0 || wr.facechange < 0) wr.ok = 0;
    }
    if (!wr.ok) return 0;
    for (i = 0; i < W_N; i++) if (!real_var(self, wr.k[i], &v[i])) return 0;
    os = ivar(self, wr.ostr);
    if (!os || os->type != VT_STR) return 0;
    lang = &g_globals[wr.language];
    if (lang->type != VT_STR || strcmp(lang->s->s, "en")) return 0;
    if (dbl_gt_half(&v[W_VTEXT]->r)) return 0;
    if (!dbl_get_int(&v[W_STRINGPOS]->r, &P)) return 0;
    shake = v[W_SHAKE]->r;
    /* spec 072: shake above 38, the waving letters (their offsets from the writer's motion, its direction turned) */
    wave = cmp3_d(&shake, &d38) > 0;
    /* (a give-up from here on leaves a waving writer to the VM as 6.29 did: drawn still, its event reads the writer's
     * motion as 0 - bvars.c) */
#define WR_GIVEUP() do { if (wave && wr_still_opt()) { g_wr_still_inst = self; vm_still_motion(1); } return 0; } while (0)
    S = (const unsigned char *)os->s->s;
    len = os->s->len;
    {
        unsigned hi = 0;
        for (i = 0; i < len; i++) hi |= S[i];
        if (hi & 0x80) WR_GIVEUP();
    }
#define SB(k) ((unsigned)((k) - 1) < (unsigned)len ? S[(k) - 1] : 0)
    /* the codes this handler leaves to the VM, before anything is written */
    for (n = 1; n <= P; ) {
        int c = SB(n);
        if (c == '^' && SB(n + 1) != '0') { n += 2; continue; }
        if (c == '\\') {
            int c1 = SB(n + 1);
            if (c1 == 'C' || c1 == 'M' || c1 == 'T' || c1 == '*' || c1 == '>' || (c1 == 'z' && wave)) WR_GIVEUP();
            n += c1 == 'E' || c1 == 'F' || c1 == 'S' || c1 == 'z' ? 3 : 2;
            continue;
        }
        if (c == '&') { n++; continue; }
        if (c == '/') break;
        if (c == '%') WR_GIVEUP();
        n += c == '^' ? 2 : 1;
    }

    typer = &g_globals[wr.typer];
    papyrus = typer->type == VT_REAL && num_eq(&typer->r, &d18);
    still = wr_still_opt() || !(DBL_HI(&shake) | DBL_LO(&shake));
    wx = v[W_WRITINGX]->r; wxe = v[W_WRITINGXEND]->r; vsp = v[W_VSPACING]->r; spc = v[W_SPACING]->r;
    hts = v[W_HTEXTSCALE]->r; vts = v[W_VTEXTSCALE]->r;
    font = num_eq(&v[W_MYFONT]->r, &d8) ? 8 : num_eq(&v[W_MYFONT]->r, &d9) ? 9 : 0;
    vw = R.view[g_view_current & 7].w;
    d = dbl_nonzero(&vw) ? 640.0 / vw : 0;
    dpow12 = d == 1.0 || d == 2.0;
    /* kept letters: the same as the frame before? */
    keepable = NATIVE_OPS && dr_rec == 1 && T.pix == g_screen.pix && !g_null_render && len < 256 &&
               !wave && (still || (shake > 0 && shake <= 1)) &&
               (g_draw_text == draw_text_plain || (g_draw_text == draw_text_w200 && (g_w200_glyph == 1 || g_w200_glyph == 2)));
    if (keepable) {
        memset(&key, 0, sizeof key);
        key.in = self; key.tpix = T.pix; key.drawfn = g_draw_text;
        key.writingx = wx; key.writingy = v[W_WRITINGY]->r; key.vspacing = vsp; key.writingxend = wxe;
        key.mycolor = v[W_MYCOLOR]->r; key.myfont = v[W_MYFONT]->r; key.hts = hts; key.vts = vts; key.spacing = spc;
        key.shake = shake; key.alpha = g_draw_alpha; key.d = d; key.xo = g_xo; key.yo = g_yo; key.xs = g_xs; key.ys = g_ys;
        key.id = self->id; key.P = P; key.len = len; key.papyrus = papyrus; key.still = still; key.tw = T.w; key.th = T.h;
        key.ablend = g_alphablend; key.dither = g_dither_alpha; key.halign = g_halign; key.valign = g_valign;
        key.glyph = g_w200_glyph; key.lrtext = g_lr_text; key.thin = g_thin_text; key.bubble = g_lr_bubble; key.room = R.index;
        kp = wr_keep_find(self, 1);
        if (kp->valid && !memcmp(&kp->k, &key, sizeof key) && !memcmp(kp->S, S, (size_t)len)) {
            kp->used = g_frame;
            if (kp->saved && dr_run_put(kp->run)) {
                gm_random_skipn(2u * (unsigned)(kp->nletters + kp->nsigns));
                v[W_MYX]->r = kp->myx; v[W_MYY]->r = kp->myy; v[W_MYCOLOR]->r = kp->mycolor;
                if (kp->halt_set) v[W_HALT]->r = kp->halt;
                if (kp->fe_set) wr_global_num(wr.faceemotion, kp->fe);
                if (kp->fc_set) { wr_global_num(wr.facechoice, kp->fc); wr_global_num(wr.facechange, 1); }
                if (kp->nletters) { g_draw_font = kp->font; g_draw_color = kp->col; }
                return 1;
            }
            /* the second run with this key: its ops are kept below */
            dr_pos(&n0, &u0);
        } else {
            kp->valid = 1; kp->saved = 0; kp->used = g_frame;
            memcpy(&kp->k, &key, sizeof key);
            memcpy(kp->S, S, (size_t)len);
            kp = NULL;
        }
    }
    v[W_MYX]->r = wx;
    v[W_MYY]->r = v[W_WRITINGY]->r;
    for (n = 1; n <= P; ) {
        int c = SB(n);
        double lx, ox, oy, r1, r2, X, Y;
        char ch[2];
        if (c == '^' && SB(n + 1) != '0') { n += 2; continue; }
        if (c == '\\') {
            int c1 = SB(n + 1);
            switch (c1) {
            case 'R': v[W_MYCOLOR]->r = 255; break;
            case 'G': v[W_MYCOLOR]->r = 65280; break;
            case 'W': v[W_MYCOLOR]->r = 16777215; break;
            case 'Y': v[W_MYCOLOR]->r = 65535; break;
            case 'X': v[W_MYCOLOR]->r = 0; break;
            case 'B': v[W_MYCOLOR]->r = 16711680; break;
            case 'O': v[W_MYCOLOR]->r = 4235519; break;
            case 'L': v[W_MYCOLOR]->r = 16629774; break;
            case 'P': v[W_MYCOLOR]->r = 16711935; break;
            case 'p': v[W_MYCOLOR]->r = 13941759; break;
            case 'E': case 'F': {
                /* real() of the one-character string after it */
                char b[2], *end;
                b[0] = (char)SB(n + 2); b[1] = 0;
                if (c1 == 'E') { fe = strtod(b, &end); fe_set = 1; wr_global_num(wr.faceemotion, fe); }
                else { fc = strtod(b, &end); fc_set = 1; wr_global_num(wr.facechoice, fc); wr_global_num(wr.facechange, 1); }
                break;
            }
            case 'z': {
                /* spec 093: real() of the next character; 4 - the infinity sign (sprite 862) at the pen, 2x, white,
                 * alpha 1, shaken by two random(shake) calls - the first for y, the second for x - the pen not moved.
                 * Drawn still where the letters are (the calls still made).  (Waving texts: left to the VM above.) */
                static const double d4 = 4, d10z = 10;
                char b[2], *end;
                double zv, zx, zy;
                b[0] = (char)SB(n + 2); b[1] = 0;
                zv = strtod(b, &end);
                if (num_eq(&zv, &d4)) {
                    if (still) {
                        gm_random_skip();
                        gm_random_skip();
                        zx = v[W_MYX]->r;
                        zy = v[W_MYY]->r + d10z;
                    } else {
                        const double r1 = gm_random(shake), r2 = gm_random(shake), hs2 = dhalf(shake);
                        zx = v[W_MYX]->r + (r2 - hs2);
                        zy = (v[W_MYY]->r + d10z) + (r1 - hs2);
                        SELFCHECK(dbl_same(&hs2, &(double){shake / 2}), "sign's half shake");
                        if (kp) landed = 0;           /* (the shaken sign: not kept - its pixels may move) */
                    }
                    if (!g_null_render) draw_sprite_ext(862, 0, zx, zy, 2, 2, 0, 0xFFFFFF, 1);
                    nsigns++;
                }
                break;
            }
            }
            n += c1 == 'E' || c1 == 'F' || c1 == 'S' || c1 == 'z' ? 3 : 2;
            continue;
        }
        if (c == '&') { v[W_MYX]->r = wx; v[W_MYY]->r = v[W_MYY]->r + vsp; n++; continue; }
        if (c == '/') {
            int c1 = SB(n + 1);
            v[W_HALT]->r = 1;
            if (c1 == '%') v[W_HALT]->r = 2;
            else if (c1 == '^' && SB(n + 2) != '0') v[W_HALT]->r = 4;
            else if (c1 == '*') v[W_HALT]->r = 6;
            halt_set = 1;
            break;
        }
        /* a letter (the writer's myx and myy are the pen while it is drawn: gfx.c lr_bubble_letter reads them) */
        if (num_gt(&v[W_MYX]->r, &wxe)) { v[W_MYX]->r = wx; v[W_MYY]->r = v[W_MYY]->r + vsp; }
        lx = v[W_MYX]->r;
        if (papyrus) {
            if (c == 'l' || c == 'i' || c == 'I' || c == '!' || c == '.' || c == '?') lx = lx + 2;
            else if (c == 'S' || c == 'D' || c == 'A' || c == '\'') lx = lx + 1;
            v[W_MYX]->r = lx;
        }
        g_draw_font = dbl_trunc(&v[W_MYFONT]->r);
        g_draw_color = wr_col(v[W_MYCOLOR]->r);
        if (wave) {
            /* spec 072: no random call; the event's position counter is the letter's place, a ^ drawn before a 0 the
             * 0's; the motion read as 0 under the still options (the VM's g_wr_still_inst), direction written anyway */
            static const double d39 = 39, d40 = 40, d41 = 41, d42 = 42, d43 = 43, d10 = 10, d07 = 0.7;
            const int sto = wr_still_opt();
            double hs, vs, m;
            int ne = n + (c == '^');
            if (cmp3_d(&shake, &d39) == 0) {
                inst_set_direction(self, *inst_direction(self) + d10);
                hs = sto ? 0.0 : self->hspeed; vs = sto ? 0.0 : self->vspeed;
                ox = 0 + hs; oy = 0 + vs;
            } else if (cmp3_d(&shake, &d40) == 0) {
                hs = sto ? 0.0 : self->hspeed; vs = sto ? 0.0 : self->vspeed;
                ox = 0 + hs; oy = 0 + vs;
            } else if (cmp3_d(&shake, &d41) == 0 || cmp3_d(&shake, &d42) == 0 || cmp3_d(&shake, &d43) == 0) {
                const int k43 = cmp3_d(&shake, &d43) == 0;
                const int mi = (cmp3_d(&shake, &d41) == 0 ? 10 : cmp3_d(&shake, &d42) == 0 ? 20 : 30) * ne;
                m = tx_dbl(mi);
                if (sto) {
                    /* the motion read as 0: the offsets are 0 + (0 * 0.7 + 10) = 10 (43) or 0 + 0, both +0 when
                     * vertical; the writer turned by m and back with nothing reading its motion in between - its
                     * hspeed and vspeed made once, for the direction it ends on */
                    inst_set_direction_only(self, add_whole(*inst_direction(self), m));
                    ox = k43 ? d10 : 0.0;
                    oy = 0.0;
                    SELFCHECK(dbl_same(&ox, &(double){k43 ? 0 + (0.0 * d07 + d10) : 0 + 0.0}) &&
                              dbl_same(&oy, &(double){0 + 0.0 * d07}), "still waving offsets");
                    inst_set_direction(self, add_whole(*inst_direction(self), -m));
                } else {
                    inst_set_direction(self, add_whole(*inst_direction(self), m));
                    hs = self->hspeed;
                    if (k43) ox = 0 + (hs * d07 + d10); else ox = 0 + hs;
                    vs = self->vspeed;
                    if (k43) oy = 0 + vs * d07; else oy = 0 + vs;
                    inst_set_direction(self, add_whole(*inst_direction(self), -m));
                }
            } else ox = oy = 0.0;
            {
                /* whole pens and offsets at d = 1 or 2 (the still options: the motion read as 0): round(v * d) / d is v,
                 * a 0 of either sign +0 - the same numbers without soft float */
                int t1, t2, t3, t4;
                if (dpow12 && dbl_get_int(&lx, &t1) && dbl_get_int(&ox, &t2) && dbl_get_int(&v[W_MYY]->r, &t3) &&
                    dbl_get_int(&oy, &t4) && t1 > -(1 << 28) && t1 < (1 << 28) && t2 > -(1 << 28) && t2 < (1 << 28) &&
                    t3 > -(1 << 28) && t3 < (1 << 28) && t4 > -(1 << 28) && t4 < (1 << 28)) {
                    X = tx_dbl(t1 + t2);
                    Y = tx_dbl(t3 + t4);
                    SELFCHECK(dbl_same(&X, &(double){floor((lx + ox) * d + 0.5) / d}) &&
                              dbl_same(&Y, &(double){floor((v[W_MYY]->r + oy) * d + 0.5) / d}), "waving letter pen");
                }
                else if (dbl_nonzero(&d)) { X = floor((lx + ox) * d + 0.5) / d; Y = floor((v[W_MYY]->r + oy) * d + 0.5) / d; }
                else X = Y = 0;
            }
        } else if (still) {
            /* drawn still: the two numbers are not looked at - the generator moves as the two calls move it; a pen of
             * whole numbers at d = 1 or 2 is on the display's grid already (round(v * d) / d is v) */
            int t1, t2;
            gm_random_skip();
            gm_random_skip();
            if (dpow12 && dbl_get_int(&lx, &t1) && dbl_get_int(&v[W_MYY]->r, &t2)) { X = lx; Y = v[W_MYY]->r; }
            else if (dbl_nonzero(&d)) { X = floor((lx + 0.0) * d + 0.5) / d; Y = floor((v[W_MYY]->r + 0.0) * d + 0.5) / d; }
            else X = Y = 0;
        } else {
            r1 = gm_random(shake);
            r2 = gm_random(shake);
            {
                /* shake / 2 and 0 + v from the bits (a halving moves the exponent; +0 + v is v but for -0), the pens at
                 * d = 1 or 2 as whole numbers (wr_pen): a shaking text's letters, soft float without a 387 */
                const double hs2 = dhalf(shake);
                ox = zero_plus(r1 - hs2); oy = zero_plus(r2 - hs2);
                SELFCHECK(dbl_same(&ox, &(double){0 + (r1 - shake / 2)}) && dbl_same(&oy, &(double){0 + (r2 - shake / 2)}), "shaken offsets");
            }
            if (dbl_nonzero(&d)) { X = wr_pen(lx + ox, d, dpow12); Y = wr_pen(v[W_MYY]->r + oy, d, dpow12); }
            else X = Y = 0;
        }
        ch[0] = (char)c; ch[1] = 0;
        draw_text_raw(X, Y, ch, hts, vts, 0, g_draw_color, g_draw_alpha);
        nletters++;
        if (kp && !still) {
            /* shaken: on its pen, a whole number, where any other offsets would put it too? */
            int t1, t2;
            if (!(X == lx && Y == v[W_MYY]->r && dbl_get_int(&lx, &t1) && dbl_get_int(&v[W_MYY]->r, &t2) &&
                  t1 > -(1 << 20) && t1 < (1 << 20) && t2 > -(1 << 20) && t2 < (1 << 20)))
                landed = 0;
        }
        lx = add_whole(lx, spc);
        {
            int adj = 0;
            if (font == 8) {
                if (c == 'w' || c == 'm') adj = 2;
                else if (c == 'i' || c == 'l') adj = -2;
                else if (c == 's' || c == 'j') adj = -1;
            } else if (font == 9) {
                switch (c) {
                case 'D': case 'M': case 'C': case 'A': case 'H': case 'B': case 'G': adj = 1; break;
                case 'Q': adj = 3; break;
                case 'L': case 'K': case 'T': case 'F': case 'J': adj = -1; break;
                case '.': case '!': case '?': adj = -3; break;
                case 'O': case 'W': adj = 2; break;
                case 'I': case '\'': adj = -6; break;
                case 'P': case 'R': adj = -2; break;
                }
            }
            /* (lx + 2, lx - 2 ..: the double add of a whole number, as written) */
            if (adj) lx = add_whole(lx, tx_dbl(adj));
        }
        v[W_MYX]->r = lx;
        n += c == '^' ? 2 : 1;
    }
#undef SB
    if (kp && dr_rec == 1 && landed && (still || d == 1.0)) {
        kp->run = dr_run_save(kp->run, n0, u0);
        kp->saved = 1;
        kp->nletters = nletters; kp->nsigns = nsigns; kp->halt_set = halt_set; kp->fe_set = fe_set; kp->fc_set = fc_set;
        kp->fe = fe; kp->fc = fc;
        kp->myx = v[W_MYX]->r; kp->myy = v[W_MYY]->r; kp->mycolor = v[W_MYCOLOR]->r; kp->halt = v[W_HALT]->r;
        kp->font = g_draw_font; kp->col = g_draw_color;
    }
    return 1;
}

/* ------------------------------------------------------------ spec 071: the speech-bubble layout's text (gfx.c lr_bubble_letter)
 * gfx.c lays out a writer's letters a line at a time when it knows the writer's whole text: every letter with the pen
 * the writer's Draw event will draw it at (WrText, gfx.h).  writer_text walks the text as that event does, to its
 * end; two answers are kept with what they were made from, and an answer has a new serial exactly when it is made
 * anew (gfx.c lays a text out again when the serial changes). */
int writer_pen(Instance *in, double *x, double *y) {
    static int kx = -2, ky;
    RValue *mx, *my;
    if (kx == -2) { kx = key_of("myx"); ky = key_of("myy"); }
    if (!real_var(in, kx, &mx) || !real_var(in, ky, &my)) return 0;
    *x = mx->r;
    *y = my->r;
    return 1;
}
typedef struct {
    int have, null, id, len, papyrus;
    unsigned long used;                 /* 0: never */
    double in[7];                       /* writingxend, vspacing, writingx, writingy, spacing, myfont, shake */
    unsigned char S[256];
    WrText t;
} WtKept;
static WtKept wt_kept[2];
static unsigned long wt_clock;
static unsigned wt_serial;
static struct { int have, id, len; uint32_t frame; const GMStr *str; const WrText *ans; } wt_last;
const WrText *writer_text(Instance *in) {
    static const double d18 = 18, d43 = 43, d8 = 8, d9 = 9;
    static int init, o_bw, lang, typer, kv[8], kos;
    static const char *const nm[8] = {"vtext", "writingxend", "vspacing", "writingx", "writingy", "spacing", "myfont", "shake"};
    RValue *v[8], *os, *tv;
    const unsigned char *S;
    double inp[7], wxe, vsp, wx, spc, x, y;
    int i, n, len, papyrus, line, font;
    WtKept *k;
    WrText *t;
    if (!init) {
        init = 1;
        o_bw = find_object("obj_base_writer");
        lang = global_slot("language"); typer = global_slot("typer");
        for (i = 0; i < 8; i++) kv[i] = key_of(nm[i]);
        kos = key_of("originalstring");
    }
    if (lang < 0 || typer < 0 || o_bw < 0 || !obj_is_a(in->obj, o_bw)) return NULL;
    for (i = 0; i < 8; i++) if (!real_var(in, kv[i], &v[i])) return NULL;
    os = kos >= 0 ? ivar(in, kos) : NULL;
    if (!os || os->type != VT_STR) return NULL;
    if (dbl_gt_half(&v[0]->r)) return NULL;
    if (g_globals[lang].type != VT_STR || strcmp(g_globals[lang].s->s, "en")) return NULL;
    len = os->s->len;
    if (len >= 256) return NULL;
    /* the same writer, frame and string as the call just before: its answer */
    if (wt_last.have && wt_last.id == in->id && wt_last.frame == g_frame && wt_last.str == os->s && wt_last.len == len)
        return wt_last.ans;
    S = (const unsigned char *)os->s->s;
    tv = &g_globals[typer];
    papyrus = tv->type == VT_REAL && num_eq(&tv->r, &d18);
    for (i = 0; i < 7; i++) inp[i] = v[i + 1]->r;
    wt_last.have = 1; wt_last.id = in->id; wt_last.frame = g_frame; wt_last.str = os->s; wt_last.len = len;
    for (i = 0; i < 2; i++) {
        k = &wt_kept[i];
        if (k->have && k->id == in->id && k->len == len && k->papyrus == papyrus && !memcmp(k->in, inp, sizeof inp) &&
            !memcmp(k->S, S, (size_t)len)) {
            k->used = ++wt_clock;
            return wt_last.ans = k->null ? NULL : &k->t;
        }
    }
    /* a new answer in place of the one used longer ago (the first while neither has been used) */
    k = wt_kept[1].used < wt_kept[0].used ? &wt_kept[1] : &wt_kept[0];
    k->have = 1; k->id = in->id; k->len = len; k->papyrus = papyrus;
    memcpy(k->in, inp, sizeof inp);
    memcpy(k->S, S, (size_t)len);
    k->used = ++wt_clock;
    k->null = 1;
    wt_last.ans = NULL;
    if (++wt_serial == 0) wt_serial = 1;
    t = &k->t;
    t->serial = wt_serial;
    t->id = in->id;
    t->n = 0;
    t->nlines = 1;
    wxe = inp[0]; vsp = inp[1]; wx = inp[2]; spc = inp[4];
    t->spc = spc;
    t->xoff = num_eq(&inp[6], &d43) ? 10 : 0;
    font = num_eq(&inp[5], &d8) ? 8 : num_eq(&inp[5], &d9) ? 9 : 0;
    for (i = 0; i < len; i++) if (S[i] & 0x80) return NULL;
#define SB(q) ((unsigned)((q) - 1) < (unsigned)len ? S[(q) - 1] : 0)
#define NEWLINE() do { x = wx; y = y + vsp; line++; } while (0)
    x = wx; y = inp[3]; line = 0;
    for (n = 1;;) {
        int c, skip = 0;
        if (SB(n) == '&') { NEWLINE(); n++; }
        if (SB(n) == '^') { if (SB(n + 1) == '0') skip = 1; else n += 2; }
        if (SB(n) == '\\') {
            int c1 = SB(n + 1);
            if (c1 == 'C' || c1 == 'M' || c1 == 'T' || c1 == 'z' || c1 == '*' || c1 == '>') return NULL;
            n += c1 == 'E' || c1 == 'F' ? 3 : 2;
        }
        c = SB(n);
        if (c == '/' || n > len) break;
        if (c == '%') return NULL;
        if (num_gt(&x, &wxe)) NEWLINE();
        if (papyrus) {
            if (c == 'l' || c == 'i' || c == 'I' || c == '!' || c == '.' || c == '?') x = x + 2;
            else if (c == 'S' || c == 'D' || c == 'A' || c == '\'') x = x + 1;
        }
        if (t->n >= WT_MAX || line >= 255) return NULL;
        t->ch[t->n] = (unsigned char)c;
        t->line[t->n] = (unsigned char)line;
        t->x[t->n] = x;
        t->y[t->n] = y;
        t->n++;
        x = x + spc;
        if (font == 8) {
            if (c == 'w' || c == 'm') x = x + 2;
            else if (c == 'i' || c == 'l') x = x - 2;
            else if (c == 's' || c == 'j') x = x - 1;
        } else if (font == 9) {
            switch (c) {
            case 'D': case 'M': case 'C': case 'A': case 'H': case 'B': case 'G': x = x + 1; break;
            case 'Q': x = x + 3; break;
            case 'L': case 'K': case 'T': case 'F': case 'J': x = x - 1; break;
            case '.': case '!': case '?': x = x - 3; break;
            case 'O': case 'W': x = x + 2; break;
            case 'I': case '\'': x = x - 6; break;
            case 'P': case 'R': x = x - 2; break;
            }
        }
        n += 1 + skip;
    }
#undef SB
#undef NEWLINE
    t->nlines = line + 1;
    k->null = 0;
    return wt_last.ans = t;
}

/* ------------------------------------------------------------ spec 038: obj_waterfall_waterfall, Draw (Waterfall's falls)
 * A fall is a grid of 20 x 20 animated pieces: a top row, middle rows and a bottom row, each with its left, middle and
 * right piece.  All pieces show the same frame, which moves on every fifth step: while the frame is recorded the whole
 * fall is one op (dr.c dr_op_user), drawn again only when its frame changes or something crosses it; where the places
 * are whole pixels a row's equal pieces are one row of sprite copies (gfx.c blit_srow).  Scenery: Reduced: the water
 * moves on once a second. */
typedef struct { double x, y, sub, alpha; int W, H; } FallKey;
static struct { int init, siner, i, j, l, r, t, b; } wf;
/* one run of a fall's pieces: n copies of sprite spr from column c0 on (right: the right piece's place) in row row
 * (last: the last row's place) */
static void fall_run(const FallKey *k, int fast, int ix, int iy, int spr, int c0, int n, int right, int row, int last) {
    const Sprite *sp;
    double x, y;
    int c;
    if (n <= 0 || spr >= G.nspr) return;
    sp = &G.spr[spr];
    if (fast && sp->nframes > 0) {
        int gid = sp->frames[(int)k->sub % sp->nframes];
        int cx = right ? ix + k->W * 20 - 20 : ix, cy = last ? iy + k->H * 20 - 20 : iy + row * 20;
        if (gid >= 0 && blit_srow(spr, gid, cx, 20, right ? 0 : c0, right ? 1 : c0 + n, cy, 256)) return;
    }
    y = last ? (k->y + (double)k->H * 20) - 20 : k->y + (double)row * 20;
    for (c = c0; c < c0 + n; c++) {
        x = right ? (k->x + (double)k->W * 20) - 20 : k->x + (double)c * 20;
        if (gc_on) {
            /* (drawn again within a rectangle: a piece that cannot reach it is left out) */
            double tx = (x - sp->ox) * g_xs + g_xo, ty = (y - sp->oy) * g_ys + g_yo;
            if (tx > gc_x1 + 2 || tx + sp->w * g_xs < gc_x0 - 2 || ty > gc_y1 + 2 || ty + sp->h * g_ys < gc_y0 - 2) continue;
        }
        draw_sprite_ext(spr, k->sub, x, y, 1, 1, 0, 0xFFFFFF, k->alpha);
    }
}
static void waterfall_paint(const void *key) {
    const FallKey *k = (const FallKey *)key;
    int W = k->W, H = k->H, fast, ix = 0, iy = 0, ixo = 0, iyo = 0, r;
    if (g_null_render) return;
    /* whole pixels at view scale 1, opaque, a frame that is a whole number: rows of copies */
    fast = DBL_HI(&g_xs) == 0x3FF00000u && !DBL_LO(&g_xs) && DBL_HI(&g_ys) == 0x3FF00000u && !DBL_LO(&g_ys) &&
           dbl_get_int(&g_xo, &ixo) && dbl_get_int(&g_yo, &iyo) && dbl_get_int(&k->x, &ix) && dbl_get_int(&k->y, &iy) &&
           ix > -100000 && ix < 100000 && iy > -100000 && iy < 100000 && DBL_HI(&k->alpha) == 0x3FF00000u && !DBL_LO(&k->alpha) &&
           k->sub >= 0 && k->sub < 1048576.0 && k->sub == floor(k->sub);
#ifdef UT_NATIVE_PLAIN
    fast = 0;
#endif
    ix += ixo; iy += iyo;
    if (W == 1) fall_run(k, fast, ix, iy, 1034, 0, 1, 0, 0, 0);
    else {
        fall_run(k, fast, ix, iy, 1033, 0, 1, 0, 0, 0);
        fall_run(k, fast, ix, iy, 1032, 1, W - 1, 0, 0, 0);
        fall_run(k, fast, ix, iy, 1035, 0, 1, 1, 0, 0);
    }
    if (H > 1 && W == 1)
        for (r = 1; r <= H; r++) fall_run(k, fast, ix, iy, 1030, 0, 1, 0, r, 0);
    if (H > 1 && W > 1)
        for (r = 1; r <= H; r++) {
            if (r < H) {
                fall_run(k, fast, ix, iy, 1029, 0, 1, 0, r, 0);
                fall_run(k, fast, ix, iy, 1030, 1, W - 1, 0, r, 0);
                fall_run(k, fast, ix, iy, 1031, 0, 1, 1, r, 0);
            } else {
                fall_run(k, fast, ix, iy, 1026, 0, 1, 0, r, 1);
                fall_run(k, fast, ix, iy, 1027, 1, W - 1, 0, r, 1);
                fall_run(k, fast, ix, iy, 1028, 0, 1, 1, r, 1);
            }
        }
}
static int native_waterfall_draw(Instance *self) {
    RValue *siner, *vi, *vj;
    double sub;
    int W, H;
    if (!wf.init) {
        int q;
        wf.init = 1;
        wf.siner = key_of("siner"); wf.i = key_of("i"); wf.j = key_of("j");
        /* how far a piece reaches from its place (the sprites are 20 x 20 with their origin at 0, 0) */
        for (q = 1026; q <= 1035 && q < G.nspr; q++) {
            const Sprite *sp = &G.spr[q];
            if (sp->ox > wf.l) wf.l = sp->ox;
            if (sp->w - sp->ox > wf.r) wf.r = sp->w - sp->ox;
            if (sp->oy > wf.t) wf.t = sp->oy;
            if (sp->h - sp->oy > wf.b) wf.b = sp->h - sp->oy;
        }
    }
    if (!real_var(self, wf.siner, &siner) || !real_var(self, wf.i, &vi) || !real_var(self, wf.j, &vj)) return 0;
    if (!dbl_get_int(&self->image_xscale, &W) || !dbl_get_int(&self->image_yscale, &H) || W < 1 || W > 64 || H < 1 || H > 64)
        return 0;

    siner->r = siner->r + 1;
    sub = siner->r / 5;
    if (g_lite && !(sub < 0)) sub = floor(siner->r / 30) * 6;       /* the water moves on once a second */
    if (!g_null_render) {
        FallKey k;
        memset(&k, 0, sizeof k);
        /* (draw_sprite: a subimage below 0 is the instance's image_index) */
        if ((DBL_HI(&sub) >> 31) && dbl_nonzero(&sub) && sub == sub) sub = self->image_index;
        /* every piece shows frame floor(sub) of its sprite */
        k.sub = sub >= 0 && sub < 1048576.0 ? floor(sub) : sub;
        k.x = self->x; k.y = self->y; k.alpha = g_draw_alpha; k.W = W; k.H = H;
        if (NATIVE_OPS && dr_rec && T.pix == g_screen.pix && lite_alpha_plain()) {
            double bx0 = k.x - wf.l, bx1 = k.x + 20.0 * W + wf.r, by0 = k.y - wf.t, by1 = k.y + 20.0 * H + wf.b;
            double vx0, vy0, vx1, vy1;
            /* (wholly off the target: nothing to record) */
            if (!(view_room_box(8, 0, &vx0, &vy0, &vx1, &vy1) && (bx1 < vx0 || bx0 > vx1 || by1 < vy0 || by0 > vy1)))
                dr_op_user(waterfall_paint, &k, (int)sizeof k, bx0, by0, bx1, by1, DRU_CLIP | (k.alpha >= 1.0 ? 0 : DRU_BLEND));
        } else waterfall_paint(&k);
    }
    if (W > 1 && H == 1) vi->r = W;
    else if (W == 1 && H > 1) vi->r = H + 1;
    else if (W > 1 && H > 1) { vi->r = W + 1; vj->r = H + 1; }
    return 1;
}

/* ------------------------------------------------------------ spec 024: obj_6glove_boss, Step (the Flowey fight's rings of gloves)
 * A ring boss turns its gloves round itself every step: two sines for the ring, a sine and a cosine a glove. */
static struct { int init, angspeed, radius, siner, i, maxnum, glove, gloveang, ourang, slower, spec; } gb;
/* *p a whole number from INST_ID_BASE to below 2e9 (p >= INST_ID_BASE && p < 2e9 && p == floor(p)), read from its bits:
 * *out = it.  (The double way is two comparisons, a floor and a third comparison, and the (int) later: library calls of
 * the no-FPU program, for each glove of each ring every step) */
static inline int dbl_inst_id(const double *p, int *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), mh, v;
    int e = (int)(hi >> 20) - 1023;            /* (the sign bit makes it negative: rejected) */
    if (e < 16 || e > 30) return 0;            /* below 65536 (< INST_ID_BASE), 2^31 or more, NaN, inf, negative */
    mh = (hi & 0xFFFFFu) | 0x100000u;
    if (e <= 20) {
        if (lo || (mh & ((1u << (20 - e)) - 1))) return 0;
        v = mh >> (20 - e);
    } else {
        if (lo & ((1u << (52 - e)) - 1)) return 0;
        v = (mh << (e - 20)) | (lo >> (52 - e));
    }
    if (v < INST_ID_BASE || v >= 2000000000u) return 0;
    *out = (int)v;
    return 1;
}
/* The 386 picture level (g_flowey_fast 4; not with -liteexact or -litenoapprox): spec 024's "Plain and Lite fight" way
 * of turning the gloves - steps 1 to 4 with cheaper numbers.  The game state the tests compare (frame, room, random
 * numbers, globals, instance count) stays the exact game's; the gloves sit within 2^-15 pixel of their exact place.
 * The sines of siner / 6 and siner / 12 from tables by whole siner 0..1023 (the same values); the first existing glove's
 * sine and cosine from a table of 2048 steps a turn, linear between steps; every other glove's the first's turned by
 * its angle's difference d (whose sine and cosine are kept per k mod 32 while d stays within 1e-7 degree); with the
 * radius and the boss's place within +-16000, the other gloves' places in fixed point. */
extern int g_flite_noapprox, g_flowey_fast, g_flite_exact;
static double gl_s6[1024], gl_s12[1024], gl_tab[2049];
static int gl_init;
static struct { int ok; double d, cd, sd; int64_t icd, isd; } gl_kd[32];
static inline int64_t gl_round(double v) { return (int64_t)floor(v + 0.5); }
static void gloves_cheap(Instance *self, RValue *radius, RValue *siner, RValue *angspeed, RValue *ourang, RValue *ga,
                         const int *ids, int n) {
    double as, A0 = 0, c0 = 1, s0 = 0;
    int k, si, first = 1, fixok = 0;
    int64_t rc = 0, rs = 0, bx = 0, by = 0;
    if (!gl_init) {
        gl_init = 1;
        for (k = 0; k < 1024; k++) { gl_s6[k] = gm_trig(0, (double)k / 6); gl_s12[k] = gm_trig(0, (double)k / 12); }
        for (k = 0; k <= 2048; k++) gl_tab[k] = sin(k * 2 * M_PI / 2048);
    }
    if (dbl_get_int(&siner->r, &si) && si >= 0 && si < 1024) {
        as = 1.1 + gl_s6[si] * 0.5;
        var_num(angspeed, as);
        radius->r = radius->r + gl_s12[si] * 3;
    } else {
        as = 1.1 + gm_trig(0, siner->r / 6) * 0.5;
        var_num(angspeed, as);
        radius->r = radius->r + gm_trig(0, siner->r / 12) * 3;
    }
    siner->r = siner->r + 1;
    for (k = 0; k < n; k++) {
        Instance *g = inst_by_id(ids[k]);
        double A;
        if (!g) continue;
        ga[k].r = ga[k].r + as;
        A = ga[k].r + ourang->r;
        if (first) {
            /* the first glove: the table, linear between its steps (outside +-1e9 steps: the library) */
            double t = A * 2048 / 360;
            first = 0;
            A0 = A;
            if (t > -1e9 && t < 1e9) {
                double f = floor(t), u = t - f;
                int nn = (int)((int64_t)f % 2048), m;
                if (nn < 0) nn += 2048;
                m = (nn + 512) & 2047;
                s0 = gl_tab[nn] + (gl_tab[nn + 1] - gl_tab[nn]) * u;
                c0 = gl_tab[m] + (gl_tab[m + 1] - gl_tab[m]) * u;
            } else {
                double rad = A * M_PI / 180.0;
                c0 = cos(rad);
                s0 = sin(rad);
            }
            g->x = self->x + radius->r * c0;
            g->y = self->y + -radius->r * s0;
            fixok = radius->r > -16000 && radius->r < 16000 && self->x > -16000 && self->x < 16000 && self->y > -16000 &&
                    self->y < 16000;
            if (fixok) {
                rc = gl_round(radius->r * c0 * 65536);
                rs = gl_round(radius->r * s0 * 65536);
                bx = gl_round(self->x * 65536);
                by = gl_round(self->y * 65536);
            }
        } else {
            /* another glove: the first's sine and cosine turned by d */
            double d = A - A0;
            int j = k & 31;
            if (!(gl_kd[j].ok && fabs(d - gl_kd[j].d) < 1e-7)) {
                double rad = d * M_PI / 180.0;
                gl_kd[j].ok = 1;
                gl_kd[j].d = d;
                gl_kd[j].cd = cos(rad);
                gl_kd[j].sd = sin(rad);
                gl_kd[j].icd = gl_round(gl_kd[j].cd * 1073741824.0);
                gl_kd[j].isd = gl_round(gl_kd[j].sd * 1073741824.0);
            }
            if (fixok) {
                int64_t px = rc * gl_kd[j].icd - rs * gl_kd[j].isd, py = rs * gl_kd[j].icd + rc * gl_kd[j].isd;
                g->x = (double)(bx + (px >> 30)) / 65536;
                g->y = (double)(by - (py >> 30)) / 65536;
            } else {
                double ck = c0 * gl_kd[j].cd - s0 * gl_kd[j].sd, sk = s0 * gl_kd[j].cd + c0 * gl_kd[j].sd;
                g->x = self->x + radius->r * ck;
                g->y = self->y + -radius->r * sk;
            }
        }
        g->image_angle = A;
    }
}
static int native_gloveboss_step(Instance *self) {
    static const double d1000 = 1000;
    RValue *angspeed, *radius, *siner, *vi, *maxnum, *glove, *gloveang, *ourang, *slower, *spec, *gv = NULL, *ga = NULL;
    double as, rw, rh;
    int n, k, ids[64];
    if (!gb.init) {
        gb.init = 1;
        gb.angspeed = key_of("angspeed"); gb.radius = key_of("radius"); gb.siner = key_of("siner"); gb.i = key_of("i");
        gb.maxnum = key_of("maxnum"); gb.glove = key_of("glove"); gb.gloveang = key_of("gloveang");
        gb.ourang = key_of("ourang"); gb.slower = key_of("slower"); gb.spec = key_of("spec");
    }
    if (gb.angspeed < 0 || gb.i < 0 || gb.glove < 0 || gb.gloveang < 0) return 0;
    if (!real_var(self, gb.radius, &radius) || !real_var(self, gb.siner, &siner) || !real_var(self, gb.maxnum, &maxnum) ||
        !real_var(self, gb.ourang, &ourang) || !real_var(self, gb.slower, &slower) || !real_var(self, gb.spec, &spec))
        return 0;
    angspeed = ivar(self, gb.angspeed); vi = ivar(self, gb.i); glove = ivar(self, gb.glove); gloveang = ivar(self, gb.gloveang);
    if (!angspeed || !vi || !glove || !gloveang || glove->type != VT_ARR || gloveang->type != VT_ARR || gloveang->a->ref != 1)
        return 0;
    if (!dbl_get_int(&maxnum->r, &n) || n < 0 || n > 64) return 0;
    if (n) {
        if (glove->a->nrows < 1 || glove->a->rows[0].len < n || gloveang->a->nrows < 1 || gloveang->a->rows[0].len < n) return 0;
        gv = glove->a->rows[0].v;
        ga = gloveang->a->rows[0].v;
        for (k = 0; k < n; k++) {
            /* (an instance id: a whole number from INST_ID_BASE on) */
            if (gv[k].type != VT_REAL || ga[k].type != VT_REAL) return 0;
#if UT_INT_DBLOPS
            if (!dbl_inst_id(&gv[k].r, &ids[k])) return 0;
#else
            if (!(gv[k].r >= INST_ID_BASE && gv[k].r < 2e9) || gv[k].r != floor(gv[k].r)) return 0;
            ids[k] = (int)gv[k].r;
#endif
        }
    }
    rw = tx_dbl(R.w); rh = tx_dbl(R.h);
    /* (the special boss turning at an edge: the VM's) */
    if (num_is1(&spec->r) && (num_gt(&self->y, &rh) || num_lt(&self->y, &d_zero))) return 0;

    if (g_flowey_fast >= 4 && !g_flite_exact && !g_flite_noapprox) {
        gloves_cheap(self, radius, siner, angspeed, ourang, ga, ids, n);
        goto turned;
    }
    as = 1.1 + gm_trig(0, siner->r / 6) * 0.5;
    var_num(angspeed, as);
    radius->r = radius->r + gm_trig(0, siner->r / 12) * 3;
    siner->r = siner->r + 1;
    for (k = 0; k < n; k++) {
        Instance *g = inst_by_id(ids[k]);
        double A, rad;
        if (!g) continue;
        ga[k].r = ga[k].r + as;
        A = ga[k].r + ourang->r;
        rad = A * M_PI / 180.0;
        g->x = self->x + radius->r * cos(rad);
        g->y = self->y + -radius->r * sin(rad);
        g->image_angle = A;
    }
turned:
    var_num(vi, maxnum->r);
    if (num_lt(&self->x, &d_zero)) inst_set_hspeed(self, -self->hspeed);
    if (num_gt(&self->x, &rw)) inst_set_hspeed(self, -self->hspeed);
    if (num_is1(&slower->r)) {
        double sp = *inst_speed(self);
        inst_set_speed(self, num_gt(&sp, &d_zero) ? sp - 0.05 : 0);
    }
    if (num_gt(&self->y, &d1000) && num_eq(&spec->r, &d_zero)) inst_destroy(self, 1);
    return 1;
}

/* ------------------------------------------------------------ spec 034: obj_memoryhead_body, Draw (the Memoryheads' glitch)
 * A glitching head is drawn a row at a time, each row a sprite part of a height and a shift that follow two sines. */
static struct { int init, ok, bb, cc, dd, on, mega, a, b, c, d, i; } mh;
/* a variable's entry, made (undefined) if it is missing: other entries of the instance may move */
static RValue *ivar_make(Instance *in, int key) {
    RValue *e = ivar(in, key);
    return e ? e : varmap_add(&in->vars, key);
}
/* v = 2^k exactly, |k| <= 8, v positive: 1 and *k */
static inline int mh_pow2(double v, int *k) {
    const uint32_t hi = DBL_HI(&v);
    const int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (DBL_LO(&v) || (hi & 0x800FFFFFu) || e < -8 || e > 8) return 0;
    *k = e;
    return 1;
}
/* *v * 2^k (|k| <= 8) as the double product gives it: the exponent moved, for a normal *v whose product stays well inside
 * the normal range, or a zero (which stays); else 0 (the caller multiplies) */
static inline __attribute__((always_inline)) int mh_scale(double *v, int k) {
    const uint32_t hi = DBL_HI(v), e = (hi >> 20) & 0x7FF;
    if (!e) return !((hi << 1) | DBL_LO(v));
    if (e < 16 || e > 0x7FE - 16) return 0;
    ((DBits *)v)->w[1] = hi + ((uint32_t)k << 20);
    return 1;
}
static int native_memoryhead_draw(Instance *self) {
    RValue *bb, *cc, *dd, *on, *mega, *av, w;
    double sw, sh;
    if (!mh.init) {
        mh.init = 1;
        mh.bb = key_of("bb"); mh.cc = key_of("cc"); mh.dd = key_of("dd"); mh.on = key_of("on"); mh.mega = key_of("mega");
        mh.a = key_of("a"); mh.b = key_of("b"); mh.c = key_of("c"); mh.d = key_of("d"); mh.i = key_of("i");
        mh.ok = script_is("scr_fx_waver_scanline", 0x1A78925Bu) && mh.b >= 0 && mh.c >= 0 && mh.d >= 0 && mh.i >= 0;
    }
    if (!mh.ok) return 0;
    if (!real_var(self, mh.bb, &bb) || !real_var(self, mh.cc, &cc) || !real_var(self, mh.dd, &dd) ||
        !real_var(self, mh.on, &on) || !real_var(self, mh.mega, &mega) || !real_var(self, mh.a, &av)) return 0;
    w = rv_real(0); bvar_get(self, BV_sprite_width, -1, &w); sw = w.r;
    w = rv_real(0); bvar_get(self, BV_sprite_height, -1, &w); sh = w.r;
    if (!(sh > -1e6 && sh < 1e6)) return 0;

    if (num_eq(&bb->r, &d_zero)) bb->r = 1;
    if (num_eq(&cc->r, &d_zero)) cc->r = 1;
    if (num_eq(&dd->r, &d_zero)) dd->r = 1;
    if (num_is1(&on->r)) {
        double B = bb->r, C = cc->r, D = dd->r, a;
        int n, nend = loop_end(0, sh), draw = !g_null_render;
        RValue *vi;
        var_num(ivar_make(self, mh.b), B);
        var_num(ivar_make(self, mh.c), C);
        var_num(ivar_make(self, mh.d), D);
        av = ivar(self, mh.a);                  /* (the table may have grown) */
        a = av->r + 1;
        vi = ivar_make(self, mh.i);
#if UT_FIXED_PATHS
        {
            /* (round 12) Whole numbers the integer way: a counter of whole numbers (+ 1 a row), y whole (y + n * 2),
             * B, C, D powers of two from 2^-8 to 2^8 (a / B, the sines times C and D: the exponent moved, as the double
             * products give it for these values - nothing near the ends of the range) - the same doubles.  ~147 rows a
             * frame of Memoryheads, five or six soft-float operations a row spared without a 387. */
            int ia, iy, kb = 0, kc = 0, kd = 0;
            const int pb = mh_pow2(B, &kb), pc = mh_pow2(C, &kc), pd = mh_pow2(D, &kd);
            if (dbl_get_int(&a, &ia) && ia > -SMALL_INT_MAX && ia < SMALL_INT_MAX - nend && dbl_get_int(&self->y, &iy) &&
                iy > -SMALL_INT_MAX / 2 && iy < SMALL_INT_MAX / 2 - 2 * nend) {
                for (n = 0; n < nend; n++) {
                    double t, q;
                    a = int_dbl(++ia);
                    if (!draw) continue;
                    t = gm_trig(0, a);
                    if (!pd || !mh_scale(&t, kd)) t = t * D;
                    q = a;
                    if (!dbl_nonzero(&B)) q = 0;
                    else if (!pb || !mh_scale(&q, -kb)) q = a / B;
                    q = gm_trig(0, q);
                    if (!pc || !mh_scale(&q, kc)) q = q * C;
#ifdef UT_SELFCHECK
                    {
                        double a2 = av->r + 1 + n + 1, t2 = gm_trig(0, a2) * D, q2 = gm_trig(0, dbl_nonzero(&B) ? a2 / B : 0) * C;
                        double y2 = self->y + (double)n * 2, y3 = int_dbl(iy + 2 * n);
                        SELFCHECK(dbl_same(&a2, &a) && dbl_same(&t2, &t) && dbl_same(&q2, &q) && dbl_same(&y2, &y3), "Memoryhead's rows");
                    }
#endif
                    draw_sprite_general(self->sprite_index, self->image_index, 0, n, sw, t, self->x + q, int_dbl(iy + 2 * n), 0, n,
                                        2, 2, 0, 0xFFFFFF, self->image_alpha);
                }
                goto rows_done;
            }
        }
#endif
        for (n = 0; n < nend; n++) {
            a = a + 1;
            if (draw)
                draw_sprite_general(self->sprite_index, self->image_index, 0, n, sw, gm_trig(0, a) * D,
                                    self->x + gm_trig(0, dbl_nonzero(&B) ? a / B : 0) * C, self->y + (double)n * 2, 0, n, 2, 2, 0,
                                    0xFFFFFF, self->image_alpha);
        }
#if UT_FIXED_PATHS
    rows_done:
#endif
        var_num(vi, (double)nend);
        ivar(self, mh.a)->r = a;
        bb = ivar(self, mh.bb); cc = ivar(self, mh.cc); on = ivar(self, mh.on); mega = ivar(self, mh.mega);
    } else if (!g_null_render) draw_sprite_ext(self->sprite_index, self->image_index, self->x, self->y, 2, 2, 0, 0xFFFFFF, 1);
    if (num_is1(&mega->r)) {
        cc->r = cc->r + 1;
        self->image_alpha = self->image_alpha - 0.03;
        if (cmp3_d(&self->image_alpha, &d_zero) <= 0) mega->r = 4;
    }
    {
        static const double d2 = 2;
        if (num_eq(&mega->r, &d2)) {
            if (num_gt1(&cc->r)) cc->r = cc->r - 1;
            if (num_lt(&self->image_alpha, &d_one)) self->image_alpha = self->image_alpha + 0.03;
            if (cmp3_d(&cc->r, &d_one) <= 0) {
                RValue t;
                mega->r = 0;
                on->r = 0;
                t = rv_real(-1); bvar_set(self, BV_alarm, 2, &t);
                t = rv_real(90); bvar_set(self, BV_alarm, 1, &t);
            }
        }
    }
    return 1;
}

/* ------------------------------------------------------------ specs 001, 002, 003: obj_floweypipetest, _2, _3, Draw
 * The three layers of pipe rings on Flowey's body: each two rings of 10, 13 or 16 pipes that sway and puff with siner,
 * and a glow while a soul is called.  ring: 1, 2, 3 (the spec's R). */
static struct { int init, siner, frozen, flash, op, blend2, i, offx, offy, offs, offx2, offy2, offs2, offv, offv2, mf[3],
                soul_rescue, debug; } pk;
static inline uint32_t rgb_of(double r, double g, double b) {      /* make_color_rgb */
    return (uint32_t)((dbl_trunc(&r) & 255) | ((dbl_trunc(&g) & 255) << 8) | ((dbl_trunc(&b) & 255) << 16));
}
static int pipes_draw(Instance *self, int ring) {
    static const int npc[4] = {0, 10, 13, 16};
    static const double d2 = 2, d5 = 5, d7 = 7;
    /* what depends on the piece alone, per ring: the sway's sine and cosine (times their sizes), made once */
    static double ksin[4][16], kcos[4][16], ks5[16];
    static int kinit;
    RValue *siner, *frozen, *flash, *op, *blend2, *vi, *offx, *offy, *offs, *offx2, *offy2, *offs2, *offv = NULL, *offv2 = NULL;
    RValue *mf[3] = {NULL, NULL, NULL}, *sr, *dbg;
    double X, Y, sub, SR, sn, opv, th1, th2, F[16], cw[16];
    uint32_t B, B2;
    int N = npc[ring], i, i0, W, spr, lit1, lit2, draw = !g_null_render;
    if (!pk.init) {
        pk.init = 1;
        pk.siner = key_of("siner"); pk.frozen = key_of("frozen"); pk.flash = key_of("flash"); pk.op = key_of("op");
        pk.blend2 = key_of("blend2"); pk.i = key_of("i"); pk.offx = key_of("offx"); pk.offy = key_of("offy");
        pk.offs = key_of("offs"); pk.offx2 = key_of("offx2"); pk.offy2 = key_of("offy2"); pk.offs2 = key_of("offs2");
        pk.offv = key_of("offv"); pk.offv2 = key_of("offv2");
        pk.mf[0] = key_of("magicfactor"); pk.mf[1] = key_of("magicfactor2"); pk.mf[2] = key_of("magicfactor3");
        pk.soul_rescue = global_slot("soul_rescue"); pk.debug = global_slot("debug");
    }
    if (pk.soul_rescue < 0 || pk.debug < 0 || pk.blend2 < 0 || pk.i < 0 || pk.offx < 0 || pk.offy < 0 || pk.offs < 0 ||
        pk.offx2 < 0 || pk.offy2 < 0 || pk.offs2 < 0) return 0;
    if (!real_var(self, pk.siner, &siner) || !real_var(self, pk.frozen, &frozen) || !real_var(self, pk.flash, &flash) ||
        !real_var(self, pk.op, &op)) return 0;
    blend2 = ivar(self, pk.blend2); vi = ivar(self, pk.i); offx = ivar(self, pk.offx); offy = ivar(self, pk.offy);
    offs = ivar(self, pk.offs); offx2 = ivar(self, pk.offx2); offy2 = ivar(self, pk.offy2); offs2 = ivar(self, pk.offs2);
    if (!blend2 || !vi || !offx || !offy || !offs || !offx2 || !offy2 || !offs2) return 0;
    if (ring == 2) {
        for (i = 0; i < 3; i++) if (!real_var(self, pk.mf[i], &mf[i])) return 0;
        if (pk.offv < 0 || pk.offv2 < 0 || !(offv = ivar(self, pk.offv)) || !(offv2 = ivar(self, pk.offv2))) return 0;
    }
    sr = &g_globals[pk.soul_rescue];
    if (sr->type != VT_REAL) return 0;
    if (ring != 1) {
        dbg = &g_globals[pk.debug];
        if (dbg->type != VT_REAL || num_is1(&dbg->r)) return 0;    /* (the event's debug keys: the VM's) */
    }
    if (!kinit) {
        kinit = 1;
        for (i = 0; i < 16; i++) {
            ksin[1][i] = gm_trig(0, (double)(i - 45) / 3) * 60; kcos[1][i] = gm_trig(1, (double)(i - 45) / 3) * 50;
            ksin[2][i] = gm_trig(0, (double)(i - 49) / 3) * 85; kcos[2][i] = gm_trig(1, (double)(i - 3) / 2.2) * 40;
            ksin[3][i] = gm_trig(0, (double)(i - 34) / 3) * 45; kcos[3][i] = gm_trig(1, (double)(i - 34) / 3) * 40;
            ks5[i] = gm_trig(0, (double)i / 5) * 0.3;
        }
    }

    /* the start: siner, the colours, the glow of a called soul */
    if (num_eq(&frozen->r, &d_zero)) siner->r = siner->r + 1;
    if (num_eq(&flash->r, &d_zero)) { self->image_blend = 16777215; var_num(blend2, 16777215); }
    W = num_is1(&flash->r) ? 1 : num_eq(&flash->r, &d2) ? 2 : 0;
    opv = op->r;
    if (W) {
        double sv = gm_trig(0, siner->r / 3), x = self->x, y = self->y, x1, y1, x2, y2;
        uint32_t C;
        if (ring == 1) g_draw_color = 65535;
        g_draw_alpha = sv / 2;
        if (ring == 1 && W == 1) { x1 = x - 70; y1 = y + 50; x2 = x + 30; y2 = y - 40; C = 16776960; }
        else if (ring == 1) { x1 = (x + opv) + 70; y1 = y + 50; x2 = (x + opv) - 30; y2 = y - 40; C = 4235519; }
        else if (ring == 2 && W == 1) { x1 = x - 85; y1 = y + 40; x2 = x + 85; y2 = y - 40; C = 16711680; }
        else if (ring == 2) { x1 = (x - 105) + opv; y1 = y + 40; x2 = (x + 85) + opv; y2 = y - 40; C = 16711935; }
        else if (W == 1) { x1 = x - 45; y1 = y + 40; x2 = x + 45; y2 = y - 40; C = 32768; }
        else { x1 = (x - 45) + opv; y1 = y + 40; x2 = (x + 45) + opv; y2 = y - 40; C = 65535; }
        prim_ellipse(x1, y1, x2, y2, C, g_draw_alpha, 0);
        g_draw_alpha = 1;
        if (W == 1) {
            if (ring == 1) self->image_blend = (int)rgb_of(100 - sv * 100, 230, 255);
            else if (ring == 2) { double q = 120 - (sv / 2) * 100; self->image_blend = (int)rgb_of(q, q, 255); }
            else self->image_blend = (int)rgb_of(100 - sv * 100, 255, 100 - sv * 100);
        } else {
            if (ring == 1) var_num(blend2, rgb_of(230, 180, 100 - sv * 100));
            else if (ring == 2) var_num(blend2, rgb_of(230, 100 - sv * 100, 200));
            else var_num(blend2, rgb_of(230, 230, 130 - sv * 120));
        }
    }
    X = self->x; Y = self->y; spr = self->sprite_index; sub = self->image_index;
    B = (uint32_t)self->image_blend & 0xFFFFFF;
    B2 = wr_col(rv_num(blend2));
    SR = sr->r; sn = siner->r;
    th1 = 2 * ring - 1; th2 = 2 * ring;
    lit1 = num_lt(&SR, &th1);
    lit2 = num_lt(&SR, &th2);
    /* (a frame that is not drawn: every piece overwrites the variables of the one before - the last one's suffice) */
    i0 = draw ? 0 : N - 1;
    for (i = i0; i < N; i++) {
        double t = gm_trig(0, (sn + (double)(i * 4)) / 6) * 2;
        F[i] = num_gt1(&t) ? (t - 1) / 3 : 0;
        cw[i] = gm_trig(1, ((double)i + sn) / 6);
    }
    for (i = i0; i < N; i++) {
        double ox, oy, os = F[i], f1 = 1 + F[i];
        if (ring == 1) ox = (X + ksin[1][i]) - (double)(i * 2);
        else ox = X + ksin[ring][i];
        oy = (Y + kcos[ring][i]) + cw[i] * 8;
        if (ring == 1) {
            if (lit1) { if (draw) draw_sprite_ext(spr, sub, ox, oy, f1, f1, i * 20 + 30, B, 1); }
            else {
                oy = (Y + kcos[1][i]) + cw[i] * 4;
                os = 0;
                if (draw) draw_sprite_ext(spr, sub, ox, oy, 1 + os, 1 + os, i * 20 + 30, 8421504, 1);
            }
        } else if (ring == 2) {
            double v = (double)(i * -12 - 330);
            double di = i;
            if (num_gt(&di, &d5)) v = (double)(i * -20 - 310);
            if (num_gt(&di, &d7)) v = (double)(i * -22 - 310);
            if (i == N - 1) var_num(offv, v);
            if (draw) {
                if (lit1) draw_sprite_ext(spr, sub, ox, oy, f1, f1 - ks5[i], v, B, 1);
                else draw_sprite_ext(spr, sub, ox, oy, 1, 1, v, 8421504, 1);
            }
        } else if (draw) {
            if (lit1) draw_sprite_ext(spr, sub, ox, oy, f1, f1, i * 20 + 50, B, 1);
            else draw_sprite_ext(spr, sub, ox, oy, 1, 1, i * 20 + 50, 8421504, 1);
        }
        if (i == N - 1) { var_num(offx, ox); var_num(offy, oy); var_num(offs, os); }
    }
    for (i = i0; i < N; i++) {
        double ox, oy, os = F[i], f1 = 1 + F[i];
        if (ring == 1) ox = ((X - ksin[1][i]) + (double)(i * 2)) + opv;
        else ox = (X - ksin[ring][i]) + opv;
        oy = (Y + kcos[ring][i]) + cw[i] * 8;
        if (ring == 1) {
            if (lit2) { if (draw) draw_sprite_ext(spr, sub, ox, oy, f1, f1, i * -20 + 150, B2, 1); }
            else {
                oy = (Y + kcos[1][i]) + cw[i] * 4;
                os = 0;
                if (draw) draw_sprite_ext(spr, sub, ox, oy, 1 + os, 1 + os, i * -20 + 150, 8421504, 1);
            }
        } else if (ring == 2) {
            double v = (double)(i * 12) + mf[0]->r;
            double di = i;
            if (num_gt(&di, &d5)) v = (double)(i * 30) + mf[1]->r;
            if (num_gt(&di, &d7)) v = (double)(i * 20) + mf[2]->r;
            if (i == N - 1) var_num(offv2, v);
            if (draw) {
                if (lit2) draw_sprite_ext(spr, sub, ox, oy, -1 - F[i], f1 - ks5[i], v, B2, 1);
                else draw_sprite_ext(spr, sub, ox, oy, -1, 1, v, 8421504, 1);
            }
        } else if (draw) {
            if (lit2) draw_sprite_ext(spr, sub, ox, oy, f1, f1, i * -20 - 50, B2, 1);
            else draw_sprite_ext(spr, sub, ox, oy, 1, 1, i * -20 - 50, 8421504, 1);
        }
        if (i == N - 1) { var_num(offx2, ox); var_num(offy2, oy); var_num(offs2, os); }
    }
    var_num(vi, (double)N);
    return 1;
}
static int native_pipes1_draw(Instance *self) { return pipes_draw(self, 1); }
static int native_pipes2_draw(Instance *self) { return pipes_draw(self, 2); }
static int native_pipes3_draw(Instance *self) { return pipes_draw(self, 3); }

/* ------------------------------------------------------------ specs 051, 052: obj_strangetangle, Draw and Alarm 0
 * A swarm of thirty squares (battle 88): drawn every frame, and given 120 new random corners every fourth. */
static struct { int init, ok, active, i, oo, w, h, siner, x1, x2, y1, y2; } tg;
static void tangle_init(void) {
    tg.init = 1;
    tg.active = key_of("active"); tg.i = key_of("i"); tg.oo = key_of("oo"); tg.w = key_of("w"); tg.h = key_of("h");
    tg.siner = key_of("siner"); tg.x1 = key_of("x1"); tg.x2 = key_of("x2"); tg.y1 = key_of("y1"); tg.y2 = key_of("y2");
    tg.ok = script_is("ossafe_fill_rectangle", 0x35C38ABBu);
}
/* entries 0 .. n - 1 of row 0 of the array in the variable with this key, all numbers (own: held by this variable
 * alone), else NULL */
static RValue *num_row0(Instance *in, int key, int n, int own) {
    RValue *e = key >= 0 ? ivar(in, key) : NULL, *v;
    int k, t = 0;
    if (!e || e->type != VT_ARR || (own && e->a->ref != 1) || e->a->nrows < 1 || e->a->rows[0].len < n) return NULL;
    v = e->a->rows[0].v;
    for (k = 0; k < n; k++) t |= v[k].type;
    return t == VT_REAL ? v : NULL;
}
static int native_tangle_draw(Instance *self) {
    RValue *active, *vi, *oo, *w, *h, *siner, *x1, *y1;
    double sv;
    int n;
    if (!tg.init) tangle_init();
    if (!tg.ok) return 0;
    if (!real_var(self, tg.active, &active) || !real_var(self, tg.i, &vi) || !real_var(self, tg.oo, &oo) ||
        !real_var(self, tg.w, &w) || !real_var(self, tg.h, &h) || !real_var(self, tg.siner, &siner)) return 0;
    if (!(x1 = num_row0(self, tg.x1, 30, 0)) || !(y1 = num_row0(self, tg.y1, 30, 0))) return 0;
    if (num_is1(&active->r)) {
        g_draw_alpha = self->image_alpha;
        oo->r = 0;
        for (n = 0; n < 30; n++) {
            double xa = x1[n].r, ya = y1[n].r, xb = xa + 16, yb = ya + 16;
            int was0 = num_eq(&oo->r, &d_zero);
            if (was0) g_draw_color = 16777215;
            if (num_gt(&xa, &xb)) { double t = xa; xa = xb; xb = t; }
            if (num_gt(&ya, &yb)) { double t = ya; ya = yb; yb = t; }
            prim_rect(xa, ya, xb, yb, g_draw_color, g_draw_alpha, 0);
            oo->r = was0 ? 1 : 0;
        }
        vi->r = 30;
        g_draw_alpha = 1;
    }
    siner->r = siner->r + 1;
    sv = gm_trig(0, siner->r / 5) * 2;
    w->r = w->r + sv;
    h->r = h->r + sv;
    return 1;
}
static int native_tangle_alarm0(Instance *self) {
    RValue *active, *vi, *w, *h, *x1, *x2, *y1, *y2, t;
    double wv, hv;
    int n;
    if (!tg.init) tangle_init();
    if (!tg.ok) return 0;
    if (!real_var(self, tg.active, &active) || !real_var(self, tg.i, &vi) || !real_var(self, tg.w, &w) ||
        !real_var(self, tg.h, &h)) return 0;
    if (!(x1 = num_row0(self, tg.x1, 30, 1)) || !(x2 = num_row0(self, tg.x2, 30, 1)) || !(y1 = num_row0(self, tg.y1, 30, 1)) ||
        !(y2 = num_row0(self, tg.y2, 30, 1))) return 0;
    active->r = 1;
    wv = w->r; hv = h->r;
    for (n = 0; n < 30; n++) {
        double r1 = gm_random(wv), r2 = gm_random(wv);
        x1[n].r = (self->x + r1) - r2;
        r1 = gm_random(wv); r2 = gm_random(wv);
        x2[n].r = (self->x + r1) - r2;
        r1 = gm_random(hv); r2 = gm_random(hv);
        y1[n].r = (self->y + r1) - r2;
        r1 = gm_random(hv); r2 = gm_random(hv);
        y2[n].r = (self->y + r1) - r2;
    }
    vi->r = 30;
    t = rv_real(4);
    bvar_set(self, BV_alarm, 0, &t);
    return 1;
}

/* ------------------------------------------------------------ spec 017: obj_6knife, Step (the Flowey fight's knives)
 * A plain knife (type 0) follows the attack object's place and angle and wraps round the room's edges.  Nearly every
 * knife of a step is inside the room's wide frame, where the four edge tests are false: the VM's "greater" is never
 * true where the plain one is false (its tolerance only makes more pairs equal; a NaN, which it calls greater, fails
 * the plain tests below and goes to knife_wrap).  The sprite's width is only read where a knife wraps. */
static struct { int ok, init, act, k[4]; } kn;       /* k: type, relx, rely, inita */
static __attribute__((noinline)) void knife_wrap(Instance *self, RValue *relx, RValue *rely, double limx, double limy) {
    static const double dm60 = -60;
    RValue w = rv_real(0);
    double W;
    bvar_get(self, BV_sprite_width, -1, &w);
    W = w.r;
    if (num_gt(&self->y, &limy)) { self->y = self->y - W * 6; rely->r = rely->r - W * 6; }
    if (num_lt(&self->y, &dm60)) { self->y = self->y + W * 6; rely->r = rely->r + W * 6; }
    if (num_gt(&self->x, &limx)) { self->x = self->x - W * 7; relx->r = relx->r - W * 7; }
    if (num_lt(&self->x, &dm60)) { self->x = self->x + W * 7; relx->r = relx->r + W * 7; }
}
/* the whole event; fast: the caller has the variables' entries in nv_v */
static __attribute__((noinline)) int knife_step_slow(Instance *self) {
    RValue *type, *relx, *rely, *inita;
    Instance *act;
    double limx, limy;
    if (!kn.init) {
        kn.init = 1;
        kn.act = find_object("obj_6knife_act");
        kn.k[0] = key_of("type"); kn.k[1] = key_of("relx"); kn.k[2] = key_of("rely"); kn.k[3] = key_of("inita");
        kn.ok = kn.act >= 0 && kn.k[0] >= 0 && kn.k[1] >= 0 && kn.k[2] >= 0 && kn.k[3] >= 0;
    }
    if (!kn.ok) return 0;
    if (!nv_ok(self, NV_KNIFE)) nv_fill(self, NV_KNIFE, kn.k, 4);
    type = self->nv_v[0]; relx = self->nv_v[1]; rely = self->nv_v[2]; inita = self->nv_v[3];
    if (!type || type->type != VT_REAL || !num_is0(&type->r)) return 0;
    if (!relx || !rely || !inita || (relx->type | rely->type | inita->type) != VT_REAL) return 0;
    if ((unsigned)self->sprite_index >= (unsigned)G.nspr) return 0;
    act = inst_resolve_first(kn.act);
    if (act) {
        self->x = relx->r + act->x;
        self->y = rely->r + act->y;
        self->image_angle = act->image_angle + inita->r;
    }
    limy = (double)R.h + 60;
    limx = (double)R.w + 60;
    knife_wrap(self, relx, rely, limx, limy);
    return 1;
}
static int native_knife_step(Instance *self) {
    RValue *type, *relx, *rely, *inita;
    const Object *ao;
    Instance *act;
    double x, y;
    /* the usual knife: its four variables numbers (found before: nv_v), type exactly 0, the attack object's first
     * instance the head of its list, and the knife inside the room's wide frame once it is placed */
    if (__builtin_expect(!kn.ok || !nv_ok(self, NV_KNIFE), 0)) return knife_step_slow(self);
    type = self->nv_v[0]; relx = self->nv_v[1]; rely = self->nv_v[2]; inita = self->nv_v[3];
    if (__builtin_expect(!type || !relx || !rely || !inita, 0)) return knife_step_slow(self);
    if (__builtin_expect((type->type | relx->type | rely->type | inita->type) != VT_REAL || (DBL_HI(&type->r) | DBL_LO(&type->r)) ||
                         (unsigned)self->sprite_index >= (unsigned)G.nspr, 0))
        return knife_step_slow(self);
    ao = &G.obj[kn.act];
    act = ao->first;
    if (__builtin_expect(ao->pre != ao->post || !act || act->marked || !act->active, 0)) return knife_step_slow(self);
    x = relx->r + act->x;
    y = rely->r + act->y;
#if UT_INT_DBLOPS
    {
        /* (decided on the high words where they differ from the bounds' - then the values differ the same way; NaNs
         * and infinities fail it - without the two conversions and four comparisons, library calls of the no-FPU
         * program for each knife every step; the bounds' words made again when the room's size changes) */
        static int rh = -1, rw = -1;
        static int32_t khy, khx, k60;
        int32_t ky = hkey(DBL_HI(&y)), kx = hkey(DBL_HI(&x));
        if (__builtin_expect(R.h != rh || R.w != rw, 0)) {
            double by = R.h + 60, bx = R.w + 60, b60 = -60.0;
            rh = R.h; rw = R.w;
            khy = hkey(DBL_HI(&by)); khx = hkey(DBL_HI(&bx)); k60 = hkey(DBL_HI(&b60));
        }
        if (__builtin_expect(!(ky < khy && ky > k60 && kx < khx && kx > k60), 0) &&
            !(y <= (double)(R.h + 60) && y >= -60.0 && x <= (double)(R.w + 60) && x >= -60.0))
            return knife_step_slow(self);
    }
#else
    if (__builtin_expect(!(y <= (double)(R.h + 60) && y >= -60.0 && x <= (double)(R.w + 60) && x >= -60.0), 0))
        return knife_step_slow(self);
#endif
    self->x = x;
    self->y = y;
    self->image_angle = act->image_angle + inita->r;
    return 1;
}

/* ------------------------------------------------------------ spec 067: the script draw_self_border
 * A battle bullet draws the part of its sprite that lies inside the bullet board. */
enum { DB_L, DB_T, DB_W, DB_H, DB_OFFX, DB_OFFY, DB_LL, DB_TT, DB_WW, DB_HH, DB_N };
static struct { int init, k[DB_N], idealborder, lborder, rborder; } db;
static inline double vm_round(double v) { return floor(v + 0.5); }     /* the builtin round */
static int native_draw_self_border(Instance *self) {
    static const char *const nm[DB_N] = {"l", "t", "w", "h", "offx", "offy", "ll", "tt", "ww", "hh"};
    RValue *v[DB_N], *ib, *g, tmp;
    Instance *lb, *rb;
    double Wb, Hb, ll, tt, ww, hh, l, t, w, h, x, y, s;
    int i;
    if (!self) return 0;
    if (!db.init) {
        db.init = 1;
        for (i = 0; i < DB_N; i++) db.k[i] = key_of(nm[i]);
        db.idealborder = global_slot("idealborder");
        db.lborder = find_object("obj_lborder"); db.rborder = find_object("obj_rborder");
    }
    if (db.idealborder < 0 || db.lborder < 0 || db.rborder < 0) return 0;
    for (i = 0; i < DB_N; i++) if (!real_var(self, db.k[i], &v[i])) return 0;
    ib = &g_globals[db.idealborder];
    if (ib->type != VT_ARR || ib->a->nrows < 1 || ib->a->rows[0].len < 4) return 0;
    g = ib->a->rows[0].v;
    if ((g[0].type | g[1].type | g[2].type | g[3].type) != VT_REAL) return 0;
    if (!(lb = inst_resolve_first(db.lborder)) || !(rb = inst_resolve_first(db.rborder))) return 0;

    x = self->x; y = self->y;
    tmp = rv_real(0); bvar_get(self, BV_sprite_width, -1, &tmp); Wb = tmp.r;
    tmp = rv_real(0); bvar_get(self, BV_sprite_height, -1, &tmp); Hb = tmp.r;
    ll = ((lb->x - x) + 1) - 0.0;
    tt = ((g[2].r - y) + 1) - 0.0;
    ww = ((x + Wb) - rb->x) - 1;
    hh = ((y + Hb) - g[3].r) - 1;
    l = vm_round(num_gt(&ll, &d_zero) ? 0.0 + ll : 0.0);
    t = vm_round(num_gt(&tt, &d_zero) ? 0.0 + tt : 0.0);
    w = vm_round(num_gt(&ww, &d_zero) ? Wb - ww : Wb);
    h = vm_round(num_gt(&hh, &d_zero) ? Hb - hh : Hb);
    v[DB_LL]->r = ll; v[DB_TT]->r = tt; v[DB_WW]->r = ww; v[DB_HH]->r = hh;
    v[DB_L]->r = l; v[DB_T]->r = t; v[DB_W]->r = w; v[DB_H]->r = h;
    v[DB_OFFX]->r = 0; v[DB_OFFY]->r = 0;
    s = w + 0.0;
    if (!num_gt(&s, &d_zero)) return 1;
    s = h + 0.0;
    if (!num_gt(&s, &d_zero) || !num_lt(&l, &w) || !num_lt(&t, &h)) return 1;
    /* draw_sprite_part (a subimage below 0 is the instance's image_index: the same number here) */
    draw_sprite_general(self->sprite_index, self->image_index, l, t, (w - l) + 0.0, (h - t) + 0.0, (x + l) - 0.0, (y + t) - 0.0,
                        l, t, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
    return 1;
}

/* ------------------------------------------------------------ spec 045: obj_battlecontroller, Draw
 * Every fight, every frame: the black board, and the line with the name, LV and the HP bar and numbers. */
static struct { int init, ok, retry, turntimer, bmenuno, myfight, mnfight, language, hp, maxhp, lv, charname, flag,
                drawrect, drawbinfo, hpwrite; } bc;
static int obj_named(int idx, const char *name) { return idx < G.nobj && G.obj[idx].name && !strcmp(G.obj[idx].name->s, name); }
/* a filled rectangle as the script ossafe_fill_rectangle draws it: the corners ordered, then draw_rectangle */
static void fill_rect_ordered(double x1, double y1, double x2, double y2) {
    if (num_gt(&x1, &x2)) { double t = x1; x1 = x2; x2 = t; }
    if (num_gt(&y1, &y2)) { double t = y1; y1 = y2; y2 = t; }
    prim_rect(x1, y1, x2, y2, g_draw_color, g_draw_alpha, 0);
}
/* ---- kept ops (as the writer's kept letters).  A fight's board and info line record the same ops for many frames.
 * When the event has run twice with everything its draw calls and their recording read the same (BcKey), the ops of
 * the second run are kept; while all of it stays the same they are appended again (dr.c dr_run_put) in place of the
 * calls.  Only where the calls do nothing but record: the frame recorded plainly, no 320x200 mode (win200.c looks at
 * fills and glyphs as they are drawn), no Lite cells, and a name that is not one letter (gfx.c may lay one out).
 * The info line's texts are kept with the numbers they were made from (bc_tx). */
typedef struct {
    const uint8_t *tpix;
    void (*drawfn)(double, double, const char *, double, double, double, uint32_t, double);
    double xo, yo, xs, ys, alpha, ux, uy, rx, dy, hp, maxhp, lv, nw;
    int tw, th, ablend, dither, halign, valign, glyph, lrtext, thin, bubble, room, rect, info, nlen;
    char N[64];
} BcKey;
static struct { int valid, saved; BcKey k; DrRun *run; } bc_keep;
static struct { int ok, hwlen; double lv, hp, maxhp; char lvt[48], hw[72], hpt[72]; } bc_tx;
/* the info line's texts for these numbers, as the VM turns numbers into strings (0: too long - the VM's) */
static __attribute__((noinline)) int bc_texts(const double *lv, const double *hp, const double *maxhp) {
    static const double d10 = 10;
    char num[330], hw[340];
    size_t n, m;
    bc_tx.ok = 0;
    real_to_string(*lv, num);
    n = strlen(num);
    if (n + 6 > 39) return 0;
    memcpy(bc_tx.lvt, "   LV ", 6);
    memcpy(bc_tx.lvt + 6, num, n + 1);
    real_to_string(*hp, num);
    n = strlen(num);
    m = 0;
    if (num_lt(hp, &d10)) hw[m++] = '0';
    memcpy(hw + m, num, n + 1);
    m += n;
    real_to_string(*maxhp, num);
    n = strlen(num);
    if (m + 3 + n > 63) return 0;
    memcpy(bc_tx.hw, hw, m + 1);
    bc_tx.hwlen = (int)m;
    memcpy(bc_tx.hpt, hw, m);
    memcpy(bc_tx.hpt + m, " / ", 3);
    memcpy(bc_tx.hpt + m + 3, num, n + 1);
    bc_tx.lv = *lv; bc_tx.hp = *hp; bc_tx.maxhp = *maxhp;
    bc_tx.ok = 1;
    return 1;
}
static int native_battlecontroller_draw(Instance *self) {
    static const double dwhite = 16777215;
    static int check = -1;          /* (test) UT_BC_CHECK=1: kept ops are recorded anew and compared */
    enum { O_UBORDER = 760, O_RBORDER = 761, O_DBORDER = 762 };
    RValue *tt, *bm, *mf, *mn, *lang, *drawrect, *drawbinfo, *hpw = NULL, *hp = NULL, *maxhp = NULL, *lv, *cn;
    Instance *U, *Rb = NULL, *D = NULL;
    char name[330];
    const char *N = name;
    double bg, nw = 0, bar;
    int rect, info, nlen = 0, keep, n0 = 0, same = 0;
    uint32_t u0 = 0;
    if (!bc.init || (!bc.ok && bc.retry && --bc.retry == 0)) {
        int scripts = G.nscripts > 170 && G.script_names[170] && !strcmp(G.script_names[170]->s, "scr_binfowrite") &&
                      script_is("scr_binfowrite", 0xB0B95EE7u) && script_is("scr_draw_name_curs", 0xF8DA50FFu) &&
                      script_is("ossafe_fill_rectangle", 0x35C38ABBu) && obj_named(O_UBORDER, "obj_uborder") &&
                      obj_named(O_RBORDER, "obj_rborder") && obj_named(O_DBORDER, "obj_dborder");
        bc.init = 1;
        bc.turntimer = global_slot("turntimer"); bc.bmenuno = global_slot("bmenuno"); bc.myfight = global_slot("myfight");
        bc.mnfight = global_slot("mnfight"); bc.language = global_slot("language"); bc.hp = global_slot("hp");
        bc.maxhp = global_slot("maxhp"); bc.lv = global_slot("lv"); bc.charname = global_slot("charname");
        bc.flag = global_slot("flag");
        bc.drawrect = key_of("drawrect"); bc.drawbinfo = key_of("drawbinfo"); bc.hpwrite = key_of("hpwrite");
        bc.ok = scripts && bc.turntimer >= 0 && bc.bmenuno >= 0 && bc.myfight >= 0 && bc.mnfight >= 0 && bc.language >= 0 &&
                bc.hp >= 0 && bc.maxhp >= 0 && bc.lv >= 0 && bc.charname >= 0 && bc.flag >= 0 && bc.hpwrite >= 0;
        bc.retry = scripts && !bc.ok ? 64 : 0;       /* (a global not set yet: asked again later) */
    }
    if (!bc.ok) return 0;
    tt = &g_globals[bc.turntimer]; bm = &g_globals[bc.bmenuno]; mf = &g_globals[bc.myfight]; mn = &g_globals[bc.mnfight];
    lang = &g_globals[bc.language];
    if ((tt->type | bm->type | mf->type | mn->type) != VT_REAL) return 0;
    if (lang->type != VT_STR || (lang->s->s[0] == 'j' && lang->s->s[1] == 'a' && !lang->s->s[2])) return 0;
    if (!real_var(self, bc.drawrect, &drawrect) || !real_var(self, bc.drawbinfo, &drawbinfo)) return 0;
    /* (the target menu: the VM's) */
    if (num_is1(&bm->r) && num_is0(&mf->r) && num_is0(&mn->r)) return 0;
    U = first_of(O_UBORDER);
    rect = U && num_is1(&drawrect->r);
    if (rect && (!(Rb = first_of(O_RBORDER)) || !(D = first_of(O_DBORDER)))) return 0;
    bg = R.bgcolor;
    info = !num_eq(&bg, &dwhite) && num_is1(&drawbinfo->r);
    if (info) {
        RValue *fl = &g_globals[bc.flag], *f;
        int k;
        if (fl->type != VT_ARR || fl->a->nrows < 1 || fl->a->rows[0].len <= 509) return 0;
        f = fl->a->rows[0].v;
        if (f[271].type != VT_REAL || !num_is0(&f[271].r) || f[509].type != VT_REAL || !num_is0(&f[509].r)) return 0;
        hp = &g_globals[bc.hp]; maxhp = &g_globals[bc.maxhp]; lv = &g_globals[bc.lv]; cn = &g_globals[bc.charname];
        if ((hp->type | maxhp->type | lv->type) != VT_REAL || num_lt(&hp->r, &d_zero)) return 0;
        if (!(hpw = ivar(self, bc.hpwrite))) return 0;
        if (cn->type == VT_STR) {
            unsigned hi = 0;
            nlen = cn->s->len;
            for (k = 0; k < nlen; k++) hi |= (unsigned char)cn->s->s[k];
            if (hi & 0x80) return 0;
            N = cn->s->s;
        } else if (cn->type == VT_REAL) { real_to_string(cn->r, name); nlen = (int)strlen(name); }
        else return 0;
        /* the texts: the last ones, when the numbers are the same bits */
        if (!(bc_tx.ok && !memcmp(&bc_tx.lv, &lv->r, 8) && !memcmp(&bc_tx.hp, &hp->r, 8) && !memcmp(&bc_tx.maxhp, &maxhp->r, 8)) &&
            !bc_texts(&lv->r, &hp->r, &maxhp->r)) return 0;
    }

    if (num_gt(&tt->r, &d_zero)) {
        inst_set_depth(self, -1000);
        g_draw_color = 255;
        tt->r = tt->r - 1;
    }
    if (U) {
        inst_set_depth(self, 5);
        g_draw_color = 0;
    }
    if (info) {
        g_draw_font = 7;
        nw = text_width(N);
    }
    /* kept ops: the same as the frame before? */
    keep = NATIVE_OPS && (rect || info) && dr_rec == 1 && T.pix == g_screen.pix && !g_null_render && !g_w200 && !g_lcell_on &&
           !g_ffast_on && g_draw_text == draw_text_plain && (!info || (nlen != 1 && nlen < 64 && (int)strlen(N) == nlen));
    if (keep) {
        BcKey key;
        memset(&key, 0, sizeof key);
        key.tpix = T.pix; key.drawfn = g_draw_text;
        key.xo = g_xo; key.yo = g_yo; key.xs = g_xs; key.ys = g_ys; key.alpha = g_draw_alpha;
        key.tw = T.w; key.th = T.h; key.ablend = g_alphablend; key.dither = g_dither_alpha; key.halign = g_halign;
        key.valign = g_valign; key.glyph = g_w200_glyph; key.lrtext = g_lr_text; key.thin = g_thin_text;
        key.bubble = g_lr_bubble; key.room = R.index; key.rect = rect; key.info = info;
        if (rect) { key.ux = U->x; key.uy = U->y; key.rx = Rb->x; key.dy = D->y; }
        if (info) {
            key.hp = hp->r; key.maxhp = maxhp->r; key.lv = lv->r; key.nw = nw; key.nlen = nlen;
            memcpy(key.N, N, (size_t)nlen);
        }
        if (bc_keep.valid && !memcmp(&bc_keep.k, &key, sizeof key)) {
            same = 1;
            if (__builtin_expect(check < 0, 0)) { const char *e = getenv("UT_BC_CHECK"); check = e && e[0] == '1'; }
            if (bc_keep.saved && !check && dr_run_put(bc_keep.run)) goto drawn;
            /* the second run with this key: its ops are kept below */
            dr_pos(&n0, &u0);
        } else {
            bc_keep.valid = 1; bc_keep.saved = 0;
            memcpy(&bc_keep.k, &key, sizeof key);
        }
    }
    if (rect) fill_rect_ordered(U->x + 5, U->y + 5, Rb->x, D->y);
    if (info) {
        g_draw_color = 16777215;
        g_draw_font = 7;
        draw_text_raw(30, 400, N, 1, 1, 0, g_draw_color, g_draw_alpha);
        g_draw_font = 7;
        draw_text_raw(30 + nw, 400, bc_tx.lvt, 1, 1, 0, g_draw_color, g_draw_alpha);
        g_draw_color = 255;
        bar = maxhp->r * 1.2;
        fill_rect_ordered(275, 400, 275 + bar, 420);
        g_draw_color = 65535;
        fill_rect_ordered(275, 400, 275 + hp->r * 1.2, 420);
        g_draw_color = 16777215;
        g_draw_font = 7;
        draw_text_raw(290 + bar, 400, bc_tx.hpt, 1, 1, 0, g_draw_color, g_draw_alpha);
    }
    if (same && dr_rec == 1) {
        if (check && bc_keep.saved && !dr_run_same(bc_keep.run, n0, u0)) fprintf(stderr, "[bc] the kept ops differ, frame %u\n", (unsigned)g_frame);
        bc_keep.run = dr_run_save(bc_keep.run, n0, u0);
        bc_keep.saved = 1;
    }
drawn:
    if (info) {
        /* the draw state the calls leave, and hpwrite (a string of these bytes that is no literal of the game's
         * code is the value already) */
        g_draw_color = 16777215;
        g_draw_font = 7;
        if (!(hpw->type == VT_STR && !hpw->s->src && hpw->s->len == bc_tx.hwlen && !memcmp(hpw->s->s, bc_tx.hw, (size_t)bc_tx.hwlen))) {
            RValue t = rv_str(str_new(bc_tx.hw, bc_tx.hwlen));
            var_set(hpw, &t);
            rv_release(&t);
        }
    }
    return 1;
}

/* ------------------------------------------------------------ specs 057, 058: obj_hotland_rededge, _x, Draw, Scenery: Reduced
 * Hotland's glowing red walls: a column of pieces 40 rows apart (058: swaying).  With Scenery: Reduced the engine
 * holds these objects' pictures (draw.c) and draws them at a steady alpha: mostly the event runs for siner and i. */
static struct { int init, siner, i; } re;
static int rededge_draw(Instance *self, int sway) {
    RValue *siner, *vi;
    double H = self->image_yscale;
    int n, nend;
    if (!g_lite) return 0;
    if (!re.init) { re.init = 1; re.siner = key_of("siner"); re.i = key_of("i"); }
    if (re.i < 0 || !real_var(self, re.siner, &siner) || !(vi = ivar(self, re.i))) return 0;
    if (!(H < 100000.0) || !(H > -1e6)) return 0;

    siner->r = siner->r + 1;
    nend = loop_end(0, H);
    if (!g_null_render) {
        /* (the held objects' alpha is the engine's: 1 - else the event's own) */
        int steady = !lite_alpha_plain();
        double sn = siner->r, alpha = steady ? 1 : sway ? 0 : fabs(gm_trig(0, sn / 16));
        for (n = 0; n < nend; n++) {
            double px = self->x;
            if (sway) {
                px = self->x + gm_trig(1, (sn + (double)(n * 4)) / 12) * 10;
                if (!steady) alpha = fabs(gm_trig(0, (double)n / 2 - sn / 12));
            }
            draw_sprite_ext(n == 0 ? 982 : self->sprite_index, self->image_index, px, self->y + (double)n * 40, 1, 1, 0,
                            0xFFFFFF, alpha);
        }
    }
    var_num(vi, (double)nend);
    return 1;
}
static int native_rededge_draw(Instance *self) { return rededge_draw(self, 0); }
static int native_rededge_x_draw(Instance *self) { return rededge_draw(self, 1); }

/* ------------------------------------------------------------ spec 056: obj_hotland_bottomedge, Draw, Scenery: Reduced
 * Hotland's cliff edges: a row of animated 20 x 20 pieces.  With Scenery: Reduced the animation moves on once a
 * second; a run of middle pieces is one op while the frame is recorded (dr.c dr_op_srow), pieces off the target are
 * left out. */
static struct { int init, siner, i; } be;
static int native_bottomedge_draw(Instance *self) {
    RValue *siner, *vi;
    double W = self->image_xscale, S, vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0, x = self->x, y = self->y, alpha = g_draw_alpha;
    int sn, n, nend, draw = !g_null_render, cull, rec;
    if (!g_lite) return 0;
    if (!be.init) { be.init = 1; be.siner = key_of("siner"); be.i = key_of("i"); }
    if (be.i < 0 || !real_var(self, be.siner, &siner) || !(vi = ivar(self, be.i))) return 0;
    if (!dbl_get_int(&siner->r, &sn) || sn < 0 || sn > 1000000) return 0;
    if (!(W < 100000.0) || !(W > -100000.0)) return 0;

    siner->r = siner->r + 1;
    S = (double)(15 * ((sn + 1) / 30));
    cull = draw && view_room_box(8, 0, &vx0, &vy0, &vx1, &vy1);
    if (cull && (y + 20 < vy0 || y > vy1)) draw = 0;               /* (the whole row off the target) */
    rec = NATIVE_OPS && dr_rec && T.pix == g_screen.pix && lite_alpha_plain();
    if (cmp3_d(&W, &d_zero) >= 0) {
        double w1 = W - 1;
        int rn = -1;
        nend = loop_end(0, W);
        if (draw) {
            /* the right edge: the n that equals W - 1 as the VM compares (not n = 0, the left edge) */
            double c = floor(w1 + 0.5);
            if (c >= 1 && c < nend && num_eq(&c, &w1)) rn = (int)c;
            for (n = 0; n < nend; ) {
                if (n == 0) { draw_sprite_ext(980, S, x, y, 1, 1, 0, 0xFFFFFF, alpha); n++; }
                else if (n == rn) { draw_sprite_ext(983, S, x + (double)n * 20, y, 1, 1, 0, 0xFFFFFF, alpha); n++; }
                else {
                    /* a run of bottom pieces [n, e): the ones that can reach the target */
                    int e = rn > n ? rn : nend, na = n, nb = e, k;
                    if (cull) {
                        double fa = (vx0 - 20 - x) / 20, fb = (vx1 - x) / 20;
                        if (fa > -1e7 && fa < 1e7 && fb > -1e7 && fb < 1e7) {
                            int ia = (int)floor(fa) - 1, ib = (int)floor(fb) + 2;
                            if (ia > na) na = ia;
                            if (ib < nb) nb = ib;
                        }
                    }
                    if (nb > na) {
                        if (rec) dr_op_srow(979, S, x, na, nb - na, 20, y, 0xFFFFFF, alpha);
                        else for (k = na; k < nb; k++) draw_sprite_ext(979, S, x + (double)k * 20, y, 1, 1, 0, 0xFFFFFF, alpha);
                    }
                    n = e;
                }
            }
        }
        var_num(vi, (double)nend);
        if (R.index == 171 && !g_null_render) draw_sprite_ext(978, 0, x, y + 19, 20 * W, 1, 0, 0xFFFFFF, 1);
        g_draw_color = 0;
    } else {
        nend = loop_end(1, -W);
        if (draw) {
            draw_sprite_ext(983, S, x - 20, y, 1, 1, 0, 0xFFFFFF, alpha);
            for (n = 1; n < nend; n++) {
                double px = (x - (double)n * 20) - 20;
                if (cull && (px + 20 < vx0 || px > vx1)) continue;
                draw_sprite_ext(979, S, px, y, 1, 1, 0, 0xFFFFFF, alpha);
            }
        }
        var_num(vi, (double)nend);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 039: obj_waterdivot_test, Step (the drifting water ripples)
 * A ripple drifts by a sine and starts again at the room's left when it has left it at the right.  Scenery: Reduced:
 * the sine from a table of 256 (the ripples then drift a little differently: scenery only). */
static struct { int init, siner, sinerfactor; } wd;
/* C's round() of v as an int, for |v| < 1e9: the nearest whole number, halves away from zero.  From floor, which
 * every build has (the portable ones have no round): v's size and its floor are whole multiples of its last place
 * and less than 1 apart, so their difference is exact. */
static int round_away_i(double v) {
    double a = v < 0 ? -v : v, f = floor(a);
    int k = (int)f;
    if (a - f >= 0.5) k++;
    return v < 0 ? -k : k;
}
static int native_waterdivot_step(Instance *self) {
    RValue *siner, *sf;
    double T, rw;
    if (!wd.init) { wd.init = 1; wd.siner = key_of("siner"); wd.sinerfactor = key_of("sinerfactor"); }
    if (!real_var(self, wd.siner, &siner) || !real_var(self, wd.sinerfactor, &sf)) return 0;
    if (R.index == 82) return 0;                    /* (room_water1: the VM's) */
    T = 0;
    if (g_lite) {
        static double S[256];
        static int have;
        const double K = 256 / (6 * 6.283185307179586);
        double u = siner->r * K;
        if (!have) {
            const double step = 6.283185307179586 / 256;
            int n;
            for (n = 0; n < 256; n++) S[n] = gm_trig(0, n * step);
            have = 1;
        }
        if (u > -1e9 && u < 1e9) T = S[round_away_i(u) & 255];
        else T = gm_trig(0, siner->r / 6);
    } else T = gm_trig(0, siner->r / 6);
    self->x = self->x + T * sf->r;
    siner->r = siner->r + 1;
    rw = R.w;
    if (num_gt(&self->x, &rw)) {
        self->x = -10;
        if (R.index == 68) self->x = 2300;
    }
    return 1;
}

/* ------------------------------------------------------------ spec 016: obj_6pan_fire, Step (the Flowey fight's pan flames) */
static int native_panfire_step(Instance *self) {
    double rh = tx_dbl(R.h);
    if (num_gt(&self->y, &rh)) return 0;            /* (the flame is destroyed there: the VM's) */
    if (num_gt(&self->vspeed, &d_zero)) inst_set_depth(self, -13);
    self->visible = 1;
    return 1;
}

/* ------------------------------------------------------------ spec 033: obj_amalgambul_parent, End Step
 * Every Amalgamate bullet: its box against the heart (User Event 6 on a hit), and the end of the enemy's turn. */
static struct { int init, ok, retry, heart, turntimer, mnfight; BuiltinFn coll; } ab;
static int native_amalgambul_endstep(Instance *self) {
    RValue a[7], ret, *tt;
    BBox b;
    int near = 0;
    if (!ab.init || (!ab.ok && ab.retry && --ab.retry == 0)) {
        ab.init = 1;
        ab.heart = find_object("obj_heart");
        ab.coll = builtin_lookup("collision_rectangle");
        ab.turntimer = global_slot("turntimer"); ab.mnfight = global_slot("mnfight");
        ab.ok = ab.heart >= 0 && ab.coll && ab.turntimer >= 0 && ab.mnfight >= 0;
        ab.retry = !ab.ok && ab.heart >= 0 && ab.coll ? 64 : 0;
    }
    if (!ab.ok) return 0;
    {
        /* a heart whose box the bullet's cannot reach (collide.c inst_far_apart: from their places and sizes, no box
         * made) is not found: with every heart so, the test finds nothing */
        Instance *one, **list;
        int n = coll_list(ab.heart, &one, &list), k;
        if (n < 0) near = one && one != self && !inst_far_apart(self, one);
        else {
            for (k = 0; k < n && !near; k++) near = list[k] != self && !inst_far_apart(self, list[k]);
            if (list) inst_free_list(list);
        }
    }
    if (near) {
        /* collision_rectangle(bbox_left, bbox_top, bbox_right, bbox_bottom, obj_heart, false, true), the builtin
         * itself; the four values as the builtin variables give them */
        if (inst_bbox(self, &b)) { a[0] = rv_real(b.l); a[1] = rv_real(b.t); a[2] = rv_real(b.r); a[3] = rv_real(b.b); }
        else { a[0] = rv_real(self->x); a[1] = rv_real(self->y); a[2] = rv_real(self->x); a[3] = rv_real(self->y); }
        a[4] = rv_real(ab.heart); a[5] = rv_real(0); a[6] = rv_real(1);
        ret = rv_real(0);
        ab.coll(&ret, 7, a);
        if (ret.type == VT_REAL && dbl_gt_half(&ret.r)) {
            Handler *h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + 6));
            if (h) event_perform_handler(self, g_other, h);
        }
    }
    tt = &g_globals[ab.turntimer];
    if (tt->type == VT_REAL && cmp3_d(&tt->r, &d_zero) <= 0) {
        RValue t = rv_real(-1);
        rv_assign(tt, &t);
        t = rv_real(3);
        rv_assign(&g_globals[ab.mnfight], &t);
        inst_destroy(self, 1);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 031: obj_time, Begin Step, in the Lite and Plain Flowey fight
 * The input object: the keyboard into the game's control variables, every step.  Only in the fight's Lite and Plain
 * picture, where its share of a step counts; a joystick, the text skip, F4 and Esc are the VM's. */
extern uint8_t *g_flite_vis;
extern int g_flowey_fast, g_flite_exact;
enum { T_STARTED, T_PAUSED, T_TIME, T_JT, T_J_CH, T_UP, T_DOWN, T_LEFT, T_RIGHT, T_TRY_UP, T_TRY_DOWN, T_TRY_RIGHT,
       T_TRY_LEFT, T_IDLE, T_IDLE_TIME, T_CANQUIT, T_DEBUG_R, T_SPEC_RTIMER, T_QUIT, T_N };
static struct { int init, ok, retry, k[T_N], osflavor, debug, cns, cs, cp, flag, writer; } ot;
static RValue *own_reals3(int slot) {
    RValue *g = &g_globals[slot], *v;
    if (g->type != VT_ARR || g->a->ref != 1 || g->a->nrows < 1 || g->a->rows[0].len < 3) return NULL;
    v = g->a->rows[0].v;
    return (v[0].type | v[1].type | v[2].type) == VT_REAL ? v : NULL;
}
static int native_time_beginstep(Instance *self) {
    static const char *const nm[T_N] = {"started", "paused", "time", "jt", "j_ch", "up", "down", "left", "right", "try_up",
        "try_down", "try_right", "try_left", "idle", "idle_time", "canquit", "debug_r", "spec_rtimer", "quit"};
    static const int real_ones[] = {T_STARTED, T_PAUSED, T_TIME, T_JT, T_J_CH, T_TRY_UP, T_TRY_DOWN, T_TRY_RIGHT, T_TRY_LEFT,
                                    T_IDLE, T_CANQUIT};
    static const double d2 = 2, d6 = 6, d8 = 8;
    static const struct { int key, tryv, dirv; } arrows[4] = {{38, T_TRY_UP, T_UP}, {40, T_TRY_DOWN, T_DOWN},
                                                              {39, T_TRY_RIGHT, T_RIGHT}, {37, T_TRY_LEFT, T_LEFT}};
    RValue *v[T_N], *osf, *dbg, *cns, *cs, *cp;
    int i, N[3], P[3], canquit, idle, was_idle, any;
    if (!g_flite_vis || g_flowey_fast < 2 || g_flite_exact) return 0;
    if (!ot.init || (!ot.ok && ot.retry && --ot.retry == 0)) {
        int keys = 1;
        ot.init = 1;
        for (i = 0; i < T_N; i++) if ((ot.k[i] = key_of(nm[i])) < 0) keys = 0;
        ot.writer = find_object("OBJ_WRITER");
        ot.osflavor = global_slot("osflavor"); ot.debug = global_slot("debug"); ot.cns = global_slot("control_new_state");
        ot.cs = global_slot("control_state"); ot.cp = global_slot("control_pressed"); ot.flag = global_slot("flag");
        ot.ok = keys && ot.osflavor >= 0 && ot.debug >= 0 && ot.cns >= 0 && ot.cs >= 0 && ot.cp >= 0 && ot.flag >= 0;
        ot.retry = keys && !ot.ok ? 64 : 0;         /* (a global not set yet: asked again later) */
    }
    if (!ot.ok) return 0;
    for (i = 0; i < T_N; i++) {
        v[i] = ivar(self, ot.k[i]);
        if (!v[i] && i < T_DEBUG_R) return 0;
    }
    for (i = 0; i < (int)(sizeof real_ones / sizeof real_ones[0]); i++) if (v[real_ones[i]]->type != VT_REAL) return 0;
    if (v[T_IDLE_TIME]->type == VT_STR || v[T_IDLE_TIME]->type == VT_ARR) return 0;
    osf = &g_globals[ot.osflavor]; dbg = &g_globals[ot.debug];
    if (osf->type != VT_REAL || dbg->type != VT_REAL || num_is1(&dbg->r)) return 0;
    if (cmp3_d(&v[T_STARTED]->r, &d_zero) <= 0 || !num_eq(&v[T_J_CH]->r, &d_zero)) return 0;
    if (!(cns = own_reals3(ot.cns)) || !(cs = own_reals3(ot.cs)) || !(cp = own_reals3(ot.cp))) return 0;
    if (cns == cs || cns == cp || cs == cp) return 0;
    N[0] = key_down(90) || key_down(13);
    N[1] = key_down(88) || key_down(16);
    N[2] = key_down(67) || key_down(17);
    if (N[2]) {
        /* (the text skip: the VM's) */
        RValue *fl = &g_globals[ot.flag];
        const RValue *f28;
        if (fl->type != VT_ARR) return 0;
        f28 = arr_get(fl->a, 0, 28);
        if (f28 && f28->type != VT_REAL) return 0;
        if (f28 && num_is1(&f28->r) && ot.writer >= 0 && inst_resolve_first(ot.writer)) return 0;
    }
    if (key_pressed(115)) return 0;
    canquit = num_is1(&v[T_CANQUIT]->r);
    if (canquit && (!v[T_DEBUG_R] || !v[T_SPEC_RTIMER] || !v[T_QUIT] || v[T_SPEC_RTIMER]->type != VT_REAL || key_down(27)))
        return 0;

    if (!dbl_gt_half(&v[T_PAUSED]->r)) v[T_TIME]->r = v[T_TIME]->r + 1;
    if (cmp3_d(&osf->r, &d2) <= 0) {
        v[T_JT]->r = v[T_JT]->r + 1;
        if (cmp3_d(&v[T_JT]->r, &d8) >= 0) v[T_JT]->r = 0;
    }
    for (i = 0; i < 3; i++) P[i] = !dbl_gt_half(&cs[i].r) && N[i];
    for (i = 0; i < 3; i++) { cns[i].r = N[i]; cp[i].r = P[i]; cs[i].r = N[i]; }
    any = N[0] || N[1] || N[2];
    for (i = 0; i < 4; i++) {
        int held = key_down(arrows[i].key), rel = key_released(arrows[i].key), d;
        RValue *t = v[arrows[i].tryv];
        if (held) t->r = 1;
        if (rel) t->r = 0;
        d = dbl_gt_half(&t->r) ? held : 0;
        if (rel) d = 0;
        var_num(v[arrows[i].dirv], d);
        if (d) any = 1;
    }
    idle = !any;
    was_idle = dbl_gt_half(&v[T_IDLE]->r);
    if (idle && !was_idle) var_num(v[T_IDLE_TIME], floor(g_current_time_ms));
    v[T_IDLE]->r = idle;
    if (canquit) {
        v[T_SPEC_RTIMER]->r = v[T_SPEC_RTIMER]->r + 1;
        if (cmp3_d(&v[T_SPEC_RTIMER]->r, &d6) >= 0) var_num(v[T_DEBUG_R], 0);
        var_num(v[T_QUIT], 0);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 070: the parked eye shots (the Lite and Plain Flowey fight)
 * The eye attacks leave about 70 shots far off the screen, parked by the game: inactive and invisible.  Nothing they
 * do there is ever read, so with the fight's Lite or Plain picture the engine leaves them alone (step.c: no Step
 * event, motion, animation, collision events of their own, nor - with memorymode 1 - the outside test).
 * g_park_obj: obj_eyeshot_a while that is on (ffast.c ffast_frame), else -1; a parked shot is an instance of exactly
 * that object that is not visible (gm.h inst_parked). */
int g_park_obj = -1;
static int k_shot[3] = {-2, -2, -2};         /* memorymode, size, active: the eye shots' variables (gm.h shot_nv) */
#define k_memorymode k_shot[0]
#define k_shot_active k_shot[2]
enum { SV_MEMORYMODE, SV_SIZE, SV_ACTIVE };
void shot_nv_fill(Instance *in) {
    if (k_shot[0] == -2) { k_shot[0] = key_of("memorymode"); k_shot[1] = key_of("size"); k_shot[2] = key_of("active"); }
    nv_fill(in, NV_SHOT, k_shot, 3);
}

/* ------------------------------------------------------------ spec 004: obj_eyeshot_a, Step (the Flowey fight's eye shots)
 * A shot that has grown stays just under 1 (0.1 added nine times), which the VM calls equal to 1: anything from
 * 0.999995 up is not "less than 1" (the tolerance is 0.00001), without the VM's comparison. */
static int native_eyeshot_step(Instance *self) {
    RValue *size;
    double s;
    if (self->obj == g_park_obj && !self->visible) return 1;       /* a parked shot (spec 070): nothing */
    size = shot_nv(self)[SV_SIZE];
    if (!size || size->type != VT_REAL) return 0;
    self->image_angle = self->image_angle + 10;
    s = size->r;
    if (!(s >= 0.999995) && num_lt(&size->r, &d_one)) size->r = s = s + 0.1;
    self->image_xscale = s;
    self->image_yscale = s;
    return 1;
}

/* ------------------------------------------------------------ spec 069: events that would change nothing in the last Flowey fight
 * A hundred bullets and eye shots test every step whether they touch the heart or have left the room, and mostly
 * the event would change nothing just then (the heart invulnerable after a hit, the shot inactive ..).  step.c
 * leaves such a test out, in the fight's room while it is drawn the fast way.  The event codes are known by their
 * byte code hash and their objects (noop_class, made once); noop_now says whether one changes nothing for an
 * instance at this moment.  Values that are missing or not numbers mean "test as usual". */
enum { NOOP_NONE, NOOP_ALWAYS, NOOP_INV, NOOP_IMG, NOOP_IMG_INV, NOOP_TYPE_A, NOOP_TYPE_A_INV, NOOP_TYPE_B, NOOP_TYPE_B_INV,
       NOOP_ACTIVE, NOOP_ACTIVE_HIT, NOOP_OUTSIDE };
static uint8_t *noop_tab;                   /* per handler (G.handlers) */
static int noop_made, noop_my_inv = -1, noop_k_type = -1;
static uint32_t handler_hash(const Handler *h) { return h && h->n == 1 && (unsigned)h->code < (unsigned)G.ncode ? code_hash(h->code) : 0; }
static void noop_make(void) {
    int heart = find_object("obj_vsflowey_heart"), P1 = find_object("obj_floweybullet_parent"), P6 = find_object("obj_6bparent");
    int eyeshot = find_object("obj_eyeshot_a"), gigavine = find_object("obj_gigavine"), o, e, p1ok, p6ok;
    Handler *h;
    noop_made = 1;
    noop_tab = (uint8_t *)xcalloc((size_t)G.nhandlers + 1, 1);
    noop_k_type = key_of("type");
    if (heart < 0) return;
    h = P1 >= 0 ? find_sub_handler(P1, SUB_COLLISION, heart) : NULL;
    p1ok = h && h->obj == P1 && handler_hash(h) == 0x6B9A897Fu;
    h = P6 >= 0 ? find_sub_handler(P6, SUB_COLLISION, heart) : NULL;
    p6ok = h && h->obj == P6 && handler_hash(h) == 0x67FE1B13u;
    for (o = 0; o < G.nobj; o++) {
        const Object *ob = &G.obj[o];
        for (e = 0; e < ob->nsub[SUB_COLLISION]; e++) {
            uint32_t hash;
            int cls = NOOP_NONE, hi = ob->sub[SUB_COLLISION][e].h;
            if (ob->sub[SUB_COLLISION][e].sub != heart || noop_tab[hi]) continue;
            h = &G.handlers[hi];
            hash = handler_hash(h);
            if (hash == 0x850B939Fu) cls = NOOP_ALWAYS;
            else if (hash == 0x6B9A897Fu && h->obj == P1 && p1ok) cls = NOOP_INV;
            else if (hash == 0x67FE1B13u && h->obj == P6 && p6ok) cls = NOOP_INV;
            else if (h->obj == o && ob->parent == P1 && P1 >= 0) {
                if (hash == 0x90B2FA2Eu) cls = p1ok ? NOOP_IMG_INV : NOOP_IMG;
                else if (hash == 0x732F2836u && (o == eyeshot || o == gigavine)) cls = p1ok ? NOOP_ACTIVE_HIT : NOOP_ACTIVE;
            } else if (h->obj == o && ob->parent == P6 && P6 >= 0) {
                if (hash == 0x332A499Cu) cls = p6ok ? NOOP_TYPE_A_INV : NOOP_TYPE_A;
                else if (hash == 0x3338752Fu) cls = p6ok ? NOOP_TYPE_B_INV : NOOP_TYPE_B;
            } else if (h->obj == o && hash == 0x732F2836u && (o == eyeshot || o == gigavine)) cls = NOOP_ACTIVE;
            /* (a handler several objects share is classed for the object that defines it: the same for all) */
            noop_tab[hi] = (uint8_t)cls;
        }
    }
    if (eyeshot >= 0) {
        h = obj_handler(eyeshot, EV_OTHER(OTHER_OUTSIDE));
        if (h && h->obj == eyeshot && handler_hash(h) == 0x3DC13DA3u) noop_tab[h - G.handlers] = NOOP_OUTSIDE;
    }
}
/* step.c: the class of an event's code (0: none), in the fight drawn the fast way */
int noop_class(const Handler *h) {
    if (g_native_off || !h) return 0;
    if (!noop_made) noop_make();
    return noop_tab[h - G.handlers];
}
/* invulnerable: global.my_inv is a number >= 0.  g_noop_inv keeps the answer (-1: ask again) - step.c forgets it at
 * the start of a pass and after every event the pass runs (only an event can change the global) */
int g_noop_inv = -1;
static int noop_inv(void) {
    static const double z = 0;
    RValue *v;
    if (g_noop_inv >= 0) return g_noop_inv;
    if (noop_my_inv < 0 && (noop_my_inv = global_slot("my_inv")) < 0) return 0;
    v = &g_globals[noop_my_inv];
    return g_noop_inv = v->type == VT_REAL && cmp3_d(&v->r, &z) >= 0;
}
/* the event of class cls changes nothing for any instance now */
int noop_all(int cls) { return cls == NOOP_ALWAYS || (cls == NOOP_INV && noop_inv()); }
/* the event of class cls would change nothing for this instance now */
int noop_now(Instance *in, int cls) {
    static const double d3 = 3, d18 = 18, d03 = 0.3;
    RValue *v;
    switch (cls) {
    case NOOP_ALWAYS: return 1;
    case NOOP_INV: return noop_inv();
    case NOOP_IMG: case NOOP_IMG_INV:
        if (num_lt(&in->image_index, &d3) || num_gt(&in->image_index, &d18)) return 1;
        return cls == NOOP_IMG_INV && noop_inv();
    case NOOP_TYPE_A: case NOOP_TYPE_A_INV:
        if (!real_var(in, noop_k_type, &v)) return 0;
        if (!num_eq(&v->r, &d_zero)) return 1;
        return cls == NOOP_TYPE_A_INV && noop_inv();
    case NOOP_TYPE_B: case NOOP_TYPE_B_INV:
        if (!real_var(in, noop_k_type, &v)) return 0;
        if (num_eq(&v->r, &d_zero)) return cls == NOOP_TYPE_B_INV && noop_inv();
        return !num_is1(&v->r);
    case NOOP_ACTIVE: case NOOP_ACTIVE_HIT:
        v = shot_nv(in)[SV_ACTIVE];
        if (!v || v->type != VT_REAL) return 0;
        if (!num_is1(&v->r)) return 1;
        if (cls != NOOP_ACTIVE_HIT) return 0;
        return noop_inv() || cmp3_d(&in->image_alpha, &d03) <= 0;
    case NOOP_OUTSIDE: {
        RValue *act;
        v = shot_nv(in)[SV_MEMORYMODE];
        if (!v || v->type != VT_REAL) return 0;
        if (!num_eq(&v->r, &d_zero) && !num_is1(&v->r)) return 1;
        if (!num_is1(&v->r) || in->visible) return 0;
        if (in->obj == g_park_obj) return 1;
        act = in->nv_v[SV_ACTIVE];
        return act && act->type == VT_REAL && !(DBL_HI(&act->r) | DBL_LO(&act->r));
    }
    }
    return 0;
}

/* ------------------------------------------------------------ spec 010: obj_floweyarm, Draw (Flowey's arms at rest)
 * The arm sways and breathes with siner.  Lite / Plain fight with parking on: on a frame that is not drawn the three
 * values that only place its picture are left as they were (the next drawn frame makes them). */
static struct { int init, siner, frozen, acon, desperate, growth, ssx, ssy, xr; } fa;
static int native_floweyarm_draw(Instance *self) {
    RValue *siner, *frozen, *acon, *desperate, *growth, *ssx, *ssy, *xr;
    double xs = self->image_xscale;
    int d, lazy = g_null_render && g_park_obj >= 0;
    if (!fa.init) {
        fa.init = 1;
        fa.siner = key_of("siner"); fa.frozen = key_of("frozen"); fa.acon = key_of("acon"); fa.desperate = key_of("desperate");
        fa.growth = key_of("growth"); fa.ssx = key_of("ssx"); fa.ssy = key_of("ssy"); fa.xr = key_of("xr");
    }
    if (!real_var(self, fa.siner, &siner) || !real_var(self, fa.frozen, &frozen) || !real_var(self, fa.acon, &acon) ||
        !real_var(self, fa.desperate, &desperate)) return 0;
    if (fa.growth < 0 || fa.ssx < 0 || fa.ssy < 0 || fa.xr < 0) return 0;
    growth = ivar(self, fa.growth); ssx = ivar(self, fa.ssx); ssy = ivar(self, fa.ssy); xr = ivar(self, fa.xr);
    if (!growth || !ssx || !ssy || !xr || !num_eq(&acon->r, &d_zero)) return 0;
    for (d = 0; d < 2; d++) {
        double g, sx, sy;
        if (d == 0 ? !num_eq(&desperate->r, &d_zero) : !num_is1(&desperate->r)) continue;
        if (num_eq(&frozen->r, &d_zero)) siner->r = siner->r + (d ? 1.2 : 0.8);
        if (lazy) continue;
        g = 1 + gm_trig(1, siner->r / 6) * 0.03;
        sx = (gm_trig(0, siner->r / 3) * (d ? 5 : 4)) * xs;
        sy = gm_trig(1, siner->r / 3) * (d ? 8 : 4);
        var_num(growth, g); var_num(ssx, sx); var_num(ssy, sy);
        if (!g_null_render)
            draw_sprite_ext(self->sprite_index, self->image_index, self->x - sx, d ? (self->y + sy) + 2 : self->y + sy, xs, g, 0,
                            (uint32_t)self->image_blend & 0xFFFFFF, 1);
    }
    var_num(xr, -xs);
    return 1;
}

/* ------------------------------------------------------------ spec 014: obj_floweyx_mouth, Draw on frames that are not drawn
 * On a skipped frame only the mouth's counters change (the drawn frames are the VM's). */
enum { MO_ONOFF, MO_CON, MO_FROZEN, MO_SINER, MO_DESPERATE, MO_ANIM, MO_MODE, MO_ROTBONUS, MO_XBONUS, MO_YBONUS, MO_LAUGH,
       MO_LAUGHTIMER, MO_N };
static struct { int init, k[MO_N], op, cntr, debug; } mo;
static int native_floweymouth_draw(Instance *self) {
    static const char *const nm[MO_N] = {"onoff", "con", "frozen", "siner", "desperate", "anim", "mode", "rotbonus", "xbonus",
        "ybonus", "laugh", "laughtimer"};
    static const double d2 = 2, d3 = 3, d4 = 4, d5 = 5, d6 = 6, d7 = 7, dm4 = -4, dm8 = -8, d15 = 15, d24 = 24;
    static const double lt[7][3] = {{-3, -1, 0}, {6, 2, -1}, {18, 4, -3}, {20, 6, -4}, {12, 4, -3}, {6, 2, -2}, {0, 0, 0}};
    RValue *v[MO_N], *op, *cntr = NULL, *dbg;
    int i, con4;
    if (!g_null_render) return 0;
    if (!mo.init) {
        mo.init = 1;
        for (i = 0; i < MO_N; i++) mo.k[i] = key_of(nm[i]);
        mo.op = key_of("op"); mo.cntr = key_of("cntr");
        mo.debug = global_slot("debug");
    }
    if (mo.debug < 0 || mo.op < 0) return 0;
    for (i = 0; i < MO_N; i++) if (!real_var(self, mo.k[i], &v[i])) return 0;
    if (!(op = ivar(self, mo.op))) return 0;
    con4 = num_eq(&v[MO_CON]->r, &d4);
    if (con4 && !real_var(self, mo.cntr, &cntr)) return 0;
    dbg = &g_globals[mo.debug];
    if (dbg->type != VT_REAL || num_is1(&dbg->r)) return 0;
    if (num_eq(&v[MO_CON]->r, &d3) || num_eq(&v[MO_CON]->r, &d5) || num_eq(&v[MO_CON]->r, &d7)) return 0;

    v[MO_ONOFF]->r = v[MO_ONOFF]->r + 1;
    if (num_gt(&v[MO_ONOFF]->r, &d3)) v[MO_ONOFF]->r = 0;
    g_draw_color = 0;
    if (con4) cntr->r = cntr->r + 1;
    if (num_eq(&v[MO_FROZEN]->r, &d_zero)) {
        v[MO_SINER]->r = v[MO_SINER]->r + 1;
        if (num_is1(&v[MO_DESPERATE]->r)) v[MO_SINER]->r = v[MO_SINER]->r + 0.4;
        v[MO_ANIM]->r = v[MO_ANIM]->r + 0.25;
    }
    var_num(op, 60);
    {
        double *rb = &v[MO_ROTBONUS]->r, *xb = &v[MO_XBONUS]->r, *yb = &v[MO_YBONUS]->r, *md = &v[MO_MODE]->r;
        if (num_eq(md, &d_zero)) {
            *rb = num_gt(rb, &d_zero) ? *rb - 5 : 0;
            *xb = num_gt(xb, &d_zero) ? *xb - 2 : 0;
            *yb = 0;
        }
        if (num_is1(md)) {
            if (num_gt(yb, &dm4)) *yb = *yb - 2;
            if (num_lt(xb, &d6)) *xb = *xb + 2;
            if (num_lt(rb, &d15)) *rb = *rb + 5;
        }
        if (num_eq(md, &d2)) {
            if (num_gt(yb, &dm8)) *yb = *yb - 4;
            if (num_lt(xb, &d6)) *xb = *xb + 2;
            if (num_lt(rb, &d24)) *rb = *rb + 8;
        }
        if (num_is1(&v[MO_LAUGH]->r)) {
            double *t = &v[MO_LAUGHTIMER]->r;
            v[MO_SINER]->r = 0;
            *t = *t + 1;
            for (i = 0; i < 7; i++) {
                double k = i + 1;
                if (num_eq(t, &k)) { *rb = lt[i][0]; *xb = lt[i][1]; *yb = lt[i][2]; }
            }
            if (num_eq(t, &d6)) *t = 1;
        }
    }
    (void)d5; (void)d7;
    return 1;
}

/* ------------------------------------------------------------ spec 011: obj_floweyx_lefteye, Draw on frames that are not drawn
 * On a skipped frame only the eye's variables change.  Lite / Plain fight with parking on: the three values that only
 * place its picture are left out, and the charging eye (con 3, 10) only counts on. */
static struct { int init, con, frozen, siner, desperate, md, rot, rotx, roty, op, siner2, debug; } le;
static int native_floweylefteye_draw(Instance *self) {
    static const double d3 = 3, d4 = 4, d10 = 10;
    RValue *con, *frozen, *siner, *desperate, *md, *rot, *rotx, *roty, *op, *dbg, *siner2;
    int lite = g_park_obj >= 0, f0, f4;
    if (!g_null_render) return 0;
    if (!le.init) {
        le.init = 1;
        le.con = key_of("con"); le.frozen = key_of("frozen"); le.siner = key_of("siner"); le.desperate = key_of("desperate");
        le.md = key_of("md"); le.rot = key_of("rot"); le.rotx = key_of("rotx"); le.roty = key_of("roty"); le.op = key_of("op");
        le.siner2 = key_of("siner2");
        le.debug = global_slot("debug");
    }
    if (le.debug < 0 || le.rot < 0 || le.rotx < 0 || le.roty < 0 || le.op < 0) return 0;
    if (!real_var(self, le.con, &con) || !real_var(self, le.frozen, &frozen) || !real_var(self, le.siner, &siner) ||
        !real_var(self, le.desperate, &desperate) || !real_var(self, le.md, &md)) return 0;
    rot = ivar(self, le.rot); rotx = ivar(self, le.rotx); roty = ivar(self, le.roty); op = ivar(self, le.op);
    if (!rot || !rotx || !roty || !op) return 0;
    dbg = &g_globals[le.debug];
    if (dbg->type != VT_REAL || num_is1(&dbg->r)) return 0;
    if (!num_eq(&con->r, &d_zero)) {
        /* (Lite: the charging eye) */
        if (!lite || !(num_eq(&con->r, &d3) || num_eq(&con->r, &d10)) || !real_var(self, le.siner2, &siner2)) return 0;
        siner2->r = siner2->r + 1.2;
        md->r = 1;
        var_num(op, 250);
        return 1;
    }
    f0 = num_eq(&frozen->r, &d_zero);
    f4 = num_eq(&frozen->r, &d4);
    if (f0) {
        siner->r = siner->r + 1;
        if (num_is1(&desperate->r)) siner->r = siner->r + 0.1;
    } else if (!f4) {
        double r1 = gm_random(6), r2 = gm_random(6);
        self->x = (self->xstart + r1) - r2;
    }
    if (!lite) {
        var_num(rot, gm_trig(0, siner->r / 3) * 4);
        var_num(rotx, gm_trig(0, siner->r / 4) * 3);
        var_num(roty, gm_trig(1, siner->r / 4) * 3);
    }
    if (num_eq(&md->r, &d_zero) && num_is1(&desperate->r) && !f0 && !f4) { (void)gm_random(2); (void)gm_random(3); }
    var_num(op, 250);
    return 1;
}

/* ------------------------------------------------------------ specs 006, 007, 008: obj_sidestalk, obj_bgpipe, obj_vines_flowey, Draw
 * Three decorations of Flowey's body that sway with their siner: one, three and three sprites. */
static struct { int init, siner, frozen, growth, ssx, ssy; } ss;
static int native_sidestalk_draw(Instance *self) {
    RValue *siner, *frozen, *growth, *ssx, *ssy;
    double g, sx, sy, xs = self->image_xscale;
    int f0;
    if (!ss.init) {
        ss.init = 1;
        ss.siner = key_of("siner"); ss.frozen = key_of("frozen"); ss.growth = key_of("growth"); ss.ssx = key_of("ssx");
        ss.ssy = key_of("ssy");
    }
    if (!real_var(self, ss.siner, &siner) || !real_var(self, ss.frozen, &frozen) || ss.growth < 0 || ss.ssx < 0 || ss.ssy < 0)
        return 0;
    growth = ivar(self, ss.growth); ssx = ivar(self, ss.ssx); ssy = ivar(self, ss.ssy);
    if (!growth || !ssx || !ssy) return 0;
    f0 = num_eq(&frozen->r, &d_zero);
    if (f0) siner->r = siner->r + 1;
    g = 1 + gm_trig(1, siner->r / 5) * 0.01;
    sx = (gm_trig(0, siner->r / 3) * 2) * xs;
    sy = gm_trig(1, siner->r / 3) * 2;
    var_num(growth, g); var_num(ssx, sx); var_num(ssy, sy);
    self->image_speed = f0 ? 3 : 1;
    if (!g_null_render)
        draw_sprite_ext(self->sprite_index, self->image_index, self->x - sx, self->y + sy, xs, g, 0,
                        (uint32_t)self->image_blend & 0xFFFFFF, 1);
    return 1;
}
enum { BP_MSIN, BP_YSIN, BP_GROWTH, BP_MSIN2, BP_YSIN2, BP_GROWTH2, BP_MSIN3, BP_YSIN3, BP_GROWTH3, BP_BLEND3, BP_N };
static struct { int init, siner, frozen, k[BP_N]; } bp;
static int native_bgpipe_draw(Instance *self) {
    static const char *const nm[BP_N] = {"msin", "ysin", "growth", "msin2", "ysin2", "growth2", "msin3", "ysin3", "growth3",
        "blend3"};
    RValue *siner, *frozen, *v[BP_N];
    double sv, w[BP_N], xs = self->image_xscale;
    uint32_t b3;
    int i, c1 = self->image_blend, r, g, b;
    if (!bp.init) {
        bp.init = 1;
        bp.siner = key_of("siner"); bp.frozen = key_of("frozen");
        for (i = 0; i < BP_N; i++) bp.k[i] = key_of(nm[i]);
    }
    if (!real_var(self, bp.siner, &siner) || !real_var(self, bp.frozen, &frozen)) return 0;
    for (i = 0; i < BP_N; i++) if (bp.k[i] < 0 || !(v[i] = ivar(self, bp.k[i]))) return 0;
    if (num_eq(&frozen->r, &d_zero)) siner->r = siner->r + 1;
    sv = siner->r;
    w[BP_MSIN] = gm_trig(0, sv / 9) * 2; w[BP_YSIN] = gm_trig(1, sv / 8) * 1; w[BP_GROWTH] = gm_trig(0, sv / 7) * 0.012;
    w[BP_MSIN2] = gm_trig(0, sv / 10) * 1.5; w[BP_YSIN2] = gm_trig(1, sv / 9) * 0.8; w[BP_GROWTH2] = gm_trig(0, sv / 8) * 0.01;
    w[BP_MSIN3] = gm_trig(0, sv / 11) * 1; w[BP_YSIN3] = gm_trig(1, sv / 10) * 0.5; w[BP_GROWTH3] = gm_trig(0, sv / 9) * 0.005;
    /* merge_color(image_blend, 0, 0.4) */
    r = (int)((c1 & 255) * (1 - 0.4) + 0 * 0.4);
    g = (int)(((c1 >> 8) & 255) * (1 - 0.4) + 0 * 0.4);
    b = (int)(((c1 >> 16) & 255) * (1 - 0.4) + 0 * 0.4);
    b3 = (uint32_t)((r & 255) | ((g & 255) << 8) | ((b & 255) << 16));
    w[BP_BLEND3] = b3;
    for (i = 0; i < BP_N; i++) var_num(v[i], w[i]);
    if (!g_null_render) {
        int spr = self->sprite_index;
        double sub = self->image_index, x = self->x, y = self->y;
        draw_sprite_ext(spr, sub, x + (w[BP_MSIN3] - 60) * xs, (y + w[BP_YSIN3]) - 20, w[BP_GROWTH3] + xs, 1, 0, b3, 1);
        draw_sprite_ext(spr, sub, x + (w[BP_MSIN2] - 40) * xs, (y + w[BP_YSIN2]) - 10, w[BP_GROWTH2] + xs, 1, 0, b3, 1);
        draw_sprite_ext(spr, sub, x + w[BP_MSIN] * xs, y + w[BP_YSIN], w[BP_GROWTH] + xs, 1, 0, (uint32_t)c1 & 0xFFFFFF, 1);
    }
    return 1;
}
enum { VF_GROWTH, VF_GROWTH2, VF_GROWTH3, VF_SSX, VF_SSX2, VF_SSX3, VF_N };
static struct { int init, siner, frozen, k[VF_N]; } vf;
static int native_vinesflowey_draw(Instance *self) {
    static const char *const nm[VF_N] = {"growth", "growth2", "growth3", "ssx", "ssx2", "ssx3"};
    RValue *siner, *frozen, *v[VF_N];
    double sv, w[VF_N], xs = self->image_xscale;
    int i;
    if (!vf.init) {
        vf.init = 1;
        vf.siner = key_of("siner"); vf.frozen = key_of("frozen");
        for (i = 0; i < VF_N; i++) vf.k[i] = key_of(nm[i]);
    }
    if (!real_var(self, vf.siner, &siner) || !real_var(self, vf.frozen, &frozen)) return 0;
    for (i = 0; i < VF_N; i++) if (vf.k[i] < 0 || !(v[i] = ivar(self, vf.k[i]))) return 0;
    if (num_eq(&frozen->r, &d_zero)) siner->r = siner->r + 1;
    sv = siner->r;
    w[VF_GROWTH] = 1 + gm_trig(0, sv / 6) * 0.05;
    w[VF_GROWTH2] = 1 + gm_trig(1, sv / 6) * 0.05;
    w[VF_GROWTH3] = 1 - gm_trig(0, sv / 7) * 0.05;
    w[VF_SSX] = (gm_trig(0, sv / 4) * 2) * xs;
    w[VF_SSX2] = (gm_trig(0, sv / 5) * 1) * xs;
    w[VF_SSX3] = (gm_trig(1, sv / 6) * 0.5) * xs;
    for (i = 0; i < VF_N; i++) var_num(v[i], w[i]);
    if (!g_null_render) {
        uint32_t col = (uint32_t)self->image_blend & 0xFFFFFF;
        double sub = self->image_index, x = self->x, y = self->y;
        draw_sprite_ext(2298, sub, (x - w[VF_SSX3]) + 20, y, xs, w[VF_GROWTH3], 0, col, 1);
        draw_sprite_ext(2297, sub, (x - w[VF_SSX2]) - 20, y, xs, w[VF_GROWTH2], 0, col, 1);
        draw_sprite_ext(2296, sub, x - w[VF_SSX], y, xs, w[VF_GROWTH], 0, col, 1);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 009: obj_flowey_bgdraw, Draw (the Flowey fight's moving backgrounds) */
static struct { int init, siner, i, siner2; } bgd;
static int native_floweybgdraw_draw(Instance *self) {
    RValue *siner, *vi, *s2, t;
    int k;
    if (!bgd.init) { bgd.init = 1; bgd.siner = key_of("siner"); bgd.i = key_of("i"); bgd.siner2 = key_of("siner2"); }
    if (!real_var(self, bgd.siner, &siner) || bgd.i < 0 || bgd.siner2 < 0) return 0;
    vi = ivar(self, bgd.i); s2 = ivar(self, bgd.siner2);
    if (!vi || !s2) return 0;
    for (k = 0; k < 8; k++) {
        double q = siner->r + (double)k, v = gm_trig(0, q / 8);
        var_num(s2, q);
        t = rv_real(0.5 + v * 0.4);
        bvar_set(self, BV_background_alpha, k, &t);
        t = rv_real(0);
        bvar_get(self, BV_background_x, k, &t);
        t.r = t.r + v * 1;
        bvar_set(self, BV_background_x, k, &t);
    }
    var_num(vi, 8);
    siner->r = siner->r + 1;
    return 1;
}

/* ------------------------------------------------------------ spec 018: obj_6shoe_musicnote, Step (the shoe soul's notes) */
static int native_musicnote_step(Instance *self) {
    static int k_siner = -2;
    RValue *siner;
    double q;
    if (k_siner == -2) k_siner = key_of("siner");
    if (!real_var(self, k_siner, &siner)) return 0;
    siner->r = siner->r + 1;
    q = siner->r / 3;
    self->x = self->x + gm_trig(0, q);
    self->y = self->y + gm_trig(1, q);
    return 1;
}

/* ------------------------------------------------------------ spec 073: blt_minihelix, Step (Toriel's fire)
 * h is a whole number (each flame counts its steps): sin(h / 5) * 8 and (-sin(h / 5)) * 8 kept by h (a pure function
 * of it: the same doubles), h + 1 as an integer - a division, a sine's look-up and two products less a flame
 * (~90 a frame; without a 387 each was a library call) */
static struct { int h, ok; double p8, n8; } mhm[128];
static int native_minihelix_step(Instance *self) {
    static int k_h = -2, k_r = -2;
    static const double d5 = 5, d8 = 8;
    RValue *h, *r;
    double p8, n8;
    int hi;
    if (k_h == -2) { k_h = key_of("h"); k_r = key_of("r"); }
    if (!real_var(self, k_h, &h) || !real_var(self, k_r, &r)) return 0;
    if (dbl_get_int(&h->r, &hi) && hi > -(1 << 20) && hi < (1 << 20)) {
        typeof(&mhm[0]) e = &mhm[hi & 127];
        if (!e->ok || e->h != hi) {
            const double sn = gm_trig(0, h->r / d5);
            e->p8 = sn * d8;
            e->n8 = (-sn) * d8;
            e->h = hi;
            e->ok = 1;
        }
        p8 = e->p8;
        n8 = e->n8;
        inst_set_hspeed(self, p8);
        if (num_is0(&r->r)) inst_set_hspeed(self, n8);         /* (not r != 0: a second write, as the VM's) */
        h->r = tx_dbl(hi + 1);
        SELFCHECK(dbl_same(&p8, &(double){gm_trig(0, (double)hi / d5) * d8}), "minihelix memo");
        return 1;
    }
    {
        const double sn = gm_trig(0, h->r / d5);
        inst_set_hspeed(self, sn * d8);
        if (num_is0(&r->r)) inst_set_hspeed(self, (-sn) * d8);    /* (not r != 0: a second write, as the VM's) */
        h->r = h->r + 1;
    }
    return 1;
}

/* ------------------------------------------------------------ spec 074: blt_crybullet and blt_crybullet2, Step (Napstablook's tears) */
static struct { int init, idealborder; } cb;
static int native_crybullet_step(Instance *self) {
    static const double d90 = 90;
    RValue *g, *e;
    if (!cb.init) { cb.init = 1; cb.idealborder = -2; }
    if (cb.idealborder < 0) cb.idealborder = global_slot("idealborder");    /* (asked again until the game has it) */
    if (cb.idealborder < 0) return 0;
    g = &g_globals[cb.idealborder];
    if (g->type != VT_ARR || g->a->nrows < 1 || g->a->rows[0].len < 4) return 0;
    e = &g->a->rows[0].v[3];
    if (e->type != VT_REAL) return 0;
    self->image_angle = *inst_direction(self) + d90;
    if (num_gt(&self->y, &e->r)) inst_destroy(self, 1);            /* (not y <= idealborder[3]) */
    return 1;
}
static int native_crybullet2_step(Instance *self) {
    static int k_dis = -2;
    static const double d90 = 90, d008 = 0.08, d01 = 0.1;
    RValue *dis;
    if (k_dis == -2) k_dis = key_of("disappear");
    if (!real_var(self, k_dis, &dis)) return 0;
    self->image_angle = *inst_direction(self) + d90;
    if (num_is1(&dis->r)) {
        self->image_alpha = self->image_alpha - d008;
        if (num_lt(&self->image_alpha, &d01)) inst_destroy(self, 1);    /* (not image_alpha >= 0.1) */
    }
    return 1;
}

/* ------------------------------------------------------------ spec 075: obj_sinefire_asghelix, Step (Asgore's fire helixes)
 * The collision test as spec 033's: a heart whose box the helix's cannot reach is not found, and with every heart so the
 * builtin's answer is "none"; else the builtin itself with the bbox values as the builtin variables give them. */
static struct { int init, ok, retry, heart, k[3], rh_h; double rh; BuiltinFn coll; } sh;
/* The far test against the heart (collide.c inst_far_apart) without the helix's whole position: far when floor(xa) and
 * floor(xb) are more than d = ra + rb + 2 apart, or the y's - that is xa >= floor(xb) + d + 1 or xa < floor(xb) - d -
 * asked of the helix's own x and y against those bounds (made into doubles once), while the heart's position, scales
 * and mask and the helix's scales and mask are the bits the bounds were made from (the helixes of a wave share them;
 * the mask as its two fields, inst_mask_sprite's inputs),
 * and the helix lies within 2^20 (where inst_far_apart makes its whole position).  The same answers as inst_far_apart:
 * ~250 helixes a step made their whole positions only for it. */
int inst_reach_at(Instance *in, int *x, int *y, int64_t *r);       /* collide.c */
int inst_reach_only(Instance *in, int64_t *r);
static struct {
    int ok, hmi, hspr, ami, aspr;      /* the heart's and the helix's mask_index and sprite_index (inst_mask_sprite's) */
    Instance *h;
    uint32_t hser, hb[8], ab[4];       /* the heart's x, y, xscale, yscale bits; the helix's xscale, yscale bits */
    double lo[2], hi[2];               /* far when x < lo[0] or x >= hi[0], y alike */
} hf;
static int helix_far(Instance *a, Instance *b) {
    const uint32_t xh = DBL_HI(&a->x) & 0x7FFFFFFFu, yh = DBL_HI(&a->y) & 0x7FFFFFFFu;
    if (xh >= 0x41300000u || yh >= 0x41300000u) return inst_far_apart(a, b);     /* (2^20 and up, inf, NaN) */
    if (!(hf.ok && b == hf.h && b->serial == hf.hser && DBL_LO(&b->x) == hf.hb[0] && DBL_HI(&b->x) == hf.hb[1] &&
          DBL_LO(&b->y) == hf.hb[2] && DBL_HI(&b->y) == hf.hb[3] && DBL_LO(&b->image_xscale) == hf.hb[4] &&
          DBL_HI(&b->image_xscale) == hf.hb[5] && DBL_LO(&b->image_yscale) == hf.hb[6] &&
          DBL_HI(&b->image_yscale) == hf.hb[7] && b->mask_index == hf.hmi && b->sprite_index == hf.hspr &&
          DBL_LO(&a->image_xscale) == hf.ab[0] && DBL_HI(&a->image_xscale) == hf.ab[1] &&
          DBL_LO(&a->image_yscale) == hf.ab[2] && DBL_HI(&a->image_yscale) == hf.ab[3] && a->mask_index == hf.ami &&
          a->sprite_index == hf.aspr)) {
        int xb, yb;
        int64_t ra, rb;
        int32_t d;
        hf.ok = 0;
        if (!inst_reach_at(b, &xb, &yb, &rb) || !inst_reach_only(a, &ra) || ((uint64_t)ra >> 28) || ((uint64_t)rb >> 28) ||
            xb <= -(1 << 29) || xb >= (1 << 29) || yb <= -(1 << 29) || yb >= (1 << 29))
            return inst_far_apart(a, b);
        d = (int32_t)ra + (int32_t)rb + 2;
        hf.lo[0] = int_dbl(xb - d); hf.hi[0] = int_dbl(xb + d + 1);
        hf.lo[1] = int_dbl(yb - d); hf.hi[1] = int_dbl(yb + d + 1);
        hf.h = b; hf.hser = b->serial;
        hf.hb[0] = DBL_LO(&b->x); hf.hb[1] = DBL_HI(&b->x); hf.hb[2] = DBL_LO(&b->y); hf.hb[3] = DBL_HI(&b->y);
        hf.hb[4] = DBL_LO(&b->image_xscale); hf.hb[5] = DBL_HI(&b->image_xscale);
        hf.hb[6] = DBL_LO(&b->image_yscale); hf.hb[7] = DBL_HI(&b->image_yscale);
        hf.hmi = b->mask_index; hf.hspr = b->sprite_index;
        hf.ab[0] = DBL_LO(&a->image_xscale); hf.ab[1] = DBL_HI(&a->image_xscale);
        hf.ab[2] = DBL_LO(&a->image_yscale); hf.ab[3] = DBL_HI(&a->image_yscale);
        hf.ami = a->mask_index; hf.aspr = a->sprite_index;
        hf.ok = 1;
    }
    {
        const int far = dbl_less_fin(&a->x, &hf.lo[0]) || !dbl_less_fin(&a->x, &hf.hi[0]) ||
                        dbl_less_fin(&a->y, &hf.lo[1]) || !dbl_less_fin(&a->y, &hf.hi[1]);
        SELFCHECK(far == inst_far_apart(a, b), "helix far test");
        return far;
    }
}
/* sin(s / sv) * sf by the bits of s, sv and sf (a pure function of them): the helixes of a wave share s and sf, and sv
 * is +4 and -4 by turns - ~250 helixes a frame ask for a few values (each a division, a sine and a product, soft float
 * without a 387).  The last two values first (consecutive helixes), then a table.  (Its index once dropped the sign of
 * sv - bit 31 of the hash: +4 and -4 took the same entry by turns and it never hit.) */
typedef struct { uint32_t k[6]; double t; int ok; } HxMemo;
static HxMemo hxm[64], hxr[2];
static int hxr_last;
static int native_asghelix_step(Instance *self) {
    static const double d100 = 100;
    RValue **v, *sv_s, *sv_sv, *sv_sf;
    double t;
    int near = 0;
    if (!sh.init || (!sh.ok && sh.retry && --sh.retry == 0)) {
        sh.init = 1;
        sh.heart = find_object("obj_heart");
        sh.coll = builtin_lookup("collision_rectangle");
        sh.k[0] = key_of("s"); sh.k[1] = key_of("sv"); sh.k[2] = key_of("sf");
        sh.ok = sh.heart >= 0 && sh.coll;
        sh.retry = !sh.ok ? 64 : 0;
        sh.rh_h = -1;
    }
    if (!sh.ok) return 0;
    /* (the three variables' entries kept with the instance while its table stays: gm.h nv_ok) */
    if (!nv_ok(self, NV_HELIX)) nv_fill(self, NV_HELIX, sh.k, 3);
    v = self->nv_v;
    if (!(sv_s = v[0]) || !(sv_sv = v[1]) || !(sv_sf = v[2]) || (sv_s->type | sv_sv->type | sv_sf->type) != VT_REAL) return 0;
#ifdef UT_SELFCHECK
    { double w_ = sv_s->r + 1, t_ = sv_s->r; if (dbl_add_int(&t_, 1)) SELFCHECK(dbl_same(&w_, &t_), "helix s + 1"); }
#endif
    if (!(UT_FIXED_PATHS && dbl_add_int(&sv_s->r, 1))) sv_s->r = sv_s->r + 1;      /* s += 1 */
    {
        const uint32_t a0 = DBL_LO(&sv_s->r), a1 = DBL_HI(&sv_s->r), b0 = DBL_LO(&sv_sv->r), b1 = DBL_HI(&sv_sv->r);
        const uint32_t c0 = DBL_LO(&sv_sf->r), c1 = DBL_HI(&sv_sf->r);
#define HX_IS(e) ((e)->ok && (e)->k[0] == a0 && (e)->k[1] == a1 && (e)->k[2] == b0 && (e)->k[3] == b1 && (e)->k[4] == c0 && \
                  (e)->k[5] == c1)
        if (HX_IS(&hxr[0])) { t = hxr[0].t; hxr_last = 0; }
        else if (HX_IS(&hxr[1])) { t = hxr[1].t; hxr_last = 1; }
        else {
            unsigned hh = (a0 * 0x9E3779B1u) ^ (a1 * 0x85EBCA77u) ^ (b1 * 0xC2B2AE3Du) ^ b0 ^ (c1 * 0x27D4EB2Fu) ^ c0;
            HxMemo *e;
            hh ^= hh >> 16;
            e = &hxm[(hh ^ (hh >> 6) ^ (hh >> 12)) & 63];
            if (HX_IS(e)) t = e->t;
            else {
                t = gm_trig(0, sv_s->r / sv_sv->r) * sv_sf->r;
                e->k[0] = a0; e->k[1] = a1; e->k[2] = b0; e->k[3] = b1; e->k[4] = c0; e->k[5] = c1; e->t = t; e->ok = 1;
            }
            hxr_last ^= 1;                  /* (the one not used last makes room) */
            hxr[hxr_last] = *e;
        }
#undef HX_IS
    }
    self->x = self->x + t;
    if (sh.rh_h != R.h) { sh.rh_h = R.h; sh.rh = tx_dbl(R.h) + d100; }
    if (num_gt(&self->y, &sh.rh)) inst_destroy(self, 1);            /* (not y <= room_height + 100; the event goes on) */
    {
        Instance *one, **list;
        int n = coll_list(sh.heart, &one, &list), k;
        if (n < 0) near = one && one != self && !helix_far(self, one);
        else {
            for (k = 0; k < n && !near; k++) near = list[k] != self && !helix_far(self, list[k]);
            if (list) inst_free_list(list);
        }
    }
    if (near) {
        RValue a[7], ret;
        BBox b;
        if (inst_bbox(self, &b)) { a[0] = rv_real(b.l); a[1] = rv_real(b.t); a[2] = rv_real(b.r); a[3] = rv_real(b.b); }
        else { a[0] = rv_real(self->x); a[1] = rv_real(self->y); a[2] = rv_real(self->x); a[3] = rv_real(self->y); }
        a[4] = rv_real(sh.heart); a[5] = rv_real(0); a[6] = rv_real(1);
        ret = rv_real(0);
        sh.coll(&ret, 7, a);
        if (ret.type == VT_REAL && dbl_gt_half(&ret.r)) {
            Handler *h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + 0));    /* event_user(0) */
            if (h) event_perform_handler(self, g_other, h);
        }
    }
    return 1;
}

/* ------------------------------------------------------------ spec 084: obj_cfire, Step (the ring of fire: Asgore, Lost Soul Toriel)
 * r -= rspeed, ang += angspeed, destroyed when not r > 0.5 (the event goes on), x = centerx + lengthdir_x(r, ang),
 * y = centery + lengthdir_y(r, ang), then the heart test as spec 075's.  The cosine and sine of ang * pi / 180 are the
 * library's from one reduction (fdsincos.h: the same doubles as the builtins' cos and sin), kept by the angle's bits:
 * Asgore's diff 0 rings never change their angle (the products with r and the sums still made each step); in Lost Soul
 * Toriel's rings it changes every step (~119 fires a frame). */
static struct { int init, ok, retry, heart, k[6]; BuiltinFn coll; } cf;
static struct CfMemo { uint32_t lo, hi; int ok; double sn, cs; } *cfm;   /* [64], made at the first use (6.39) */
static int native_cfire_step(Instance *self) {
    static const char *const nm[6] = {"r", "rspeed", "ang", "angspeed", "centerx", "centery"};
    static const double d05 = 0.5, d180 = 180.0;
    RValue **v, *r, *rs, *ang, *as, *cx, *cy;
    double sn, cs, t;
    int near = 0, i;
    if (!cf.init || (!cf.ok && cf.retry && --cf.retry == 0)) {
        cf.init = 1;
        cf.heart = find_object("obj_heart");
        cf.coll = builtin_lookup("collision_rectangle");
        for (i = 0; i < 6; i++) cf.k[i] = key_of(nm[i]);
        cf.ok = cf.heart >= 0 && cf.coll;
        cf.retry = !cf.ok ? 64 : 0;
    }
    if (!cf.ok) return 0;
    /* (r, rspeed, ang, angspeed kept with the instance while its table stays: gm.h nv_ok; centerx, centery asked) */
    if (!nv_ok(self, NV_CFIRE)) nv_fill(self, NV_CFIRE, cf.k, 4);
    v = self->nv_v;
    if (!(r = v[0]) || !(rs = v[1]) || !(ang = v[2]) || !(as = v[3]) || (r->type | rs->type | ang->type | as->type) != VT_REAL ||
        !real_var(self, cf.k[4], &cx) || !real_var(self, cf.k[5], &cy))
        return 0;
    r->r = r->r - rs->r;                                         /* 1 */
    ang->r = ang->r + as->r;                                     /* 2 */
    if (!num_gt(&r->r, &d05)) inst_destroy(self, 1);             /* 3 (not r > 0.5; the event goes on) */
    {
        const uint32_t lo = DBL_LO(&ang->r), hi = DBL_HI(&ang->r);
        static struct CfMemo one;                    /* (no table: computed every time) */
        struct CfMemo *e;
        if (!cfm) cfm = (struct CfMemo *)calloc(64, sizeof *cfm);
        e = cfm ? &cfm[(lo * 0x9E3779B1u ^ hi * 0x85EBCA77u) >> 26] : &one;
        if (!cfm) one.ok = 0;
        if (e->ok && e->lo == lo && e->hi == hi) { sn = e->sn; cs = e->cs; }
        else {
            fd_sincos(ang->r * M_PI / d180, &sn, &cs);
            e->lo = lo; e->hi = hi; e->sn = sn; e->cs = cs; e->ok = 1;
        }
        SELFCHECK(dbl_same(&cs, &(double){cos(ang->r * M_PI / 180.0)}) && dbl_same(&sn, &(double){sin(ang->r * M_PI / 180.0)}),
                  "cfire sine and cosine");
    }
    t = r->r * cs;
    self->x = cx->r + t;                                         /* 4: centerx + lengthdir_x(r, ang) */
    t = -r->r * sn;
    self->y = cy->r + t;                                         /* 5: centery + lengthdir_y(r, ang) */
    {
        Instance *one, **list;
        int n = coll_list(cf.heart, &one, &list), k;
        if (n < 0) near = one && one != self && !inst_far_apart(self, one);
        else {
            for (k = 0; k < n && !near; k++) near = list[k] != self && !inst_far_apart(self, list[k]);
            if (list) inst_free_list(list);
        }
    }
    if (near) {
        RValue a[7], ret;
        BBox b;
        if (inst_bbox(self, &b)) { a[0] = rv_real(b.l); a[1] = rv_real(b.t); a[2] = rv_real(b.r); a[3] = rv_real(b.b); }
        else { a[0] = rv_real(self->x); a[1] = rv_real(self->y); a[2] = rv_real(self->x); a[3] = rv_real(self->y); }
        a[4] = rv_real(cf.heart); a[5] = rv_real(0); a[6] = rv_real(1);
        ret = rv_real(0);
        cf.coll(&ret, 7, a);
        if (ret.type == VT_REAL && dbl_gt_half(&ret.r)) {
            Handler *h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + 0));    /* event_user(0) */
            if (h) event_perform_handler(self, g_other, h);
        }
    }
    return 1;
}

/* ------------------------------------------------------------ spec 087: obj_undynex_body, Draw (Undyne the Undying's body)
 * siner, three sines (s_f, s_f2, s_f3), the body's six sprites, the face, the eye's beam and the shake's four random
 * numbers.  The slash (movetype 2: the arm turned, two instances made and destroyed) is left to the VM's event. */
enum { UB_MOVETYPE, UB_SINER, UB_PAUSE, UB_HEADY, UB_ARMV, UB_FACETYPE, UB_EYETIMER, UB_SHAKIFY, UB_SF, UB_SF2, UB_SF3, UB_N };
static struct { int init, ok, face, k[UB_N]; } ub;
/* a subimage as the drawing builtins take it (bi_draw.c sub_of): below 0 (not -0, not a nan), the instance's own */
static inline double bi_sub(const Instance *self, double s) {
    if (UT_FIXED_PATHS ? ((dbits(s) >> 63) && !dzero(s) && !dnan(s)) : s < 0) s = self->image_index;
    return s;
}
static int native_undynex_draw(Instance *self) {
    static const char *const nm[UB_N] = {"movetype", "siner", "pause", "heady", "arm_v", "facetype", "eyetimer", "shakify",
                                         "s_f", "s_f2", "s_f3"};
    static const double d2 = 2, d10 = 10, d40 = 40;
    RValue *v[UB_N], *fe = NULL;
    double sf, sf2, sf3, X, Y, sn;
    int i, draw = !g_null_render;
    if (!ub.init) {
        ub.init = 1;
        ub.ok = 1;
        for (i = 0; i < UB_N; i++) if ((ub.k[i] = key_of(nm[i])) < 0) ub.ok = 0;
        ub.face = -2;
    }
    if (!ub.ok) return 0;
    for (i = 0; i <= UB_SHAKIFY; i++) if (!real_var(self, ub.k[i], &v[i])) return 0;
    if (num_eq(&v[UB_MOVETYPE]->r, &d2)) return 0;                              /* (1: the slash, the VM's) */
    if (num_eq(&v[UB_FACETYPE]->r, &d2)) {                                       /* (5: global.faceemotion read) */
        if (ub.face == -2) ub.face = global_slot("faceemotion");
        if (ub.face < 0 || g_globals[ub.face].type != VT_REAL) return 0;
        fe = &g_globals[ub.face];
    }
    /* 2 */
    v[UB_SINER]->r = v[UB_SINER]->r + 1.4;
    if (num_eq(&v[UB_PAUSE]->r, &d_one)) v[UB_SINER]->r = 0;
    sn = v[UB_SINER]->r;
    /* 3 (made if missing, in this order: the others' entries may move) */
    sf = gm_trig(0, sn / 6);
    var_num(ivar_make(self, ub.k[UB_SF]), sf);
    sf2 = gm_trig(0, sn / 3);
    var_num(ivar_make(self, ub.k[UB_SF2]), sf2);
    sf3 = gm_trig(0, sn / 14);
    var_num(ivar_make(self, ub.k[UB_SF3]), sf3);
    for (i = 0; i <= UB_SHAKIFY; i++) v[i] = ivar(self, ub.k[i]);
    /* 4 */
    if (draw) {
        const double hy = v[UB_HEADY]->r;
        draw_sprite_ext(327, 0, self->x + 85, ((self->y + sf * 3) + hy) + 4, 2, 2, 70 - sf * 15, 0xFFFFFF, 1);
        draw_sprite_ext(330, 0, self->x + 100, self->y + 164, 2, 2, 0, 0xFFFFFF, 1);
        if (num_eq(&v[UB_ARMV]->r, &d_zero))
            draw_sprite_ext(331, 0, (self->x + 64) + sf * 5, (self->y + 78) + sf * 5, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(332, 0, (self->x + 136) + sf2 * 3, ((self->y + 78) + sf * 6) + sf2 * 2, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(328, 0, self->x + 100, (self->y + 78) + sf * 4, 2, 2, -(sf * 4), 0xFFFFFF, 1);
        draw_sprite_ext(329, 0, self->x + 100, (self->y + 122) + sf * 2, 2, 2, sf * 2, 0xFFFFFF, 1);
    }
    /* 5 */
    X = self->x + 100;
    Y = ((self->y + 28) + sf * 2) + v[UB_HEADY]->r;
    if (num_eq(&v[UB_FACETYPE]->r, &d_zero)) {
        if (num_eq(&v[UB_PAUSE]->r, &d_zero) && draw) draw_sprite_ext(322, bi_sub(self, floor(sn / 3)), X, Y, 2, 2, 0, 0xFFFFFF, 1);
        if (num_eq(&v[UB_PAUSE]->r, &d_one) && draw) draw_sprite_ext(324, bi_sub(self, floor(sn / 3)), X, Y, 2, 2, 0, 0xFFFFFF, 1);
    }
    if (num_eq(&v[UB_FACETYPE]->r, &d_one) && draw) draw_sprite_ext(325, bi_sub(self, floor(sn / 3)), X, Y, 2, 2, 0, 0xFFFFFF, 1);
    if (fe && draw) draw_sprite_ext(323, bi_sub(self, fe->r), X, Y, 2, 2, 0, 0xFFFFFF, 1);
    /* 6 */
    {
        RValue *et = v[UB_EYETIMER];
        if (!num_eq(&v[UB_FACETYPE]->r, &d_zero)) et->r = 0;
        et->r = et->r + 1;
        if (!num_lt(&et->r, &d10)) {
            const double e10 = et->r - 10;
            if (draw)
                draw_sprite_ext(321, 0, self->x + 110, (self->y + 24) + sf * 2, e10 / 4, 2.5 - e10 / 20, -(sf3 * 32), 0xFFFFFF,
                                1.5 - e10 / 20);
            if (!num_lt(&et->r, &d40)) et->r = 0;
        }
    }
    /* 7: movetype is not 2 here.  8 */
    if (num_gt(&v[UB_SHAKIFY]->r, &d_zero)) {
        double t;
        const double sh = v[UB_SHAKIFY]->r;
        t = self->xstart + gm_random(sh);
        self->x = t - gm_random(sh);
        t = self->ystart + gm_random(sh);
        self->y = t - gm_random(sh);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 086: obj_spiderb_body, Draw (Muffet's body)
 * The body follows the top border, sways with siner (S, C) and draws 23 sprites; the eyes blink with anim; the purple
 * rising (step 17) with Muffet's user event 2 and alarm 4 (with parent), the body's user event 1 and the script
 * ossafe_fill_rectangle run as the VM runs them. */
enum { SB_HURT, SB_PAUSER, SB_SINER, SB_MODE, SB_ANIM, SB_PURPLE, SB_HEADY, SB_HAIRROT, SB_SINERT, SB_POUR, SB_PARENT,
       SB_ARM, SB_I, SB_EYE, SB_N };
static struct { int init, ok, ubo, dbo, lbo, rbo, fill, k[SB_N], kp2, kpt; BuiltinFn color, alpha; } sbd;
static int native_spiderb_draw(Instance *self) {
    static const char *const nm[SB_N] = {"hurt", "pauser", "siner", "mode", "anim", "purple", "heady", "hairrot",
                                         "sinert", "pour", "parent", "arm", "i", "eye"};
    static const double d240 = 240, d55 = 55, d70 = 70, d77 = 77, d88 = 88, d95 = 95, d110 = 110;
    RValue *v[SB_N], *eye, t;
    Instance *ub = NULL, *par = NULL;
    double S, C, hy, hr;
    int i, k, draw = !g_null_render, hurt1, hurt0;
    if (!sbd.init) {
        sbd.init = 1;
        sbd.ok = 1;
        for (i = 0; i < SB_N; i++) if ((sbd.k[i] = key_of(nm[i])) < 0) sbd.ok = 0;
        sbd.ubo = find_object("obj_uborder");
        sbd.dbo = find_object("obj_dborder"); sbd.lbo = find_object("obj_lborder"); sbd.rbo = find_object("obj_rborder");
        sbd.fill = script_code("ossafe_fill_rectangle");
        sbd.kp2 = key_of("purple2"); sbd.kpt = key_of("purpletime");
        sbd.color = builtin_lookup("draw_set_color"); sbd.alpha = builtin_lookup("draw_set_alpha");
        if (sbd.ubo < 0 || sbd.dbo < 0 || sbd.lbo < 0 || sbd.rbo < 0 || sbd.fill < 0 || sbd.kp2 < 0 || sbd.kpt < 0 || !sbd.color ||
            !sbd.alpha)
            sbd.ok = 0;
    }
    if (!sbd.ok) return 0;
    /* what is read, before anything is changed */
    for (i = 0; i <= SB_HAIRROT; i++) if (!real_var(self, sbd.k[i], &v[i])) return 0;
    if (!num_row0(self, sbd.k[SB_EYE], 5, 1)) return 0;
    ub = inst_resolve_first(sbd.ubo);
    if (ub && num_gt(&v[SB_PURPLE]->r, &d_zero)) {
        /* (17 reads purpletime, the other borders, and parent when it calls Muffet) */
        RValue *pt, *pv;
        int id;
        if (!real_var(self, sbd.kpt, &pt) || !inst_resolve_first(sbd.dbo) || !inst_resolve_first(sbd.lbo) ||
            !inst_resolve_first(sbd.rbo) || !real_var(self, sbd.k[SB_PARENT], &pv) || !dbl_get_int(&pv->r, &id) ||
            !inst_resolve_first(id))
            return 0;
    }
    hurt1 = num_eq(&v[SB_HURT]->r, &d_one);
    if (hurt1) {
        RValue *pv;
        int id;
        if (!real_var(self, sbd.k[SB_PARENT], &pv) || !dbl_get_int(&pv->r, &id) || !(par = inst_resolve_first(id))) return 0;
    }
    if (num_eq(&v[SB_MODE]->r, &d_one)) {
        if (!real_var(self, sbd.k[SB_SINERT], &v[SB_SINERT]) || !real_var(self, sbd.k[SB_POUR], &v[SB_POUR])) return 0;
    }
    /* arm and i made if missing (in the VM's order of writes); the entries are looked up again after */
    ivar_make(self, sbd.k[SB_ARM]);
    ivar_make(self, sbd.k[SB_I]);
    for (i = 0; i <= SB_HAIRROT; i++) v[i] = ivar(self, sbd.k[i]);
    v[SB_ARM] = ivar(self, sbd.k[SB_ARM]);
    v[SB_I] = ivar(self, sbd.k[SB_I]);
    eye = num_row0(self, sbd.k[SB_EYE], 5, 1);
    /* 1 */
    if (ub) {
        if (num_lt(&ub->y, &d240)) self->y = (self->ystart - 4) - (240 - ub->y);
        else self->y = self->ystart;
    }
    /* 2, 3 */
    if (hurt1) {
        self->x = par->x + 62;
        v[SB_SINER]->r = 0;
        for (k = 0; k < 5; k++) eye[k].r = 0;
    }
    if (num_eq(&v[SB_PAUSER]->r, &d_one)) {
        v[SB_SINER]->r = 0;
        for (k = 0; k < 5; k++) eye[k].r = 0;
    }
    /* 4 */
    S = gm_trig(0, v[SB_SINER]->r / 5);
    C = gm_trig(1, v[SB_SINER]->r / 5);
    hy = self->y + S * 4;
    var_num(v[SB_HEADY], hy);
    hr = S * 25;
    var_num(v[SB_HAIRROT], hr);
    /* 5 */
    if (draw) {
        const double X = self->x, Y = self->y;
        draw_sprite_ext(445, 0, X + 14, ((Y + 86) + 26) + C, -2, 2, -S * 6, 0xFFFFFF, 1);
        draw_sprite_ext(446, 0, X + 42, (Y + 86) + C, -2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(445, 0, X + 78, ((Y + 86) + 26) + C, 2, 2, S * 6, 0xFFFFFF, 1);
        draw_sprite_ext(446, 0, X + 50, (Y + 86) + C, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(447, 0, X + 80, hy * 1.02 + 18, 2, 2, hr, 0xFFFFFF, 1);
        draw_sprite_ext(447, 0, X + 12, hy * 1.02 + 18, -2, 2, -hr, 0xFFFFFF, 1);
        draw_sprite_ext(448, 0, X, hy, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(443, 0, X + 30, Y + 162, 2, 2, 0, 0xFFFFFF, 1);
    }
    /* 6, 7 */
    var_num(v[SB_ARM], num_lt(&S, &d_zero) ? 1 : 0);
    if (draw) {
        const double A = v[SB_ARM]->r;
        draw_sprite_ext(441, bi_sub(self, A), self->x + 26, (self->y + 130) + S, 2, 2, S * 8 - 8, 0xFFFFFF, 1);
        draw_sprite_ext(441, bi_sub(self, A), self->x + 64, (self->y + 130) + S, -2, 2, -(S * 8) + 8, 0xFFFFFF, 1);
    }
    /* 8, 9 */
    if (num_eq(&v[SB_MODE]->r, &d_zero) && draw) {
        const double X = self->x, Y = self->y;
        draw_sprite_ext(440, 0, X - 22, (Y + 104) + C * 2, 2, 2, -S * 24, 0xFFFFFF, 1);
        draw_sprite_ext(438, 0, X + 12, (Y + 116) + C * 2, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(439, 0, X + 12, (Y + 130) + C * 2, 2, 2, S * 3, 0xFFFFFF, 1);
        draw_sprite_ext(440, 0, X + 114, (Y + 104) + C * 2, -2, 2, -S * 24, 0xFFFFFF, 1);
        draw_sprite_ext(438, 0, X + 80, (Y + 116) + C * 2, -2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(439, 0, X + 80, (Y + 130) + C * 2, -2, 2, S * 3, 0xFFFFFF, 1);
    }
    /* 10 */
    if (num_eq(&v[SB_MODE]->r, &d_one)) {
        RValue *st = ivar(self, sbd.k[SB_SINERT]), *po = ivar(self, sbd.k[SB_POUR]);
        double Sx, Cx;
        if (num_lt(&st->r, &d55)) {
            if (num_eq(&po->r, &d_zero)) { t = rv_real(1); bvar_set(self, BV_alarm, 5, &t); }
            po->r = 1;
        } else st->r = st->r - 1;
        Sx = gm_trig(0, st->r / 5);
        Cx = gm_trig(1, st->r / 5);
        if (draw) {
            const double X = self->x, Y = self->y;
            draw_sprite_ext(440, 0, X - 22, (Y + 104) + Cx * 2, 2, 2, -Sx * 36, 0xFFFFFF, 1);
            draw_sprite_ext(438, 0, X + 12, (Y + 116) + Cx * 2, 2, 2, 0, 0xFFFFFF, 1);
            draw_sprite_ext(439, 0, X + 12, (Y + 130) + Cx * 2, 2, 2, Sx * 3, 0xFFFFFF, 1);
            draw_sprite_ext(440, 0, X + 114, (Y + 104) + Cx * 2, -2, 2, Sx * 36, 0xFFFFFF, 1);
            draw_sprite_ext(438, 0, X + 80, (Y + 116) + Cx * 2, -2, 2, 0, 0xFFFFFF, 1);
            draw_sprite_ext(439, 0, X + 80, (Y + 130) + Cx * 2, -2, 2, Sx * 3, 0xFFFFFF, 1);
        }
    }
    /* 11 */
    if (draw) {
        draw_sprite_ext(444, 0, self->x + 20, (self->y + 114) + S, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(442, 0, self->x + 28, (self->y + 92) + S * 2, 2, 2, 0, 0xFFFFFF, 1);
    }
    /* 12 (eye[i] by the VM's tests of anim against the bounds; i ends at 5) */
    {
        const double an = ivar(self, sbd.k[SB_ANIM])->r;
        for (k = 0; k < 5; k++) {
            const double i5 = tx_dbl(k) * 5, a0 = 0 + i5, a1 = 7 + i5, b0 = 12 + i5, b1 = 16 + i5;
            if (num_gt(&an, &a0) && num_lt(&an, &a1)) eye[k].r = eye[k].r + 0.5;
            if (num_gt(&an, &b0) && num_lt(&an, &b1)) eye[k].r = eye[k].r - 1;
            if (num_gt(&an, &d70) && num_lt(&an, &d77)) eye[k].r = eye[k].r + 0.5;
            if (num_gt(&an, &d88) && num_lt(&an, &d95)) eye[k].r = eye[k].r - 0.5;
        }
        var_num(v[SB_I], 5);
    }
    /* 13, 14 */
    hurt0 = num_eq(&v[SB_HURT]->r, &d_zero);
    if (draw && (hurt0 || hurt1)) {
        const int b = hurt0 ? 0 : 1;
        draw_sprite_ext(449 + b, bi_sub(self, eye[0].r), self->x + 24, hy + 42, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(451 + b, bi_sub(self, eye[1].r), self->x + 30, hy + 32, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(453 + b, bi_sub(self, eye[2].r), self->x + 42, hy + 26, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(451 + b, bi_sub(self, eye[3].r), self->x + 62, hy + 32, -2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(449 + b, bi_sub(self, eye[4].r), self->x + 68, hy + 42, -2, 2, 0, 0xFFFFFF, 1);
    }
    /* 15, 16 */
    if (hurt0) v[SB_SINER]->r = v[SB_SINER]->r + 1;
    {
        RValue *an = ivar(self, sbd.k[SB_ANIM]);
        an->r = an->r + 1;
        if (num_gt(&an->r, &d110)) an->r = 0;
    }
    /* 17 (the variables looked up again after each call that runs byte code) */
    if ((ub = inst_resolve_first(sbd.ubo)) && num_gt(&ivar(self, sbd.k[SB_PURPLE])->r, &d_zero)) {
        static const double d125 = 125, d160 = 160, d210 = 210, d01 = 0.1;
        Instance *db = inst_resolve_first(sbd.dbo), *lb, *rb;
        RValue ret, fa[4];
        double gap;
        t = rv_real(-5); bvar_set(self, BV_depth, -1, &t);
        var_num(ivar_make(self, sbd.kp2), ivar(self, sbd.k[SB_PURPLE])->r);
        gap = db->y - ub->y;
        if (num_gt(&ivar(self, sbd.kp2)->r, &gap)) {
            if (num_eq(&ivar(self, sbd.kpt)->r, &d_zero)) {
                int id;
                Instance *mf;
                if (dbl_get_int(&ivar(self, sbd.k[SB_PARENT])->r, &id) && (mf = inst_resolve_first(id))) {
                    Handler *h = obj_handler(mf->obj, EV_OTHER(OTHER_USER0 + 2));
                    if (h) event_perform_handler(mf, self, h);
                }
                var_num(ivar(self, sbd.kpt), 1);
                if (dbl_get_int(&ivar(self, sbd.k[SB_PARENT])->r, &id) && (mf = inst_resolve_first(id))) {
                    t = rv_real(60); bvar_set(mf, BV_alarm, 4, &t);
                }
            }
            ub = inst_resolve_first(sbd.ubo); db = inst_resolve_first(sbd.dbo);
            var_num(ivar(self, sbd.kp2), db->y - ub->y);
        }
        if (num_gt(&ivar(self, sbd.k[SB_PURPLE])->r, &d125) && num_eq(&ivar(self, sbd.k[SB_MODE])->r, &d_one)) {
            Handler *h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + 1));
            if (h) event_perform_handler(self, g_other, h);
        }
        ret = rv_real(0); t = rv_real(8388736); sbd.color(&ret, 1, &t); rv_release(&ret);
        if (num_gt(&ivar(self, sbd.k[SB_PURPLE])->r, &d160)) {
            const double al = 1 - (ivar(self, sbd.k[SB_PURPLE])->r - 160) / 40;
            ret = rv_real(0); t = rv_real(al); sbd.alpha(&ret, 1, &t); rv_release(&ret);
            if (num_lt(&al, &d01)) { t = rv_real(5); bvar_set(self, BV_depth, -1, &t); }
        }
        if (num_gt(&ivar(self, sbd.k[SB_PURPLE])->r, &d210)) {
            var_num(ivar(self, sbd.k[SB_PURPLE]), 0);
            t = rv_real(5); bvar_set(self, BV_depth, -1, &t);
        }
        lb = inst_resolve_first(sbd.lbo); rb = inst_resolve_first(sbd.rbo); db = inst_resolve_first(sbd.dbo);
        fa[0] = rv_real(lb->x + 2);
        fa[1] = rv_real(db->y - ivar(self, sbd.kp2)->r);
        fa[2] = rv_real(rb->x + 2);
        fa[3] = rv_real(db->y + 2);
        ret = rv_real(0);
        vm_run(sbd.fill, self, g_other, 4, fa, &ret);
        rv_release(&ret);
        ret = rv_real(0); t = rv_real(1); sbd.alpha(&ret, 1, &t); rv_release(&ret);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 085: obj_ratingsmaster, Draw (Mettaton EX's ratings box)
 * The VM's work of the event done here; the builtins (the text, the lines, string, string_width, round, the draw state)
 * and the script scr_gettext called as the VM calls them, user events 0 and 1 run in the VM.  Variables are looked up
 * again after every call that may run byte code. */
enum { RM_SINER, RM_ACTIVE, RM_CHECKHP, RM_BOAST, RM_HEEL, RM_OOB, RM_NOVEL, RM_TIMELOSS, RM_OO, RM_RQV, RM_RQS, RM_RQ, RM_RP,
       RM_I, RM_THISV, RM_RATINGSY, RM_RPY, RM_CURTYPE, RM_TURNS, RM_N };
enum { RB_FONT, RB_COLOR, RB_ALPHA, RB_TEXTT, RB_TEXT, RB_STRING, RB_SWIDTH, RB_ROUND, RB_LINEW, RB_LINE, RB_N };
static struct { int init, ok, k[RM_N], g_lang, g_ratings, g_hp, g_turntimer, g_mnfight, g_myfight, o_mett, o_essay, gettext;
                BuiltinFn b[RB_N]; GMStr *s_mett; } rmd;
static inline RValue *rm_v(Instance *self, int i) { return ivar(self, rmd.k[i]); }
/* e = v for a variable's entry: its key (pad) kept, v's reference copied */
static inline void rm_set(RValue *e, const RValue *v) { const int pad = e->pad; rv_assign(e, v); e->pad = pad; }
static inline void rm_call(int b, int argc, RValue *a) { RValue ret = rv_real(0); rmd.b[b](&ret, argc, a); rv_release(&ret); }
static void rm_color(double c) { RValue a = rv_real(c); rm_call(RB_COLOR, 1, &a); }
static void rm_alpha(double c) { RValue a = rv_real(c); rm_call(RB_ALPHA, 1, &a); }
static int rm_row_ok(Instance *self, int i, int n, int type) {
    const RValue *e = rm_v(self, i), *v;
    int k;
    if (!e || e->type != VT_ARR || e->a->nrows < 1 || e->a->rows[0].len < n) return 0;
    v = e->a->rows[0].v;
    for (k = 0; k < n; k++) if (v[k].type != type) return 0;
    return 1;
}
static inline const RValue *rm_el(Instance *self, int i, int k) { return &rm_v(self, i)->a->rows[0].v[k]; }
static void rm_user(Instance *self, int n) {
    Handler *h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + n));
    if (h) event_perform_handler(self, g_other, h);
}
/* (round 8) What repeats with the same inputs, kept:
 * - thisv, "+" + string(v) or string(v), by v's bits and the sign test's result (string is a function of the bits): the
 *   six lines' values change only when a line is made - each frame six strings made and dropped;
 * - the title, scr_gettext("mett_ratings", string(global.ratings)), while global.ratings (its bits), global.language,
 *   global.charname and global.gold (what the script may read for codes) and the text tables' ids are the same: the
 *   script writes only its locals (spec 085), so its result is all of its effect; the VM ran it every frame. */
static struct { uint64_t v; int pos, used; GMStr *s; } rm_sk[8];
static unsigned rm_sk_next;
static GMStr *rm_str_kept(double v, int pos) {
    const uint64_t b = dbits(v);
    int k;
    for (k = 0; k < 8; k++)
        if (rm_sk[k].used && rm_sk[k].v == b && rm_sk[k].pos == pos) { str_ref(rm_sk[k].s); return rm_sk[k].s; }
    return NULL;
}
static void rm_str_keep(double v, int pos, GMStr *s) {
    typeof(&rm_sk[0]) e = &rm_sk[rm_sk_next++ & 7];
    if (e->used) str_unref(e->s);
    e->v = dbits(v); e->pos = pos; e->s = s; str_ref(s); e->used = 1;
}
static struct { int init, ok, g_en, g_jp, g_name, g_gold, have; RValue key[6]; RValue t; } rmt;
static void rm_title_key(RValue *k) {
    k[0] = g_globals[rmd.g_ratings]; k[1] = g_globals[rmd.g_lang]; k[2] = g_globals[rmt.g_en];
    k[3] = g_globals[rmt.g_jp]; k[4] = g_globals[rmt.g_name]; k[5] = g_globals[rmt.g_gold];
}
/* two values the same: the same type and bits, strings by their text */
static int rm_same(const RValue *a, const RValue *b) {
    if (a->type != b->type) return 0;
    if (a->type == VT_STR) return a->s == b->s || (a->s->len == b->s->len && !memcmp(a->s->s, b->s->s, (size_t)a->s->len));
    if (a->type == VT_REAL) return dbits(a->r) == dbits(b->r);
    return a->type == VT_UNDEF;
}
static int rm_title_kept(RValue *T) {
    RValue k[6];
    int i;
    if (!rmt.init) {
        rmt.init = 1;
        rmt.g_en = global_slot("text_data_en"); rmt.g_jp = global_slot("text_data_ja");
        rmt.g_name = global_slot("charname"); rmt.g_gold = global_slot("gold");
        rmt.ok = rmt.g_en >= 0 && rmt.g_jp >= 0 && rmt.g_name >= 0 && rmt.g_gold >= 0;
    }
    if (!rmt.ok || !rmt.have) return 0;
    rm_title_key(k);
    for (i = 0; i < 6; i++) if (k[i].type == VT_ARR || !rm_same(&k[i], &rmt.key[i])) return 0;
    rv_copy(T, &rmt.t);
    return 1;
}
static void rm_title_keep(const RValue *T) {
    int i;
    if (!rmt.ok) return;
    if (rmt.have) { for (i = 0; i < 6; i++) rv_release(&rmt.key[i]); rv_release(&rmt.t); }
    rm_title_key(rmt.key);
    for (i = 0; i < 6; i++) rv_addref(&rmt.key[i]);
    rv_copy(&rmt.t, T);
    rmt.have = 1;
}
static int native_ratingsmaster_draw(Instance *self) {
    static const char *const nm[RM_N] = {"siner", "active", "checkhp", "boastmode", "heel", "o_ob", "novel_armor", "timeloss",
                                         "o_o", "rq_v", "rq_s", "rq", "rp", "i", "thisv", "ratingsy", "rpy", "curtype", "turns"};
    static const char *const bn[RB_N] = {"draw_set_font", "draw_set_color", "draw_set_alpha", "draw_text_transformed",
                                         "draw_text", "string", "string_width", "round", "draw_line_width", "draw_line"};
    static const double d2 = 2, d10 = 10, d120 = 120, d3 = 3, d4000 = 4000;
    int i, ja, k;
    double X, Y;
    if (!rmd.init) {
        rmd.init = 1;
        rmd.ok = 1;
        for (i = 0; i < RM_N; i++) if ((rmd.k[i] = key_of(nm[i])) < 0) rmd.ok = 0;
        for (i = 0; i < RB_N; i++) if (!(rmd.b[i] = builtin_lookup(bn[i]))) rmd.ok = 0;
        rmd.g_lang = global_slot("language"); rmd.g_ratings = global_slot("ratings"); rmd.g_hp = global_slot("hp");
        rmd.g_turntimer = global_slot("turntimer"); rmd.g_mnfight = global_slot("mnfight"); rmd.g_myfight = global_slot("myfight");
        rmd.o_mett = find_object("obj_mettatonex"); rmd.o_essay = find_object("obj_essaystuff");
        rmd.gettext = script_code("scr_gettext");
        if (rmd.g_lang < 0 || rmd.g_ratings < 0 || rmd.g_hp < 0 || rmd.g_turntimer < 0 || rmd.g_mnfight < 0 || rmd.g_myfight < 0 ||
            rmd.gettext < 0)
            rmd.ok = 0;
        if (rmd.ok) rmd.s_mett = str_newz("mett_ratings");
    }
    if (!rmd.ok) return 0;
    /* what is read, before anything is changed */
    {
        RValue *e;
        for (i = 0; i <= RM_OO; i++) if (!real_var(self, rmd.k[i], &e)) return 0;
        if (g_globals[rmd.g_lang].type != VT_STR) return 0;
        if ((g_globals[rmd.g_ratings].type | g_globals[rmd.g_hp].type | g_globals[rmd.g_turntimer].type |
             g_globals[rmd.g_mnfight].type | g_globals[rmd.g_myfight].type) != VT_REAL)
            return 0;
        if (num_is1(&rm_v(self, RM_ACTIVE)->r) &&
            (!rm_row_ok(self, RM_RQV, 6, VT_REAL) || !rm_row_ok(self, RM_RQS, 6, VT_REAL) || !rm_row_ok(self, RM_RQ, 6, VT_STR) ||
             !rm_row_ok(self, RM_RP, 10, VT_REAL)))
            return 0;
    }
    ja = !strcmp(g_globals[rmd.g_lang].s->s, "ja");
    /* 1 (scr_setfont(2)), 2, 3 */
    { RValue a = rv_real(ja ? 14 : 2); rm_call(RB_FONT, 1, &a); }
    rm_color(16777215);
    { RValue *sv = rm_v(self, RM_SINER); sv->r = sv->r + 1; }
    /* 4 */
    if (num_is1(&rm_v(self, RM_ACTIVE)->r)) {
        double l1, sn4, cs4, l2, l3, l4;
        RValue a[6], T;
        /* 5, 6 */
        l1 = self->x + 20;
        if (ja) l1 = l1 - 30;
        sn4 = gm_trig(0, rm_v(self, RM_SINER)->r / 4);
        cs4 = gm_trig(1, rm_v(self, RM_SINER)->r / 4);
        if (!rm_title_kept(&T)) {
            RValue sr = rv_real(0), ga[2];
            rmd.b[RB_STRING](&sr, 1, &g_globals[rmd.g_ratings]);
            str_ref(rmd.s_mett);
            ga[0] = rv_str(rmd.s_mett);
            ga[1] = sr;
            T = rv_real(0);
            vm_run(rmd.gettext, self, g_other, 2, ga, &T);
            rv_release(&ga[0]);
            rv_release(&ga[1]);
            rm_title_keep(&T);
        }
        X = self->x; Y = self->y;
        a[0] = rv_real(l1 + gm_trig(0, rm_v(self, RM_SINER)->r / 4));
        a[1] = rv_real(Y + gm_trig(1, rm_v(self, RM_SINER)->r / 4));
        a[2] = T;
        a[3] = rv_real(2 - sn4 * 0.05);
        a[4] = rv_real(2 - cs4 * 0.05);
        a[5] = rv_real(0);
        rm_call(RB_TEXTT, 6, a);
        rv_release(&T);
        /* 7 */
        var_num(ivar_make(self, rmd.k[RM_I]), 0);
        for (i = 0; i < 6; i++) {
            const double di = tx_dbl(i);
            double l5, l6, l7, q;
            RValue sv = rv_real(0), *tv;
            {
                const RValue *rqv = rm_el(self, RM_RQV, i);
                const int pos = !num_lt(&rqv->r, &d_zero);
                GMStr *ks = rm_str_kept(rqv->r, pos);
                if (ks) sv = rv_str(ks);
                else {
                    rmd.b[RB_STRING](&sv, 1, (RValue *)rqv);
                    if (pos) {
                        RValue plus = rv_str(str_newz("+"));
                        GMStr *sa = rv_tostr(&plus), *sb = rv_tostr(&sv), *r = str_alloc(sa->len + sb->len);
                        memcpy(r->s, sa->s, sa->len);
                        memcpy(r->s + sa->len, sb->s, sb->len);
                        str_unref(sa);
                        str_unref(sb);
                        rv_release(&plus);
                        rv_release(&sv);
                        sv = rv_str(r);
                    }
                    rm_str_keep(rqv->r, pos, sv.s);
                }
                tv = ivar_make(self, rmd.k[RM_THISV]);
                rm_set(tv, &sv);
                rv_release(&sv);
                rm_color(pos ? 65280 : 255);
            }
            /* b */
            q = (di + 2) / 2;
            vm_arr_set_real(rm_v(self, RM_RQS), i, rm_el(self, RM_RQS, i)->r + 1 * q);
            /* c */
            if (num_gt(&rm_el(self, RM_RQS, i)->r, &d120)) rm_alpha((170 - rm_el(self, RM_RQS, i)->r) / 50);
            /* d, e, f */
            l2 = ja ? 40 : 60; l3 = ja ? 150 : 130; l4 = ja ? 15 : 12;
            l5 = 1;
            {
                RValue w = rv_real(0);
                rmd.b[RB_SWIDTH](&w, 1, (RValue *)rm_el(self, RM_RQ, i));
                l6 = w.r;
                rv_release(&w);
            }
            {
                const double span = l3 - l2;
                if (num_gt(&l6, &span)) l5 = span / l6;
            }
            {
                RValue r = rv_real(0), ar = rv_real(l3 - l6 * l5);
                rmd.b[RB_ROUND](&r, 1, &ar);
                l7 = r.r;
            }
            /* g */
            l1 = 0;
            {
                const double rs = rm_el(self, RM_RQS, i)->r;
                if (num_lt(&rs, &d10)) l1 = (gm_trig(1, rs) * 21) / (rs * 2 + 1);
            }
            /* h, i */
            X = self->x; Y = self->y;
            a[0] = rv_real((X + l7) + l1);
            a[1] = rv_real((Y + 140) + di * l4);
            a[2] = *rm_el(self, RM_RQ, i);
            a[3] = rv_real(l5);
            a[4] = rv_real(1);
            a[5] = rv_real(0);
            rm_call(RB_TEXTT, 6, a);
            a[0] = rv_real((X + l3) + l1);
            a[1] = rv_real((Y + 140) + di * l4);
            a[2] = *rm_v(self, RM_THISV);
            rm_call(RB_TEXT, 3, a);
            /* j */
            rm_alpha(1);
            var_num(ivar_make(self, rmd.k[RM_I]), tx_dbl(i + 1));
        }
        /* 8 .. 11 */
        X = self->x; Y = self->y;
        rm_color(16777215);
        a[0] = rv_real(X + 10); a[1] = rv_real(Y + 40); a[2] = rv_real(X + 10); a[3] = rv_real(Y + 130); a[4] = rv_real(3);
        rm_call(RB_LINEW, 5, a);
        rm_color(16777215);
        a[0] = rv_real(X + 10); a[1] = rv_real(Y + 130); a[2] = rv_real(X + 180); a[3] = rv_real(Y + 130); a[4] = rv_real(3);
        rm_call(RB_LINEW, 5, a);
        rm_color(65535);
        a[0] = rv_real(X + 10); a[1] = rv_real(Y + 55); a[2] = rv_real(X + 180); a[3] = rv_real(Y + 55);
        rm_call(RB_LINE, 4, a);
        {
            const double ry = g_globals[rmd.g_ratings].r * 0.0075;
            var_num(ivar_make(self, rmd.k[RM_RATINGSY]), ry);
            rm_color(16776960);
            a[0] = rv_real(X + 10); a[1] = rv_real((Y + 130) - ry); a[2] = rv_real(X + 180); a[3] = rv_real((Y + 130) - ry);
            rm_call(RB_LINE, 4, a);
        }
        /* 12 */
        var_num(ivar_make(self, rmd.k[RM_I]), 0);
        for (k = 0; k < 9; k++) {
            const double dk = tx_dbl(k);
            double y0, y1;
            rm_color(16711935);
            vm_arr_set_real(ivar_make(self, rmd.k[RM_RPY]), k, rm_el(self, RM_RP, k)->r * 0.0075);
            vm_arr_set_real(ivar_make(self, rmd.k[RM_RPY]), k + 1, rm_el(self, RM_RP, k + 1)->r * 0.0075);
            y0 = rm_el(self, RM_RPY, k)->r;
            y1 = rm_el(self, RM_RPY, k + 1)->r;
            a[0] = rv_real((X + 10) + dk * 20); a[1] = rv_real((Y + 130) - y0);
            a[2] = rv_real((X + 30) + dk * 20); a[3] = rv_real((Y + 130) - y1); a[4] = rv_real(2);
            rm_call(RB_LINEW, 5, a);
            var_num(ivar_make(self, rmd.k[RM_I]), tx_dbl(k + 1));
        }
    }
    /* 14, 15 */
    if (!(cmp3_d(&rm_v(self, RM_CHECKHP)->r, &g_globals[rmd.g_hp].r) <= 0)) {
        var_num(ivar_make(self, rmd.k[RM_CURTYPE]), 1);
        if (num_is1(&rm_v(self, RM_BOAST)->r)) { var_num(ivar_make(self, rmd.k[RM_CURTYPE]), 2); var_num(rm_v(self, RM_BOAST), 0); }
        if (num_is1(&rm_v(self, RM_HEEL)->r)) var_num(ivar_make(self, rmd.k[RM_CURTYPE]), 3);
        rm_user(self, 0);
    }
    { RValue t = g_globals[rmd.g_hp]; rm_set(ivar_make(self, rmd.k[RM_CHECKHP]), &t); }
    /* 16 */
    if (num_is1(&rm_v(self, RM_BOAST)->r)) {
        RValue *gr = &g_globals[rmd.g_ratings];
        if (num_gt(&g_globals[rmd.g_turntimer].r, &d_zero) && num_eq(&g_globals[rmd.g_mnfight].r, &d2)) {
            RValue *ob = rm_v(self, RM_OOB);
            if (num_eq(&ob->r, &d_zero)) ob->r = 1; else ob->r = 0;
            if (num_eq(&ob->r, &d_zero)) gr->r = gr->r + 1;
            if (num_is1(&ob->r)) gr->r = gr->r + 2;
            if (rmd.o_mett >= 0) {
                Instance *m = inst_resolve_first(rmd.o_mett);
                if (m) {
                    RValue *tu = ivar(m, rmd.k[RM_TURNS]);
                    static const double d20b = 20;
                    if (tu && tu->type == VT_REAL && !num_lt(&tu->r, &d20b)) gr->r = gr->r + 2;
                }
            }
        }
        if (num_eq(&g_globals[rmd.g_myfight].r, &d_zero) && num_eq(&g_globals[rmd.g_mnfight].r, &d_zero)) var_num(rm_v(self, RM_BOAST), 0);
        if (rmd.o_essay >= 0 && inst_resolve_first(rmd.o_essay)) var_num(rm_v(self, RM_BOAST), 0);
    }
    /* 17, 18 */
    if (num_is1(&rm_v(self, RM_HEEL)->r) && num_eq(&g_globals[rmd.g_myfight].r, &d_zero) &&
        num_eq(&g_globals[rmd.g_mnfight].r, &d_zero))
        var_num(rm_v(self, RM_HEEL), 0);
    rm_user(self, 1);
    /* 19 */
    {
        RValue *nv;
        if (real_var(self, rmd.k[RM_NOVEL], &nv) && num_is1(&nv->r)) {
            var_num(ivar_make(self, rmd.k[RM_CURTYPE]), 6);
            rm_user(self, 0);
            var_num(ivar_make(self, rmd.k[RM_NOVEL]), 0);
        }
    }
    /* 20 */
    if (num_eq(&g_globals[rmd.g_mnfight].r, &d_zero) && num_eq(&g_globals[rmd.g_myfight].r, &d_zero)) {
        RValue *tl = rm_v(self, RM_TIMELOSS), *oo;
        tl->r = tl->r + 1;
        oo = rm_v(self, RM_OO);
        oo->r = oo->r + 1;
        if (num_gt(&oo->r, &d3)) oo->r = 0;
        if (num_lt(&rm_v(self, RM_TIMELOSS)->r, &d4000) && num_eq(&rm_v(self, RM_OO)->r, &d_zero))
            g_globals[rmd.g_ratings].r = g_globals[rmd.g_ratings].r - 1;
    }
    return 1;
}

/* ------------------------------------------------------------ spec 088: obj_mettb_body, Draw (Mettaton EX's body)
 * The leg and arm tables, the legs' sines, the two random() calls, the legs, arms, body, heart and face sprites with the
 * body's blend and alpha, the hurt face (choose), the border's height and the leg mode (choose, depth, user event 0).
 * Left to the VM's event, before anything is changed: the white fade (fadewhite 1: a sound, an instance, the room), and
 * a frame where a variable the event touches is missing or not a real (the first frames, where the VM makes them). */
enum { MB_NOLEG, MB_LEGR, MB_LEGL, MB_ARML, MB_ARMR, MB_LEGLH, MB_LEGRH, MB_LEGH, MB_SINERON, MB_SINER, MB_RSIN, MB_LSIN, MB_DSF,
       MB_NOARM, MB_BODYOPEN, MB_BODYIMG, MB_HEARTDEAD, MB_ENDFACE, MB_HURT, MB_FACESET, MB_FACENO, MB_HURTFACE, MB_PAUSE,
       MB_LEGMODE, MB_FADEWHITE, MB_MYBLEND, MB_MYALPHA, MB_LEGRS, MB_XOFFR, MB_YOFFR, MB_LEGLS, MB_XOFFL, MB_YOFFL, MB_ARMLS,
       MB_ARMRS, MB_OFFANGLE, MB_DS1, MB_DS2, MB_N };
static struct { int init, ok, o_heartp, o_burst, o_ub, g_ideal, g_face, k[MB_N]; } mbd;
/* draw_sprite_ext as the builtin takes its arguments: the sprite and the colour from the reals as AI and ucol do */
static void mb_spr(Instance *self, double spr, double sub, double x, double y, double xs, double ys, double rot, double blend,
                   double alpha) {
    int k;
    uint32_t col;
    if (g_null_render) return;
    col = UT_FIXED_PATHS && dint(blend, &k) ? (uint32_t)k & 0xFFFFFF : (uint32_t)(int64_t)blend & 0xFFFFFF;
    draw_sprite_ext(dbl_trunc(&spr), bi_sub(self, sub), x, y, xs, ys, rot, col, alpha);
}
static int native_mettb_draw(Instance *self) {
    static const char *const nm[MB_N] = {"noleg", "legr", "legl", "arml", "armr", "leglh", "legrh", "legh", "sineron", "siner",
                                         "rsin", "lsin", "dsf", "noarm", "bodyopen", "bodyimg", "heartdead", "endface", "hurt",
                                         "face_set", "faceno", "hurtface", "pause", "legmode", "fadewhite", "myblend", "myalpha",
                                         "legrsprite", "xoffr", "yoffr", "leglsprite", "xoffl", "yoffl", "armlsprite",
                                         "armrsprite", "offangle", "ds1", "ds2"};
    /* the leg tables: value of legr / legl, sprite, x and y offsets, height (the left table differs at 9 and 10) */
    static const double lgk[7] = {0, 1, 2, 3, 4, 9, 10};
    static const int lgr[7][4] = {{520, -14, 10, 36}, {521, -16, 6, 8}, {528, -10, 14, 60}, {526, -10, 14, 30},
                                  {527, -18, 2, 42}, {524, 20, 6, 8}, {525, 15, 2, 0}};
    static const int lgl[7][4] = {{520, -14, 10, 36}, {521, -16, 6, 8}, {528, -10, 14, 60}, {526, -10, 14, 30},
                                  {527, -18, 2, 42}, {522, -5, 2, 6}, {523, 0, 5, 2}};
    static const double d2 = 2, d5 = 5, d6 = 6, d9 = 9, d10 = 10, d250 = 250, d0p = 0;
    RValue *v[MB_N];
    const RValue *ib2 = NULL;
    Instance *ub = NULL;
    double sn35, cs35, X, Y, B, A, F, ds1, ds2, legh;
    int i, k;
#define MV(i) (v[i]->r)
    if (!mbd.init) {
        mbd.init = 1;
        mbd.ok = 1;
        for (i = 0; i < MB_N; i++) if ((mbd.k[i] = key_of(nm[i])) < 0) mbd.ok = 0;
        mbd.o_heartp = find_object("obj_mettheart_parent");
        mbd.o_burst = find_object("obj_mettheart_burst");
        mbd.o_ub = find_object("obj_uborder");
        mbd.g_ideal = global_slot("idealborder");
        mbd.g_face = global_slot("faceemotion");
        if (mbd.o_heartp < 0 || mbd.o_burst < 0 || mbd.o_ub < 0 || mbd.g_ideal < 0 || mbd.g_face < 0) mbd.ok = 0;
    }
    if (!mbd.ok) return 0;
    /* what the event touches, before anything is changed */
    for (i = 0; i < MB_N; i++) if (!real_var(self, mbd.k[i], &v[i])) return 0;
    if (num_is1(&MV(MB_FADEWHITE))) return 0;                                     /* (14: the VM's) */
    if (g_globals[mbd.g_face].type != VT_REAL) return 0;
    if (num_is1(&MV(MB_SINERON))) {
        const RValue *g = &g_globals[mbd.g_ideal];
        if (!(ub = inst_resolve_first(mbd.o_ub)) || g->type != VT_ARR || !(ib2 = arr_get(g->a, 0, 2)) || ib2->type != VT_REAL)
            return 0;
    }
    /* 1 */
    if (num_eq(&MV(MB_NOLEG), &d_zero)) {
        for (k = 0; k < 7; k++)
            if (num_eq(&MV(MB_LEGR), &lgk[k])) {
                MV(MB_LEGRS) = lgr[k][0]; MV(MB_XOFFR) = lgr[k][1]; MV(MB_YOFFR) = lgr[k][2]; MV(MB_LEGRH) = lgr[k][3];
            }
        for (k = 0; k < 7; k++)
            if (num_eq(&MV(MB_LEGL), &lgk[k])) {
                MV(MB_LEGLS) = lgl[k][0]; MV(MB_XOFFL) = lgl[k][1]; MV(MB_YOFFL) = lgl[k][2]; MV(MB_LEGLH) = lgl[k][3];
            }
    }
    /* 2 */
    for (k = 0; k < 8; k++) { const double dk = tx_dbl(k); if (num_eq(&MV(MB_ARML), &dk)) MV(MB_ARMLS) = 529 + k; }
    for (k = 0; k < 8; k++) { const double dk = tx_dbl(k); if (num_eq(&MV(MB_ARMR), &dk)) MV(MB_ARMRS) = 529 + k; }
    /* 3 */
    if (num_eq(&MV(MB_LEGL), &d9) || num_eq(&MV(MB_LEGR), &d9) || num_eq(&MV(MB_LEGL), &d10) || num_eq(&MV(MB_LEGR), &d10)) {
        if (!(cmp3_d(&MV(MB_LEGLH), &MV(MB_LEGRH)) <= 0)) MV(MB_LEGH) = MV(MB_LEGLH) * 2;
        else MV(MB_LEGH) = MV(MB_LEGRH) * 2;
        if (num_eq(&MV(MB_LEGL), &d10)) MV(MB_LSIN) = 0;
        if (num_is1(&MV(MB_SINERON))) { MV(MB_SINER) = MV(MB_SINER) + 1; MV(MB_RSIN) = MV(MB_RSIN) + 1; MV(MB_LSIN) = MV(MB_LSIN) + 1; }
        MV(MB_OFFANGLE) = 10;
    } else {
        MV(MB_OFFANGLE) = 0;
        if (num_gt(&MV(MB_LEGLH), &d10) || (num_gt(&MV(MB_LEGRH), &d10) && num_is1(&MV(MB_SINERON)))) MV(MB_SINER) = MV(MB_SINER) + 1;
        if (num_is1(&MV(MB_SINERON))) { MV(MB_RSIN) = MV(MB_RSIN) + 1; MV(MB_LSIN) = MV(MB_LSIN) + 1; }
        if (!(cmp3_d(&MV(MB_LEGLH), &MV(MB_LEGRH)) <= 0)) { MV(MB_LEGH) = MV(MB_LEGLH) * 2; MV(MB_LSIN) = 0; }
        else { MV(MB_LEGH) = MV(MB_LEGRH) * 2; MV(MB_RSIN) = 0; }
        {
            const double dl = fabs(MV(MB_LEGLH) - MV(MB_LEGRH));
            if (num_lt(&dl, &d5)) { MV(MB_LSIN) = 0; MV(MB_RSIN) = 0; }
        }
    }
    /* 4 */
    ds1 = gm_random(MV(MB_DSF) * 2) - MV(MB_DSF);
    MV(MB_DS1) = ds1;
    ds2 = gm_random(MV(MB_DSF) * 2) - MV(MB_DSF);
    MV(MB_DS2) = ds2;
    /* 5 .. 11 */
    X = self->x; Y = self->y; B = MV(MB_MYBLEND); A = MV(MB_MYALPHA); legh = MV(MB_LEGH);
    sn35 = gm_trig(0, MV(MB_SINER) / 3.5);
    cs35 = gm_trig(1, MV(MB_SINER) / 3.5);
    if (num_eq(&MV(MB_NOLEG), &d_zero)) {
        const double s2 = gm_trig(0, MV(MB_SINER) / 2) * 0.05, ys = 2 - sn35 * 0.05;
        mb_spr(self, MV(MB_LEGRS), 0, (X + 90) + MV(MB_XOFFR), (((Y + 120) + MV(MB_YOFFR)) - legh) - s2, 2, ys,
               gm_trig(0, MV(MB_RSIN) / 7) * 10 - MV(MB_OFFANGLE), B, A);
        mb_spr(self, MV(MB_LEGLS), 0, ((X + 90) - MV(MB_XOFFL)) - 32, (((Y + 120) + MV(MB_YOFFL)) - legh) - s2, -2, ys,
               gm_trig(0, MV(MB_LSIN) / 7) * 10, B, A);
    }
    if (num_eq(&MV(MB_NOARM), &d_zero)) {
        if (!num_eq(&MV(MB_ARML), &d5)) mb_spr(self, MV(MB_ARMLS), 0, (X + 36) + sn35, ((Y - legh) + 80) + cs35 * 2, 2, 2, 0, B, A);
        if (!num_eq(&MV(MB_ARMR), &d5)) mb_spr(self, MV(MB_ARMRS), 0, (X + 110) + sn35, ((Y - legh) + 80) + cs35 * 2, -2, 2, 0, B, A);
    }
    if (num_is1(&MV(MB_BODYOPEN))) { if (num_lt(&MV(MB_BODYIMG), &d5)) MV(MB_BODYIMG) = MV(MB_BODYIMG) + 0.25; }
    else if (num_gt(&MV(MB_BODYIMG), &d0p)) MV(MB_BODYIMG) = MV(MB_BODYIMG) - 0.25;
    mb_spr(self, 579, MV(MB_BODYIMG), ((X + 72) + sn35) + ds1, (((Y - legh) + 134) + cs35 * 2) + ds2, 2, 2, 0, B, A);
    if (!inst_resolve_first(mbd.o_heartp) && !inst_resolve_first(mbd.o_burst) && num_eq(&MV(MB_HEARTDEAD), &d_zero))
        mb_spr(self, 580, 0, (((X + 72) + sn35) + 66) + ds1, ((((Y - legh) + 134) + cs35 * 2) + 108) + ds2, 2, 2, 0, B, A);
    F = ((Y + 40) - legh) + cs35 * 3;
    if (num_eq(&MV(MB_ENDFACE), &d_zero)) {
        const double fe = g_globals[mbd.g_face].r;
        if (num_eq(&MV(MB_HURT), &d_zero) && num_eq(&MV(MB_FACESET), &d_zero)) mb_spr(self, 516, MV(MB_FACENO), X + 68, F, 2, 2, 0, B, A);
        if (num_eq(&MV(MB_HURT), &d_zero) && num_is1(&MV(MB_FACESET))) mb_spr(self, 519, fe, (X + 68) - ds1, F - ds2, 2, 2, 0, B, A);
        if (num_is1(&MV(MB_HURT))) mb_spr(self, 518, MV(MB_HURTFACE), X + 68, F, 2, 2, 0, B, A);
        if (num_eq(&MV(MB_HURT), &d2)) mb_spr(self, 519, fe, (X + 68) - ds1, F - ds2, 2, 2, 0, B, A);
    } else mb_spr(self, 517, g_globals[mbd.g_face].r, X + 68, F, 2, 2, 0, B, A);
    if (num_eq(&MV(MB_NOARM), &d_zero)) {
        if (num_eq(&MV(MB_ARML), &d5)) mb_spr(self, MV(MB_ARMLS), 0, (X + 42) + sn35, ((Y - legh) + 80) + cs35 * 2, 2, 2, 0, B, A);
        if (num_eq(&MV(MB_ARMR), &d5)) mb_spr(self, MV(MB_ARMRS), 0, (X + 110) + sn35, ((Y - legh) + 80) + cs35 * 2, -2, 2, 0, B, A);
    }
    /* 12 (choose(0, 1): the builtin's index from one random()) */
    if (num_is1(&MV(MB_PAUSE)) && num_eq(&MV(MB_HURT), &d_zero)) {
        MV(MB_HURT) = 1;
        k = (int)gm_random(2);
        MV(MB_HURTFACE) = k >= 2 ? 1 : k;
    }
    if (num_eq(&MV(MB_PAUSE), &d2) && num_eq(&MV(MB_HURT), &d_zero)) { MV(MB_HURT) = 1; MV(MB_HURTFACE) = 2; }
    if (num_eq(&MV(MB_PAUSE), &d_zero)) MV(MB_HURT) = 0;
    /* 13 */
    if (num_is1(&MV(MB_SINERON))) {
        RValue t;
        self->y = ub->y - 136;
        if (num_lt(&ib2->r, &d250)) {
            if (num_eq(&MV(MB_LEGMODE), &d_zero)) {
                t = rv_real(0); bvar_set(self, BV_depth, -1, &t);
                MV(MB_LEGMODE) = 1;
                k = (int)gm_random(2);
                MV(MB_LEGL) = k >= 1 ? 10 : 9;
                MV(MB_LEGR) = MV(MB_LEGL);
            }
        } else if (num_is1(&MV(MB_LEGMODE))) {
            Handler *h;
            t = rv_real(10); bvar_set(self, BV_depth, -1, &t);
            MV(MB_LEGMODE) = 0;
            if ((h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + 0)))) event_perform_handler(self, g_other, h);
            for (i = 0; i < MB_N; i++) v[i] = ivar(self, mbd.k[i]);           /* (the VM's event may have moved them) */
        }
    }
    /* 15 */
    if (num_is1(&MV(MB_NOLEG))) {
        if (num_gt(&MV(MB_LEGRH), &d6)) MV(MB_LEGRH) = MV(MB_LEGRH) - 4; else MV(MB_LEGRH) = 6;
        if (num_gt(&MV(MB_LEGLH), &d6)) MV(MB_LEGLH) = MV(MB_LEGLH) - 4; else MV(MB_LEGLH) = 6;
        if (num_gt(&MV(MB_LEGH), &d6)) MV(MB_LEGH) = MV(MB_LEGH) - 4; else MV(MB_LEGH) = 6;
    }
#undef MV
    return 1;
}

/* ------------------------------------------------------------ spec 076: obj_orangeparticle, Step (the embers in Asgore's battle) */
enum { OP_GOALSIZE, OP_SIZE, OP_SINER, OP_GG, OP_RR, OP_VV, OP_N };
static struct { int init, k[OP_N]; } opart;
static int native_orangeparticle_step(Instance *self) {
    static const char *const nm[OP_N] = {"goalsize", "size", "siner", "gg", "rr", "vv"};
    static const double d01 = 0.1, d003 = 0.03, d001 = 0.01;
    RValue *v[OP_N];
    double t, q, sn, cs;
    int i;
    if (!opart.init) { opart.init = 1; for (i = 0; i < OP_N; i++) opart.k[i] = key_of(nm[i]); }
    for (i = 0; i < OP_N; i++) if (!real_var(self, opart.k[i], &v[i])) return 0;
    t = v[OP_SIZE]->r + d01;
    if (num_gt(&v[OP_GOALSIZE]->r, &t)) v[OP_SIZE]->r = v[OP_SIZE]->r + d003;      /* (not goalsize <= size + 0.1) */
    t = v[OP_SIZE]->r - d01;
    if (num_lt(&v[OP_GOALSIZE]->r, &t)) v[OP_SIZE]->r = v[OP_SIZE]->r - d003;      /* (not goalsize >= size - 0.1) */
    self->image_xscale = v[OP_SIZE]->r;
    self->image_yscale = v[OP_SIZE]->r;
    self->image_alpha = self->image_alpha - d001;
    if (num_lt(&self->image_alpha, &d001)) inst_destroy(self, 1);                  /* (the event goes on) */
    v[OP_SINER]->r = v[OP_SINER]->r + 1;
    q = v[OP_SINER]->r / v[OP_GG]->r;
    /* the builtins' sin and cos of q (the library's, as gm_trig's memo holds them): from one reduction (fdsincos.h), past
     * the memo - each ember's angle is its own (~90 a frame, none found there; they only pushed the helixes' out) */
    fd_sincos(q, &sn, &cs);
    self->x = self->x + sn * v[OP_RR]->r;
    self->y = self->y + cs * v[OP_VV]->r;
    return 1;
}

/* ------------------------------------------------------------ spec 080: Asgore's embers made - obj_orangeparticle's Create,
 * obj_orangeparticlegen's Step (one ember a frame).  Scenery: Reduced (g_lite): an ember that Scenery: Reduced does not
 * draw (draw.c lite_plain bit 32: an id that is not a multiple of 8 - spec 080's odd ids, and three in four of the even
 * ones, a thinner Scenery: Reduced) is not made at all: its id and its Create's nine random draws are used up as if it
 * were.  Only while
 * nothing can tell: the ember's only events are this Create and spec 076's Step (both done here, their hashes checked),
 * it has no parent, and no object has a collision event with it. */
extern const uint32_t g_lite_ember_mask;    /* draw.c */
enum { OC_SIZE, OC_GOALSIZE, OC_SINER, OC_RR, OC_VV, OC_GG, OC_N };
static struct { int init, k[OC_N]; } ocr;
static int native_orangeparticle_create(Instance *self) {
    static const char *const nm[OC_N] = {"size", "goalsize", "siner", "rr", "vv", "gg"};
    static const double d04 = 0.4, d08 = 0.8, d02 = 0.2, d14 = 1.4, d09 = 0.9, dm01 = -0.1, d01 = 0.1, d2 = 2, dm4 = -4,
                        dm1 = -1, d360 = 360, d05 = 0.5, d025 = 0.25, d4 = 4, d8 = 8;
    double v;
    int i;
    if (!ocr.init) { ocr.init = 1; for (i = 0; i < OC_N; i++) ocr.k[i] = key_of(nm[i]); }
    for (i = 0; i < OC_N; i++) if (ocr.k[i] < 0) return 0;
    /* (the variables made in this order, as the VM makes them; each written right after it is made: making one may
     * move the others) */
    v = d04 + gm_random(d08);
    var_num(ivar_make(self, ocr.k[OC_SIZE]), v);
    v = d02 + gm_random(d14);
    var_num(ivar_make(self, ocr.k[OC_GOALSIZE]), v);
    self->image_alpha = d09;
    self->gravity = dm01 + gm_random(d01);
    inst_set_hspeed(self, d2 + gm_random(dm4));
    inst_set_vspeed(self, dm1);
    v = gm_random(d360);
    var_num(ivar_make(self, ocr.k[OC_SINER]), v);
    v = gm_random(d05) - d025;
    var_num(ivar_make(self, ocr.k[OC_RR]), v);
    v = gm_random(d05) - d025;
    var_num(ivar_make(self, ocr.k[OC_VV]), v);
    v = d2 + gm_random(d4);
    var_num(ivar_make(self, ocr.k[OC_GG]), v);
    self->image_speed = d025;
    self->image_index = gm_random(d8);
    return 1;
}
static int event_code(const char *obj, int slot);
static struct { int init, ok, lite_ok, obj; } ogen;
static void orangegen_init(void) {
    int ci, cs, o, i, e, okev;
    ogen.init = 1;
    ogen.obj = find_object("obj_orangeparticle");
    if (ogen.obj != 486) return;                /* (the object the maker's byte code makes) */
    ogen.ok = 1;
    ci = event_code("obj_orangeparticle", EV_CREATE);
    cs = event_code("obj_orangeparticle", EV_STEP);
    if (ci < 0 || cs < 0 || !g_native || g_native[ci] != native_orangeparticle_create || g_native[cs] != native_orangeparticle_step)
        return;
    {
        const int par = G.obj[ogen.obj].parent;
        if (par >= 0 && par < G.nobj) return;
    }
    okev = 1;
    for (e = 0; e < EV_SLOTS; e++)
        if (((G.obj[ogen.obj].evmask[e >> 5] >> (e & 31)) & 1) && e != EV_CREATE && e != EV_STEP) okev = 0;
    for (i = 0; i < SUB_KINDS; i++) if (G.obj[ogen.obj].nsub[i]) okev = 0;
    for (o = 0; o < G.nobj && okev; o++)
        for (i = 0; i < G.obj[o].nsub[SUB_COLLISION]; i++)
            if (obj_is_a(ogen.obj, G.obj[o].sub[SUB_COLLISION][i].sub)) okev = 0;
    ogen.lite_ok = okev;
}
static int native_orangeparticlegen_step(Instance *self) {
    static const double dm100 = -100;
    double w, py, px;
    if (!ogen.init) orangegen_init();
    if (!ogen.ok) return 0;
    py = tx_dbl(R.h + 10);                      /* room_height + 10 */
    w = tx_dbl(R.w + 200);                      /* room_width + 200 */
    px = dm100 + gm_random(w);
    if (g_lite && ogen.lite_ok && ((uint32_t)g_next_inst_id & g_lite_ember_mask)) {
        g_next_inst_id++;                       /* (left out: its id and its Create's nine draws used up) */
        gm_random_skipn(9);
        return 1;
    }
    inst_create(ogen.obj, px, py, 0, 1, self);  /* instance_create (its value unused): the Create above runs in it */
    return 1;
}

/* ------------------------------------------------------------ spec 081: obj_mercybutton_part, Step (the MERCY button's
 * pieces in Asgore's battle): image_angle += aa.  Scenery: Reduced (g_lite): a piece that falls for ever (gravity 1 at
 * 270, friction 0.1, falling, all finite) and whose top is 1000 below every view is removed, as instance_destroy() would
 * (it has no Destroy event): the pieces cost a square root, an arc tangent, a sine and a cosine a step each for the rest of
 * the fight (the friction).  Only while nothing can tell: the object's only events are its Create and this Step (both
 * hashes checked), it has no parent, is not persistent, and no object has a collision event with it. */
static uint32_t code_hash(int ci);
static int native_mercypart_step(Instance *self);
static struct { int init, lite_ok, k_aa; } mbp;
static void mercypart_init(void) {
    int o, ci, cs, i, e;
    mbp.init = 1;
    mbp.k_aa = key_of("aa");
    o = find_object("obj_mercybutton_part");
    if (o < 0) return;
    ci = event_code("obj_mercybutton_part", EV_CREATE);
    cs = event_code("obj_mercybutton_part", EV_STEP);
    if (ci < 0 || cs < 0 || !g_native || g_native[cs] != native_mercypart_step || code_hash(ci) != 0x826E8436u) return;
    {
        const int par = G.obj[o].parent;
        if (par >= 0 && par < G.nobj) return;
    }
    if (G.obj[o].persistent) return;
    for (e = 0; e < EV_SLOTS; e++)
        if (((G.obj[o].evmask[e >> 5] >> (e & 31)) & 1) && e != EV_CREATE && e != EV_STEP) return;
    for (i = 0; i < SUB_KINDS; i++) if (G.obj[o].nsub[i]) return;
    for (e = 0; e < G.nobj; e++)
        for (i = 0; i < G.obj[e].nsub[SUB_COLLISION]; i++)
            if (obj_is_a(o, G.obj[e].sub[SUB_COLLISION][i].sub)) return;
    mbp.lite_ok = 1;
}
static inline int dfinite_b(const double *v) { return (DBL_HI(v) & 0x7FF00000u) != 0x7FF00000u; }
static inline int dsame_b(const double *a, const double *b) { return DBL_HI(a) == DBL_HI(b) && DBL_LO(a) == DBL_LO(b); }
/* spec 081's test: the piece falls for ever and its top is far below what any view can show */
static int mercypart_gone(Instance *self) {
    static const double d1 = 1, d270 = 270, d01 = 0.1, d1000 = 1000;
    const Sprite *sp;
    double b, ms, xs, ys, r;
    int v, any = 0;
    if (!dsame_b(&self->gravity, &d1) || !dsame_b(&self->gravity_direction, &d270) || !dsame_b(&self->friction, &d01))
        return 0;
    if (!dfinite_b(&self->hspeed) || !dfinite_b(&self->vspeed) || !dfinite_b(&self->x) || !dfinite_b(&self->y)) return 0;
    if ((DBL_HI(&self->vspeed) & 0x80000000u) || !((DBL_HI(&self->vspeed) & 0x7FFFFFFFu) | DBL_LO(&self->vspeed)))
        return 0;                                               /* (vspeed > 0) */
    if (self->persistent || (unsigned)self->sprite_index >= (unsigned)G.nspr) return 0;
    sp = &G.spr[self->sprite_index];
    /* R: the farthest any of its pixels can be from (x, y), turned or not */
    xs = fabs(self->image_xscale);
    ys = fabs(self->image_yscale);
    ms = ys > xs ? ys : xs;
    r = int_dbl(abs(sp->ox) + abs(sp->oy) + sp->w + sp->h) * ms;
    /* B: the lowest row any view shows (as draw.c draws the room: without views, the window or the room) */
    b = 0;
    if (R.views_enabled)
        for (v = 0; v < 8; v++)
            if (R.view[v].visible && R.view[v].w > 0 && R.view[v].h > 0) {
                double t = R.view[v].y + R.view[v].h;
                if (!any || t > b) b = t;
                any = 1;
            }
    if (!any) {
        int h = G.win_h > 0 ? G.win_h : 480;
        if (h < R.h) h = R.h;
        b = int_dbl(h);
    }
    return self->y - r > b + d1000;
}
static int native_mercypart_step(Instance *self) {
    RValue *aa;
    if (!mbp.init) mercypart_init();
    if (!real_var(self, mbp.k_aa, &aa)) return 0;
    self->image_angle = self->image_angle + aa->r;          /* image_angle += aa */
    if (g_lite && mbp.lite_ok && mercypart_gone(self)) inst_destroy(self, 1);
    return 1;
}

/* ------------------------------------------------------------ specs 077-079: a monster turning to dust
 * spec 079: the events whose whole code is action_kill_object() (a dust particle's Outside Room and Animation End, and
 * 33 more entries with the same bytes, found when they first run: native_first_run) */
static BuiltinFn kill_bi;
static int native_kill_object(Instance *self) {
    RValue ret, arg;
    (void)self;
    if (!kill_bi && !(kill_bi = builtin_lookup("action_kill_object"))) return 0;
    ret = rv_real(0);
    arg = rv_real(0);
    kill_bi(&ret, 0, &arg);         /* (the builtin as the VM calls it: g_self destroyed, its Destroy event run) */
    return 1;
}

/* spec 077: obj_whtpxlgrav, Create (a dust particle: its fall and its drift) */
static struct { int init, ok; BuiltinFn grav, hsp; } wpx;
static int native_whtpxl_create(Instance *self) {
    static const double d05 = 0.5, d02 = 0.2, d4 = 4, d2 = 2, d90 = 90;
    RValue a[2], ret;
    (void)self;
    if (!wpx.init) {
        wpx.init = 1;
        wpx.grav = builtin_lookup("action_set_gravity");
        wpx.hsp = builtin_lookup("action_set_hspeed");
        wpx.ok = wpx.grav && wpx.hsp;
    }
    if (!wpx.ok) return 0;
    a[0] = rv_real(d90);
    a[1] = rv_real(gm_random(d05) + d02);
    ret = rv_real(0);
    wpx.grav(&ret, 2, a);
    a[0] = rv_real(gm_random(d4) - d2);
    ret = rv_real(0);
    wpx.hsp(&ret, 1, a);
    return 1;
}

/* spec 078: obj_vaporized_new, Draw (a monster turning to dust).  Each frame the part of the sprite not yet turned to
 * dust is drawn, then four lines of the run-length string mydata are read: a letter from 39 to 82 is a run of ord - 40
 * particles (obj_whtpxlgrav, 2 pixels apart), one from 84 to 121 a gap of ord - 85 steps, "}" a line's end, "~" the
 * data's.  The letters are read here from the string's bytes (only a string whose every byte is a character, and only
 * when the four lines end before the string does: else the VM's); nothing reads the event's variables while it runs
 * (the particles' Create is spec 077's, they have no user event 0), so they are written once, where the VM leaves them.
 * Scenery: Reduced (g_lite): the particles of a run that 6.32 left out of the picture (draw.c build_list: an id not a
 * multiple of 2^g_lite_dust) are not made at all - their ids and their Create's two random draws are used up as if
 * they were; never while something that asks whether particles exist is there (obj_coverup, obj_blkpxl0tall). */
GMStr *str_one_char(unsigned c);            /* bi_core.c */
int str_char_count(const GMStr *s);         /* bi_core.c: string_length's count (its layout remembered) */
extern int g_lite_dust;                     /* draw.c */
static int event_code(const char *obj, int slot);
enum { VP_LINE, VP_WD, VP_SPEC, VP_FIN, VP_MYDATA, VP_MYREAD, VP_MYVAPOR, VP_DN, VP_HTA, VP_HTB, VP_HTC, VP_WW,
       VP_MYCHAR, VP_I, VP_BLK, VP_N };
static struct { int init, ok, lite_ok, obj, nblock, k[VP_N]; int *block; BuiltinFn part; } vp;
static void vaporized_init(void) {
    static const char *const nm[VP_N] = {"line", "wd", "spec", "finishedreading", "mydata", "myread", "myvapor", "dn",
                                         "ht_a", "ht_b", "ht_c", "ww", "mychar", "i", "blk"};
    int i, ci, o, e, okev;
    vp.init = 1;
    for (i = 0; i < VP_N; i++) if ((vp.k[i] = key_of(nm[i])) < 0) return;
    vp.obj = find_object("obj_whtpxlgrav");
    vp.part = builtin_lookup("draw_sprite_part_ext");
    ci = event_code("obj_whtpxlgrav", EV_CREATE);
    if (vp.obj < 0 || !vp.part || ci < 0 || !g_native || g_native[ci] != native_whtpxl_create) return;
    if (obj_handler(vp.obj, EV_OTHER(OTHER_USER0))) return;
    vp.ok = 1;
    /* leaving particles out: a particle's only events are its Create (spec 077) and the two that kill it (spec 079), and
     * no object has a collision event with it */
    okev = 1;
    for (e = 0; e < EV_SLOTS; e++)
        if (((G.obj[vp.obj].evmask[e >> 5] >> (e & 31)) & 1) && e != EV_CREATE) {
            int c = (e == EV_OTHER(OTHER_OUTSIDE) || e == EV_OTHER(OTHER_ANIM_END)) ? event_code("obj_whtpxlgrav", e) : -1;
            if (c < 0 || g_native[c] != native_kill_object) okev = 0;
        }
    for (i = 0; i < SUB_KINDS; i++) if (G.obj[vp.obj].nsub[i]) okev = 0;
    for (o = 0; o < G.nobj && okev; o++)
        for (i = 0; i < G.obj[o].nsub[SUB_COLLISION]; i++)
            if (obj_is_a(vp.obj, G.obj[o].sub[SUB_COLLISION][i].sub)) okev = 0;
    if (!okev) return;
    {
        int c1 = find_object("obj_coverup"), c2 = find_object("obj_blkpxl0tall");
        vp.block = (int *)xmalloc(sizeof(int) * (G.nobj + 1));
        for (o = 0; o < G.nobj; o++)
            if ((c1 >= 0 && obj_is_a(o, c1)) || (c2 >= 0 && obj_is_a(o, c2))) vp.block[vp.nblock++] = o;
    }
    vp.lite_ok = 1;
}
static int native_vaporized_draw(Instance *self) {
    static const double d120 = 120;
    RValue *v[VP_N], t, a[12], ret;
    const unsigned char *data = NULL;
    double ln, sh, d2line, xw;
    int i, rd = 0, len = 0, ix = 0, xint = 0, dmask = 0, nlines, iww, ii = 0, iset = 0, blk = 0, bset = 0, last = '0';
    int fin, exitev = 0, alarm = 0;
    if (!vp.init) vaporized_init();
    if (!vp.ok) return 0;
    for (i = 0; i <= VP_MYVAPOR; i++) {
        v[i] = ivar(self, vp.k[i]);
        if (!v[i] || v[i]->type != (i == VP_MYDATA ? VT_STR : VT_REAL)) return 0;
    }
    fin = !num_eq(&v[VP_FIN]->r, &d_zero);
    if (!fin) {
        /* the string's letters: myread a whole number inside it, every byte a character (string_char_at's count), and
         * the four lines' ends ("}", or "~" first) before its end; only ASCII on the way */
        const GMStr *s = v[VP_MYDATA]->s;
        int q, n = 0;
        data = (const unsigned char *)s->s;
        len = s->len;
        if (!dbl_get_int(&v[VP_MYREAD]->r, &rd) || rd < 0 || rd >= len || str_char_count(s) != len) return 0;
        for (q = rd; n < 4; q++) {
            if (q >= len || data[q] >= 128) return 0;
            if (data[q] == '}') n++;
            else if (data[q] == '~') break;
        }
    }
    /* 1-3: dn, the three heights, the part of the sprite still whole */
    var_num(ivar_make(self, vp.k[VP_DN]), 1);
    t = rv_real(0);
    bvar_get(self, BV_sprite_height, -1, &t);
    sh = t.r;
    ln = ivar(self, vp.k[VP_LINE])->r;
    d2line = ln * 2;
    var_num(ivar_make(self, vp.k[VP_HTA]), sh - d2line);
    var_num(ivar_make(self, vp.k[VP_HTB]), self->y + d2line);
    var_num(ivar_make(self, vp.k[VP_HTC]), d2line);
    t = rv_real(0);
    bvar_get(self, BV_sprite_index, -1, &t);
    a[0] = t;
    a[1] = rv_real(self->image_index);
    a[2] = rv_real(0);
    a[3] = rv_real(d2line);
    a[4] = rv_real(ivar(self, vp.k[VP_WD])->r);
    a[5] = rv_real(sh - d2line);
    a[6] = rv_real(self->x);
    a[7] = rv_real(self->y + d2line);
    a[8] = rv_real(self->image_xscale);
    a[9] = rv_real(self->image_yscale);
    a[10] = rv_real(16777215);
    a[11] = rv_real(1);
    ret = rv_real(0);
    vp.part(&ret, 12, a);
    if (fin) return 1;
    /* 5: four lines of the data */
    if (g_lite && g_lite_dust > 0 && vp.lite_ok) {
        for (i = 0; i < vp.nblock && !G.obj[vp.block[i]].count; i++) ;
        if (i == vp.nblock) dmask = (1 << g_lite_dust) - 1;
    }
    for (nlines = 0; nlines < 4 && !exitev; nlines++) {
        const double wd = ivar(self, vp.k[VP_WD])->r, spec = ivar(self, vp.k[VP_SPEC])->r;
        const int wide = num_gt(&wd, &d120) && num_eq(&spec, &d_zero);
        double py = self->y + ln * 2, py2 = py + 2;
        int c;
        xint = UT_FIXED_PATHS && dbl_get_int(&self->x, &ix) && ix > -(1 << 20) && ix < (1 << 20);
        iww = 0;
        do {
            c = last = data[rd++];
            if (c >= 84 && c <= 121) {                  /* a gap */
                ii = c - 85 > 0 ? c - 85 : 0;
                iset = 1;
                iww += 2 * ii;
            }
            if (c >= 39 && c <= 82) {                   /* a run */
                if (wide) {
                    Instance *in;
                    xw = xint ? tx_dbl(ix + iww) : self->x + tx_dbl(iww);
                    in = inst_create(vp.obj, xw, py, 0, 1, self);
                    blk = in ? in->id : -4;
                    bset = 1;
                    if (in && !in->marked && in->active) in->image_xscale = tx_dbl(c - 40);    /* (blk.image_xscale: inst_by_id's) */
                    iww += (c - 40) * 2;
                } else {
                    int k, n = c - 40;
                    for (k = 0; k < n; k++, iww += 2) {
                        if (dmask && ((uint32_t)g_next_inst_id & (uint32_t)dmask)) {
                            g_next_inst_id++;               /* (left out: its id and its Create's draws used up) */
                            gm_random_skipn(2);
                            continue;
                        }
                        xw = xint ? tx_dbl(ix + iww) : self->x + tx_dbl(iww);
                        inst_create(vp.obj, xw, py2, 0, 1, self);
                    }
                    ii = n > 0 ? n : 0;
                    iset = 1;
                }
            }
        } while (c != '}' && c != '~');
        ln = ln + 1;
        if (c == '~') exitev = 1;
        else alarm = 1;
    }
    /* the variables as the VM leaves them; then (the data's end) the instance destroyed */
    g_draw_color = 16777215;
    var_num(ivar_make(self, vp.k[VP_WW]), 0);
    {
        RValue *e = ivar_make(self, vp.k[VP_MYCHAR]), s;
        s = rv_str(str_one_char((unsigned)last));
        var_set(e, &s);
    }
    if (iset) var_num(ivar_make(self, vp.k[VP_I]), tx_dbl(ii));
    if (bset) var_num(ivar_make(self, vp.k[VP_BLK]), tx_dbl(blk));
    var_num(ivar(self, vp.k[VP_MYREAD]), tx_dbl(rd));
    var_num(ivar(self, vp.k[VP_LINE]), ln);
    if (alarm) {
        t = rv_real(1 + ivar(self, vp.k[VP_MYVAPOR])->r);
        bvar_set(self, BV_alarm, 0, &t);
    }
    if (exitev) {
        var_num(ivar(self, vp.k[VP_FIN]), 1);
        inst_destroy(self, 1);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 025: obj_6shoe_master, Draw on frames that are not drawn
 * On a skipped frame the line of stars only moves on; a heart at the line (or above it) is the VM's. */
static struct { int init, ok, siner, type, starx, stary, ioff, stsp, i; BuiltinFn line; } sm;
static int native_shoemaster_draw(Instance *self) {
    static const double d2 = 2, dm80 = -80;
    enum { O_HEART = 1587 };
    RValue *siner, *type, *starx, *stary, *ioff, *stsp, *vi;
    int t0, t2;
    if (!g_null_render) return 0;
    if (!sm.init) {
        sm.init = 1;
        sm.siner = key_of("siner"); sm.type = key_of("type"); sm.starx = key_of("starx"); sm.stary = key_of("stary");
        sm.ioff = key_of("ioff"); sm.stsp = key_of("stsp"); sm.i = key_of("i");
        sm.line = builtin_lookup("collision_line");
        sm.ok = sm.line && sm.i >= 0 && obj_named(O_HEART, "obj_vsflowey_heart");
    }
    if (!sm.ok) return 0;
    if (!real_var(self, sm.siner, &siner) || !real_var(self, sm.type, &type) || !real_var(self, sm.starx, &starx) ||
        !real_var(self, sm.stary, &stary) || !real_var(self, sm.ioff, &ioff) || !real_var(self, sm.stsp, &stsp) ||
        !(vi = ivar(self, sm.i))) return 0;
    t0 = num_eq(&type->r, &d_zero);
    t2 = num_eq(&type->r, &d2);
    if (t0 || t2) {
        /* the line where the stars will be: a heart on it or above it makes the event do more */
        double yl = stary->r + gm_trig(0, (siner->r + 1) / 9) * 10;
        Instance *heart = inst_resolve_first(O_HEART);
        RValue a[7], ret;
        if (!heart || num_lt(&heart->y, &yl)) return 0;
        a[0] = rv_real(-20); a[1] = rv_real(yl); a[2] = rv_real((double)R.w + 20); a[3] = rv_real(yl);
        a[4] = rv_real(O_HEART); a[5] = rv_real(0); a[6] = rv_real(1);
        ret = rv_real(0);
        sm.line(&ret, 7, a);
        if (ret.type != VT_REAL || dbl_gt_half(&ret.r)) return 0;
    }
    siner->r = siner->r + 1;
    if (t0) {
        starx->r = starx->r - 8;
        if (num_lt(&starx->r, &dm80)) { starx->r = starx->r + 80; ioff->r = ioff->r + 2; }
    }
    if (t2) {
        stsp->r = stsp->r - 0.2;
        if (num_lt(&stsp->r, &d_zero)) stsp->r = 0;
        starx->r = starx->r - stsp->r;
    }
    if (t0 || t2) var_num(vi, 30);
    return 1;
}

/* ------------------------------------------------------------ spec 019: obj_6book_wordbullet, Draw (the book soul's flying words) */
static struct { int init, counter, width, factor, type, shake, word, language; } wb;
static int native_wordbullet_draw(Instance *self) {
    static const double d2 = 2, d405 = 405, d120 = 120;
    RValue *counter, *width, *factor, *type, *shake, *word, *lang;
    double w;
    GMStr *ws;
    if (!wb.init) {
        wb.init = 1;
        wb.counter = key_of("counter"); wb.width = key_of("width"); wb.factor = key_of("factor"); wb.type = key_of("type");
        wb.shake = key_of("shake"); wb.word = key_of("word");
        wb.language = global_slot("language");
    }
    if (wb.language < 0 || wb.word < 0) return 0;
    lang = &g_globals[wb.language];
    if (lang->type != VT_STR || !strcmp(lang->s->s, "ja")) return 0;
    if (!real_var(self, wb.counter, &counter) || !real_var(self, wb.width, &width) || !real_var(self, wb.factor, &factor) ||
        !real_var(self, wb.type, &type) || !real_var(self, wb.shake, &shake)) return 0;
    word = ivar(self, wb.word);
    if (!word || word->type != VT_STR || !word->s->len) return 0;

    counter->r = counter->r + 1;
    g_draw_font = 2;
    ws = word->s;
    w = text_width(ws->s);
    width->r = w;
    factor->r = dbl_nonzero(&w) ? 100 / w : 0;
    g_draw_color = (uint32_t)self->image_blend & 0xFFFFFF;
    draw_text_raw(self->x, self->y, ws->s, factor->r, 4.2, 0, g_draw_color, g_draw_alpha);
    if (num_gt(&self->hspeed, &d_zero) && num_gt(&self->x, &d405)) inst_destroy(self, 1);
    if (num_lt(&self->hspeed, &d_zero) && num_lt(&self->x, &d120)) inst_destroy(self, 1);
    /* (the Destroy event may have made variables: the entries again) */
    if (real_var(self, wb.type, &type) && num_eq(&type->r, &d2) && real_var(self, wb.shake, &shake)) {
        double r1, r2;
        shake->r = shake->r + 0.2;
        r1 = gm_random(shake->r); r2 = gm_random(shake->r);
        self->x = self->x + (r1 - r2);
        r1 = gm_random(shake->r); r2 = gm_random(shake->r);
        self->y = self->y + (r1 - r2);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 020: obj_6book_master, Draw (the book soul's columns of pages) */
static struct { int init, ok, i, booky, booky2, con; } bm;
static int native_bookmaster_draw(Instance *self) {
    static const double d245 = 245, d382 = 382, d138 = 138, d170 = 170, dm170 = -170;
    enum { O_HEART = 1587, SPR_BOOK = 2329 };
    RValue *vi, *booky, *booky2, *con;
    Instance *heart;
    int k;
    if (!bm.init) {
        bm.init = 1;
        bm.i = key_of("i"); bm.booky = key_of("booky"); bm.booky2 = key_of("booky2"); bm.con = key_of("con");
        bm.ok = obj_named(O_HEART, "obj_vsflowey_heart");
    }
    if (!bm.ok) return 0;
    if (!real_var(self, bm.i, &vi) || !real_var(self, bm.booky, &booky) || !real_var(self, bm.booky2, &booky2) ||
        !real_var(self, bm.con, &con) || !num_eq(&con->r, &d_zero)) return 0;
    /* (the event keeps the heart between the columns: at their edge the VM's) */
    heart = inst_resolve_first(O_HEART);
    if (!heart || num_lt(&heart->x, &d245) || num_gt(&heart->x, &d382) || num_lt(&heart->y, &d138)) return 0;
    if (!g_null_render)
        for (k = 0; k < 6; k++) {
            draw_sprite_ext(SPR_BOOK, self->image_index, 100, (double)(-170 + 170 * k) + booky->r, 2, 2, 0, 0xFFFFFF, 1);
            draw_sprite_ext(SPR_BOOK, self->image_index, 540, (double)(170 * k) + booky2->r, -2, -2, 0, 0xFFFFFF, 1);
        }
    vi->r = 6;
    booky->r = booky->r + 4;
    booky2->r = booky2->r - 4;
    if (num_gt(&booky->r, &d170)) booky->r = booky->r - 170;
    if (num_lt(&booky2->r, &dm170)) booky2->r = booky2->r + 170;
    return 1;
}

/* ------------------------------------------------------------ spec 026: obj_6glove_part, Step (a glove of the rings)
 * Nearly always the event does nothing; the shaking glove (random numbers) is the VM's. */
static int native_glovepart_step(Instance *self) {
    static int k_shakeboy = -2;
    RValue *sb;
    if (k_shakeboy == -2) k_shakeboy = key_of("shakeboy");
    return real_var(self, k_shakeboy, &sb) && !num_is1(&sb->r);
}

/* ------------------------------------------------------------ spec 029: obj_flowey_master, Draw, in the Lite and Plain fight
 * The fight's overlay in its usual state: the darkness of the soul segments and the HP bar. */
enum { FM_SAVETIMER, FM_LOADTIMER, FM_DARKMODE, FM_PD, FM_DRAWHP, FM_DCON, FM_INTROCON, FM_TURNTURN, FM_N };
static struct { int init, k[FM_N], language, debug, my_hp; } fm;
static int native_floweymaster_draw(Instance *self) {
    static const char *const nm[FM_N] = {"savetimer", "loadtimer", "darkmode", "pd", "drawhp", "dcon", "introcon", "turnturn"};
    static const double d2 = 2;
    RValue *v[FM_N], *lang, *dbg, *hp = NULL;
    double t;
    int i, drawhp;
    if (g_flowey_fast < 2 || g_flite_exact) return 0;
    if (!fm.init) {
        fm.init = 1;
        for (i = 0; i < FM_N; i++) fm.k[i] = key_of(nm[i]);
        fm.language = global_slot("language"); fm.debug = global_slot("debug"); fm.my_hp = global_slot("my_hp");
    }
    if (fm.language < 0 || fm.debug < 0) return 0;
    for (i = 0; i < FM_N; i++) if (!real_var(self, fm.k[i], &v[i])) return 0;
    lang = &g_globals[fm.language]; dbg = &g_globals[fm.debug];
    if (lang->type != VT_STR || !strcmp(lang->s->s, "ja") || dbg->type != VT_REAL || num_is1(&dbg->r)) return 0;
    t = v[FM_SAVETIMER]->r - 1;
    if (num_gt(&t, &d_zero)) return 0;
    t = v[FM_LOADTIMER]->r - 1;
    if (num_gt(&t, &d_zero)) return 0;
    if (!num_eq(&v[FM_DARKMODE]->r, &d_zero) && !num_eq(&v[FM_DARKMODE]->r, &d2)) return 0;
    if (num_is1(&v[FM_PD]->r) || num_gt(&v[FM_DCON]->r, &d_zero) || num_gt(&v[FM_INTROCON]->r, &d_zero)) return 0;
    drawhp = num_is1(&v[FM_DRAWHP]->r);
    if (drawhp) {
        if (fm.my_hp < 0 && (fm.my_hp = global_slot("my_hp")) < 0) return 0;
        hp = &g_globals[fm.my_hp];
        if (hp->type != VT_REAL) return 0;
    }

    g_draw_color = 16777215;
    g_draw_font = 2;
    v[FM_SAVETIMER]->r = v[FM_SAVETIMER]->r - 1;
    v[FM_LOADTIMER]->r = v[FM_LOADTIMER]->r - 1;
    if (num_gt(&v[FM_DARKMODE]->r, &d_zero)) {
        g_draw_color = 0;
        prim_rect(-20, -20, 700, 500, g_draw_color, g_draw_alpha, 0);       /* (on every frame: ffast.c looks at it) */
    }
    g_draw_alpha = 1;
    if (drawhp) {
        g_draw_color = 128;
        if (!g_null_render) prim_rect(295, 450, 345, 470, g_draw_color, g_draw_alpha, 0);
        g_draw_color = 65535;
        if (!g_null_render && num_gt(&hp->r, &d_zero)) prim_rect(295, 450, 295 + hp->r, 470, g_draw_color, g_draw_alpha, 0);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 032: obj_strangeman_butterfly, Step (battle 83's butterflies) */
static int native_butterfly_step(Instance *self) {
    static int k_siner = -2;
    RValue *siner;
    double q;
    if (k_siner == -2) k_siner = key_of("siner");
    if (!real_var(self, k_siner, &siner)) return 0;
    self->image_angle = *inst_direction(self);
    q = siner->r / 2;
    self->x = self->x + gm_trig(0, q) * 2;
    self->y = self->y + gm_trig(1, q) * 2;
    siner->r = siner->r + gm_random(2);
    return 1;
}

/* ------------------------------------------------------------ specs 063, 064: the scripts scr_depth and scr_npc_anim
 * Every NPC, sign and readable object calls them in its Begin Step: the draw order from the y position, and the
 * talking animation (nothing while the NPC is not talking). */
static int native_scr_depth(Instance *self) {
    RValue h;
    if (!self) return 0;
    h = rv_real(0);
    bvar_get(self, BV_sprite_height, -1, &h);
    inst_set_depth(self, 50000 - (self->y * 10 + (h.type == VT_REAL ? h.r : 0) * 10));
    return 1;
}
static int native_scr_npc_anim(Instance *self) {
    static const double d3 = 3;
    static int k_tt = -2, k_myinteract;
    RValue *tt, *mi;
    if (!self) return 0;
    if (k_tt == -2) { k_tt = key_of("tt"); k_myinteract = key_of("myinteract"); }
    if (k_tt < 0 || !(tt = ivar(self, k_tt)) || !real_var(self, k_myinteract, &mi) || num_eq(&mi->r, &d3)) return 0;
    var_num(tt, 0);
    return 1;
}

/* ------------------------------------------------------------ spec 012: obj_floweyx_flipeye, Draw on frames that are not drawn
 * As the left eye (spec 011): on a skipped frame only a few variables change. */
static struct { int init, con, frozen, siner, desperate, op, siner2, md, debug; } fe;
static int native_floweyflipeye_draw(Instance *self) {
    static const double d3 = 3, d4 = 4, d10 = 10;
    RValue *con, *frozen, *siner, *desperate, *op, *dbg;
    int f0;
    if (!g_null_render) return 0;
    if (!fe.init) {
        fe.init = 1;
        fe.con = key_of("con"); fe.frozen = key_of("frozen"); fe.siner = key_of("siner"); fe.desperate = key_of("desperate");
        fe.op = key_of("op"); fe.siner2 = key_of("siner2"); fe.md = key_of("md");
        fe.debug = global_slot("debug");
    }
    if (fe.debug < 0 || fe.op < 0) return 0;
    if (!real_var(self, fe.con, &con) || !real_var(self, fe.frozen, &frozen) || !real_var(self, fe.siner, &siner) ||
        !real_var(self, fe.desperate, &desperate) || !(op = ivar(self, fe.op))) return 0;
    dbg = &g_globals[fe.debug];
    if (dbg->type != VT_REAL || num_is1(&dbg->r)) return 0;
    f0 = num_eq(&frozen->r, &d_zero);
    if (!num_eq(&con->r, &d_zero)) {
        /* (Lite / Plain with parking on: the charging eye only counts on) */
        RValue *siner2, *md;
        if (g_park_obj < 0 || !(num_eq(&con->r, &d3) || num_eq(&con->r, &d10))) return 0;
        if (!real_var(self, fe.siner2, &siner2) || fe.md < 0 || !(md = ivar(self, fe.md))) return 0;
        siner2->r = siner2->r + 1.2;
        var_num(md, 1);
        if (num_is1(&desperate->r) && f0) siner->r = siner->r + 0.5;
        var_num(op, 126);
        return 1;
    }
    if (f0) siner->r = siner->r + 1;
    else if (!num_eq(&frozen->r, &d4)) {
        double r1 = gm_random(4), r2 = gm_random(4);
        self->y = (self->ystart + r1) - r2;
    }
    if (num_is1(&desperate->r) && f0) siner->r = siner->r + 0.5;
    var_num(op, 126);
    return 1;
}

/* ------------------------------------------------------------ spec 013: obj_floweyx_tv, Draw in its usual mode (Flowey's TV screen)
 * The static and its animation: on frames that are not drawn, and on drawn frames too with the Lite or Plain picture. */
enum { TV_TVMODE, TV_ANIM, TV_ANIMSPEED, TV_ANIMCHOICE, TV_ANIMTIMER, TV_SINER, TV_OVERNOISER, TV_SHUDDER, TV_N };
static struct { int init, k[TV_N], size; } tv;
/* draw_sprite_ext's subimage: below 0 it is the instance's image_index */
static inline double sub_or_index(const Instance *in, double sub) {
    return (DBL_HI(&sub) >> 31) && dbl_nonzero(&sub) && sub == sub ? in->image_index : sub;
}
static int native_floweytv_draw(Instance *self) {
    static const char *const nm[TV_N] = {"tvmode", "anim", "animspeed", "animchoice", "animtimer", "siner", "overnoiser",
        "shudder"};
    static const double d100 = 100, d106 = 106;
    RValue *v[TV_N], *size = NULL;
    double r1, r2, r3, r4, t, sz = 0;
    int i, draw = !g_null_render;
    if (draw && (g_flowey_fast < 2 || g_flite_exact)) return 0;
    if (!tv.init) {
        tv.init = 1;
        for (i = 0; i < TV_N; i++) tv.k[i] = key_of(nm[i]);
        tv.size = key_of("size");
    }
    for (i = 0; i < TV_N; i++) if (!real_var(self, tv.k[i], &v[i])) return 0;
    if (draw) { if (!real_var(self, tv.size, &size)) return 0; sz = size->r; }
    if (!num_eq(&v[TV_TVMODE]->r, &d_zero) || num_gt(&v[TV_OVERNOISER]->r, &d_zero) || num_gt(&v[TV_SHUDDER]->r, &d_zero)) return 0;

    r1 = gm_random(0.1); r2 = gm_random(0.1); r3 = gm_random(4); r4 = gm_random(4);
    if (draw)
        draw_sprite_ext(2310, sub_or_index(self, v[TV_ANIM]->r), (self->x + 20) + r4, (self->y + 50) + r3, (sz + 0.9) + r2,
                        (sz + r1) + 0.4, 0, 0xFFFFFF, 1);
    v[TV_ANIM]->r = v[TV_ANIM]->r + v[TV_ANIMSPEED]->r;
    t = v[TV_ANIMCHOICE]->r + 1;
    if (num_gt(&v[TV_ANIM]->r, &t)) v[TV_ANIMSPEED]->r = -v[TV_ANIMSPEED]->r;
    t = v[TV_ANIMCHOICE]->r - 1;
    if (num_lt(&v[TV_ANIM]->r, &t)) v[TV_ANIMSPEED]->r = -v[TV_ANIMSPEED]->r;
    v[TV_ANIMTIMER]->r = v[TV_ANIMTIMER]->r + 1;
    if (num_gt(&v[TV_ANIMTIMER]->r, &d100)) {
        double f;
        r1 = gm_random(0.1); r2 = gm_random(0.1); r3 = gm_random(4); r4 = gm_random(4);
        f = gm_random(3);
        if (draw)
            draw_sprite_ext(2309, sub_or_index(self, f), (self->x + 20) + r4, (self->y + 50) + r3, (sz + 0.8) + r2,
                            (sz + r1) + 0.4, 0, 0xFFFFFF, 1);
        v[TV_ANIMCHOICE]->r = floor(gm_random(100) + 0.5);
        v[TV_ANIM]->r = v[TV_ANIMCHOICE]->r;
        if (num_gt(&v[TV_ANIMTIMER]->r, &d106)) v[TV_ANIMTIMER]->r = 0;
    }
    if (draw)
        draw_sprite_ext(self->sprite_index, self->image_index, self->x, self->y + gm_trig(0, v[TV_SINER]->r / 3) * 1, 1, 1, 0,
                        0xFFFFFF, g_draw_alpha);
    v[TV_SINER]->r = v[TV_SINER]->r + 1;
    return 1;
}

/* ------------------------------------------------------------ spec 022: obj_6pan, Draw on frames that are not drawn (the frying pans)
 * A pan swings and counts towards its throw; the throw itself (flames made) is the VM's. */
static struct { int init, siner, ss, rot, counter, num, xox, yoy; } pn;
static int native_pan_draw(Instance *self) {
    static const double d3 = 3, d12 = 12, d57 = 57, d60 = 60, d62 = 62, d63 = 63, d67 = 67, d70 = 70, d72 = 72;
    RValue *siner, *ss, *rot, *counter, *num, *xox, *yoy;
    double c, a;
    if (!g_null_render) return 0;
    if (!pn.init) {
        pn.init = 1;
        pn.siner = key_of("siner"); pn.ss = key_of("ss"); pn.rot = key_of("rot"); pn.counter = key_of("counter");
        pn.num = key_of("num"); pn.xox = key_of("xox"); pn.yoy = key_of("yoy");
    }
    if (!real_var(self, pn.siner, &siner) || !real_var(self, pn.ss, &ss) || !real_var(self, pn.rot, &rot) ||
        !real_var(self, pn.counter, &counter) || !real_var(self, pn.num, &num) || pn.xox < 0 || pn.yoy < 0) return 0;
    xox = ivar(self, pn.xox); yoy = ivar(self, pn.yoy);
    if (!xox || !yoy) return 0;
    c = counter->r + 1;
    if (num_gt(&c, &d60) && num_lt(&c, &d62)) return 0;         /* (the throw) */

    siner->r = siner->r + 1;
    g_draw_color = 0;
    a = (rot->r + 180) * M_PI / 180.0;
    var_num(xox, 220 * cos(a));
    var_num(yoy, -220.0 * sin(a));
    if (num_is1(&ss->r)) {
        self->x = self->x + gm_trig(0, siner->r / 3) * 5;
        self->y = self->y + gm_trig(1, siner->r / 2) * 2;
    }
    counter->r = c;
    if (num_gt(&c, &d57) && num_lt(&c, &d60)) rot->r = rot->r + 2;
    if (cmp3_d(&c, &d63) >= 0 && num_lt(&c, &d67)) rot->r = rot->r - 3;
    if (cmp3_d(&c, &d63) >= 0 && num_lt(&c, &d72)) ss->r = 0;
    if (num_gt(&c, &d70) && num_lt(&c, &d72)) rot->r = rot->r + 6;
    if (cmp3_d(&c, &d72) >= 0) {
        self->image_index = 0;
        rot->r = rot->r + 5;
        if (num_gt(&rot->r, &d3)) {
            ss->r = 1;
            rot->r = 0;
            counter->r = 50;
            if (num_eq(&num->r, &d12)) counter->r = -20;
        }
    }
    return 1;
}

/* ------------------------------------------------------------ specs 060, 061: obj_readable and obj_readablesolid, Step
 * Signs, boxes and NPCs: the event does something only while the player reads them (the VM's). */
static int native_readable_step(Instance *self) {
    static const double d3 = 3;
    static int k_myinteract = -2;
    RValue *mi;
    if (k_myinteract == -2) k_myinteract = key_of("myinteract");
    return real_var(self, k_myinteract, &mi) && !num_is1(&mi->r) && !num_eq(&mi->r, &d3);
}

/* ------------------------------------------------------------ spec 068: the NPCs' Begin Step
 * About fifty objects have the same Begin Step: the scripts scr_depth and scr_npc_anim, one after the other.  The
 * handler is installed for obj_townnpc_bunboy's code entry, and for every other entry with the same 17 bytes: each
 * entry is looked at when it first runs (native_first_run, asked by vm.c - its code page is loaded then anyway;
 * reading every page at start-up would cost a 386's disk seconds). */
static uint8_t npc_bs_bytes[17];
static int npc_bs_on;
static int native_npc_beginstep(Instance *self) {
    static const double d3 = 3;
    static int k_tt = -2, k_myinteract;
    RValue *tt, *mi;
    if (k_tt == -2) { k_tt = key_of("tt"); k_myinteract = key_of("myinteract"); }
    if (k_tt < 0 || !(tt = ivar(self, k_tt)) || !real_var(self, k_myinteract, &mi) || num_eq(&mi->r, &d3)) return 0;
    native_scr_depth(self);
    var_num(tt, 0);
    return 1;
}
/* an entry not looked at yet (g_native holds this until native_first_run has seen the entry); called as a handler it
 * gives up */
int native_probe(Instance *self) { (void)self; return 0; }
static void code_bounds(int ci, CodePage **pg, uint32_t *start, uint32_t *end);
/* vm.c: code entry ci runs for the first time.  (Its end without a search: the entries of a page are neighbours in
 * the table, in the order of their places - natives_init has made sure, or this is not asked.) */
/* spec 079: the bytes of action_kill_object() and the exit, from obj_whtpxlgrav's Outside Room event (its hash checked) */
static uint8_t kill_bytes[16];
static uint32_t kill_len;
static int kill_on;
NativeFn native_first_run(int ci) {
    const CodeEnt *ce;
    CodePage *pg;
    uint32_t end;
    g_native[ci] = NULL;
    if (!npc_bs_on && !kill_on) return NULL;
    ce = &G.code[ci];
    pg = code_page(ce->page);
    end = ci + 1 < G.ncode && G.code[ci + 1].page == ce->page ? G.code[ci + 1].off : ((const uint32_t *)(pg + 1))[0];
    if (npc_bs_on && end >= ce->off + sizeof npc_bs_bytes && !memcmp(pg->code + ce->off, npc_bs_bytes, sizeof npc_bs_bytes)) {
        g_native[ci] = native_npc_beginstep;
        if (getenv("UT_NATIVE_HASH")) fprintf(stderr, "[native] code %d: the NPCs' Begin Step\n", ci);
    } else if (kill_on && end - ce->off == kill_len && !memcmp(pg->code + ce->off, kill_bytes, kill_len)) {
        g_native[ci] = native_kill_object;
        if (getenv("UT_NATIVE_HASH")) fprintf(stderr, "[native] code %d: action_kill_object() alone\n", ci);
    }
    return g_native[ci];
}

/* ------------------------------------------------------------ spec 091: Asriel's afterimages, the final form's stars and their trails
 * obj_afterimage_asriel's Draw (it fades, its hue moves on, a copy of his body), obj_ultimatrail's Draw (its 13 places
 * moved on, four widening lines), obj_ultimabullet's Step (steered at obj_ultimatarget, its speed capped, turned, its
 * hue on), End Step (gone past the edge with its trail, else the trail brought along) and Draw.  The stars hurt: every
 * line of their events stays exact under every option; under Scenery: Reduced only the afterimages' and the trails'
 * pixels change (draw.c's 253, gfx.c's trail_line). */
static struct { int init, ok, hue, mycolor, xprev, yprev, hh, vv, side, huer, trail, o_target, o_trail; BuiltinFn hsv; } a91;
static void a91_init(void) {
    a91.init = 1;
    a91.hue = key_of("hue"); a91.mycolor = key_of("mycolor"); a91.xprev = key_of("xprev"); a91.yprev = key_of("yprev");
    a91.hh = key_of("hh"); a91.vv = key_of("vv"); a91.side = key_of("side"); a91.huer = key_of("huer");
    a91.trail = key_of("trail");
    a91.o_target = find_object("obj_ultimatarget"); a91.o_trail = find_object("obj_ultimatrail");
    a91.hsv = builtin_lookup("make_color_hsv");
    a91.ok = a91.hue >= 0 && a91.mycolor >= 0 && a91.xprev >= 0 && a91.yprev >= 0 && a91.hh >= 0 && a91.vv >= 0 &&
             a91.side >= 0 && a91.huer >= 0 && a91.trail >= 0 && a91.o_target >= 0 && a91.o_trail >= 0 && a91.hsv;
}
/* make_color_hsv(h, s, v): the builtin's value, kept by the three arguments' bits (it reads nothing else: the same
 * number).  The afterimages' hues are the same 23 every frame; the builtin is soft float without a 387. */
#define HSV_N 64
static struct { uint64_t h, s, v; double c; int have; } hsv_c[HSV_N];
static double nat_hsv(BuiltinFn fn, double h, double s, double v) {
    const uint64_t bh = dbits(h), bs = dbits(s), bv = dbits(v);
    const uint32_t m = (uint32_t)bh ^ (uint32_t)(bh >> 32) ^ ((uint32_t)(bs >> 32) * 7u) ^ ((uint32_t)(bv >> 32) * 13u);
    const unsigned k = (unsigned)((m * 0x9E3779B1u) >> 26) & (HSV_N - 1);
    RValue a[3], r;
    if (hsv_c[k].have && hsv_c[k].h == bh && hsv_c[k].s == bs && hsv_c[k].v == bv) return hsv_c[k].c;
    a[0] = rv_real(h); a[1] = rv_real(s); a[2] = rv_real(v); r = rv_real(0);
    fn(&r, 3, a);
    if (r.type != VT_REAL) { rv_release(&r); return 0; }
    hsv_c[k].h = bh; hsv_c[k].s = bs; hsv_c[k].v = bv; hsv_c[k].c = r.r; hsv_c[k].have = 1;
    return r.r;
}
/* a colour as the drawing builtins take it from a real (bi_draw.c ucol) */
static inline uint32_t nat_ucol(double v) {
    int k;
    if (UT_FIXED_PATHS && dint(v, &k)) return (uint32_t)k & 0xFFFFFF;
    return (uint32_t)(int64_t)v & 0xFFFFFF;
}
static int native_afterimage_draw(Instance *self) {
    static const double d002 = 0.02, d9 = 9, d006 = 0.06, d255 = 255, d250 = 250;
    RValue *hue, *mc, t;
    if (!a91.init) a91_init();
    if (!a91.ok || !real_var(self, a91.hue, &hue) || (unsigned)self->sprite_index >= (unsigned)G.nspr) return 0;
    mc = ivar_make(self, a91.mycolor);                 /* (made first: the entries may move) */
    hue = ivar(self, a91.hue);
    self->image_alpha = self->image_alpha - d002;      /* 1 */
    hue->r = hue->r + d9;                              /* 2 */
    t = rv_real(nat_hsv(a91.hsv, hue->r, d255, d250)); /* 3 */
    if (mc->type == VT_REAL) mc->r = t.r; else rm_set(mc, &t);
    if (!g_null_render)                                /* 4 */
        draw_sprite_ext(self->sprite_index, bi_sub(self, self->image_index), self->x, self->y, 2, 2, 0, nat_ucol(t.r),
                        self->image_alpha);
    if (num_lt(&self->image_alpha, &d006)) inst_destroy(self, 1);     /* 5 */
    return 1;
}
/* the instance's arrays xprev and yprev with reals at 0 .. 12 */
static int trail_rows_ok(Instance *in, RValue **xp, RValue **yp) {
    int k;
    if (!(*xp = ivar(in, a91.xprev)) || !(*yp = ivar(in, a91.yprev)) || (*xp)->type != VT_ARR || (*yp)->type != VT_ARR) return 0;
    for (k = 0; k <= 12; k++) {
        const RValue *a = arr_get((*xp)->a, 0, k), *b = arr_get((*yp)->a, 0, k);
        if (!a || !b || a->type != VT_REAL || b->type != VT_REAL) return 0;
    }
    return 1;
}
static int native_ultimatrail_draw(Instance *self) {
    static const double d2 = 2, d4 = 4, d6 = 6, d8 = 8;
    RValue *xp, *yp;
    double X[13], Y[13];
    int k;
    if (!a91.init) a91_init();
    if (!a91.ok || !trail_rows_ok(self, &xp, &yp)) return 0;
    /* 1, 2: the places moved on (each copied as it is - reals), the newest at 0 */
    for (k = 0; k <= 12; k++) { X[k] = arr_get(xp->a, 0, k)->r; Y[k] = arr_get(yp->a, 0, k)->r; }
    for (k = 12; k >= 1; k--) {
        vm_arr_set_real(xp, k, X[k - 1]);
        vm_arr_set_real(yp, k, Y[k - 1]);
    }
    vm_arr_set_real(xp, 0, self->x);
    vm_arr_set_real(yp, 0, self->y);
    for (k = 12; k >= 1; k--) { X[k] = X[k - 1]; Y[k] = Y[k - 1]; }
    X[0] = self->x; Y[0] = self->y;
    /* 3, 4 */
    g_draw_color = (uint32_t)self->image_blend & 0xFFFFFF;          /* (ucol of the whole number image_blend reads as) */
    prim_line_width(X[10], Y[10], X[12], Y[12], d2, g_draw_color, g_draw_alpha);
    prim_line_width(X[8], Y[8], X[10], Y[10], d4, g_draw_color, g_draw_alpha);
    prim_line_width(X[4], Y[4], X[8], Y[8], d6, g_draw_color, g_draw_alpha);
    prim_line_width(self->x, self->y, X[4], Y[4], d8, g_draw_color, g_draw_alpha);
    return 1;
}
/* the star's trail: the instance whose id the variable trail holds, if it is an obj_ultimatrail */
static Instance *star_trail(Instance *self) {
    RValue *tv;
    Instance *tr;
    int id;
    if (!real_var(self, a91.trail, &tv) || !dbl_inst_id(&tv->r, &id) || !(tr = inst_by_id(id)) || tr->obj != a91.o_trail)
        return NULL;
    return tr;
}
static int native_ultimabullet_step(Instance *self) {
    static const double d20 = 20, dm1 = -1, d22 = 22, d60 = 60, d255 = 255;
    RValue *side, *huer, *e, t;
    Instance *tg, *tr;
    double h, v;
    if (!a91.init) a91_init();
    if (!a91.ok || !real_var(self, a91.side, &side) || !real_var(self, a91.huer, &huer)) return 0;
    if (!(tg = first_of(a91.o_target)) || !(tr = star_trail(self))) return 0;
    /* 1, 2 */
    h = (tg->x - self->x) / d20;
    if (num_gt(&h, &d_one)) h = 1;
    if (num_lt(&h, &dm1)) h = -1;
    if (num_eq(&side->r, &d_zero) && num_lt(&h, &d_zero)) h = 0;
    if (num_eq(&side->r, &d_one) && num_gt(&h, &d_zero)) h = 0;
    t = rv_real(h);
    e = ivar_make(self, a91.hh);
    if (e->type == VT_REAL) e->r = h; else rm_set(e, &t);
    /* 3, 4 */
    v = (tg->y - self->y) / d20;
    if (num_gt(&v, &d_one)) v = 1;
    if (num_lt(&v, &dm1)) v = -1;
    if (num_gt(&v, &d_zero)) v = 0;
    t = rv_real(v);
    e = ivar_make(self, a91.vv);
    if (e->type == VT_REAL) e->r = v; else rm_set(e, &t);
    /* 5 - 7: the builtins' writes and reads, in the VM's order */
    inst_set_hspeed(self, self->hspeed + h);
    inst_set_vspeed(self, self->vspeed + v);
    if (num_gt(inst_speed(self), &d22)) inst_set_speed(self, 22);
    self->image_angle = *inst_direction(self);
    /* 8 */
    huer = ivar(self, a91.huer);
    huer->r = huer->r + d20;
    {
        double c = nat_hsv(a91.hsv, huer->r, d60, d255);
        self->image_blend = dbl_trunc(&c);
        tr->image_blend = self->image_blend;
    }
    return 1;
}
static int native_ultimabullet_endstep(Instance *self) {
    static const double d680 = 680, d640 = 640, dm40 = -40;
    RValue *side, *xp;
    const RValue *x12;
    Instance *tr;
    if (!a91.init) a91_init();
    if (!a91.ok || !real_var(self, a91.side, &side) || !(tr = star_trail(self))) return 0;
    if (!(xp = ivar(tr, a91.xprev)) || xp->type != VT_ARR || !(x12 = arr_get(xp->a, 0, 12)) || x12->type != VT_REAL) return 0;
    if (num_eq(&side->r, &d_zero) && !num_lt(&self->x, &d680) && !num_lt(&x12->r, &d640)) { inst_destroy(self, 1); return 1; }
    if (num_eq(&side->r, &d_one) && num_lt(&self->x, &dm40) && num_lt(&x12->r, &d_zero)) { inst_destroy(self, 1); return 1; }
    tr->x = self->x;
    tr->y = self->y;
    return 1;
}
static int native_ultimabullet_draw(Instance *self) {
    double dir;
    if ((unsigned)self->sprite_index >= (unsigned)G.nspr) return 0;
    dir = *inst_direction(self);                       /* (read as the VM reads it, drawn or not) */
    if (!g_null_render)
        draw_sprite_ext(self->sprite_index, bi_sub(self, self->image_index), self->x, self->y, self->image_xscale,
                        self->image_yscale, dir, (uint32_t)self->image_blend & 0xFFFFFF, self->image_alpha);
    return 1;
}

/* ------------------------------------------------------------ spec 090: obj_roundedge, Draw (the walls of Asriel's first fight)
 * Every variable written as the VM writes it, the 80 strips' arguments made in C as the VM makes them and drawn as the
 * builtin draws them (gfx.c's wall code puts them together).  Not made, as they draw nothing: a strip of width 0 (i = 0),
 * a strip wholly beyond the target's side (from i = 17 on at the battles' view), and with Scenery: Reduced every strip of
 * a frame whose walls are the kept ones put back (gfx_walls_kept).  The frame where ftimer becomes 671 (obj_asriel_body,
 * global.turntimer, the text) is left to the VM, as the spec allows. */
enum { RE_EDGE, RE_PART, RE_W0, RE_H0, RE_COL, RE_IMAGE, RE_ROTSPEED, RE_FTIMER, RE_FALPHA, RE_N };
enum { RN_WP, RN_HP, RN_LSIDE, RN_RSIDE, RN_SIDE, RN_CURX, RN_SIZE, RN_COLOR, RN_I, RN_N };
static struct { int init, ok, k[RE_N], n[RN_N], fill; BuiltinFn hsv; } red;
int gfx_walls_kept(int spr);                                                           /* gfx.c */
extern int g_lcell_on;
/* a variable the event writes (made already) = d */
static inline void re_set(Instance *self, int key, double d) {
    RValue *e = ivar(self, key);
    if (e->type == VT_REAL) e->r = d;
    else { RValue t = rv_real(d); rm_set(e, &t); }
}
/* a strip that lands wholly off the target: its near edge more than two pixels beyond the target's side (x scale xs:
 * the part is drawn right of X when positive, left when negative) */
static inline int re_off(double X, double xs) {
    double c;
    if (!(g_xs > 0) || g_lcell_on) return 0;
    c = X * g_xs + g_xo;
    return xs > 0 ? c > T.w + 2 : xs < 0 ? c < -2 : 0;
}
/* the key of an instance variable whose name the game also gives a global (hp: two slots): the name's one slot whose
 * global holds no value (asked when the game runs); -1 if that is not one slot */
static int inst_key_of(const char *name) {
    const int *v = vname_slots(name);
    int k, s, found = -1;
    for (k = 0; k < 3 && (s = v ? v[k] : game_var_slot_n(name, k)) >= 0; k++) {
        if (g_globals[s].type != VT_UNDEF) continue;
        if (found >= 0) return -1;
        found = s;
    }
    return found < 0 ? -1 : VAR_KEY(found);
}
static void re_fill(Instance *self) {
    RValue a[4], r = rv_real(0);
    a[0] = rv_real(-10); a[1] = rv_real(-10); a[2] = rv_real(999); a[3] = rv_real(999);
    vm_run(red.fill, self, g_other, 4, a, &r);
    rv_release(&r);
}
/* (round 15) step 7's loop in integers where its values are whole numbers - part, wp, x and room_width / 2 whole (the
 * fight's 40, 20, x and 320): wp * i, the sums and the half are then whole numbers or halves, each the double the VM
 * makes (spec 090), made from the integers (int_dbl; a half by the exponent); re_off from them where the view's scale is
 * 1 or 0.5 and its offset whole (c = X g_xs + g_xo exact).  Without a 387 the doubles were ~20 soft-float operations a
 * round, 40 rounds a frame.  1: the strips drawn and *pi the loop's end value (part); 0: the double loop decides */
static int re_int(int spr, double sub, double part, double wp, double x, double rw2, int kept, uint32_t c, double ia,
                  double *pi) {
#if UT_FIXED_PATHS
    static const double d999 = 999;
    int ip, iw, ix, ir, gx = 0, k = 0, ng, n;
    if (!dbl_get_int(&part, &ip) || ip < 0 || ip >= 4096 || !dbl_get_int(&wp, &iw) || iw <= 0 || iw >= 4096 ||
        iw * ip >= (1 << 19) || !dbl_get_int(&x, &ix) || ix <= -(1 << 19) || ix >= (1 << 19) || !dbl_get_int(&rw2, &ir) ||
        ir <= -(1 << 19) || ir >= (1 << 19))
        return 0;
    if (!g_lcell_on && (!dpow2(g_xs, &k, &ng) || ng || (k != 0 && k != -1) || !dbl_get_int(&g_xo, &gx) || gx <= -(1 << 19) ||
                        gx >= (1 << 19)))
        return 0;
    if (!kept && !g_null_render)
        for (n = 1; n < ip; n++) {                   /* (i = 0: wp * i is 0, not above 0 - nothing) */
            const int wi = iw * n, L = wi + ix, XR = (ir + wi) - 6, XL = (ir - wi) + 6;
            /* re_off: X g_xs + g_xo beyond the target's side (none while lcell is on) */
            const int offr = !g_lcell_on && (k == 0 ? XR + gx > T.w + 2 : XR + 2 * gx > 2 * (T.w + 2));
            const int offl = !g_lcell_on && (k == 0 ? XL + gx < -2 : XL + 2 * gx < -4);
            double dl, dw, dy, di;
            if (offr && offl) continue;
            dl = int_dbl(L);
            dw = int_dbl(wi);
            di = int_dbl(n);
            dy = int_dbl(-wi);                           /* 0 - wi / 2: -wi halved (wi >= 1: the exponent less one) */
            ((DBits *)&dy)->w[1] -= 0x00100000u;
            if (!offr) draw_sprite_general(spr, sub, dl, 0, dw, d999, int_dbl(XR), dy, dl, 0, di, di, 0, c, ia);
            if (!offl) draw_sprite_general(spr, sub, dl, 0, dw, d999, int_dbl(XL), dy, dl, 0, int_dbl(-n), di, 0, c, ia);
        }
    *pi = int_dbl(ip);                                   /* (the loop ends at part: 0 when it is 0) */
    return 1;
#else
    (void)spr; (void)sub; (void)part; (void)wp; (void)x; (void)rw2; (void)kept; (void)c; (void)ia; (void)pi;
    return 0;
#endif
}
static int native_roundedge_draw(Instance *self) {
    static const char *const nm[RE_N] = {"edge", "part", "w0", "h0", "col", "image", "rotspeed", "ftimer", "falpha"};
    static const char *const nn[RN_N] = {"wp", "hp", "lside", "rside", "side", "curx", "size", "color", "i"};
    static const double d01 = 0.1, d2 = 2, d6 = 6, d233 = 233, d200 = 200, d254 = 254, d800 = 800, d630 = 630,
                        d671 = 671, d685 = 685, d670 = 670, d0025 = 0.025, d999 = 999, d05 = 0.5;
    RValue *v[RE_N];
    double part, wp, col, cval, x, ia, sub, rw2, i, ft, fa;
    int k, spr, kept;
    uint32_t c;
    if (!red.init) {
        red.init = 1;
        red.ok = 1;
        for (k = 0; k < RE_N; k++) if ((red.k[k] = key_of(nm[k])) < 0) red.ok = 0;
        for (k = 0; k < RN_N; k++) if ((red.n[k] = k == RN_HP ? inst_key_of(nn[k]) : key_of(nn[k])) < 0) red.ok = 0;
        red.fill = script_is("ossafe_fill_rectangle", 0x35C38ABBu) ? script_code("ossafe_fill_rectangle") : -1;
        red.hsv = builtin_lookup("make_color_hsv");
        if (red.fill < 0 || !red.hsv) red.ok = 0;
    }
    if (!red.ok) return 0;
    for (k = 0; k < RE_N; k++) if (!real_var(self, red.k[k], &v[k])) return 0;
    if (num_eq(&v[RE_FTIMER]->r, &d670)) return 0;                    /* (the turn's frame: the VM's) */
    /* the variables the event makes, in its order (the entries may move: the pointers after) */
    for (k = 0; k < RN_N; k++) ivar_make(self, red.n[k]);
    for (k = 0; k < RE_N; k++) v[k] = ivar(self, red.k[k]);
    /* 1 - 5 */
    if (num_is0(&v[RE_EDGE]->r)) v[RE_EDGE]->r = d01;
    if (num_is0(&v[RE_PART]->r)) v[RE_PART]->r = 1;
    part = v[RE_PART]->r;
    wp = v[RE_W0]->r / part;
    re_set(self, red.n[RN_WP], wp);
    re_set(self, red.n[RN_HP], v[RE_H0]->r / part);
    re_set(self, red.n[RN_LSIDE], R.view[0].x);
    re_set(self, red.n[RN_RSIDE], R.view[0].x + R.view[0].w);
    re_set(self, red.n[RN_SIDE], 0);
    re_set(self, red.n[RN_CURX], 0);
    re_set(self, red.n[RN_SIZE], 1);
    /* 6 */
    col = v[RE_COL]->r = v[RE_COL]->r + 1;
    cval = nat_hsv(red.hsv, col, d233, d200);
    re_set(self, red.n[RN_COLOR], cval);
    if (num_gt(&v[RE_COL]->r, &d254)) v[RE_COL]->r = 0;
    /* 7: the strips, right then left for each i (the arguments as the VM makes them: (wp * i) + x, ...) */
    {
        double img = v[RE_IMAGE]->r;
        spr = dbl_trunc(&img);
    }
    sub = bi_sub(self, self->image_index);
    ia = self->image_alpha;
    c = nat_ucol(cval);
    rw2 = tx_dbl(R.w) / d2;
    x = self->x;
    kept = gfx_walls_kept(spr);                      /* (asked on every frame, drawn or not, as the first strip asks) */
    if (!re_int(spr, sub, part, wp, x, rw2, kept, c, ia, &i))
        for (i = 0; num_lt(&i, &part); i = i + 1) {
            const double wi = wp * i, L = wi + x, Y = 0 - wi / d2, XR = (rw2 + wi) - d6, XL = (rw2 - wi) + d6;
            if (kept || g_null_render || !(wi > 0)) continue;
            if (!re_off(XR, i)) draw_sprite_general(spr, sub, L, 0, wi, d999, XR, Y, L, 0, i, i, 0, c, ia);
            if (!re_off(XL, -i)) draw_sprite_general(spr, sub, L, 0, wi, d999, XL, Y, L, 0, -i, i, 0, c, ia);
        }
    re_set(self, red.n[RN_I], i);
    /* 8, 9 */
    x = x + v[RE_ROTSPEED]->r;
    if (num_gt(&x, &d800)) x = x - d800;
    if (num_lt(&x, &d_zero)) x = x + d800;
    self->x = x;
    ft = v[RE_FTIMER]->r = v[RE_FTIMER]->r + 1;
    /* 10, 11 (12: ftimer 671 - left to the VM above) */
    if (num_gt(&ft, &d630) && num_lt(&ft, &d671)) {
        fa = v[RE_FALPHA]->r = v[RE_FALPHA]->r + d0025;
        g_draw_alpha = fa;
        g_draw_color = 0xFFFFFF;
        re_fill(self);
    }
    v[RE_FALPHA] = ivar(self, red.k[RE_FALPHA]);      /* (the script may have made variables: the entries may move) */
    v[RE_FTIMER] = ivar(self, red.k[RE_FTIMER]);
    ft = v[RE_FTIMER]->r;
    if (!num_lt(&ft, &d671) && num_lt(&ft, &d685)) {
        self->image_alpha = d05;
        fa = v[RE_FALPHA]->r = v[RE_FALPHA]->r - d01;
        g_draw_alpha = fa;
        g_draw_color = 0xFFFFFF;
        re_fill(self);
    }
    /* 13 */
    g_draw_alpha = 1;
    return 1;
}

/* ------------------------------------------------------------ spec 092: obj_afinal_body, Draw (Asriel's final form)
 * The top half's black, the two walls (gfx.c's wall code), the wings and stem, the four shake numbers, the face, the
 * arms, the star attack's and the beam's arm swings and the beam's charging circles, as the VM does them.  Left to the
 * VM's event, before anything is changed (one frame each, or the darkening at the end): ucon 1, 4 and 6 (the sound,
 * obj_ultimagen and obj_ultimatarget made, the generator destroyed), bcon 1 and 6 (the alarm, obj_lastbeam made),
 * darker 1 (obj_hpname's depth), and a frame where a variable the event reads is missing or not a real. */
enum { AF_ANIM, AF_SINER, AF_SIDE, AF_ARSHAKE, AF_BODYFADER, AF_CRY, AF_ARMROT, AF_UCON, AF_BCON, AF_DARKER, AF_N };
enum { AN_YOFF, AN_YOFF2, AN_THISCOLOR, AN_RX, AN_RY, AN_ARF, AN_RAL, AN_RADI, AN_RSINER, AN_RBREAK, AN_RADIS, AN_ARMX,
       AN_ARMY, AN_N };
static struct { int init, ok, k[AF_N], n[AN_N], fill, g_face, g_debug, g_mnfight; BuiltinFn hsv, ldx, ldy; } afb;
static inline double af_get(Instance *self, int key) { return ivar(self, key)->r; }
/* a variable the event writes = d (made where missing, in the event's order: the entries may move) */
static inline void af_set(Instance *self, int key, double d) {
    RValue *e = ivar_make(self, key);
    if (e->type == VT_REAL) e->r = d;
    else { RValue t = rv_real(d); rm_set(e, &t); }
}
static void af_fill(Instance *self, double x1, double y1, double x2, double y2) {
    RValue a[4], r = rv_real(0);
    a[0] = rv_real(x1); a[1] = rv_real(y1); a[2] = rv_real(x2); a[3] = rv_real(y2);
    vm_run(afb.fill, self, g_other, 4, a, &r);
    rv_release(&r);
}
static double af_bi2(BuiltinFn fn, double a0, double a1) {
    RValue a[2], r = rv_real(0);
    a[0] = rv_real(a0); a[1] = rv_real(a1);
    fn(&r, 2, a);
    if (r.type != VT_REAL) { rv_release(&r); return 0; }
    return r.r;
}
static inline void af_spr(Instance *self, int spr, double sub, double x, double y, double xs, double ys, double rot, uint32_t col,
                          double alpha) {
    if (!g_null_render) draw_sprite_ext(spr, bi_sub(self, sub), x, y, xs, ys, rot, col, alpha);
}
static inline void af_glob(int slot, double d) { RValue t = rv_real(d); rv_assign(&g_globals[slot], &t); }
static int native_afinal_body_draw(Instance *self) {
    static const char *const nm[AF_N] = {"anim", "siner", "side", "ar_shake", "bodyfader", "cry", "armrot", "ucon", "bcon",
                                         "darker"};
    static const char *const nn[AN_N] = {"yoff", "yoff2", "thiscolor", "rx", "ry", "arf", "r_al", "radi", "r_siner", "r_break",
                                         "radi_s", "armx", "army"};
    static const double d1 = 1, d2 = 2, d4 = 4, d5 = 5, d6 = 6, d7 = 7, d8 = 8, d16 = 16, d60 = 60, d200 = 200, d800 = 800,
                        d41 = 4.1, d51 = 5.1, d15 = 1.5, d07 = 0.7, d02 = 0.2, d01 = 0.1, d150 = 150, d90 = 90, d40 = 40,
                        d3 = 3;
    RValue *v[AF_N];
    double x, y, F, yoff, yoff2, tc, rx, ry, ia, bf, cry, ucon, bcon, sd;
    uint32_t tcol, blend;
    int k;
    if (!afb.init) {
        afb.init = 1;
        afb.ok = 1;
        for (k = 0; k < AF_N; k++) if ((afb.k[k] = key_of(nm[k])) < 0) afb.ok = 0;
        for (k = 0; k < AN_N; k++) if ((afb.n[k] = key_of(nn[k])) < 0) afb.ok = 0;
        afb.fill = script_is("ossafe_fill_rectangle", 0x35C38ABBu) ? script_code("ossafe_fill_rectangle") : -1;
        afb.hsv = builtin_lookup("make_color_hsv"); afb.ldx = builtin_lookup("lengthdir_x"); afb.ldy = builtin_lookup("lengthdir_y");
        afb.g_face = global_slot("faceemotion"); afb.g_debug = global_slot("debug"); afb.g_mnfight = global_slot("mnfight");
        if (afb.fill < 0 || !script_is("caster_play", 0x8AA5D83Bu) || !afb.hsv || !afb.ldx || !afb.ldy || afb.g_face < 0 ||
            afb.g_debug < 0 || afb.g_mnfight < 0)
            afb.ok = 0;
    }
    if (!afb.ok) return 0;
    for (k = 0; k < AF_N; k++) if (!real_var(self, afb.k[k], &v[k])) return 0;
    if (g_globals[afb.g_face].type != VT_REAL || g_globals[afb.g_debug].type == VT_UNDEF) return 0;
    ucon = v[AF_UCON]->r; bcon = v[AF_BCON]->r;
    if (num_eq(&ucon, &d_one) || num_eq(&ucon, &d4) || num_eq(&ucon, &d6) || num_eq(&bcon, &d_one) || num_eq(&bcon, &d6) ||
        num_eq(&v[AF_DARKER]->r, &d_one))
        return 0;
    {
        /* what the handled branches read: arf (ucon 2, bcon 2), the circles' variables (0 < bcon < 7) */
        RValue *e;
        if ((num_eq(&ucon, &d2) || num_eq(&bcon, &d2)) && !real_var(self, afb.n[AN_ARF], &e)) return 0;
        if (num_gt(&bcon, &d_zero) && num_lt(&bcon, &d7) &&
            (!real_var(self, afb.n[AN_RAL], &e) || !real_var(self, afb.n[AN_RADI], &e) ||
             !real_var(self, afb.n[AN_RSINER], &e) || !real_var(self, afb.n[AN_RBREAK], &e)))
            return 0;
    }
    x = self->x; y = self->y;
    /* 1 */
    v[AF_ANIM]->r = v[AF_ANIM]->r + 1;
    v[AF_SINER]->r = v[AF_SINER]->r + 1;
    sd = v[AF_SIDE]->r = v[AF_SIDE]->r + d2;
    if (num_gt(&sd, &d800)) sd = v[AF_SIDE]->r = sd - d800;
    /* 2 */
    yoff = gm_trig(0, v[AF_SINER]->r / d4);
    af_set(self, afb.n[AN_YOFF], yoff);
    yoff2 = gm_trig(0, af_get(self, afb.k[AF_SINER]) / d16);
    af_set(self, afb.n[AN_YOFF2], yoff2);
    /* 3 */
    g_draw_color = 0;
    af_fill(self, -10, 240, 999, -10);
    /* 4 */
    tc = nat_hsv(afb.hsv, af_get(self, afb.k[AF_SINER]) * d6, d200, d200);
    af_set(self, afb.n[AN_THISCOLOR], tc);
    tcol = nat_ucol(tc);
    g_draw_color = tcol;
    /* 5 - 7: the walls (as the builtin draws a sprite part: its origin the part's corner) */
    sd = af_get(self, afb.k[AF_SIDE]);
    for (k = 0; k < 3; k++) {
        const double L = k == 0 ? sd : k == 1 ? sd + d60 : sd + 120;
        draw_sprite_general(2470, 0, L, 0, 276, 216, 640, 0, L, 0, -1, 1, 0, tcol, 0.5);
    }
    g_draw_color = tcol;
    for (k = 0; k < 3; k++) {
        const double L = k == 0 ? sd : k == 1 ? sd + d60 : sd + 120;
        draw_sprite_general(2470, 0, L, 0, 276, 216, 0, 0, L, 0, 1, 1, 0, tcol, 0.5);
    }
    /* 8 */
    blend = (uint32_t)self->image_blend & 0xFFFFFF;
    ia = self->image_alpha;
    {
        const double an = af_get(self, afb.k[AF_ANIM]) / d6;
        F = floor(an);
    }
    af_spr(self, 2449, F, x + 42, (y - 52) + yoff2 * d4, 2, 2, 0, blend, ia);
    af_spr(self, 2449, F, x - 44, (y - 52) + yoff2 * d4, -2, 2, 0, blend, ia);
    af_spr(self, 2444, F, x - 110, y - 52, 2, 2, 0, blend, ia);
    af_spr(self, 2444, F, x + 108, y - 52, -2, 2, 0, blend, ia);
    af_spr(self, 2448, F, x - 2, y + 146, 2, 2, 0, blend, ia);
    af_spr(self, 2446, F, x - 2, y + 68, 2, 2, 0, blend, ia);
    /* 9: four random numbers, every frame */
    {
        const double as = af_get(self, afb.k[AF_ARSHAKE]);
        const double r1 = gm_random(as), r2 = gm_random(as);
        double r3, r4;
        af_set(self, afb.n[AN_RX], r1 - r2);
        r3 = gm_random(as); r4 = gm_random(as);
        af_set(self, afb.n[AN_RY], r3 - r4);
        ry = (r3 - r4) * d15;
        af_set(self, afb.n[AN_RY], ry);
        rx = (r1 - r2) * d07;
        af_set(self, afb.n[AN_RX], rx);
    }
    /* 10: the black at alpha bodyfader (an alpha of 0 changes no pixel: not drawn) */
    bf = af_get(self, afb.k[AF_BODYFADER]);
    g_draw_alpha = bf;
    g_draw_color = 0;
    if (dbits(bf) << 1) af_fill(self, -10, -10, 999, 999);
    g_draw_alpha = 1;
    /* 11 */
    cry = af_get(self, afb.k[AF_CRY]);
    if (num_is0(&cry)) af_spr(self, 2450, g_globals[afb.g_face].r, x, y, 2, 2, 0, blend, ia);
    if (num_eq(&cry, &d_one)) {
        const double s8 = af_get(self, afb.k[AF_SINER]) / d8;
        af_spr(self, 2451, floor(s8), x + rx / d3, y + ry / d3, 2, 2, 0, blend, ia);
    }
    if (num_eq(&cry, &d2)) {
        const double s2 = af_get(self, afb.k[AF_SINER]) / d2;
        af_spr(self, 2452, floor(s2), x + rx / d3, y + ry / d3, 2, 2, 0, blend, ia);
    }
    /* 12 */
    {
        const double ar = af_get(self, afb.k[AF_ARMROT]), ea = ia - bf;
        af_spr(self, 2454, F, (x - 58) + rx, ((y + 56) + yoff * d2) + ry, 2, 2, ar, blend, ea);
        af_spr(self, 2454, F, (x + 56) + rx, ((y + 56) + yoff * d2) + ry, -2, 2, -ar, blend, ea);
        af_spr(self, 2455, F, x - 84, y + 32, 2, 2, 0, blend, ea);
        af_spr(self, 2455, F, x + 82, y + 32, -2, 2, 0, blend, ea);
    }
    /* 13 (ucon 1, 4, 6: the VM's frames) */
    ucon = af_get(self, afb.k[AF_UCON]);
    if (num_gt(&ucon, &d_zero) && num_eq(&ucon, &d2)) {
        const double arf = af_get(self, afb.n[AN_ARF]);
        af_set(self, afb.k[AF_ARMROT], af_get(self, afb.k[AF_ARMROT]) + arf);
        af_set(self, afb.n[AN_ARF], arf - d2);
        if (!num_gt(&ivar(self, afb.n[AN_ARF])->r, &d_zero)) {
            af_set(self, afb.k[AF_UCON], 3);
            { RValue t = rv_real(5); bvar_set(self, BV_alarm, 10, &t); }
        }
    }
    /* 14: nothing (as the byte code stands) */
    /* 15 (bcon 1, 6: the VM's frames) */
    bcon = af_get(self, afb.k[AF_BCON]);
    if (num_gt(&bcon, &d_zero)) {
        if (num_eq(&bcon, &d2)) {
            const double arf = af_get(self, afb.n[AN_ARF]);
            af_set(self, afb.k[AF_ARMROT], af_get(self, afb.k[AF_ARMROT]) - arf);
            af_set(self, afb.n[AN_ARF], arf - d5);
            if (!num_gt(&ivar(self, afb.n[AN_ARF])->r, &d_zero)) {
                af_set(self, afb.k[AF_BCON], 3);
                { RValue t = rv_real(35); bvar_set(self, BV_alarm, 11, &t); }
            }
        }
        bcon = af_get(self, afb.k[AF_BCON]);
        if (num_eq(&bcon, &d4)) {
            af_set(self, afb.k[AF_BCON], d41);
            { RValue t = rv_real(2); bvar_set(self, BV_alarm, 11, &t); }
        }
        bcon = af_get(self, afb.k[AF_BCON]);
        if (num_eq(&bcon, &d41)) af_set(self, afb.k[AF_ARMROT], af_get(self, afb.k[AF_ARMROT]) - d5);
        if (num_eq(&bcon, &d51)) {
            af_set(self, afb.k[AF_BCON], 5);
            { RValue t = rv_real(5); bvar_set(self, BV_alarm, 11, &t); }
        }
        bcon = af_get(self, afb.k[AF_BCON]);
        if (num_eq(&bcon, &d5)) {
            af_set(self, afb.k[AF_ARSHAKE], 0);
            af_set(self, afb.k[AF_ARMROT], af_get(self, afb.k[AF_ARMROT]) + 26);
        }
        if (num_lt(&bcon, &d7) && num_gt(&ivar(self, afb.n[AN_RAL])->r, &d_zero)) {
            double radi, rs, armx, army, ral, R, S;
            /* a */
            af_set(self, afb.k[AF_ARSHAKE], af_get(self, afb.k[AF_ARSHAKE]) + d02);
            radi = af_get(self, afb.n[AN_RADI]);
            if (num_lt(&radi, &d60)) af_set(self, afb.n[AN_RADI], radi + d15);
            /* b */
            af_set(self, afb.n[AN_RSINER], af_get(self, afb.n[AN_RSINER]) + 1);
            rs = gm_trig(0, af_get(self, afb.n[AN_RSINER]) / d2) * (af_get(self, afb.n[AN_RADI]) / d8);
            af_set(self, afb.n[AN_RADIS], rs);
            /* c */
            armx = af_bi2(afb.ldx, d150, -af_get(self, afb.k[AF_ARMROT]) - d90);
            af_set(self, afb.n[AN_ARMX], armx);
            army = af_bi2(afb.ldy, d150, -af_get(self, afb.k[AF_ARMROT]) - d90);
            af_set(self, afb.n[AN_ARMY], army);
            /* d */
            if (num_eq(&ivar(self, afb.n[AN_RBREAK])->r, &d_one)) {
                af_set(self, afb.n[AN_RADI], af_get(self, afb.n[AN_RADI]) - d6);
                af_set(self, afb.n[AN_RAL], af_get(self, afb.n[AN_RAL]) - d01);
                if (!num_gt(&ivar(self, afb.n[AN_RAL])->r, &d_zero)) af_set(self, afb.n[AN_RAL], 0);
            }
            /* e */
            ral = af_get(self, afb.n[AN_RAL]);
            g_draw_alpha = ral;
            g_draw_color = 0xFFFFFF;
            R = af_get(self, afb.n[AN_RADI]) + rs;
            S = d2 * (R / d40);
            if (!g_null_render) {
                prim_circle((x + 56) + armx, (y + 56) + army, R, g_draw_color, g_draw_alpha, 1);
                prim_circle((x + 56) + armx, (y + 56) + army, R - d1, g_draw_color, g_draw_alpha, 1);
            }
            af_spr(self, 2502, 0, (x + 56) + armx, (y + 56) + army, S, S, 0, 0xFFFFFF, ral);
            if (!g_null_render) {
                prim_circle((x - 58) - armx, (y + 56) + army, R, g_draw_color, g_draw_alpha, 1);
                prim_circle((x - 58) - armx, (y + 56) + army, R - d1, g_draw_color, g_draw_alpha, 1);
            }
            af_spr(self, 2502, 0, (x - 58) - armx, (y + 56) + army, S, S, 0, 0xFFFFFF, ral);
            g_draw_alpha = 1;
        }
        bcon = af_get(self, afb.k[AF_BCON]);
        if (num_eq(&bcon, &d8)) {
            double as, ar;
            af_set(self, afb.k[AF_CRY], 0);
            af_glob(afb.g_face, 5);
            as = af_get(self, afb.k[AF_ARSHAKE]);
            if (num_gt(&as, &d_zero)) af_set(self, afb.k[AF_ARSHAKE], as - 1);
            ar = af_get(self, afb.k[AF_ARMROT]);
            if (num_gt(&ar, &d_zero)) af_set(self, afb.k[AF_ARMROT], ar - d2);
            else af_set(self, afb.k[AF_ARMROT], 0);
            if (!num_gt(&ivar(self, afb.k[AF_ARSHAKE])->r, &d_zero)) {
                af_set(self, afb.k[AF_ARSHAKE], 0);
                af_set(self, afb.k[AF_BCON], 0);
                af_glob(afb.g_mnfight, 3);
            }
        }
    }
    /* 16: global.debug read and compared, nothing follows; 17: darker 1 is the VM's frame */
    return 1;
}

/* ------------------------------------------------------------ specs 094, 095, 096: three bodies of everyday battles
 * obj_barabody (the Royal Guards), obj_mettatonb_body (Mettaton's box form) and obj_pyropebody (Pyrope): their Draw
 * events as the VM does them - the sines, the variable writes, the random numbers and the draws in their order. */
/* a sprite index held in a real, as the drawing builtins take it; -1 if it is not a sprite */
static inline int body_spr(double v) {
    const int k = dbl_trunc(&v);
    return k >= 0 && k < G.nspr ? k : -1;
}
/* x of the first instance of what a variable holds (an object index or an instance id), as the VM reads parent.x */
static Instance *body_parent(const RValue *p) {
    int t;
    if (!dbl_get_int(&p->r, &t)) return NULL;
    return inst_resolve_first(t);
}
enum { BB_SINER, BB_ARM1, BB_ARM2, BB_HAND, BB_PANTSY, BB_SHOESY, BB_ARMORY, BB_HEADY, BB_HAND1, BB_HAND2, BB_BODY, BB_HEAD,
       BB_PAUSE, BB_SHAKER, BB_PARENT, BB_N };
static struct { int init, ok, k[BB_N]; } bbd;
static int native_barabody_draw(Instance *self) {
    static const char *const nm[BB_N] = {"siner", "arm1", "arm2", "hand", "pantsy", "shoesy", "armory", "heady", "hand1pic",
                                         "hand2pic", "bodypic", "headpic", "pause", "shaker", "parent"};
    static const double d2 = 2, d3 = 3, d4 = 4, d16 = 16, d30 = 30, d005 = 0.05, d01 = 0.1, d05 = 0.5, d28 = 28;
    RValue *v[BB_N];
    Instance *par = NULL;
    double x, S, C;
    int k, h1, h2, bp, hp;
    if (!bbd.init) {
        bbd.init = 1;
        bbd.ok = G.nspr > 389;
        for (k = 0; k < BB_N; k++) if ((bbd.k[k] = key_of(nm[k])) < 0) bbd.ok = 0;
    }
    if (!bbd.ok) return 0;
    for (k = 0; k < BB_N; k++) if (k != BB_PARENT && !real_var(self, bbd.k[k], &v[k])) return 0;
    if ((h1 = body_spr(v[BB_HAND1]->r)) < 0 || (h2 = body_spr(v[BB_HAND2]->r)) < 0 || (bp = body_spr(v[BB_BODY]->r)) < 0 ||
        (hp = body_spr(v[BB_HEAD]->r)) < 0)
        return 0;
    if (num_is1(&v[BB_PAUSE]->r) && (!real_var(self, bbd.k[BB_PARENT], &v[BB_PARENT]) || !(par = body_parent(v[BB_PARENT]))))
        return 0;
    x = self->x;
    S = gm_trig(0, v[BB_SINER]->r / d4);
    C = gm_trig(1, v[BB_SINER]->r / d4);
    if (!g_null_render) {
        /* 1 - 10 */
        draw_sprite_ext(376, 0, x + 110, v[BB_ARM1]->r + S * d3, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(376, 0, x + 120, v[BB_ARM2]->r + C * d2, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(h2, 0, x + 140, (v[BB_HAND]->r + C * d4) + d16, 2, 2, S * d4 - d30, 0xFFFFFF, 1);
        draw_sprite_ext(376, 0, x - 10, v[BB_ARM1]->r + S * d3, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(376, 0, x - 20, v[BB_ARM2]->r + C * d2, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(h1, 0, x - 10, (v[BB_HAND]->r + C * d4) + d16, 2, 2, S * d4, 0xFFFFFF, 1);
        draw_sprite_ext(389, 0, x + 64, v[BB_PANTSY]->r + S * 1, d2 + S * d005, d2 - S * d005, 0, 0xFFFFFF, 1);
        draw_sprite_ext(382, 0, x + 64, v[BB_SHOESY]->r, d2 + S * d01, d2 - S * d005, 0, 0xFFFFFF, 1);
        draw_sprite_ext(bp, 0, x, v[BB_ARMORY]->r + S * d2, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(hp, 0, x, v[BB_HEADY]->r + S * d4, 2, 2, 0, 0xFFFFFF, 1);
    }
    /* 11 - 13 */
    if (num_is0(&v[BB_PAUSE]->r)) v[BB_SINER]->r = v[BB_SINER]->r + 1;
    if (num_is1(&v[BB_PAUSE]->r)) self->x = par->x + d28;
    if (num_gt(&v[BB_SHAKER]->r, &d_zero) && num_is0(&v[BB_PAUSE]->r)) {
        v[BB_SINER]->r = v[BB_SINER]->r + d05;
        self->x = self->x + gm_trig(0, v[BB_SINER]->r / d2);
    }
    return 1;
}
enum { MB2_HSPEED, MB2_SINER, MB2_SHAKER, MB2_ARMS, MB2_SINERON, MB2_N };
static struct { int init, ok, siner, shaker, arms, sineron, sinvalue; } mbb;
static int native_mettatonb_body_draw(Instance *self) {
    static const double d2 = 2, d3 = 3, d4 = 4, d5 = 5, d6 = 6;
    RValue *sn, *sh, *ar, *so, *sv;
    double sinv, r1, r2;
    int arms;
    if (!mbb.init) {
        mbb.init = 1;
        mbb.siner = key_of("siner"); mbb.shaker = key_of("shaker"); mbb.arms = key_of("arms"); mbb.sineron = key_of("sineron");
        mbb.sinvalue = key_of("sinvalue");
        mbb.ok = mbb.siner >= 0 && mbb.shaker >= 0 && mbb.arms >= 0 && mbb.sineron >= 0 && mbb.sinvalue >= 0;
    }
    if (!mbb.ok || !real_var(self, mbb.siner, &sn) || !real_var(self, mbb.shaker, &sh) || !real_var(self, mbb.arms, &ar) ||
        !real_var(self, mbb.sineron, &so))
        return 0;
    if ((arms = body_spr(ar->r)) < 0 || (unsigned)self->sprite_index >= (unsigned)G.nspr) return 0;
    /* 1 (the variable made where missing: the entries may move) */
    sv = ivar_make(self, mbb.sinvalue);
    { RValue t = rv_real(0); if (sv->type == VT_REAL) sv->r = 0; else rm_set(sv, &t); }
    sn = ivar(self, mbb.siner); sh = ivar(self, mbb.shaker); so = ivar(self, mbb.sineron);
    sinv = 0;
    /* 2 */
    if (num_is0(&self->hspeed)) {
        sinv = sv->r = sv->r + gm_trig(0, sn->r / d3) * d2;
        self->image_angle = self->image_angle + sinv;
    }
    /* 3: two random numbers, the first for y */
    r1 = gm_random(sh->r * d2);
    r2 = gm_random(sh->r * d2);
    if (!g_null_render)
        draw_sprite_ext(self->sprite_index, bi_sub(self, self->image_index), (self->x + sinv) + (r2 - sh->r), self->y + (r1 - sh->r),
                        self->image_xscale, self->image_yscale, self->image_angle, 0xFFFFFF, 1);
    /* 4 */
    if (!g_null_render)
        draw_sprite_ext(arms, bi_sub(self, sn->r / d6), self->x + sinv, self->y - gm_trig(0, sn->r / d4) * d5, self->image_xscale,
                        self->image_yscale, self->image_angle, 0xFFFFFF, 1);
    /* 5 */
    if (num_is1(&so->r)) sn->r = sn->r + 1;
    return 1;
}
static struct { int init, ok, hurt, siner, rotto, parent, nowy, i; } pyb;
static int native_pyropebody_draw(Instance *self) {
    static const double d6 = 6, d8 = 8, d10 = 10, d12 = 12, d14 = 14, d20 = 20, d28 = 28, d30 = 30, d40 = 40, d120 = 120, dm1 = -1;
    RValue *hu, *sn, *ro, *pv;
    Instance *par = NULL;
    double x, nowy, A, i;
    if (!pyb.init) {
        pyb.init = 1;
        pyb.hurt = key_of("hurt"); pyb.siner = key_of("siner"); pyb.rotto = key_of("rotto"); pyb.parent = key_of("parent");
        pyb.nowy = key_of("nowy"); pyb.i = key_of("i");
        pyb.ok = G.nspr > 419 && pyb.hurt >= 0 && pyb.siner >= 0 && pyb.rotto >= 0 && pyb.parent >= 0 && pyb.nowy >= 0 && pyb.i >= 0;
    }
    if (!pyb.ok || !real_var(self, pyb.hurt, &hu) || !real_var(self, pyb.siner, &sn) || !real_var(self, pyb.rotto, &ro)) return 0;
    if (num_is1(&hu->r) && (!real_var(self, pyb.parent, &pv) || !(par = body_parent(pv)))) return 0;
    /* the variables the event makes, in its order (the entries may move: the pointers after) */
    ivar_make(self, pyb.nowy);
    ivar_make(self, pyb.i);
    hu = ivar(self, pyb.hurt); sn = ivar(self, pyb.siner); ro = ivar(self, pyb.rotto);
    /* 1, 2 */
    if (num_is0(&hu->r)) { ro->r = 0; sn->r = sn->r + 1; }
    if (num_is1(&hu->r)) { ro->r = ro->r + 1; self->x = par->x + d8; sn->r = d28; }
    /* 3 - 5 */
    x = self->x;
    nowy = self->y + d120;
    A = fabs(-gm_trig(0, sn->r / d14) * d20);
    if (!g_null_render) {
        draw_sprite_ext(416, 0, x + 38, nowy - A, 2, 2, fabs(-gm_trig(0, sn->r / d14) * d40), 0xFFFFFF, 1);
        draw_sprite_ext(415, 0, x + 60, nowy - A, 2, 2, -fabs(gm_trig(0, sn->r / d14) * d40), 0xFFFFFF, 1);
    }
    /* 6, 7 */
    nowy = nowy - (d20 + A);
    for (i = 5; !(cmp3_d(&i, &dm1) <= 0); i = i - 1) {
        if (!g_null_render) draw_sprite_ext(419, bi_sub(self, i), x, nowy, 2, 2, 0, 0xFFFFFF, 1);
        nowy = nowy - d12;
        nowy = nowy - fabs(gm_trig(0, (sn->r - i) / d14) * d6);
    }
    re_set(self, pyb.nowy, nowy);
    re_set(self, pyb.i, i);
    /* 8, 9 */
    if (num_is0(&hu->r) && !g_null_render)
        draw_sprite_ext(417, bi_sub(self, sn->r / d10), x + 50, nowy - d30, 2, 2,
                        gm_trig(0, sn->r / d6) * 4 + gm_trig(0, ro->r) * d12, 0xFFFFFF, 1);
    if (num_is1(&hu->r) && !g_null_render)
        draw_sprite_ext(418, bi_sub(self, sn->r / d10), x + 50, nowy - d30, 2, 2, gm_trig(0, ro->r) * d12, 0xFFFFFF, 1);
    return 1;
}

/* ------------------------------------------------------------ spec 097: Vulkin's clouds and body, Tsunderplane's body (group 77)
 * As the VM does them.  Tsunderplane's frames with fall or hurt not 0 (shot down, hit) are the VM's. */
static struct { int init, ok, rot, size, siner; } vkc;
static int native_vulkincloud_draw(Instance *self) {
    static const double d002 = 0.02, d005 = 0.05, d2 = 2, d007 = 0.07, d5 = 5;
    RValue *rot, *size, *siner;
    if (!vkc.init) {
        vkc.init = 1;
        vkc.rot = key_of("rot"); vkc.size = key_of("size"); vkc.siner = key_of("siner");
        vkc.ok = vkc.rot >= 0 && vkc.size >= 0 && vkc.siner >= 0;
    }
    if (!vkc.ok || !real_var(self, vkc.rot, &rot) || !real_var(self, vkc.size, &size) || !real_var(self, vkc.siner, &siner) ||
        (unsigned)self->sprite_index >= (unsigned)G.nspr)
        return 0;
    self->image_alpha = self->image_alpha - d002;                          /* 1 */
    if (num_lt(&self->image_alpha, &d005)) inst_destroy(self, 1);          /* 2 (the event goes on) */
    rot->r = rot->r + d2;                                                  /* 3 */
    size->r = size->r + d007;
    if (!g_null_render)                                                    /* 4 (Scenery: Reduced: unturned) */
        draw_sprite_ext(self->sprite_index, 9, self->x, self->y, size->r, size->r, g_lite ? 0 : rot->r, 0xFFFFFF, self->image_alpha);
    siner->r = siner->r + 1;                                               /* 5 */
    self->x = self->x + gm_trig(0, siner->r / d5) * d2;
    return 1;
}
static struct { int init, ok, siner, pause, face, parent; } vkb;
static int native_vulkinbody_draw(Instance *self) {
    static const double d2 = 2, d6 = 6, d8 = 8, d12 = 12, d15 = 15, d7 = 7, d02 = 0.2, d102 = 102;
    RValue *siner, *pause, *face, *pv;
    Instance *par = NULL;
    double x, y, sn;
    int fc;
    if (!vkb.init) {
        vkb.init = 1;
        vkb.siner = key_of("siner"); vkb.pause = key_of("pause"); vkb.face = key_of("face"); vkb.parent = key_of("parent");
        vkb.ok = G.nspr > 409 && vkb.siner >= 0 && vkb.pause >= 0 && vkb.face >= 0 && vkb.parent >= 0;
    }
    if (!vkb.ok || !real_var(self, vkb.siner, &siner) || !real_var(self, vkb.pause, &pause) || !real_var(self, vkb.face, &face) ||
        (unsigned)self->sprite_index >= (unsigned)G.nspr)
        return 0;
    if (num_is1(&pause->r) && (!real_var(self, vkb.parent, &pv) || !(par = body_parent(pv)))) return 0;
    if (!num_is1(&pause->r) && body_spr(face->r) < 0) return 0;
    /* 1 - 3 */
    siner->r = siner->r + 1;
    if (num_is1(&pause->r)) { siner->r = 0; face->r = 409; self->x = par->x; }
    if (num_eq(&pause->r, &d2)) siner->r = 0;
    fc = body_spr(face->r);
    x = self->x; y = self->y; sn = siner->r;
    if (g_null_render) return 1;
    /* 4 - 8 */
    draw_sprite_ext(406, 0, (x + 2) + gm_trig(1, sn / d6) * d2, (y + d102) + gm_trig(0, sn / d6) * d2, 2, 2, 0, 0xFFFFFF, 1);
    draw_sprite_ext(self->sprite_index, 0, x, y, 2, 2, 0, 0xFFFFFF, 1);
    draw_sprite_ext(407, bi_sub(self, sn / d8), x + 42, y + 10, 2, 2, 0, 0xFFFFFF, 1);
    draw_sprite_ext(fc, bi_sub(self, sn / d15), ((x + 26) + 18) + gm_trig(0, sn / d12) * d7, y + 50,
                    g_lite ? d2 : d2 - fabs(gm_trig(0, sn / d12)) * d02, 2, 0, 0xFFFFFF, 1);    /* (Scenery: Reduced: at 2) */
    draw_sprite_ext(405, 0, (x + 2) + gm_trig(0, sn / d6) * d2, (y + d102) + gm_trig(1, sn / d6) * d2, 2, 2, 0, 0xFFFFFF, 1);
    return 1;
}
enum { TP_SINER, TP_ALPHA, TP_ROT, TP_FALL, TP_HURT, TP_PARENT, TP_GRCHANGE, TP_PREVGR, TP_CURGR, TP_N };
static struct { int init, ok, k[TP_N], xcolor, grgr, graze; BuiltinFn merge; } tpb;
static int native_tsunderplane_body_draw(Instance *self) {
    static const char *const nm[TP_N] = {"siner", "alpha", "rot", "fall", "hurt", "parent", "grchange", "prevgr", "curgr"};
    static const double d7 = 7, d10 = 10, d3 = 3, d4 = 4, d2 = 2, d76 = 76, d90 = 90, d154 = 154, d94 = 94, d07 = 0.7, d01 = 0.1;
    RValue *v[TP_N], *gz = NULL;
    Instance *par;
    int k, have;
    double xc, sn;
    if (!tpb.init) {
        tpb.init = 1;
        tpb.ok = G.nspr > 399;
        for (k = 0; k < TP_N; k++) if ((tpb.k[k] = key_of(nm[k])) < 0) tpb.ok = 0;
        tpb.xcolor = key_of("x_color"); tpb.grgr = key_of("grgr"); tpb.graze = key_of("graze");
        tpb.merge = builtin_lookup("merge_color");
        if (tpb.xcolor < 0 || tpb.grgr < 0 || tpb.graze < 0 || !tpb.merge) tpb.ok = 0;
    }
    if (!tpb.ok) return 0;
    for (k = 0; k < TP_N; k++) if (!real_var(self, tpb.k[k], &v[k])) return 0;
    if (!num_is0(&v[TP_FALL]->r) || !num_is0(&v[TP_HURT]->r) || (unsigned)self->sprite_index >= (unsigned)G.nspr) return 0;
    {
        int t;
        par = dbl_get_int(&v[TP_PARENT]->r, &t) ? inst_resolve_first(t) : NULL;
    }
    have = par != NULL;
    if (have && !real_var(par, tpb.graze, &gz)) return 0;
    /* (x_color made where missing, in the event's order; grgr below) */
    ivar_make(self, tpb.xcolor);
    for (k = 0; k < TP_N; k++) v[k] = ivar(self, tpb.k[k]);
    /* 1 (hurt 0) */
    sn = v[TP_SINER]->r = v[TP_SINER]->r + 1;
    /* 2 (fall 0 < 3) */
    v[TP_GRCHANGE]->r = v[TP_GRCHANGE]->r - 1;
    if (have) {
        v[TP_CURGR]->r = gz->r;
        if (!num_eq(&v[TP_PREVGR]->r, &v[TP_CURGR]->r)) v[TP_GRCHANGE]->r = 7;
        v[TP_PREVGR]->r = v[TP_CURGR]->r;
    }
    xc = 16777215;
    if (num_gt(&v[TP_GRCHANGE]->r, &d_zero)) {
        RValue a[3], r = rv_real(0);
        a[0] = rv_real(16777215); a[1] = rv_real(255); a[2] = rv_real(v[TP_GRCHANGE]->r / d10);
        tpb.merge(&r, 3, a);
        xc = r.type == VT_REAL ? r.r : 0;
    }
    re_set(self, tpb.xcolor, xc);
    if (!g_null_render) {
        draw_sprite_ext(self->sprite_index, bi_sub(self, self->image_index), self->x + d94, (d76 + self->y) + gm_trig(0, sn / d7) * d3,
                        2, 2, v[TP_ROT]->r, nat_ucol(xc), v[TP_ALPHA]->r);
        draw_sprite_ext(397, bi_sub(self, self->image_index), d154 + self->x, (d90 + self->y) + gm_trig(0, sn / d7) * d3, 2, 2,
                        v[TP_ROT]->r, 0xFFFFFF, v[TP_ALPHA]->r);
    }
    /* 3: fall 0 - nothing; 4: the blush */
    if (have && num_gt(&gz->r, &d_zero)) {
        double g = gz->r - 1;
        if (num_gt(&g, &d3)) g = 3;
        ivar_make(self, tpb.grgr);
        re_set(self, tpb.grgr, g);
        if (!g_null_render)
            draw_sprite_ext(399, bi_sub(self, g), (self->x + d94) + gm_trig(0, sn / d7) * d2, (d76 + self->y) + gm_trig(0, sn / d7) * d4,
                            2, 2, ivar(self, tpb.k[TP_ROT])->r, 0xFFFFFF, d07 + gm_trig(0, sn / d4) * d01);
    }
    return 1;
}
/* ------------------------------------------------------------ spec 099: Asgore's body and the purple glow at the bottom of his fight */
static struct { int init, ok, part, partx, party, fakeanim, siner, moving, i; } agb;
static int ag_row(Instance *self, int key, RValue **out) {
    int k;
    RValue *e = ivar(self, key);
    if (!e || e->type != VT_ARR) return 0;
    for (k = 0; k < 8; k++) { const RValue *el = arr_get(e->a, 0, k); if (!el || el->type != VT_REAL) return 0; }
    *out = e;
    return 1;
}
static int native_asgoreb_body_draw(Instance *self) {
    static const int parts[8] = {632, 640, 639, 638, 635, 634, 637, 636};      /* part[0 .. 7] as step 4 sets them */
    static const double d15 = 15, d03 = 0.3, d02 = 0.2, d01 = 0.1, d005 = 0.05;
    RValue *pa, *px, *py, *fa, *sn, *mv;
    double i;
    int k;
    if (!agb.init) {
        agb.init = 1;
        agb.part = key_of("part"); agb.partx = key_of("partx"); agb.party = key_of("party"); agb.fakeanim = key_of("fakeanim");
        agb.siner = key_of("siner"); agb.moving = key_of("moving"); agb.i = key_of("i");
        agb.ok = G.nspr > 640 && agb.part >= 0 && agb.partx >= 0 && agb.party >= 0 && agb.fakeanim >= 0 && agb.siner >= 0 &&
                 agb.moving >= 0 && agb.i >= 0;
    }
    if (!agb.ok || !ag_row(self, agb.part, &pa) || !ag_row(self, agb.partx, &px) || !ag_row(self, agb.party, &py) ||
        !real_var(self, agb.fakeanim, &fa) || !real_var(self, agb.siner, &sn) || !real_var(self, agb.moving, &mv))
        return 0;
    for (k = 0; k < 8; k++) if (body_spr(arr_get(pa->a, 0, k)->r) < 0) return 0;
    ivar_make(self, agb.i);
    pa = ivar(self, agb.part); px = ivar(self, agb.partx); py = ivar(self, agb.party);
    fa = ivar(self, agb.fakeanim); sn = ivar(self, agb.siner); mv = ivar(self, agb.moving);
    /* 1 */
    for (i = 0, k = 0; k < 8; k++, i = i + 1)
        if (!g_null_render)
            draw_sprite_ext(body_spr(arr_get(pa->a, 0, k)->r), bi_sub(self, fa->r), self->x + arr_get(px->a, 0, k)->r,
                            self->y + arr_get(py->a, 0, k)->r, 2, 2, 0, 0xFFFFFF, 1);
    re_set(self, agb.i, i);
    /* 2 */
    sn->r = sn->r + 1;
    fa->r = fa->r + d01;
    /* 3 */
    if (num_is1(&mv->r)) {
        const double s = gm_trig(0, sn->r / d15), c = gm_trig(1, sn->r / d15);
        vm_arr_set_real(py, 7, arr_get(py->a, 0, 7)->r + s * d03);
        vm_arr_set_real(py, 6, arr_get(py->a, 0, 6)->r + s * d02);
        vm_arr_set_real(py, 5, arr_get(py->a, 0, 5)->r + c * d01);
        vm_arr_set_real(py, 4, arr_get(py->a, 0, 4)->r + c * d01);
        vm_arr_set_real(py, 3, arr_get(py->a, 0, 3)->r + s * d01);
        vm_arr_set_real(py, 0, arr_get(py->a, 0, 0)->r + s * d005);
    }
    /* 4 */
    for (k = 7; k >= 0; k--) vm_arr_set_real(pa, k, parts[k]);
    return 1;
}
static struct { int init, ok, siner, amt, fade, ac, i, fill; } pgr;
static int native_purplegradienter_draw(Instance *self) {
    static const double d15 = 1.5, d20 = 20, d08 = 0.8, d16 = 16, d003 = 0.03, d005 = 0.05;
    RValue *sn, *amt, *fade;
    double ac, i, rh, rw;
    if (!pgr.init) {
        pgr.init = 1;
        pgr.siner = key_of("siner"); pgr.amt = key_of("amt"); pgr.fade = key_of("fade"); pgr.ac = key_of("ac"); pgr.i = key_of("i");
        pgr.fill = script_is("ossafe_fill_rectangle", 0x35C38ABBu) ? script_code("ossafe_fill_rectangle") : -1;
        pgr.ok = pgr.siner >= 0 && pgr.amt >= 0 && pgr.fade >= 0 && pgr.ac >= 0 && pgr.i >= 0 && pgr.fill >= 0;
    }
    if (!pgr.ok || !real_var(self, pgr.siner, &sn) || !real_var(self, pgr.amt, &amt) || !real_var(self, pgr.fade, &fade)) return 0;
    /* (the variables the event makes, in its order) */
    ivar_make(self, pgr.ac);
    ivar_make(self, pgr.i);
    /* 1 */
    ac = d15 + gm_trig(0, ivar(self, pgr.siner)->r / d20);
    re_set(self, pgr.ac, ac);
    sn = ivar(self, pgr.siner);
    sn->r = sn->r + 1;
    /* 2, 3 */
    g_draw_alpha = 1;
    rh = tx_dbl(R.h); rw = tx_dbl(R.w);
    for (i = 0; num_lt(&i, &(double){10}); i = i + 1) {
        RValue a[4], r = rv_real(0);
        re_set(self, pgr.i, i);
        g_draw_alpha = (d08 - i / d16) * ivar(self, pgr.amt)->r;
        g_draw_color = 8388736;
        if (g_lite) {
            /* Scenery: Reduced: the bands two by two, each pair one band at their mean alpha (five fills, not ten) */
            const double j = i + 1;
            if (dbl_get_int(&i, &(int){0}) && ((int)i & 1)) continue;
            g_draw_alpha = (d08 - (i + 0.5) / d16) * ivar(self, pgr.amt)->r;
            a[0] = rv_real(-10); a[1] = rv_real(rh - (i * i) * ac); a[2] = rv_real(rw + 10); a[3] = rv_real(rh - ((j + 1) * (j + 1)) * ac);
        } else {
            a[0] = rv_real(-10); a[1] = rv_real(rh - (i * i) * ac); a[2] = rv_real(rw + 10); a[3] = rv_real(rh - ((i + 1) * (i + 1)) * ac);
        }
        vm_run(pgr.fill, self, g_other, 4, a, &r);
        rv_release(&r);
    }
    re_set(self, pgr.i, i);
    /* 4, 5 */
    g_draw_alpha = 1;
    fade = ivar(self, pgr.fade);
    if (num_is1(&fade->r)) {
        amt = ivar(self, pgr.amt);
        amt->r = amt->r - d003;
        if (num_lt(&amt->r, &d005)) inst_destroy(self, 1);
    }
    return 1;
}

/* ------------------------------------------------------------ spec 098: obj_answernodule, Draw (Mettaton's quiz: the four answers)
 * As the VM does it: the font and colours, the answer's text (or the special answer's number), its width and size, the
 * two random numbers, the text at its place, the sprite while it is not answered.  With "Shaky text: still" (-stilltext,
 * Scenery: Reduced) the text is drawn still - its two random numbers drawn all the same - as spec 035's writer does. */
/* the key of a name the game gives more than one slot (phase), the one instance in holds; -1 if it holds none or both */
static int key_in(Instance *in, const char *name) {
    const int *v = vname_slots(name);
    int k, s, found = -1;
    for (k = 0; k < 3 && (s = v ? v[k] : game_var_slot_n(name, k)) >= 0; k++)
        if (ivar(in, VAR_KEY(s))) { if (found >= 0) return -1; found = VAR_KEY(s); }
    return found;
}
enum { AN_ANSWERED, AN_ANO, AN_QNO, AN_N2 };
static struct { int init, ok, o_qa, setfont, k[AN_N2], atext, atext2, sizefactor, txtsize, answer, correct, mettamt, phase, g_lang;
                BuiltinFn string, swidth; GMStr *special; } anb;
static int native_answernodule_draw(Instance *self) {
    static const char *const nm[AN_N2] = {"answered", "ano", "qno"};
    static const double d2 = 2, dm1 = -1, d160 = 160, d3 = 3;
    RValue *v[AN_N2], *at, *ph, *ans, *cor, *mett = NULL, t;
    Instance *qa;
    double sf, tw, q;
    int k, ja, special;
    if (!anb.init) {
        anb.init = 1;
        anb.ok = 1;
        for (k = 0; k < AN_N2; k++) if ((anb.k[k] = key_of(nm[k])) < 0) anb.ok = 0;
        anb.atext = key_of("atext"); anb.atext2 = key_of("atext2"); anb.sizefactor = key_of("sizefactor");
        anb.txtsize = key_of("txtsize"); anb.answer = key_of("answer"); anb.correct = key_of("correct");
        anb.mettamt = key_of("mettamt"); anb.phase = -2; anb.g_lang = global_slot("language");
        anb.o_qa = find_object("obj_questionasker");
        anb.setfont = script_is("scr_setfont", 0xE4CC76D6u) ? script_code("scr_setfont") : -1;
        anb.string = builtin_lookup("string"); anb.swidth = builtin_lookup("string_width");
        if (anb.atext < 0 || anb.atext2 < 0 || anb.sizefactor < 0 || anb.txtsize < 0 || anb.answer < 0 || anb.correct < 0 ||
            anb.mettamt < 0 || anb.g_lang < 0 || anb.o_qa < 0 || anb.setfont < 0 || !anb.string || !anb.swidth)
            anb.ok = 0;
        if (anb.ok) anb.special = str_newz("special1");
    }
    if (!anb.ok || !(qa = first_of(anb.o_qa))) return 0;
    if (anb.phase == -2) anb.phase = key_in(qa, "phase");
    if (anb.phase < 0) { anb.phase = -2; return 0; }
    for (k = 0; k < AN_N2; k++) if (!real_var(self, anb.k[k], &v[k])) return 0;
    if (!(at = ivar(self, anb.atext)) || at->type != VT_STR || !real_var(qa, anb.phase, &ph) || !real_var(qa, anb.answer, &ans) ||
        !real_var(qa, anb.correct, &cor) || g_globals[anb.g_lang].type != VT_STR)
        return 0;
    special = at->s->len == anb.special->len && !memcmp(at->s->s, anb.special->s, (size_t)at->s->len);
    if (special && !real_var(qa, anb.mettamt, &mett)) return 0;
    ja = !strcmp(g_globals[anb.g_lang].s->s, "ja");
    /* 1, 2 */
    { RValue a = rv_real(1), r = rv_real(0); vm_run(anb.setfont, self, g_other, 1, &a, &r); rv_release(&r); }
    g_draw_color = 0xFFFFFF;
    /* 3, 4 (the script may make variables: the entries again) */
    ph = ivar(qa, anb.phase); ans = ivar(qa, anb.answer); cor = ivar(qa, anb.correct);
    for (k = 0; k < AN_N2; k++) v[k] = ivar(self, anb.k[k]);
    if (num_gt(&ph->r, &d2)) {
        g_draw_color = 65535;
        if (num_eq(&ans->r, &dm1)) self->visible = 0;
    }
    if (num_is1(&v[AN_ANSWERED]->r)) g_draw_color = num_eq(&cor->r, &v[AN_ANO]->r) ? 32768 : 255;
    /* 5, 6 */
    ivar_make(self, anb.atext2);
    rm_set(ivar(self, anb.atext2), ivar(self, anb.atext));
    q = ivar(self, anb.k[AN_QNO])->r;
    if (special) {
        const double l1 = ja ? 4 : 8, m = ivar(qa, anb.mettamt)->r;
        for (k = 0; k < 4; k++) {
            const double kk = k;
            if (num_eq(&q, &kk)) {
                RValue a = rv_real(k == 0 ? (m + l1) + d3 : k == 1 ? (m + l1) - d2 : k == 2 ? m + l1 : (m + l1) + d2), r = rv_real(0);
                anb.string(&r, 1, &a);
                rm_set(ivar(self, anb.atext2), &r);
                rv_release(&r);
            }
        }
    }
    /* 7 */
    ivar_make(self, anb.sizefactor);
    ivar_make(self, anb.txtsize);
    sf = 1;
    {
        RValue r = rv_real(0);
        anb.swidth(&r, 1, ivar(self, anb.atext2));
        tw = r.type == VT_REAL ? r.r : 0;
        rv_release(&r);
    }
    if (num_gt(&tw, &d160)) sf = d160 / tw;
    re_set(self, anb.sizefactor, sf);
    re_set(self, anb.txtsize, tw);
    /* 8, 9: the two random numbers, the first for y */
    if (num_is0(&q) || num_eq(&q, &d2) || num_is1(&q) || num_eq(&q, &d3)) {
        const int left = num_is0(&q) || num_eq(&q, &d2);
        double r1, r2, X, Y;
        const RValue *a2 = ivar(self, anb.atext2);
        GMStr *s;
        if (left) g_halign = 2;
        r1 = gm_random(d2);
        r2 = gm_random(d2);
        X = left ? self->x - 20 : self->x + 60;
        Y = self->y;
        if (!wr_still_opt()) { X = X + r2; Y = Y + r1; }
        s = a2->type == VT_STR ? (str_ref(a2->s), a2->s) : rv_tostr(a2);
        draw_text_raw(X, Y, s->s, sf, 1, 0, g_draw_color, g_draw_alpha);
        str_unref(s);
    }
    /* 10, 11 */
    if (num_is0(&ivar(self, anb.k[AN_ANSWERED])->r) && num_eq(&ivar(qa, anb.phase)->r, &d2) && !g_null_render &&
        (unsigned)self->sprite_index < (unsigned)G.nspr)
        draw_sprite_ext(self->sprite_index, 0, self->x, self->y, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
    g_halign = 0;
    (void)t;
    return 1;
}

/* ------------------------------------------------------------ spec 100: obj_gasterblaster, Draw (Sans's Gaster Blasters)
 * The blaster's whole behaviour, as the VM does it: the skull, the approach (floor steps and nudges), the turn, the
 * mouth, and while firing the speed, the beam's size and fade, its three lines, its four random numbers and its eight
 * collision_line tests against the heart (each hit the parent's event_user(7)).  The first firing frame (btimer 0:
 * obj_sansb's p_beam, the shaker made) is the VM's. */
enum { GB_CON, GB_SKIP, GB_PAUSE, GB_IDEALX, GB_IDEALY, GB_IDEALROT, GB_BT, GB_BTIMER, GB_FADE, GB_TERMINAL, GB_BB, GB_BBSINER,
       GB_COLO, GB_N };
enum { GN_XX, GN_YY, GN_RR, GN_RR2, GN_XXX, GN_YYY, GN_XXA, GN_YYA, GN_XXB, GN_YYB, GN_NXF, GN_NYF, GN_CL, GN_N };
static struct { int init, ok, k[GB_N], n[GN_N], o_heart; BuiltinFn ldx, ldy, cline; } gbl;
static inline double gb_v(Instance *self, int i) { return ivar(self, gbl.k[i])->r; }
static inline void gb_set(Instance *self, int i, double d) { ivar(self, gbl.k[i])->r = d; }
/* image_angle toward idealrot: the third of the way (floored), a nudge, the snap */
static void gb_turn(Instance *self) {
    static const double d3 = 3;
    const double ir = gb_v(self, GB_IDEALROT);
    double a = self->image_angle;
    a = a + floor((ir - a) / d3);
    if (num_lt(&a, &ir)) a = a + 1;
    if (num_gt(&a, &ir)) a = a - 1;
    { const double d = fabs(a - ir); if (num_lt(&d, &d3)) a = ir; }
    self->image_angle = a;
}
/* x and y toward idealx and idealy (2a-2c) */
static void gb_approach(Instance *self) {
    static const double d3 = 3;
    const double ix = gb_v(self, GB_IDEALX), iy = gb_v(self, GB_IDEALY);
    double x = self->x, y = self->y, d;
    x = x + floor((ix - x) / d3);
    y = y + floor((iy - y) / d3);
    if (num_lt(&x, &ix)) x = x + 1;
    if (num_lt(&y, &iy)) y = y + 1;
    if (num_gt(&x, &ix)) x = x - 1;
    if (num_gt(&y, &iy)) y = y - 1;
    d = fabs(x - ix); if (num_lt(&d, &d3)) x = ix;
    d = fabs(y - iy); if (num_lt(&d, &d3)) y = iy;
    self->x = x; self->y = y;
}
static inline void gb_alarm4(Instance *self, double v) { RValue t = rv_real(v); bvar_set(self, BV_alarm, 4, &t); }
static int native_gasterblaster_draw(Instance *self) {
    static const char *const nm[GB_N] = {"con", "skip", "pause", "idealx", "idealy", "idealrot", "bt", "btimer", "fade",
                                         "terminal", "bb", "bbsiner", "col_o"};
    static const char *const nn[GN_N] = {"xx", "yy", "rr", "rr2", "xxx", "yyy", "xxa", "yya", "xxb", "yyb", "nx_factor",
                                         "ny_factor", "cl"};
    static const double d01 = 0.1, d001 = 0.01, d4 = 4, d5 = 5, d7 = 7, d2 = 2, d35 = 35, d08 = 0.8, d15 = 1.5, d125 = 1.25,
                        d90 = 90, d70 = 70, d1000 = 1000, d50 = 50, d60 = 60, d6 = 6;
    RValue *e;
    double con;
    int k;
    if (!gbl.init) {
        gbl.init = 1;
        gbl.ok = 1;
        for (k = 0; k < GB_N; k++) if ((gbl.k[k] = key_of(nm[k])) < 0) gbl.ok = 0;
        for (k = 0; k < GN_N; k++) if ((gbl.n[k] = key_of(nn[k])) < 0) gbl.ok = 0;
        gbl.o_heart = find_object("obj_heart");
        gbl.ldx = builtin_lookup("lengthdir_x"); gbl.ldy = builtin_lookup("lengthdir_y"); gbl.cline = builtin_lookup("collision_line");
        if (gbl.o_heart != 744 || !gbl.ldx || !gbl.ldy || !gbl.cline) gbl.ok = 0;
    }
    if (!gbl.ok) return 0;
    for (k = 0; k < GB_N; k++) if (!real_var(self, gbl.k[k], &e)) return 0;
    con = gb_v(self, GB_CON);
    if (num_eq(&con, &d7) && num_is0(&ivar(self, gbl.k[GB_BTIMER])->r)) return 0;      /* (the first firing frame: the VM's) */
    /* 1: the skull */
    if (!g_null_render)
        draw_sprite_ext(self->sprite_index, bi_sub(self, self->image_index), self->x, self->y, self->image_xscale,
                        self->image_yscale, self->image_angle, (uint32_t)self->image_blend & 0xFFFFFF, self->image_alpha);
    /* 2, 3: the approach (3: and the turn) */
    if (num_is1(&con) && num_is0(&ivar(self, gbl.k[GB_SKIP])->r)) {
        gb_approach(self);
        {
            const double dx = fabs(self->x - gb_v(self, GB_IDEALX)), dy = fabs(self->y - gb_v(self, GB_IDEALY));
            if (num_lt(&dx, &d01) && num_lt(&dy, &d01)) { gb_set(self, GB_CON, 2); gb_alarm4(self, 2); }
        }
    }
    con = gb_v(self, GB_CON);
    if (num_is1(&con) && num_is1(&ivar(self, gbl.k[GB_SKIP])->r)) {
        gb_approach(self);
        gb_turn(self);
        {
            const double dx = fabs(self->x - gb_v(self, GB_IDEALX)), dy = fabs(self->y - gb_v(self, GB_IDEALY)),
                         da = fabs(gb_v(self, GB_IDEALROT) - self->image_angle);
            if (num_lt(&dx, &d01) && num_lt(&dy, &d01) && num_lt(&da, &d001)) { gb_set(self, GB_CON, 4); gb_alarm4(self, gb_v(self, GB_PAUSE)); }
        }
    }
    /* 4 - 6 */
    con = gb_v(self, GB_CON);
    {
        static const double d3 = 3;
        if (num_eq(&con, &d3)) {
            gb_turn(self);
            { const double da = fabs(gb_v(self, GB_IDEALROT) - self->image_angle);
              if (num_lt(&da, &d001)) { gb_set(self, GB_CON, 4); gb_alarm4(self, gb_v(self, GB_PAUSE)); } }
        }
    }
    con = gb_v(self, GB_CON);
    if (num_eq(&con, &d5)) { gb_set(self, GB_CON, 6); gb_alarm4(self, 4); }
    con = gb_v(self, GB_CON);
    if (num_eq(&con, &d6)) self->image_index = self->image_index + 1;
    /* 7: firing */
    con = gb_v(self, GB_CON);
    if (num_eq(&con, &d7)) {
        double bt, bb, xs2, a90, xx, yy, rr, rr2, xxx, yyy, xxa, yya, xxb, yyb, nxf, nyf, X, Y;
        RValue t;
        /* (the variables the event makes, in its order; cl where the tests make it) */
        for (k = 0; k < GN_CL; k++) ivar_make(self, gbl.n[k]);
        /* a */
        if (num_eq(&self->image_index, &d4)) self->image_index = 5;
        else if (num_eq(&self->image_index, &d5)) self->image_index = 4;
        /* b */
        inst_set_direction(self, gb_v(self, GB_IDEALROT) + d90);
        /* c: btimer is not 0 here */
        /* d */
        gb_set(self, GB_BTIMER, gb_v(self, GB_BTIMER) + 1);
        if (num_lt(&ivar(self, gbl.k[GB_BTIMER])->r, &d5)) {
            inst_set_speed(self, *inst_speed(self) + 1);
            gb_set(self, GB_BT, gb_v(self, GB_BT) + floor((d35 * self->image_xscale) / d4));
        } else inst_set_speed(self, *inst_speed(self) + d4);
        /* e */
        {
            const double lim = d5 + gb_v(self, GB_TERMINAL);
            if (num_gt(&ivar(self, gbl.k[GB_BTIMER])->r, &lim)) {
                static const double d2b = 2;
                gb_set(self, GB_BT, gb_v(self, GB_BT) * d08);
                gb_set(self, GB_FADE, gb_v(self, GB_FADE) - d01);
                g_draw_alpha = gb_v(self, GB_FADE);
                if (!num_gt(&ivar(self, gbl.k[GB_BT])->r, &d2b)) inst_destroy(self, 1);      /* (the event goes on) */
            }
        }
        /* f */
        {
            RValue sw, sh;
            double xv = self->x, yv = self->y, lim;
            bvar_get(self, BV_sprite_width, -1, &sw);
            bvar_get(self, BV_sprite_height, -1, &sh);
            lim = -sw.r; if (num_lt(&xv, &lim)) inst_set_speed(self, 0);
            lim = tx_dbl(R.w) + sw.r; if (num_gt(&xv, &lim)) inst_set_speed(self, 0);
            lim = tx_dbl(R.h) + sh.r; if (num_gt(&yv, &lim)) inst_set_speed(self, 0);
            lim = -sh.r; if (num_lt(&xv, &lim)) inst_set_speed(self, 0);
        }
        /* g */
        gb_set(self, GB_BBSINER, gb_v(self, GB_BBSINER) + 1);
        bt = gb_v(self, GB_BT);
        bb = (gm_trig(0, gb_v(self, GB_BBSINER) / d15) * bt) / d4;
        gb_set(self, GB_BB, bb);
        /* h - j */
        xs2 = self->image_xscale / d2;
        a90 = self->image_angle - d90;
        xx = af_bi2(gbl.ldx, d70, a90) * xs2; re_set(self, gbl.n[GN_XX], xx);
        yy = af_bi2(gbl.ldy, d70, a90) * xs2; re_set(self, gbl.n[GN_YY], yy);
        { const double r1 = gm_random(d2), r2 = gm_random(d2); rr = r1 - r2; }
        re_set(self, gbl.n[GN_RR], rr);
        { const double r3 = gm_random(d2), r4 = gm_random(d2); rr2 = r3 - r4; }
        re_set(self, gbl.n[GN_RR2], rr2);
        xxx = af_bi2(gbl.ldx, d1000, a90); re_set(self, gbl.n[GN_XXX], xxx);
        yyy = af_bi2(gbl.ldy, d1000, a90); re_set(self, gbl.n[GN_YYY], yyy);
        /* k */
        g_draw_color = 0xFFFFFF;
        X = self->x; Y = self->y;
        prim_line_width((X + xx) + rr, (Y + yy) + rr2, (X + xxx) + rr, (Y + yyy) + rr2, bt + bb, g_draw_color, g_draw_alpha);
        /* l, m */
        xxa = af_bi2(gbl.ldx, d50, a90) * xs2; re_set(self, gbl.n[GN_XXA], xxa);
        yya = af_bi2(gbl.ldy, d50, a90) * xs2; re_set(self, gbl.n[GN_YYA], yya);
        xxb = af_bi2(gbl.ldx, d60, a90) * xs2; re_set(self, gbl.n[GN_XXB], xxb);
        yyb = af_bi2(gbl.ldy, d60, a90) * xs2; re_set(self, gbl.n[GN_YYB], yyb);
        prim_line_width((X + xx) + rr, (Y + yy) + rr2, (X + xxa) + rr, (Y + yya) + rr2, bt / d2 + bb, g_draw_color, g_draw_alpha);
        prim_line_width((X + xx) + rr, (Y + yy) + rr2, (X + xxb) + rr, (Y + yyb) + rr2, bt / d125 + bb, g_draw_color, g_draw_alpha);
        /* n */
        nxf = af_bi2(gbl.ldx, 1, self->image_angle); re_set(self, gbl.n[GN_NXF], nxf);
        nyf = af_bi2(gbl.ldy, 1, self->image_angle); re_set(self, gbl.n[GN_NYF], nyf);
        /* o: the eight tests (the beam's sides, then the other side) */
        {
            static const double d08b = 0.8;
            const double fd = gb_v(self, GB_FADE);
            if (num_is1(&ivar(self, gbl.k[GB_COLO])->r) && !num_lt(&fd, &d08b)) {
                int side;
                ivar_make(self, gbl.n[GN_CL]);
                for (side = 0; side < 2; side++) {
                    double cl;
                    for (cl = 0; num_lt(&cl, &d4); cl = cl + 1) {
                        const double btn = gb_v(self, GB_BT);
                        const double ox = ((nxf * btn) / d2) * (cl / d4), oy = ((nyf * btn) / d2) * (cl / d4);
                        RValue a[7], r = rv_real(0);
                        re_set(self, gbl.n[GN_CL], cl);
                        if (side == 0) {
                            a[0] = rv_real((self->x + xx) - ox); a[1] = rv_real((self->y + yy) - oy);
                            a[2] = rv_real((self->x + xxx) - ox); a[3] = rv_real((self->y + yyy) - oy);
                        } else {
                            a[0] = rv_real((self->x + xx) + ox); a[1] = rv_real((self->y + yy) + oy);
                            a[2] = rv_real((self->x + xxx) + ox); a[3] = rv_real((self->y + yyy) + oy);
                        }
                        a[4] = rv_real(744); a[5] = rv_real(0); a[6] = rv_real(1);
                        gbl.cline(&r, 7, a);
                        if (r.type == VT_REAL && dbl_gt_half(&r.r)) {
                            Handler *h = obj_handler(self->obj, EV_OTHER(OTHER_USER0 + 7));
                            if (h) event_perform_handler(self, g_other, h);
                        }
                        rv_release(&r);
                    }
                    re_set(self, gbl.n[GN_CL], cl);
                }
            }
        }
        /* p, q */
        if (num_is0(&ivar(self, gbl.k[GB_COLO])->r)) gb_set(self, GB_COLO, 1);
        g_draw_alpha = 1;
        (void)t;
    }
    return 1;
}

/* ------------------------------------------------------------ spec 101: Mettaton NEO's body and the shading of Mettaton's attacks
 * obj_mneo_body's Draw (siner, the wings, legs, arms, body and face, the shake's four random numbers; the white fade's
 * frames are the VM's) and obj_mettattackgen's Draw (darkamt toward dark, the black at alpha darkamt - not drawn at
 * alpha 0, where it changes no pixel). */
enum { MN_PAUSE, MN_SINER, MN_BURSTON, MN_FADEWHITE, MN_SHAKE, MN_N };
static struct { int init, ok, k[MN_N], xnow, ynow, g_face; } mnb;
static int native_mneo_body_draw(Instance *self) {
    static const char *const nm[MN_N] = {"pause", "siner", "burston", "fadewhite", "shake"};
    static const double d2 = 2, d3 = 3, d6 = 6, d03 = 0.3, d05 = 0.5, d04 = 0.4, d005 = 0.05;
    RValue *v[MN_N], *xn = NULL, *yn = NULL;
    double x, y, sn, s3, s6, wa;
    int k;
    if (!mnb.init) {
        mnb.init = 1;
        mnb.ok = G.nspr > 597;
        for (k = 0; k < MN_N; k++) if ((mnb.k[k] = key_of(nm[k])) < 0) mnb.ok = 0;
        mnb.xnow = key_of("xnow"); mnb.ynow = key_of("ynow"); mnb.g_face = global_slot("faceemotion");
        if (mnb.xnow < 0 || mnb.ynow < 0 || mnb.g_face < 0) mnb.ok = 0;
    }
    if (!mnb.ok) return 0;
    for (k = 0; k < MN_N; k++) if (!real_var(self, mnb.k[k], &v[k])) return 0;
    if (num_is1(&v[MN_FADEWHITE]->r) || g_globals[mnb.g_face].type != VT_REAL) return 0;
    if (num_is1(&v[MN_SHAKE]->r) && (!real_var(self, mnb.xnow, &xn) || !real_var(self, mnb.ynow, &yn))) return 0;
    /* 1 */
    if (num_is0(&v[MN_PAUSE]->r)) v[MN_SINER]->r = v[MN_SINER]->r + 1; else v[MN_SINER]->r = 0;
    x = self->x; y = self->y; sn = v[MN_SINER]->r;
    s3 = gm_trig(0, sn / d3); s6 = gm_trig(0, sn / d6);
    if (!g_null_render) {
        /* 2 - 7 */
        if (num_is1(&v[MN_BURSTON]->r)) {
            wa = fabs(gm_trig(0, sn * d03)) * d05 + d04;
            draw_sprite_ext(596, 0, x - 24, (y + 18) + s3 * 1, -2, 2, s6 * d2, 0xFFFFFF, wa);
            draw_sprite_ext(596, 0, x + 28, (y + 18) + s3 * 1, 2, 2, -s6 * d2, 0xFFFFFF, wa);
        }
        draw_sprite_ext(597, 0, x, (y + 84) + 112, 2, d2 - s3 * d005, 0, 0xFFFFFF, 1);
        draw_sprite_ext(594, 0, (x + 40) + s3 * d2, y + 40, 2, 2, s6 * d2, 0xFFFFFF, 1);
        draw_sprite_ext(595, 0, (x - 26) - s3 * d2, y + 40, 2, 2, -s6 * d2, 0xFFFFFF, 1);
        draw_sprite_ext(593, 0, x + 4, (y + 36) + s3 * d2, 2, 2, 0, 0xFFFFFF, 1);
        draw_sprite_ext(592, bi_sub(self, g_globals[mnb.g_face].r), x, y + s3 * d3, 2, 2, 0, 0xFFFFFF, 1);
    }
    /* 8: fadewhite 1 is the VM's; 9 */
    if (num_is1(&v[MN_SHAKE]->r)) {
        const double r1 = gm_random(d2), r2 = gm_random(d2);
        double r3, r4;
        self->x = (xn->r + r1) - r2;
        r3 = gm_random(d2); r4 = gm_random(d2);
        self->y = (yn->r + r3) - r4;
    }
    return 1;
}
static struct { int init, ok, dark, darkamt, g_turn, fill; } mag;
static int native_mettattackgen_draw(Instance *self) {
    static const double d9 = 9, d05 = 0.5, d005 = 0.05;
    RValue *dk, *da;
    if (!mag.init) {
        mag.init = 1;
        mag.dark = key_of("dark"); mag.darkamt = key_of("darkamt"); mag.g_turn = global_slot("turntimer");
        mag.fill = script_is("ossafe_fill_rectangle", 0x35C38ABBu) ? script_code("ossafe_fill_rectangle") : -1;
        mag.ok = mag.dark >= 0 && mag.darkamt >= 0 && mag.g_turn >= 0 && mag.fill >= 0;
    }
    if (!mag.ok || !real_var(self, mag.dark, &dk) || !real_var(self, mag.darkamt, &da) || g_globals[mag.g_turn].type != VT_REAL)
        return 0;
    if (!num_gt(&g_globals[mag.g_turn].r, &d9)) dk->r = 0;                         /* 1 */
    if (num_is1(&dk->r) && num_lt(&da->r, &d05)) da->r = da->r + d005;          /* 2 */
    if (num_is0(&dk->r) && num_gt(&da->r, &d_zero)) da->r = da->r - d005;
    g_draw_alpha = da->r;                                                         /* 3 */
    g_draw_color = 0;
    if (dbits(da->r) << 1) {
        RValue a[4], r = rv_real(0);
        a[0] = rv_real(-20); a[1] = rv_real(-20); a[2] = rv_real(999); a[3] = rv_real(999);
        vm_run(mag.fill, self, g_other, 4, a, &r);
        rv_release(&r);
    }
    g_draw_alpha = 1;
    return 1;
}

/* ------------------------------------------------------------ spec 065: the script textdata_ja, deferred until it is used
 * The Japanese text table (16,455 entries) is filled at start-up and read only in Japanese: its map is made lazy
 * instead (bi_ds.c fills it by running the script when the map is first used). */
extern int g_lazy_vm;
int ds_map_create_c(void);
void ds_map_set_lazy(int id, int ci, int gslot);
static int native_textdata_ja(Instance *self) {
    static int slot = -2, ci = -1;
    RValue t;
    int id;
    (void)self;
    if (g_lazy_vm) return 0;                    /* (the filling itself: the VM's) */
    if (slot == -2) { slot = global_slot("text_data_ja"); ci = script_code("textdata_ja"); }
    if (slot < 0 || ci < 0) return 0;
    id = ds_map_create_c();
    t = rv_real(id);
    rv_assign(&g_globals[slot], &t);
    ds_map_set_lazy(id, ci, slot);
    return 1;
}

/* ------------------------------------------------------------ registration */
/* FNV-1a of code entry ci's byte code: from its start to the next entry on its page, or the page's end */
/* code entry ci's byte code: its page (loaded) and [start, end) in it - to the next entry on the page, or the page's end */
static void code_bounds(int ci, CodePage **ppg, uint32_t *start, uint32_t *pend) {
    const CodeEnt *ce = &G.code[ci];
    CodePage *pg = code_page(ce->page);
    uint32_t end = ((const uint32_t *)(pg + 1))[0];
    int j;
    for (j = 0; j < G.ncode; j++)
        if (G.code[j].page == ce->page && G.code[j].off > ce->off && G.code[j].off < end) end = G.code[j].off;
    *ppg = pg; *start = ce->off; *pend = end;
}
static uint32_t code_hash(int ci) {
    CodePage *pg;
    uint32_t a, end, h = 2166136261u, k;
    code_bounds(ci, &pg, &a, &end);
    for (k = a; k < end; k++) h = (h ^ pg->code[k]) * 16777619u;
    return h;
}
/* ------------------------------------------------------------ spec 103: obj_glydeshot, Draw (Glyde's small shots)
 * The two turned see-through blits of sprite 259, the growth and the end, as the VM does them: the same doubles, the same
 * builtins in the same order.  A bullet: nothing left out in any mode.  What every shot of one age shares is made once,
 * each value by the VM's own operation the first time its operands come (so the same doubles): the two alphas of a whole
 * siner, 0.7 + sin(siner / 3) and (-sin(siner / 3)) + 0.7 (sin from gm_trig, as the builtin; ~45 shots a frame share a
 * dozen ages), and without a 387 the scale's next value (x + 0.05: the same 21 doubles for every shot).  Whole numbers
 * (siner, the angle) add from their bits where the no-FPU program would call the library. */
#define GS_N 256
static struct { int init, ok, retry, siner, aa, turntimer; } gs;
static double gs_al[GS_N][2];
static uint8_t gs_have[GS_N];
/* x + k, k a small whole number, as the VM's double add gives it */
INL double gs_addk(double x, int k) {
#if UT_FIXED_PATHS
    int n;
    if (dbl_get_int(&x, &n)) return tx_dbl(n + k);
    if (dbl_add_int(&x, k)) return x;
#endif
    return x + tx_dbl(k);
}
#if UT_FIXED_PATHS
static struct { uint32_t lo, hi, ok; double r; } gs_inc[32];
#endif
/* x + 0.05 (0.050000000000000003), as the VM adds it */
INL double gs_add005(double x) {
#if UT_FIXED_PATHS
    const uint32_t lo = DBL_LO(&x), hi = DBL_HI(&x), h = ((lo ^ hi) * 0x9E3779B1u) >> 27;
    if (gs_inc[h].ok && gs_inc[h].lo == lo && gs_inc[h].hi == hi) return gs_inc[h].r;
    gs_inc[h].lo = lo; gs_inc[h].hi = hi; gs_inc[h].ok = 1;
    return gs_inc[h].r = x + 0.05;
#else
    return x + 0.05;
#endif
}
static int native_glydeshot_draw(Instance *self) {
    static const double d2 = 2, d3 = 3, d500 = 500;
    RValue *sn, *aa, *tt;
    int k;
    if (!gs.init || (!gs.ok && gs.retry && --gs.retry == 0)) {
        gs.init = 1;
        gs.siner = key_of("siner"); gs.aa = key_of("aa"); gs.turntimer = global_slot("turntimer");
        gs.ok = gs.siner >= 0 && gs.aa >= 0 && gs.turntimer >= 0;
        gs.retry = !gs.ok && gs.siner >= 0 && gs.aa >= 0 ? 64 : 0;      /* (the global not set yet: asked again later) */
    }
    if (!gs.ok || !real_var(self, gs.siner, &sn) || !real_var(self, gs.aa, &aa) || g_globals[gs.turntimer].type != VT_REAL)
        return 0;
    /* 1, 2: siner += 1; image_angle += aa */
    sn->r = gs_addk(sn->r, 1);
    if (dbl_get_int(&aa->r, &k)) self->image_angle = gs_addk(self->image_angle, k);
    else self->image_angle = self->image_angle + aa->r;
    /* 3, 4: the two blits (their arguments have no other effect: not made when nothing is drawn) */
    if (!g_null_render) {
        const uint32_t col = (uint32_t)self->image_blend & 0xFFFFFF;
        double a0, a1;
        if (dbl_get_int(&sn->r, &k) && (unsigned)k < GS_N) {
            if (!gs_have[k]) {
                const double s = gm_trig(0, sn->r / 3);
                gs_al[k][0] = 0.7 + s;
                gs_al[k][1] = -s + 0.7;
                gs_have[k] = 1;
            }
            a0 = gs_al[k][0]; a1 = gs_al[k][1];
        } else {
            const double s = gm_trig(0, sn->r / 3);
            a0 = 0.7 + s; a1 = -s + 0.7;
        }
        draw_sprite_ext(259, 0, self->x, self->y, self->image_xscale, self->image_yscale, self->image_angle, col, a0);
        draw_sprite_ext(259, 1, self->x, self->y, self->image_xscale, self->image_yscale, gs_addk(self->image_angle, 45), col,
                        a1);
    }
    /* 5: the growth, while image_xscale < 3 */
    if (cmp3_d(&self->image_xscale, &d3) < 0) {
        self->image_xscale = gs_add005(self->image_xscale);
        self->image_yscale = gs_add005(self->image_yscale);
    }
    /* 6, 7: the end (a second instance_destroy does nothing: the instance is marked by the first) */
    if (cmp3_d(&self->y, &d500) > 0) inst_destroy(self, 1);
    if (!self->marked) {
        tt = &g_globals[gs.turntimer];                    /* (a real: nothing has run since it was looked at) */
        if (cmp3_d(&tt->r, &d2) < 0) inst_destroy(self, 1);
    }
    return 1;
}

/* the code entry of object obj's own event in slot (not one it inherits), -1 if none */
static int event_code(const char *obj, int slot) {
    int o = find_object(obj);
    Handler *h;
    if (o < 0) return -1;
    h = obj_handler(o, slot);
    if (!h || h->n != 1 || h->obj != o) return -1;
    return h->code;
}
/* the code entry of a script, -1 if none */
static int script_code(const char *name) {
    int s;
    for (s = 0; s < G.nscripts; s++)
        if (G.script_names[s] && !strcmp(G.script_names[s]->s, name))
            return G.script_code[s] >= 0 && G.script_code[s] < G.ncode ? G.script_code[s] : -1;
    return -1;
}
static void install(int ci, NativeFn fn) {
    if (!g_native) g_native = (NativeFn *)xcalloc((size_t)G.ncode, sizeof(NativeFn));
    g_native[ci] = fn;
}
void natives_init(void) {
    /* objects' events: {object, event slot (gm.h EV_*), the byte code's hash, handler} */
    static const struct { const char *obj; int slot; uint32_t hash; NativeFn fn; } tab[] = {
        {"obj_snowfloor", EV_DRAW, 0xE6F90CE7u, native_snowfloor_draw},
        {"obj_fogmaker", EV_DRAW, 0xD3EE17D6u, native_fogmaker_draw},
        {"obj_hotlandparalava", EV_DRAW, 0x968FA8E5u, native_paralava_draw},
        {"obj_true_lavawaver", EV_DRAW, 0xF2727EBEu, native_lavawaver_draw},
        {"obj_true_antiwaver", EV_DRAW, 0x9D9E718Bu, native_antiwaver_draw},
        {"obj_hotlandrock_bg", EV_DRAW, 0x70C6202Du, native_hotlandrock_draw},
        {"obj_hotland_rededge", EV_DRAW, 0x63FBCC4Du, native_rededge_draw},
        {"obj_hotland_rededge_x", EV_DRAW, 0x7ABC7B7Fu, native_rededge_x_draw},
        {"obj_hotland_bottomedge", EV_DRAW, 0x47DEB345u, native_bottomedge_draw},
        {"obj_base_writer", EV_DRAW, 0xD181EED5u, native_writer_draw},
        {"obj_waterfall_waterfall", EV_DRAW, 0x206A8ECCu, native_waterfall_draw},
        {"obj_waterdivot_test", EV_STEP, 0xC61CC5D6u, native_waterdivot_step},
        {"obj_6pan_fire", EV_STEP, 0xE8D9E935u, native_panfire_step},
        {"obj_readable", EV_STEP, 0x231B3BB1u, native_readable_step},
        {"obj_readablesolid", EV_STEP, 0x231B3BB1u, native_readable_step},
        {"obj_townnpc_bunboy", EV_STEP_BEGIN, 0xF4D5CD0Cu, native_npc_beginstep},
        {"obj_strangeman_butterfly", EV_STEP, 0x40C1DCF2u, native_butterfly_step},
        {"obj_eyeshot_a", EV_STEP, 0x0B170562u, native_eyeshot_step},
        {"obj_time", EV_STEP_BEGIN, 0x1DD916E5u, native_time_beginstep},
        {"obj_amalgambul_parent", EV_STEP_END, 0x06315CD3u, native_amalgambul_endstep},
        {"obj_6glove_boss", EV_STEP, 0x7FCA8AC3u, native_gloveboss_step},
        {"obj_6knife", EV_STEP, 0x6DA89279u, native_knife_step},
        {"obj_memoryhead_body", EV_DRAW, 0xA7522C1Du, native_memoryhead_draw},
        {"obj_battlecontroller", EV_DRAW, 0x6C2801A4u, native_battlecontroller_draw},
        {"obj_strangetangle", EV_DRAW, 0xD1F8128Fu, native_tangle_draw},
        {"obj_strangetangle", EV_ALARM0, 0xE0ED1F42u, native_tangle_alarm0},
        {"obj_floweyarm", EV_DRAW, 0xCA89FD09u, native_floweyarm_draw},
        {"obj_floweyx_flipeye", EV_DRAW, 0x79D41901u, native_floweyflipeye_draw},
        {"obj_floweyx_tv", EV_DRAW, 0x3E537DBAu, native_floweytv_draw},
        {"obj_6pan", EV_DRAW, 0xB47FEFF0u, native_pan_draw},
        {"obj_6book_wordbullet", EV_DRAW, 0xCDF5D21Du, native_wordbullet_draw},
        {"obj_6book_master", EV_DRAW, 0x58A5D8D6u, native_bookmaster_draw},
        {"obj_6glove_part", EV_STEP, 0xAAA2D78Bu, native_glovepart_step},
        {"obj_flowey_master", EV_DRAW, 0xAE690A9Eu, native_floweymaster_draw},
        {"obj_flowey_bgdraw", EV_DRAW, 0x1238B288u, native_floweybgdraw_draw},
        {"obj_6shoe_musicnote", EV_STEP, 0x03BC12D8u, native_musicnote_step},
        {"obj_6shoe_master", EV_DRAW, 0x10FF0C42u, native_shoemaster_draw},
        {"obj_sidestalk", EV_DRAW, 0x753751DAu, native_sidestalk_draw},
        {"obj_bgpipe", EV_DRAW, 0xE08A7EC3u, native_bgpipe_draw},
        {"obj_vines_flowey", EV_DRAW, 0xDF455730u, native_vinesflowey_draw},
        {"obj_floweyx_mouth", EV_DRAW, 0x12F70D45u, native_floweymouth_draw},
        {"obj_floweyx_lefteye", EV_DRAW, 0x33E334F4u, native_floweylefteye_draw},
        {"obj_floweypipetest", EV_DRAW, 0xC34F9BA1u, native_pipes1_draw},
        {"obj_floweypipetest_2", EV_DRAW, 0x951CC1C2u, native_pipes2_draw},
        {"obj_floweypipetest_3", EV_DRAW, 0xD1B6633Du, native_pipes3_draw},
        {"blt_minihelix", EV_STEP, 0x1893592Du, native_minihelix_step},
        {"blt_crybullet", EV_STEP, 0x533CCBA0u, native_crybullet_step},
        {"blt_crybullet2", EV_STEP, 0x4D6192AEu, native_crybullet2_step},
        {"obj_sinefire_asghelix", EV_STEP, 0xB4EF90CEu, native_asghelix_step},
        {"obj_cfire", EV_STEP, 0xAFC99512u, native_cfire_step},
        {"obj_undynex_body", EV_DRAW, 0x7D6EB4F6u, native_undynex_draw},
        {"obj_spiderb_body", EV_DRAW, 0x805C3B59u, native_spiderb_draw},
        {"obj_ratingsmaster", EV_DRAW, 0x5FBC926Bu, native_ratingsmaster_draw},
        {"obj_mettb_body", EV_DRAW, 0xFF12A1F9u, native_mettb_draw},
        {"obj_orangeparticle", EV_STEP, 0x32955AB3u, native_orangeparticle_step},
        {"obj_orangeparticle", EV_CREATE, 0x470108DAu, native_orangeparticle_create},
        {"obj_orangeparticlegen", EV_STEP, 0x318CC701u, native_orangeparticlegen_step},
        {"obj_whtpxlgrav", EV_CREATE, 0x0D4D0117u, native_whtpxl_create},
        {"obj_whtpxlgrav", EV_OTHER(OTHER_OUTSIDE), 0x3F7CD205u, native_kill_object},
        {"obj_whtpxlgrav", EV_OTHER(OTHER_ANIM_END), 0x3F7CD205u, native_kill_object},
        {"obj_coverup", EV_ALARM0 + 1, 0x3F7CD205u, native_kill_object},
        {"obj_vaporized_new", EV_DRAW, 0xF0552F56u, native_vaporized_draw},
        {"obj_mercybutton_part", EV_STEP, 0x062C9604u, native_mercypart_step},
        {"obj_roundedge", EV_DRAW, 0x4C12BE49u, native_roundedge_draw},
        {"obj_afinal_body", EV_DRAW, 0x33A43BE8u, native_afinal_body_draw},
        {"obj_barabody", EV_DRAW, 0xC2BFEB20u, native_barabody_draw},
        {"obj_mettatonb_body", EV_DRAW, 0x2AF9B106u, native_mettatonb_body_draw},
        {"obj_pyropebody", EV_DRAW, 0xFCFB41DFu, native_pyropebody_draw},
        {"obj_vulkincloud", EV_DRAW, 0xA492800Cu, native_vulkincloud_draw},
        {"obj_vulkinbody", EV_DRAW, 0xB150C5F0u, native_vulkinbody_draw},
        {"obj_tsunderplane_body", EV_DRAW, 0xE0046356u, native_tsunderplane_body_draw},
        {"obj_asgoreb_body", EV_DRAW, 0xC47C50FBu, native_asgoreb_body_draw},
        {"obj_purplegradienter", EV_DRAW, 0x2BA52477u, native_purplegradienter_draw},
        {"obj_answernodule", EV_DRAW, 0x040D529Bu, native_answernodule_draw},
        {"obj_gasterblaster", EV_DRAW, 0xC8BFBD2Cu, native_gasterblaster_draw},
        {"obj_mneo_body", EV_DRAW, 0xC9FB9D0Bu, native_mneo_body_draw},
        {"obj_mettattackgen", EV_DRAW, 0xF64B4960u, native_mettattackgen_draw},
        {"obj_afterimage_asriel", EV_DRAW, 0x75617A57u, native_afterimage_draw},
        {"obj_ultimatrail", EV_DRAW, 0x88F8E0BEu, native_ultimatrail_draw},
        {"obj_ultimabullet", EV_STEP, 0x4E59A8C1u, native_ultimabullet_step},
        {"obj_ultimabullet", EV_STEP_END, 0xDD10BB22u, native_ultimabullet_endstep},
        {"obj_ultimabullet", EV_DRAW, 0x908540E7u, native_ultimabullet_draw},
        {"obj_glydeshot", EV_DRAW, 0xC51C51D6u, native_glydeshot_draw},
        {NULL, 0, 0, NULL}
    };
    /* scripts: {script, the byte code's hash, handler} */
    static const struct { const char *name; uint32_t hash; NativeFn fn; } stab[] = {
        {"draw_self_border", 0xA03D379Du, native_draw_self_border},
        {"scr_depth", 0xF5733189u, native_scr_depth},
        {"scr_npc_anim", 0xE18628EEu, native_scr_npc_anim},
        {"textdata_ja", 0xD6DA3E36u, native_textdata_ja},
        {NULL, 0, NULL}
    };
    int i;
    const char *dbg = getenv("UT_NATIVE_HASH");
    vnames_init();
    if (g_native_off) return;
    for (i = 0; i < (int)(sizeof tab / sizeof tab[0]); i++) {
        int ci;
        uint32_t h;
        if (!tab[i].obj || (ci = event_code(tab[i].obj, tab[i].slot)) < 0) continue;
        h = code_hash(ci);
        if (dbg) fprintf(stderr, "[native] %s slot %d: code %d hash %08X\n", tab[i].obj, tab[i].slot, ci, (unsigned)h);
        if (h != tab[i].hash && !(dbg && atoi(dbg) == 2)) continue;
        install(ci, tab[i].fn);
    }
    for (i = 0; i < (int)(sizeof stab / sizeof stab[0]); i++) {
        int ci;
        uint32_t h;
        if (!stab[i].name || (ci = script_code(stab[i].name)) < 0) continue;
        h = code_hash(ci);
        if (dbg) fprintf(stderr, "[native] script %s: code %d hash %08X\n", stab[i].name, ci, (unsigned)h);
        if (h != stab[i].hash && !(dbg && atoi(dbg) == 2)) continue;
        install(ci, stab[i].fn);
    }
    {
        /* spec 068: the NPCs' Begin Step on every entry with obj_townnpc_bunboy's 17 bytes - if that entry is the
         * one the handler was written for (17 bytes ending in the exit, calling the scripts' entries 116 and 111,
         * which have their handlers).  Every other entry is looked at when it first runs (native_first_run). */
        int ci = event_code("obj_townnpc_bunboy", EV_STEP_BEGIN), c1 = script_code("scr_depth"), c2 = script_code("scr_npc_anim");
        int ck = event_code("obj_whtpxlgrav", EV_OTHER(OTHER_OUTSIDE)), ordered = 1;
        CodePage *pg;
        uint32_t a, b;
        /* (the other entries only if the table is in order: a page's entries together, by their places) */
        for (i = 1; i < G.ncode && ordered; i++)
            if (G.code[i].page == G.code[i - 1].page ? G.code[i].off <= G.code[i - 1].off : G.code[i].page < G.code[i - 1].page)
                ordered = 0;
        if (ci >= 0 && g_native && g_native[ci] == native_npc_beginstep) {
            code_bounds(ci, &pg, &a, &b);
            if (b - a == sizeof npc_bs_bytes && pg->code[b - 1] == OP_EXIT && c1 == 116 && c2 == 111 &&
                g_native[c1] == native_scr_depth && g_native[c2] == native_scr_npc_anim) {
                memcpy(npc_bs_bytes, pg->code + a, sizeof npc_bs_bytes);
                npc_bs_on = ordered;
            } else g_native[ci] = NULL;
        }
        /* spec 079: every entry with the bytes of obj_whtpxlgrav's Outside Room event (if that is the one the handler was
         * written for: its hash) */
        if (ck >= 0 && g_native && g_native[ck] == native_kill_object) {
            code_bounds(ck, &pg, &a, &b);
            if (b - a <= sizeof kill_bytes && b > a && pg->code[b - 1] == OP_EXIT) {
                memcpy(kill_bytes, pg->code + a, b - a);
                kill_len = b - a;
                kill_on = ordered;
            }
        }
        if (npc_bs_on || kill_on)
            for (i = 0; i < G.ncode; i++) if (!g_native[i]) g_native[i] = native_probe;
    }
}
