/* dr.c - the retained frame.
 *
 * GameMaker draws every frame from nothing: the tile layers, every instance, the text, then (here) the whole frame was
 * compared with the last one on its way to the screen.  On a 386 those full-screen passes are most of a frame (Snowdin:
 * the tile layers' copies, the foreground tiles, the frame compare and the copy to the card ~45%).  Here the draw calls
 * of a frame are recorded instead of drawn (the Draw events still run: they hold game logic): each call becomes an op,
 * its arguments and the drawing state it reads.  At the end of the frame the ops are compared with the last drawn
 * frame's; where the view scrolled by whole pixels, the last frame is moved with it.  Only where an op differs (its old
 * place and its new one), or the scroll uncovered pixels, is anything drawn: every op that touches such a place is
 * drawn again there, in the frame's order - restricted to those places for the ops that can be drawn so exactly (fills,
 * layer copies, unrotated blits at exact power-of-two scales), whole for the others (their whole box then counts as
 * changed, so whatever lies under or over them is drawn again too).  A pixel outside the changed places is covered by
 * the same ops in the same order as in the last frame, so it keeps its value; inside them it is drawn as always.
 *
 * Whatever reads the frame or draws elsewhere (surfaces, draw_getpixel, sprites made from the screen) first draws
 * what is recorded (dr_flush); such a frame is then drawn at once.  Frames of the 320x200 modes that record text
 * glyphs or boxes (dialogue in 320x200), the Flowey fight, sharp text and several views are drawn as before.
 * -nodr: off; -drfull: every frame from its record, whole (the recording checked against direct drawing);
 * -drcheck: every frame also drawn whole into a scratch frame and compared; -drstat: a line per frame. */
#include <stddef.h>
#include "gm.h"
#include "gfx.h"
#include "fixed.h"
#include "dr.h"

int dr_rec;
int g_dr_opt = 1, g_dr_check, g_dr_stat;
int g_dr_axis = 1;                      /* -nodraxis (test): only exact blits (power-of-two scales, exact values) clipped */
int g_dr_side = 1;                      /* sideways view moves recorded (-nodrside: such frames drawn whole) */
int g_dr_relax;                         /* -drrelax (test): many changed ops alone do not make a place rest */
FILE *g_dr_log;                         /* -drlog FILE: the -drstat lines there (DOS: stderr is the screen) */
extern int g_null_render, g_ffast_on, g_ffast_active, g_w200_glyph, g_dither_alpha;
int gfx_sharp_frame(void);
int w200_active(void);
int w200_cut(void);
int dr_replaying;                       /* gfx.c / win200.c: an op is being drawn from its record (hooks stay quiet) */
int gfx_quick_sprx(int spr, const double *sub, const double *x, const double *y, const double *xs, const double *ys,
                   const double *rot, uint32_t col, const double *alpha);                     /* gfx.c */

/* ---------------------------------------------------------------- records */
typedef struct { double xo, fyo, yo; int32_t ixo, ifyo; int32_t iok; int16_t trow, th; } DrHead;   /* compared with the scroll; iok: xo,
                                                        * fyo are the whole numbers ixo, ifyo (compared as integers) */
typedef struct {
    double xs, ys, dalpha;
    uint32_t dcolor;
    int16_t font, halign, valign, cprec, ablend, tw;
} DrState;                                              /* compared as bytes (the target's rows are in the head: an op
                                                         * draws the same in frame rows wherever the 320x200 window cuts) */
#define DRF_CLIP 1          /* can be drawn restricted to rectangles, exactly */
#define DRF_DITHER 2        /* may draw dithered: matches only for scrolls by multiples of 4 */
#define DRF_BOX 4           /* x0..y1 known */
#define DRF_ANYPOS 8        /* fills the whole target with one value: the same under any scroll */
#define DRF_FIXBOX 16       /* its box is cut to the target or the view: computed anew, not moved */
#define DRF_COVER 32        /* paints some cells whole, whatever was there (op_cover) */
#define DRF_CLIPQ 64        /* a blit: DRF_CLIP not decided yet (op_clip, when it is needed) */
#define DRF_WCAP 128        /* a 320x200 white box that takes what is under it when drawn (box_plan): drawn whole */
typedef struct {
    uint8_t kind, flags;
    uint16_t len;           /* blob bytes */
    uint16_t clen;          /* the bytes compared (the head with the scroll, the rest as they are) */
    int16_t wbi;            /* a frame with 320x200 boxes: the white box (win200.c's index) this fill is, or -1 */
    uint32_t sig;           /* a few argument words: ops that differ in them are not compared further */
    uint32_t off;           /* blob in the list's arena */
    int32_t m;              /* compare(): the op it matched in the other list, or -1 */
    int32_t x0, y0, x1, y1; /* box in frame pixels, [x0, x1) x [y0, y1); not clipped to the target (an op as last frame
                             * has last frame's box moved by the scroll), except the ops that fill the target or copy
                             * a layer's part in view (DRF_FIXBOX: computed every frame) */
    int16_t ox0, oy0, ox1, oy1;   /* a battle frame's text op (fr_bt): its own box (x0.. may be the low-res fonts' union) */
} DrOp;
typedef struct {
    DrOp *op;
    int n, cap;
    uint8_t *ar;
    uint32_t used, acap;
    int valid;              /* the whole record of a drawn frame */
    int trow, tw, th;       /* its target (rows of g_fb320) */
    int bt;                 /* the 320x200 map its text rows went through, else 0 */
    int vok;                /* the first view's transform: */
    double vxs, vys, vxo, vfyo;
    uint32_t gen;           /* which recorded frame (1, 2, ..: dr_hold_epoch) */
    int16_t *pre;           /* dr_reissue: op i is PREV->op[pre[i] - 1] (NULL when unused) */
    int pcap, pre_any;
} DrList;
static DrList dls[2];
static int dcur;
#define CUR (&dls[dcur])
#define PREV (&dls[dcur ^ 1])
static uint8_t *dr_base;            /* the frame ops draw into (g_fb320; a scratch frame for -drcheck) */
/* Where most ops change every frame (Waterfall's falls, Hotland's lava: ~100 moving pieces) the record and the
 * comparison cost more than the drawing they save: such a place is drawn at once for a second, then tried again.
 * (6.28: in the battle rooms "most" is more than half of them, elsewhere two thirds as before - Toriel's fire, 35 of
 * 55-75 ops changing every frame, cost 4 M host instructions a second more recorded than drawn at once.  Only there:
 * with the half rule Core's laser room came out one picture different in the room sweep, a frame the record draws
 * otherwise than drawing at once does - not looked into) */
static int dr_rest;                 /* frames still drawn at once */
static int dr_bad;                  /* frames in a row not worth it */
static int dr_rests;                /* rests in a row (each one longer) */
static int dr_heavy;                /* recorded frames in a row that drew more than whole (dr_frame_end) */
static int rep_last, rep_ops;       /* the last compared frame's ops drawn again, and its ops */
static int fr_unmatched;            /* compare(): this frame's ops without a match */
#define DR_REST 30
/* a 320x200 frame with boxes (win200.c: the boxes moved to the screen's edge, the picture under them kept): its text is
 * recorded without win200.c's glyph hooks (they read the frame as it is drawn); the picture under each white box is
 * taken when its fill is drawn again, else kept from the last frame; a frame that win200.c will squash (its glyphs are
 * needed) is drawn whole with the hooks */
static int fr_box, fr_cmp;           /* fr_cmp: dr_frame_end draws only the changed cells of this frame */
/* a battle of the 320x200 modes (win200.c's squashed screen, its map fixed): text is drawn with each glyph row on the
 * frame row the screen shows it (g_w200_glyph 2) - recorded like any text, drawn so again; its box is the frame rows
 * that hook writes (text_box_bt), and it is drawn whole.  The low-res battle fonts place each line after the lines
 * drawn before it in the frame (win200.c w200_text_line): their ops share one box, so all are drawn when one is */
static int fr_bt;
int g_dr_battle = 1;                 /* -nodrbattle (test) */
#define DR_WB 32
static int wb_op[DR_WB];            /* white box k: its op */
static uint8_t wb_cap[DR_WB];       /* white box k: the picture under it taken this frame */
extern int g_w200_dr;
int w200_take_white(void);
int w200_follow(void);
void w200_capture_under(int k);
int w200_under_kept(int k, int pk);
void w200_copy_under_prev(int k, int pk);
int w200_will_squash(void);
void w200_glyph_mode(int mode);
static int wbc_op[DR_WB], wbc_n;    /* this frame's white boxes that may keep the last frame's picture under them */

static int fr_full;                 /* this frame: drawn at once after a flush (no comparison needed) */
static unsigned long st_frames, st_ops, st_same, st_cells, st_replayed, st_full;
static int st_draws_frame;
unsigned long dc_box, dc_cover, dc_same, dc_far, dc_exact, dc_hits;   /* -drstat: calls this frame */

/* argument blocks */
typedef DrSpr ASpr;
typedef DrSprX ASprX;
typedef struct { int bg, gid; double rl, rt, rw, rh, x, y, xs, ys, alpha; uint32_t col; int pad; } ABg;
/* dr_op_srow: compared up to xx (keys as DrSprX's: kx that of the first piece's x0), drawn from xx, y, alpha; x0, xl
 * the first and last pieces' x (boxes) */
typedef struct { int spr, kx; double sub; int ky, ka, i0, n, dx; uint32_t col; int gid; uint32_t gser; double xc, yc, ac;
                 double xx, y, alpha, x0, xl; int km, pad3; } ASRow;          /* km: kx, ky are keys */
typedef struct { RTile t; int gid, pad; } ATile;
typedef struct { double x1, y1, x2, y2; int qa, outline; uint32_t col, pad; double alpha; } ARect;   /* alpha: not compared */
typedef struct { double x1, y1, x2, y2, alpha; uint32_t c1, c2, c3, c4; int outline, pad; } ARectC;
typedef struct { int n, pad; uint32_t col, pad2; double alpha; double xy[]; } APoly;
typedef struct { int n, pad; uint32_t col, pad2; double alpha, r; double xy[]; } ADots;
typedef struct { double x1, y1, x2, y2, w, alpha; uint32_t col; int pad; } ALine;
typedef struct { double x1, y1, x2, y2, x3, y3, alpha; uint32_t c1, c2, c3; int outline; } ATri;
typedef struct { double x, y, xs, ys, rot, alpha; uint32_t col; int len; char s[]; } AText;
typedef struct { int id, w, h; uint32_t ser; double x, y, xs, ys, rot, alpha; uint32_t col; int pad; } ASurf;
typedef struct { uint32_t v; int pad; } AFill;
typedef struct { int which, nkey, narg, pad; } AComp;    /* + key bytes (compared) + AComp2 + arg bytes (not) */
typedef struct { int x0, y0, x1, y1; } AComp2;
typedef struct { DrUserFn fn; double x0, y0, x1, y1; int nkey, uflags; } AUser;   /* + key bytes; all compared */

static void *ar_room(DrList *L, uint32_t n) {
    n = (n + 7) & ~7u;
    if (L->used + n > L->acap) {
        L->acap = (L->used + n) * 2 + 4096;      /* (8 MB PCs: a few KB for most frames, more only when needed) */
        L->ar = (uint8_t *)xrealloc(L->ar, L->acap);
    }
    return L->ar + L->used;
}
/* a new op of the current list with argbytes of arguments (returned, to be filled) */
static void dr_overflow(void);
/* the head and state of the ops recorded under the current transform and target, made again only when those change
 * (each op then copies 80 bytes: on a 386 + 387 every double moved through the 387 and the row division cost more) */
static DrHead tp_h;
static DrState tp_s;
static unsigned tp_gen;
static const uint8_t *tp_pix;
static int tp_w, tp_hh, tp_ab = -1;
static int tp_key;                  /* the view at scale 1 and whole offsets: blits at scale +-1 get position keys */
static void tp_make(void) {
    extern unsigned gt_gen;
    int trow = (int)((T.pix - g_fb320) / 320), ix, iy;
    memset(&tp_h, 0, sizeof tp_h);
    memset(&tp_s, 0, sizeof tp_s);
    tp_h.xo = g_xo; tp_h.yo = g_yo; tp_h.fyo = g_yo + trow;
    tp_h.iok = dint(g_xo, &ix) && dint(g_yo, &iy) && ix > -30000 && ix < 30000 && iy > -30000 && iy < 30000;
    if (tp_h.iok) { tp_h.ixo = ix; tp_h.ifyo = iy + trow; }
    tp_h.trow = (int16_t)trow; tp_h.th = (int16_t)T.h;
    tp_s.xs = g_xs; tp_s.ys = g_ys;
    tp_s.ablend = (int16_t)g_alphablend;
    tp_s.tw = (int16_t)T.w;
    tp_gen = gt_gen; tp_pix = T.pix; tp_w = T.w; tp_hh = T.h; tp_ab = g_alphablend;
    tp_key = tp_h.iok && DBL_HI(&g_xs) == 0x3FF00000u && !DBL_LO(&g_xs) && DBL_HI(&g_ys) == 0x3FF00000u && !DBL_LO(&g_ys);
}
static void *op_new_z(int kind, uint32_t argbytes, int flags, int zero);
static void *op_new(int kind, uint32_t argbytes, int flags) { return op_new_z(kind, argbytes, flags, 1); }
/* zero 0: the caller writes every argument byte (a multiple of 8 bytes) */
static void *op_new_z(int kind, uint32_t argbytes, int flags, int zero) {
    extern unsigned gt_gen;
    DrList *L = CUR;
    uint32_t len = (uint32_t)(sizeof(DrHead) + sizeof(DrState) + argbytes);
    uint8_t *b = (uint8_t *)ar_room(L, len);
    DrOp *o;
    if (tp_gen != gt_gen || tp_pix != T.pix || tp_w != T.w || tp_hh != T.h || tp_ab != g_alphablend) tp_make();
    memcpy(b, &tp_h, sizeof tp_h);
    memcpy(b + sizeof(DrHead), &tp_s, sizeof tp_s);
    /* (to the blob's 8-byte end: a text's bytes after its string are compared too) */
    if (zero) memset(b + sizeof(DrHead) + sizeof(DrState), 0, ((len + 7) & ~7u) - (sizeof(DrHead) + sizeof(DrState)));
    /* (the drawing code never reads g_draw_color / g_draw_alpha: the builtins pass them; the font and alignment only
     * matter to text, the circle precision only to ellipses and dots - kept only there, so they do not make ops differ) */
    if (kind == DR_TEXT || kind == DR_ELL || kind == DR_DOTS) {
        DrState *s = (DrState *)(b + sizeof(DrHead));
        if (kind == DR_TEXT) { s->font = (int16_t)g_draw_font; s->halign = (int16_t)g_halign; s->valign = (int16_t)g_valign; }
        else s->cprec = (int16_t)g_circle_prec;
    }
    if (L->n == L->cap) {
        L->cap = L->cap ? L->cap * 2 : 128;
        L->op = (DrOp *)xrealloc(L->op, sizeof(DrOp) * L->cap);
    }
    o = &L->op[L->n++];
    o->kind = (uint8_t)kind;
    o->flags = (uint8_t)flags;
    o->len = (uint16_t)((len + 7) & ~7u);
    o->clen = o->len;
    o->wbi = -1;
    o->m = -1;
    o->sig = 0;
    o->off = L->used;
    L->used += o->len;
    if (__builtin_expect(L->pre_any != 0, 0)) {
        if (L->n > L->pcap) { L->pcap = L->cap; L->pre = (int16_t *)xrealloc(L->pre, sizeof(int16_t) * L->pcap); }
        L->pre[L->n - 1] = 0;
    }
    return b + sizeof(DrHead) + sizeof(DrState);
}
static void op_draw(const DrList *L, const DrOp *o);
static void dbg_args(const DrList *L, const DrOp *o);
/* dr_rec 2: the op just recorded is drawn at once; a frame of very many ops (the dust: ~1000 particles) is drawn at once
 * from the 1500th on and not kept (memory, and the comparison would only find it all changed) */
static void op_done(void) {
    /* (a frame has rarely 200 ops; recording a monster's dust up to the limit costs a 386 most of a frame) */
    if (CUR->n >= 600 || CUR->used > 128u * 1024u) { dr_overflow(); return; }
    if (dr_rec == 2) {
        DrList *L = CUR;
        dr_rec = 0;
        dr_replaying = 1;
        op_draw(L, &L->op[L->n - 1]);
        dr_replaying = 0;
        dr_rec = 2;
    }
}

/* ---- the same tests on doubles where they lie, from their bits: no 387 load or store (a double copied through the 387
 * - passed by value - costs a 386 ~50 clocks) and none of the 64-bit shifts a 386 does in several steps */
static inline int dzero_p(const double *v) { return !((DBL_HI(v) & 0x7FFFFFFFu) | DBL_LO(v)); }
/* *v == +-2^k with -2 <= k <= 2 (dpow2) */
static inline int dpow2_p(const double *v, int *k, int *neg) {
    uint32_t hi = DBL_HI(v);
    int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (DBL_LO(v) || (hi & 0xFFFFFu) || e < -2 || e > 2) return 0;
    *k = e;
    *neg = (int)(hi >> 31);
    return 1;
}
/* dfix(*v) succeeds: |v| < 2^24 and a multiple of 2^-12 (dfix_slow's test) */
static inline int dfix_ok_p(const double *v) {
    uint32_t hi = DBL_HI(v), lo = DBL_LO(v);
    int e = (int)((hi >> 20) & 0x7FF), z;
    if (!e) return !((hi << 1) | lo);
    if (e >= 1023 + 24) return 0;
    z = 1063 - e;                       /* the mantissa's low bits that must be 0 */
    if (z <= 0) return 1;
    if (z > 52) return 0;
    if (z < 32) return !(lo & ((1u << z) - 1));
    if (lo) return 0;
    return z == 32 || !(hi & ((1u << (z - 32)) - 1));
}
/* floor(*v) (dfloor_i), from the high word for |v| < 2^20 */
static inline int dfloor_p(const double *v, int *out) {
    uint32_t hi = DBL_HI(v), lo = DBL_LO(v);
    int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (e < 0) {
        if (!((hi << 1) | lo)) { *out = 0; return 1; }
        *out = (int32_t)hi < 0 ? -1 : 0;
        return 1;
    }
    if (e < 20) {
        uint32_t m = (hi & 0xFFFFFu) | 0x100000u, ip = m >> (20 - e);
        int frac = (m & ((1u << (20 - e)) - 1)) != 0 || lo != 0;
        *out = (int32_t)hi < 0 ? -(int)ip - frac : (int)ip;
        return 1;
    }
    return dfloor_i(*v, out);
}
/* *v is a whole number below 2^20 */
static inline int dint_p(const double *v, int *out) {
    uint32_t hi = DBL_HI(v), lo = DBL_LO(v), m;
    int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (e < 0) { if (!((hi << 1) | lo)) { *out = 0; return 1; } return 0; }
    if (e >= 20 || lo) return 0;
    m = (hi & 0xFFFFFu) | 0x100000u;
    if (m & ((1u << (20 - e)) - 1)) return 0;
    *out = (int32_t)hi < 0 ? -(int)(m >> (20 - e)) : (int)(m >> (20 - e));
    return 1;
}
/* !(*v >= 1) (dith's test; not a number is below) */
static inline int dlt1_p(const double *v) {
    uint32_t hi = DBL_HI(v);
    if ((int32_t)hi < 0) return 1;
    if (hi >= 0x7FF00000u) return (hi & 0xFFFFFu) || DBL_LO(v);
    return hi < 0x3FF00000u;
}
/* an int argument of blit_exact: a whole number dfix takes */
static inline int iok_(int v) { return v > -(1 << 23) && v < (1 << 23); }
/* any unrotated sprite blit is drawn within rectangles exactly: gfx.c blit_image_q walks a clipped blit's columns and
 * rows from the whole blit's first ones (each pixel gets the source pixel the whole blit gives it), a one-colour frame
 * is a fill of the box the whole blit computes.  Its values need only be ordinary numbers (finite, positions below
 * 2^20, scales from 1/16 to 2^16 - the walk's steps then stay far inside 32 bits); not while rotated text was recorded
 * (win200.c's cover marks) */
extern int g_w200_xcov;
static inline int dmid_p(const double *v) {             /* 2^-4 <= |v| < 2^16 */
    uint32_t e = (DBL_HI(v) >> 20) & 0x7FF;
    return e >= 1023 - 4 && e < 1023 + 16;
}
static inline int dsmall_p(const double *v) {           /* |v| < 2^20 (0 too) */
    return ((DBL_HI(v) >> 20) & 0x7FF) < 1023 + 20;
}
static int blit_axis_p(const double *x, const double *y, const double *xs, const double *ys, const double *rot,
                       const DrState *s, const DrHead *h) {
    return !g_w200_xcov && (!rot || dzero_p(rot)) && dmid_p(xs) && dmid_p(ys) && dmid_p(&s->xs) && dmid_p(&s->ys) &&
           dsmall_p(x) && dsmall_p(y) && dsmall_p(&h->xo) && dsmall_p(&h->yo);
}
/* blit_exact with the values where they lie; NULL: a whole number that iok_ took (or 0) */
static int blit_exact_p(const double *x, const double *y, const double *ox, const double *oy, const double *rl,
                        const double *rt, const double *rw, const double *rh, const double *xs, const double *ys,
                        const double *rot, const DrState *s, const DrHead *h) {
    int k1, n1, k2, n2, k3, n3, k4, n4;
    dc_exact++;
    if ((rot && !dzero_p(rot)) || !dpow2_p(xs, &k1, &n1) || !dpow2_p(ys, &k2, &n2) || !dpow2_p(&s->xs, &k3, &n3) ||
        !dpow2_p(&s->ys, &k4, &n4) || k1 + k3 < -2 || k1 + k3 > 2 || k2 + k4 < -2 || k2 + k4 > 2)
        return 0;
    return dfix_ok_p(x) && dfix_ok_p(y) && (!ox || dfix_ok_p(ox)) && (!oy || dfix_ok_p(oy)) && (!rl || dfix_ok_p(rl)) &&
           (!rt || dfix_ok_p(rt)) && (!rw || dfix_ok_p(rw)) && (!rh || dfix_ok_p(rh)) && dfix_ok_p(&h->xo) &&
           dfix_ok_p(&h->yo);
}
/* the blit of an op is exact when drawn restricted to a rectangle: unrotated, power-of-two scales on the target, every
 * value a multiple of 2^-12 (fixed.h): then each target pixel's source pixel is computed from its own column and row
 * by exact arithmetic (or, at scale 1, by an index), whatever the first drawn column or row */
static __attribute__((unused)) int blit_exact(double x, double y, double ox, double oy, double rl, double rt, double rw, double rh,
                      double xs, double ys, double rot, double gxs, double gys, double gxo, double gyo) {
    int k1, n1, k2, n2, k3, n3, k4, n4;
    dc_exact++;
    int64_t f;
    /* (powers of two found from the bits: no floating point, which UTNOFPU.EXE does in software) */
    if (!dzero(rot) || !dpow2(xs, &k1, &n1) || !dpow2(ys, &k2, &n2) || !dpow2(gxs, &k3, &n3) || !dpow2(gys, &k4, &n4) ||
        k1 + k3 < -2 || k1 + k3 > 2 || k2 + k4 < -2 || k2 + k4 > 2)
        return 0;
    return dfix(x, &f) && dfix(y, &f) && dfix(ox, &f) && dfix(oy, &f) && dfix(rl, &f) && dfix(rt, &f) && dfix(rw, &f) &&
           dfix(rh, &f) && dfix(gxo, &f) && dfix(gyo, &f);
}
/* a blit that certainly lands outside the target draws nothing: not recorded.  From the integer parts (no floating
 * point): ext bounds the sprite's reach from (x, y) in its own pixels (size plus origin), scales below 8, view scales
 * 1/2 .. 2 (Snowdin draws ~15 animated pieces 2000 pixels off screen every frame) */
/* v << k for a v that may be negative (|v| < 2^20, k 0 or 1): the same bits as the plain shift, without C's undefined
 * left shift of a negative value (UBSan, the item sweep 2026-11-18) */
static inline int shl_s(int v, int k) { return (int)((unsigned)v << k); }
static int far_off(double x, double y, int ext, double xs, double ys) {
    int k1, n1, k2, n2, ix, iy, gx, gy, m, sx, sy, mx, my;
    if (((dbits(xs) >> 52) & 0x7FF) > 1025 || ((dbits(ys) >> 52) & 0x7FF) > 1025) return 0;   /* |scale| >= 8, inf, nan */
    if (!dpow2(g_xs, &k1, &n1) || !dpow2(g_ys, &k2, &n2) || n1 || n2 || k1 < -1 || k1 > 1 || k2 < -1 || k2 > 1) return 0;
    if (!dfloor_i(x, &ix) || !dfloor_i(y, &iy) || !dfloor_i(g_xo, &gx) || !dfloor_i(g_yo, &gy)) return 0;
    if (ix < -100000 || ix > 100000 || iy < -100000 || iy > 100000 || ext < 0 || ext > 100000) return 0;
    m = ext * 8 + 4;
    sx = (k1 >= 0 ? shl_s(ix, k1) : ix >> 1) + gx;
    sy = (k2 >= 0 ? shl_s(iy, k2) : iy >> 1) + gy;
    mx = (k1 >= 0 ? m << k1 : (m >> 1) + 1) + 4;
    my = (k2 >= 0 ? m << k2 : (m >> 1) + 1) + 4;
    return sx + mx < 0 || sx - mx > T.w || sy + my < 0 || sy - my > T.h;
}

static int dith(double alpha) { return DITHER_ALPHA && !(alpha >= 1.0); }
static inline int dith_p(const double *alpha) { return DITHER_ALPHA && dlt1_p(alpha); }
static int iabs_(int v) { return v < 0 ? -v : v; }

static uint32_t gfx_ser(int gid) {
    extern uint32_t gfx_serial(int gid);
    return gid >= 0 ? gfx_serial(gid) : 0;
}

/* the graphic of sprite spr's frame sub (as frame_of picks it), -1 if none */
static int spr_gid(int spr, double sub) {
    Sprite *s = (spr >= 0 && spr < G.nspr) ? &G.spr[spr] : NULL;
    int f;
    if (!s || s->nframes <= 0 || !(sub > -1e9 && sub < 1e9)) return -1;
    if (!dfloor_i(sub, &f)) f = (int)floor(sub);
    f %= s->nframes;
    if (f < 0) f += s->nframes;
    return s->frames[f];
}
/* the view transform's integer parts for far_off, worked out again only when it changes */
extern unsigned gt_gen;                  /* gfx.c: changes with every new transform */
static int vt_ok, vt_k1, vt_k2, vt_gx, vt_gy;
static unsigned vt_gen;
static int vt_get(void) {
    if (vt_gen != gt_gen) {
        int n1, n2;
        vt_gen = gt_gen;
        vt_ok = dpow2(g_xs, &vt_k1, &n1) && dpow2(g_ys, &vt_k2, &n2) && !n1 && !n2 && vt_k1 >= -1 && vt_k1 <= 1 &&
                vt_k2 >= -1 && vt_k2 <= 1 && dfloor_i(g_xo, &vt_gx) && dfloor_i(g_yo, &vt_gy) &&
                vt_gx > -100000 && vt_gx < 100000 && vt_gy > -100000 && vt_gy < 100000;
    }
    return vt_ok;
}
/* the integer part of v (truncated: within 1 of floor), from its high word alone, |v| < 2^20; 0: not such a value */
static inline int hi_int(const double *v, int *out) {
    uint32_t hi = DBL_HI(v);
    int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (e < 0) { *out = 0; return 1; }
    if (e >= 20) return 0;
    *out = (int)(((hi & 0xFFFFFu) | 0x100000u) >> (20 - e));
    if ((int32_t)hi < 0) *out = -*out;
    return 1;
}
/* far_off with the reach ext already an integer and the transform's parts cached (32-bit work only) */
static int far_off_i(double x, double y, int ext, double xs, double ys) {
    int ix, iy, m, sx, sy, mx, my;
    dc_far++;
    if (!vt_get()) return 0;
    if (((DBL_HI(&xs) >> 20) & 0x7FF) > 1025 || ((DBL_HI(&ys) >> 20) & 0x7FF) > 1025) return 0;
    if (!hi_int(&x, &ix) || !hi_int(&y, &iy)) return 0;
    if (ext < 0 || ext > 100000) return 0;
    m = ext * 8 + 6;
    sx = (vt_k1 >= 0 ? shl_s(ix, vt_k1) : ix >> 1) + vt_gx;
    sy = (vt_k2 >= 0 ? shl_s(iy, vt_k2) : iy >> 1) + vt_gy;
    mx = (vt_k1 >= 0 ? m << vt_k1 : (m >> 1) + 1) + 4;
    my = (vt_k2 >= 0 ? m << vt_k2 : (m >> 1) + 1) + 4;
    return sx + mx < 0 || sx - mx > T.w || sy + my < 0 || sy - my > T.h;
}
/* gfx.c: a turned sprite drawn at once whose pixels cannot reach the target (far_off_i's reach: any angle, scales below
 * 8) - nothing to draw, so its transform need not be made (Asgore's shattered MERCY button: 22 turning pieces fallen far
 * below the battle, ~1.4 ms each of a 386's frame without a 387) */
int dr_far_turned(int spr, const double *x, const double *y, const double *xs, const double *ys) {
    const Sprite *sp = &G.spr[spr];
    return far_off_i(*x, *y, sp->w + sp->h + iabs_(sp->ox) + iabs_(sp->oy) + 2, *xs, *ys);
}
/* |v| <= 1, from its bits */
static inline int dabs_le1(const double *v) {
    uint32_t hi = DBL_HI(v) & 0x7FFFFFFFu;
    return hi < 0x3FF00000u || (hi == 0x3FF00000u && DBL_LO(v) == 0);
}
static inline int dzero_b(const double *v) { return !((DBL_HI(v) & 0x7FFFFFFFu) | DBL_LO(v)); }
/* far_off_i for an unrotated sprite at a scale of at most 1 (either sign): its pixels lie within rx, ry of (x, y)
 * (far_off_i's reach is good for any scale below 8 and any angle: the falls of Waterfall, 40-60 pixels off the frame,
 * were recorded, compared and boxed every frame) */
static int far_off_u(const double *x, const double *y, int rx, int ry) {
    int ix, iy, sx, sy, mx, my;
    dc_far++;
    if (!vt_get()) return 0;
    if (!hi_int(x, &ix) || !hi_int(y, &iy)) return 0;
    if (rx < 0 || ry < 0 || rx > 100000 || ry > 100000) return 0;
    rx += 2;                                           /* (ix, iy: within 1 of x, y) */
    ry += 2;
    sx = (vt_k1 >= 0 ? shl_s(ix, vt_k1) : ix >> 1) + vt_gx;
    sy = (vt_k2 >= 0 ? shl_s(iy, vt_k2) : iy >> 1) + vt_gy;
    mx = (vt_k1 >= 0 ? rx << vt_k1 : (rx >> 1) + 1) + 4;
    my = (vt_k2 >= 0 ? ry << vt_k2 : (ry >> 1) + 1) + 4;
    return sx + mx < 0 || sx - mx > T.w || sy + my < 0 || sy - my > T.h;
}
/* the frame a sub-image index draws (frame_of): sub as that whole number, so that ops showing the same frame match (an
 * animation at a speed below 1 shows each frame several steps: Waterfall's ~100 pieces); the same frame is drawn */
static inline void sub_frame(const Sprite *sp, double *sub) {
    int f;
    if (sp->nframes > 0 && dfloor_p(sub, &f)) {
        f %= sp->nframes;
        if (f < 0) f += sp->nframes;
        *sub = f;
    }
}
/* per sprite: its pixels' reach from the origin at scale 1, unrotated (far_off_u), made when first needed */
static int32_t *spr_reach;           /* rx << 16 | ry, -1 = not made */
static int spr_reach_n;
static inline int32_t sprite_reach(int spr, const Sprite *sp) {
    if (spr >= spr_reach_n) {
        int k, n = G.nspr;
        spr_reach = (int32_t *)xrealloc(spr_reach, sizeof(int32_t) * (size_t)n);
        for (k = spr_reach_n; k < n; k++) spr_reach[k] = -1;
        spr_reach_n = n;
    }
    if (spr_reach[spr] < 0) {
        int ax = iabs_(sp->ox), bx = iabs_(sp->w - sp->ox), ay = iabs_(sp->oy), by = iabs_(sp->h - sp->oy);
        int rx = ax > bx ? ax : bx, ry = ay > by ? ay : by;
        spr_reach[spr] = rx < 0 || ry < 0 || rx > 30000 || ry > 30000 ? 0x7FFF7FFF : (int32_t)((rx << 16) | ry);
    }
    return spr_reach[spr];
}
static inline void dcopy_(double *d, const double *s) {      /* (integer moves: no 387 load / store) */
    ((DBits *)d)->w[0] = ((const DBits *)s)->w[0];
    ((DBits *)d)->w[1] = ((const DBits *)s)->w[1];
}
/* *v as 32.32 fixed point rounded down - *ip the whole part (floor), *f the fraction's top 32 bits, *more: bits below
 * them (*v then lies strictly between that and 2^-32 more; else it is that) - for finite |*v| < 2^20; 0 if not */
static int dsplit(const double *v, int32_t *ip, uint32_t *f, int *more) {
    uint32_t hi = DBL_HI(v), lo = DBL_LO(v), mh, qh, ql;
    int e = (int)((hi >> 20) & 0x7FF), s, m;
    if (!e) {
        if ((hi << 1) | lo) return 0;                  /* (subnormal) */
        *ip = 0; *f = 0; *more = 0;
        return 1;
    }
    e -= 1023;
    if (e >= 20) return 0;
    mh = (hi & 0xFFFFFu) | 0x100000u;                  /* |v| * 2^32 = (mh:lo) >> s */
    s = 20 - e;
    if (s >= 53) { qh = 0; ql = 0; m = 1; }
    else if (s >= 32) { qh = 0; ql = mh >> (s - 32); m = lo != 0 || (s > 32 && (mh & ((1u << (s - 32)) - 1)) != 0); }
    else { qh = mh >> s; ql = (lo >> s) | (mh << (32 - s)); m = (lo & ((1u << s) - 1)) != 0; }
    if (hi >> 31) {
        /* -(Q + d), 0 <= d < 1 unit: -Q, or one unit below it when d > 0 */
        uint32_t nl = ~ql + 1u, nh = ~qh + (ql == 0);
        if (m) { if (!nl) nh--; nl--; }
        qh = nh; ql = nl;
    }
    *ip = (int32_t)qh; *f = ql; *more = m;
    return 1;
}
/* t = *v - 0.5: 2 floor(t) + (t not whole) in *k - what floor(t) and ceil(t) both follow from - when t is whole or at
 * least 2^-30 from the nearest whole number (the blit's own sums of t with whole numbers then round to the same
 * floor and ceiling); 0 if not */
static int dhalf_key_slow(const double *v, int32_t *k);
static inline __attribute__((always_inline)) int dhalf_key(const double *v, int32_t *k) {
    /* (a whole number x, most positions: t = x - 0.5, floor x - 1, not whole) */
    uint32_t hi = DBL_HI(v), lo = DBL_LO(v), m;
    int e = (int)((hi >> 20) & 0x7FF) - 1023;
    if (!lo && e >= 0 && e < 20) {
        m = (hi & 0xFFFFFu) | 0x100000u;
        if (!(m & ((1u << (20 - e)) - 1))) {
            int ix = (int)(m >> (20 - e));
            *k = 2 * ((int32_t)hi < 0 ? -ix : ix) - 1;
            return 1;
        }
    }
    if (!((hi << 1) | lo)) { *k = -1; return 1; }
    return dhalf_key_slow(v, k);
}
static int dhalf_key_slow(const double *v, int32_t *k) {
    int32_t ip;
    uint32_t f;
    int more;
    if (!dsplit(v, &ip, &f, &more)) return 0;
    if (f < 0x80000000u) ip--;
    f -= 0x80000000u;
    if (!f && !more) { *k = 2 * ip; return 1; }
    if (f < 4u || f > 0xFFFFFFFBu) return 0;
    *k = 2 * ip + 1;
    return 1;
}
/* what a sprite blit does with its alpha (gfx.c blit_image_q, draw_solid: nothing at <= 1/64, else a256 = (int)(alpha *
 * 256 + 0.5), 256 from 252 on or without blending): -1 nothing, else a256; 0 if not sure (then compared as it is) */
static int alpha_key(const double *v, int *k) {
    int32_t ip;
    uint32_t f, w;
    int more, a;
    if (DBL_HI(v) == 0x3FF00000u && !DBL_LO(v)) { *k = 256; return 1; }   /* (1.0, done()) */
    if (!dsplit(v, &ip, &f, &more)) return 0;
    if (ip < 0 || (ip == 0 && (f < (1u << 26) || (f == (1u << 26) && !more)))) { *k = -1; return 1; }
    if (ip >= 1) { *k = 256; return 1; }                   /* (> 1: a256 > 256) */
    /* alpha * 256 + 0.5 = (f >> 24) + ((f << 8) + 2^31) / 2^32: its fraction w, 2^-24 of a unit uncertain with more */
    a = (int)(f >> 24);
    w = (f << 8) + 0x80000000u;
    if (w < 0x80000000u) a++;
    if (!(!w && !more) && (w < (1u << 12) || w > 0xFFFFFFFFu - (1u << 12))) return 0;
    if (a >= 252 || !g_alphablend) a = 256;
    *k = a;
    return 1;
}
void dr_op_sprx(DrSprX *in) {
    ASprX *a;
    const Sprite *sp = &G.spr[in->spr];
    int fl = DRF_CLIPQ, f;
    if (dzero_b(&in->rot) && dabs_le1(&in->xs) && dabs_le1(&in->ys)) {
        int32_t r = sprite_reach(in->spr, sp);
        if (far_off_u(&in->x, &in->y, r >> 16, r & 0xFFFF)) return;
    } else if (far_off_i(in->x, in->y, sp->w + sp->h + iabs_(sp->ox) + iabs_(sp->oy) + 2, in->xs, in->ys)) return;
    /* the frame drawn (sub_frame), as the whole number it is, and its graphic (spr_gid) */
    if (sp->nframes > 0 && dfloor_p(&in->sub, &f) && f > -(1 << 20) && f < (1 << 20)) {
        if ((unsigned)f >= (unsigned)sp->nframes) { f %= sp->nframes; if (f < 0) f += sp->nframes; }
        ((DBits *)&in->sub)->w[0] = 0;
        ((DBits *)&in->sub)->w[1] = int_dhi(f);
        in->gid = sp->frames[f];
    } else {
        sub_frame(sp, &in->sub);
        in->gid = spr_gid(in->spr, in->sub);
    }
    if (dith_p(&in->alpha)) fl |= DRF_DITHER;
    in->gser = gfx_ser(in->gid);
    in->pad2 = 0;
    a = (ASprX *)op_new_z(DR_SPRX, sizeof(ASprX), fl, 0);    /* (tp_key: this op's transform) */
    /* compared by where the pixels go (dr.h): scale +-1 both ways, unrotated, the view at scale 1 and whole offsets */
    {
        int32_t kx, ky;
        uint32_t xh = DBL_HI(&in->xs) & 0x7FFFFFFFu, yh = DBL_HI(&in->ys) & 0x7FFFFFFFu;
        if (tp_key && xh == 0x3FF00000u && !DBL_LO(&in->xs) && yh == 0x3FF00000u && !DBL_LO(&in->ys) && dzero_p(&in->rot) &&
            dhalf_key(&in->x, &kx) && dhalf_key(&in->y, &ky)) {
            in->kx = kx; in->ky = ky;
            in->pad2 = 1;                      /* (key mode: kx, ky are where the frame's pixels go) */
            ((DBits *)&in->xc)->w[0] = ((DBits *)&in->xc)->w[1] = 0;
            ((DBits *)&in->yc)->w[0] = ((DBits *)&in->yc)->w[1] = 0;
        } else {
            in->kx = in->ky = 0;
            dcopy_(&in->xc, &in->x);
            dcopy_(&in->yc, &in->y);
        }
    }
    {
        int ka;
        if (DBL_HI(&in->alpha) == 0x3FF00000u && !DBL_LO(&in->alpha)) in->ka = 256;
        else if (!alpha_key(&in->alpha, &ka)) { in->ka = -3; dcopy_(&in->ac, &in->alpha); goto ac_set; }
        else in->ka = ka;
        ((DBits *)&in->ac)->w[0] = ((DBits *)&in->ac)->w[1] = 0;
    ac_set:;
    }
    *a = *in;
    CUR->op[CUR->n - 1].clen = (uint16_t)(sizeof(DrHead) + sizeof(DrState) + offsetof(ASprX, x));
    op_done();
}
void dr_op_srow(int spr, double sub, double xx, int i0, int n, int dx, double y, uint32_t col, double alpha) {
    ASRow *a;
    const Sprite *sp;
    int fl = DRF_CLIPQ, f, ka;
    int32_t kx, kl, ky;
    double x0, xl;
    if (n <= 0 || spr < 0 || spr >= G.nspr) return;
    sp = &G.spr[spr];
    x0 = (double)i0 * dx + xx;
    xl = (double)(i0 + n - 1) * dx + xx;
    a = (ASRow *)op_new(DR_SROW, sizeof(ASRow), fl);
    a->spr = spr;
    a->sub = sub;
    if (sp->nframes > 0 && dfloor_p(&a->sub, &f) && f > -(1 << 20) && f < (1 << 20)) {
        if ((unsigned)f >= (unsigned)sp->nframes) { f %= sp->nframes; if (f < 0) f += sp->nframes; }
        ((DBits *)&a->sub)->w[0] = 0;
        ((DBits *)&a->sub)->w[1] = int_dhi(f);
        a->gid = sp->frames[f];
    } else {
        sub_frame(sp, &a->sub);
        a->gid = spr_gid(spr, a->sub);
    }
    a->gser = gfx_ser(a->gid);
    a->i0 = i0; a->n = n; a->dx = dx; a->col = col;
    a->xx = xx; a->y = y; a->alpha = alpha; a->x0 = x0; a->xl = xl;
    if (dith_p(&alpha)) CUR->op[CUR->n - 1].flags |= DRF_DITHER;
    if (tp_key && dhalf_key(&x0, &kx) && dhalf_key(&xl, &kl) &&
        kl == kx + 2 * (n - 1) * dx && dhalf_key(&y, &ky)) {
        a->kx = kx; a->ky = ky;            /* (xc, yc: 0 from op_new) */
        a->km = 1;
    } else {
        a->kx = a->ky = 0;
        dcopy_(&a->xc, &xx);
        dcopy_(&a->yc, &y);
    }
    if (alpha_key(&alpha, &ka)) a->ka = ka;
    else { a->ka = -3; dcopy_(&a->ac, &alpha); }
    CUR->op[CUR->n - 1].clen = (uint16_t)(sizeof(DrHead) + sizeof(DrState) + offsetof(ASRow, xx));
    op_done();
}
void dr_op_spr(DrSpr *in) {
    int irl, irt, irw, irh, iox, ioy;
    if (dfloor_i(in->rl, &irl) && dfloor_i(in->rt, &irt) && dfloor_i(in->rw, &irw) && dfloor_i(in->rh, &irh) &&
        dfloor_i(in->ox, &iox) && dfloor_i(in->oy, &ioy) && irw >= 0 && irh >= 0 && irw < 20000 && irh < 20000 &&
        far_off_i(in->x, in->y, iabs_(irl) + iabs_(irt) + irw + irh + iabs_(iox) + iabs_(ioy) + 2, in->xs, in->ys))
        return;
    {
        ASpr *a;
        int fl = DRF_CLIPQ | (dith_p(&in->alpha) ? DRF_DITHER : 0);
        if (in->spr >= 0 && in->spr < G.nspr) sub_frame(&G.spr[in->spr], &in->sub);
        in->ext = 0;
        in->gid = spr_gid(in->spr, in->sub);
        in->gser = gfx_ser(in->gid);
        in->pad2 = 0;
        a = (ASpr *)op_new(DR_SPR, sizeof(ASpr), fl);
        *a = *in;
        op_done();
    }
}
void dr_op_bg(int bg, double rl, double rt, double rw, double rh, double x, double y, double xs, double ys,
              uint32_t col, double alpha) {
    ABg *a;
    int fl = 0;
    fl |= DRF_CLIPQ;
    if (dith(alpha)) fl |= DRF_DITHER;
    a = (ABg *)op_new(DR_BG, sizeof(ABg), fl);
    a->bg = bg; a->gid = (bg >= 0 && bg < G.nbg) ? G.bg[bg].gfx : -1;
    a->rl = rl; a->rt = rt; a->rw = rw; a->rh = rh; a->x = x; a->y = y; a->xs = xs; a->ys = ys; a->alpha = alpha; a->col = col;
    op_done();
}
void dr_op_tile(const RTile *t) {
    ATile *a;
    int fl = 0;
    fl |= DRF_CLIPQ;
    if (dith(t->alpha)) fl |= DRF_DITHER;
    a = (ATile *)op_new(DR_TILE, sizeof(ATile), fl);
    a->t = *t;
    a->t.depth = 0;                     /* (not drawn from: the order of the ops holds it) */
    a->t.id = 0;
    a->gid = (t->bg >= 0 && t->bg < G.nbg) ? G.bg[t->bg].gfx : -1;
    op_done();
}
/* what a fill's alpha does (gfx.c prim_rect -> fill_fb_box): -1 nothing, 256 opaque, else the blend's a256 - or with
 * dithering only its threshold a256 >> 4 (a fading overlay is then the same op for 16 steps of its alpha) */
static int fill_qa(double alpha) {
    int a;
    if (alpha <= 1.0 / 64) return -1;
    a = (int)(alpha * 256 + 0.5);
    if (a >= 252 || !g_alphablend) return 256;
    return DITHER_ALPHA ? (a >> 4) << 4 : a;
}
void dr_op_rect(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline) {
    int qa = fill_qa(alpha);
    ARect *a = (ARect *)op_new(DR_RECT, sizeof(ARect), DRF_CLIP | (dith(alpha) ? DRF_DITHER : 0) |
                               (qa == 256 && !outline ? DRF_COVER : 0));
    DrOp *o = &CUR->op[CUR->n - 1];
    a->x1 = x1; a->y1 = y1; a->x2 = x2; a->y2 = y2; a->alpha = alpha; a->col = col; a->outline = outline; a->qa = qa;
    o->clen = (uint16_t)(sizeof(DrHead) + sizeof(DrState) + offsetof(ARect, alpha));
    if (fr_box) {
        /* (win200.c recorded a white box for this fill just now, in prim_rect's dry run) */
        int k = w200_take_white();
        if (k >= 0 && k < DR_WB) { o->wbi = (int16_t)k; wb_op[k] = CUR->n - 1; }
    }
    op_done();
}
void dr_op_rectc(double x1, double y1, double x2, double y2, uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4,
                 double alpha, int outline) {
    ARectC *a = (ARectC *)op_new(DR_RECTC, sizeof(ARectC), dith(alpha) ? DRF_DITHER : 0);
    a->x1 = x1; a->y1 = y1; a->x2 = x2; a->y2 = y2; a->alpha = alpha; a->c1 = c1; a->c2 = c2; a->c3 = c3; a->c4 = c4;
    a->outline = outline;
    op_done();
}
void dr_op_poly(const double *x, const double *y, int n, uint32_t col, double alpha) {
    APoly *a;
    int i;
    if (n > 64) n = 64;
    if (n < 0) n = 0;
    a = (APoly *)op_new(DR_POLY, (uint32_t)(sizeof(APoly) + sizeof(double) * 2 * n), dith(alpha) ? DRF_DITHER : 0);
    a->n = n; a->col = col; a->alpha = alpha;
    for (i = 0; i < n; i++) { a->xy[2 * i] = x[i]; a->xy[2 * i + 1] = y[i]; }
    op_done();
}
/* (spans, like a filled ellipse's: clippable) */
void dr_op_dots(const double *xy, int n, double r, uint32_t col, double alpha) {
    ADots *a;
    if (n > 256) n = 256;
    if (n < 0) n = 0;
    a = (ADots *)op_new(DR_DOTS, (uint32_t)(sizeof(ADots) + sizeof(double) * 2 * n), DRF_CLIP | (dith(alpha) ? DRF_DITHER : 0));
    a->n = n; a->col = col; a->alpha = alpha; a->r = r;
    memcpy(a->xy, xy, sizeof(double) * 2 * n);
    op_done();
}
void dr_op_line(double x1, double y1, double x2, double y2, uint32_t col, double alpha) {
    ALine *a = (ALine *)op_new(DR_LINE, sizeof(ALine), dith(alpha) ? DRF_DITHER : 0);
    a->x1 = x1; a->y1 = y1; a->x2 = x2; a->y2 = y2; a->w = 1; a->alpha = alpha; a->col = col;
    op_done();
}
void dr_op_linew(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha) {
    ALine *a = (ALine *)op_new(DR_LINEW, sizeof(ALine), dith(alpha) ? DRF_DITHER : 0);
    a->x1 = x1; a->y1 = y1; a->x2 = x2; a->y2 = y2; a->w = w; a->alpha = alpha; a->col = col;
    op_done();
}
int g_dr_ellclip = 1;                   /* -nodrellclip (test): filled ellipses drawn whole again */
void dr_op_ellipse(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline) {
    /* a filled ellipse is clippable: fill_poly_fb makes each row's span from the edges alone and hspan cuts it to the
     * rectangle, so a pixel inside is the same as when drawn whole.  Drawn whole, the snow puzzle's 400 overlapping
     * dots spread every change over the whole block (each dot's box changed, so its neighbours were drawn again ...)
     * (outlines: prim_line's points do not see the rectangle - whole as before; outline 2, the simplified snow dots,
     * are spans too) */
    ARect *a = (ARect *)op_new(DR_ELL, sizeof(ARect), (dith(alpha) ? DRF_DITHER : 0) | (outline != 1 && g_dr_ellclip ? DRF_CLIP : 0));
    a->x1 = x1; a->y1 = y1; a->x2 = x2; a->y2 = y2; a->alpha = alpha; a->col = col; a->outline = outline;
    op_done();
}
void dr_op_point(double x, double y, uint32_t col, double alpha) {
    ARect *a = (ARect *)op_new(DR_POINT, sizeof(ARect), DRF_CLIP | (dith(alpha) ? DRF_DITHER : 0));
    a->x1 = x; a->y1 = y; a->alpha = alpha; a->col = col;
    op_done();
}
void dr_op_tri(double x1, double y1, double x2, double y2, double x3, double y3, uint32_t c1, uint32_t c2, uint32_t c3,
               double alpha, int outline) {
    ATri *a = (ATri *)op_new(DR_TRI, sizeof(ATri), dith(alpha) ? DRF_DITHER : 0);
    a->x1 = x1; a->y1 = y1; a->x2 = x2; a->y2 = y2; a->x3 = x3; a->y3 = y3; a->alpha = alpha;
    a->c1 = c1; a->c2 = c2; a->c3 = c3; a->outline = outline;
    op_done();
}
void dr_op_clear(uint32_t col, double alpha) {
    ARect *a = (ARect *)op_new(DR_CLEAR, sizeof(ARect), DRF_CLIP | DRF_ANYPOS | DRF_FIXBOX | DRF_COVER);
    a->alpha = alpha; a->col = col;
    op_done();
}
/* (the doubles where the caller has them: copied as bytes, not through the 387) */
void dr_op_text_p(const double *x, const double *y, const char *s, const double *xs, const double *ys, const double *rot,
                  uint32_t col, const double *alpha) {
    int n = (int)strlen(s);
    AText *a = (AText *)op_new(DR_TEXT, (uint32_t)(sizeof(AText) + n + 1), DRF_CLIPQ | (dith_p(alpha) ? DRF_DITHER : 0));
    memcpy(&a->x, x, 8); memcpy(&a->y, y, 8); memcpy(&a->xs, xs, 8); memcpy(&a->ys, ys, 8); memcpy(&a->rot, rot, 8);
    memcpy(&a->alpha, alpha, 8);
    a->col = col; a->len = n;
    memcpy(a->s, s, (size_t)n + 1);
    op_done();
}
struct DrRun { int n, capn; uint32_t bytes, capb; DrOp *ops; uint8_t *ar; };
void dr_pos(int *n, uint32_t *used) { *n = CUR->n; *used = CUR->used; }
DrRun *dr_run_save(DrRun *r, int n0, uint32_t u0) {
    DrList *L = CUR;
    int n = L->n - n0, k;
    uint32_t b = L->used - u0;
    if (!r) r = (DrRun *)xcalloc(1, sizeof *r);
    if (n > r->capn) { r->capn = n + 16; r->ops = (DrOp *)xrealloc(r->ops, sizeof(DrOp) * (size_t)r->capn); }
    if (b > r->capb) { r->capb = b + 1024; r->ar = (uint8_t *)xrealloc(r->ar, r->capb); }
    if (n) memcpy(r->ops, L->op + n0, sizeof(DrOp) * (size_t)n);   /* (an empty run: no copy - the arrays may be NULL) */
    for (k = 0; k < n; k++) r->ops[k].off -= u0;
    if (b) memcpy(r->ar, L->ar + u0, b);
    r->n = n; r->bytes = b;
    return r;
}
/* (the limits op_done keeps: no op of the run would overflow the list there; dr_rec 1 - op_done draws nothing) */
int dr_run_put(const DrRun *r) {
    DrList *L = CUR;
    int k;
    if (!r || dr_rec != 1 || L->n + r->n >= 600 || L->used + r->bytes > 128u * 1024u) return 0;
    ar_room(L, r->bytes);
    if (L->n + r->n > L->cap) {
        while (L->n + r->n > L->cap) L->cap = L->cap ? L->cap * 2 : 128;
        L->op = (DrOp *)xrealloc(L->op, sizeof(DrOp) * L->cap);
    }
    if (r->bytes) memcpy(L->ar + L->used, r->ar, r->bytes);
    if (__builtin_expect(L->pre_any != 0, 0)) {
        if (L->n + r->n > L->pcap) { L->pcap = L->cap; L->pre = (int16_t *)xrealloc(L->pre, sizeof(int16_t) * L->pcap); }
        if (r->n) memset(L->pre + L->n, 0, sizeof(int16_t) * (size_t)r->n);
    }
    for (k = 0; k < r->n; k++) { DrOp *o = &L->op[L->n++]; *o = r->ops[k]; o->off += L->used; }
    L->used += r->bytes;
    return 1;
}
int dr_run_same(const DrRun *r, int n0, uint32_t u0) {
    DrList *L = CUR;
    int k;
    if (!r || L->n - n0 != r->n || L->used - u0 != r->bytes || memcmp(L->ar + u0, r->ar, r->bytes)) return 0;
    for (k = 0; k < r->n; k++) {
        const DrOp *a = &L->op[n0 + k], *b = &r->ops[k];
        if (a->kind != b->kind || a->flags != b->flags || a->len != b->len || a->clen != b->clen || a->wbi != b->wbi ||
            a->sig != b->sig || a->m != b->m || a->off - u0 != b->off) return 0;
    }
    return 1;
}
void dr_op_text(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha) {
    dr_op_text_p(&x, &y, s, &xs, &ys, &rot, col, &alpha);
}
void dr_op_surf(int id, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha) {
    extern uint32_t surface_serial(int id);
    ASurf *a;
    int fl = dith(alpha) ? DRF_DITHER : 0;
    int w = surface_w(id), h = surface_h(id);
    fl |= DRF_CLIPQ;
    a = (ASurf *)op_new(DR_SURF, sizeof(ASurf), fl);
    a->id = id; a->w = w; a->h = h; a->ser = surface_serial(id);
    a->x = x; a->y = y; a->xs = xs; a->ys = ys; a->rot = rot; a->alpha = alpha; a->col = col;
    op_done();
}
void dr_op_user(DrUserFn fn, const void *key, int nkey, double x0, double y0, double x1, double y1, int flags) {
    AUser *a;
    int fl = ((flags & DRU_CLIP) ? DRF_CLIPQ : 0) | (((flags & DRU_BLEND) && DITHER_ALPHA) ? DRF_DITHER : 0);
    if (!fn || nkey < 0 || nkey > 4096) return;
    a = (AUser *)op_new(DR_USER, (uint32_t)(sizeof(AUser) + nkey), fl);     /* (zeroed: the padding compares equal) */
    a->fn = fn;
    a->x0 = x0; a->y0 = y0; a->x1 = x1; a->y1 = y1;
    a->nkey = nkey; a->uflags = flags;
    if (nkey) memcpy(a + 1, key, (size_t)nkey);
    op_done();
}
void dr_op_fill(uint8_t v) {
    AFill *a = (AFill *)op_new(DR_FILL, sizeof(AFill), DRF_CLIP | DRF_ANYPOS | DRF_FIXBOX | DRF_COVER);
    a->v = v;
    op_done();
}
void dr_op_comp(int which, const void *key, int nkey, const void *arg, int narg, int x0, int y0, int x1, int y1) {
    uint32_t nk = (uint32_t)((nkey + 7) & ~7), na = (uint32_t)((narg + 7) & ~7);
    AComp *a = (AComp *)op_new(DR_COMP, (uint32_t)(sizeof(AComp) + nk + sizeof(AComp2) + na), DRF_CLIP | DRF_FIXBOX | DRF_COVER);
    AComp2 *b = (AComp2 *)((uint8_t *)(a + 1) + nk);
    DrOp *o = &CUR->op[CUR->n - 1];
    a->which = which; a->nkey = nkey; a->narg = narg;
    memcpy((uint8_t *)(a + 1), key, (size_t)nkey);
    b->x0 = x0; b->y0 = y0; b->x1 = x1; b->y1 = y1;
    memcpy((uint8_t *)(b + 1), arg, (size_t)narg);
    /* compared: the key (what the layer's pixels are) and the transform (where the room is); not where the copy starts
     * (the view's place: it moves with the scroll) */
    o->clen = (uint16_t)(sizeof(DrHead) + sizeof(DrState) + sizeof(AComp) + nk);
    op_done();
}

/* ---------------------------------------------------------------- drawing an op */
static void st_set(const uint8_t *b) {
    const DrHead *h = (const DrHead *)b;
    const DrState *s = (const DrState *)(b + sizeof(DrHead));
    if (DBL_LO(&g_xo) != DBL_LO(&h->xo) || DBL_HI(&g_xo) != DBL_HI(&h->xo) || DBL_LO(&g_yo) != DBL_LO(&h->yo) ||
        DBL_HI(&g_yo) != DBL_HI(&h->yo) || DBL_LO(&g_xs) != DBL_LO(&s->xs) || DBL_HI(&g_xs) != DBL_HI(&s->xs) ||
        DBL_LO(&g_ys) != DBL_LO(&s->ys) || DBL_HI(&g_ys) != DBL_HI(&s->ys))
        gfx_set_transform(s->xs, s->ys, h->xo, h->yo);
    g_draw_font = s->font; g_halign = s->halign; g_valign = s->valign;
    g_circle_prec = s->cprec; g_alphablend = s->ablend;
    T.pix = dr_base + h->trow * 320;
    T.w = s->tw;
    T.h = h->th;
}
static void op_draw(const DrList *L, const DrOp *o) {
    const uint8_t *b = L->ar + o->off;
    const void *p = b + sizeof(DrHead) + sizeof(DrState);
    st_set(b);
    switch (o->kind) {
    case DR_SPR: {
        const ASpr *a = (const ASpr *)p;
        if (a->ext) { draw_sprite_ext(a->spr, a->sub, a->x, a->y, a->xs, a->ys, a->rot, a->col, a->alpha); break; }
        draw_sprite_general(a->spr, a->sub, a->rl, a->rt, a->rw, a->rh, a->x, a->y, a->ox, a->oy, a->xs, a->ys, a->rot,
                            a->col, a->alpha);
        break;
    }
    case DR_SPRX: {
        const ASprX *a = (const ASprX *)p;
        if (a->pad2 && a->col == 0xFFFFFF && a->ka >= -1 && DBL_HI(&a->xs) == 0x3FF00000u && !DBL_LO(&a->xs) &&
            DBL_HI(&a->ys) == 0x3FF00000u && !DBL_LO(&a->ys)) {
            /* at scale 1, its whole-pixel place from the keys: gfx.c blit_srow's set-up (a piece of a row) */
            const DrHead *hd = (const DrHead *)b;
            const Sprite *sp = &G.spr[a->spr];
            int cx = ((a->kx + 1) >> 1) - sp->ox + hd->ixo, cy = ((a->ky + 1) >> 1) - sp->oy + (hd->ifyo - hd->trow);
            if (a->ka < 0) break;
            if (blit_srow(a->spr, a->gid, cx, 0, 0, 1, cy, a->ka)) break;
        }
        /* (at scale 1 in a battle's half-scale view: with whole numbers, gfx.c quick_spr) */
        if (gfx_quick_sprx(a->spr, &a->sub, &a->x, &a->y, &a->xs, &a->ys, &a->rot, a->col, &a->alpha)) break;
        draw_sprite_ext(a->spr, a->sub, a->x, a->y, a->xs, a->ys, a->rot, a->col, a->alpha);
        break;
    }
    case DR_SROW: {
        const ASRow *a = (const ASRow *)p;
        const DrState *st = (const DrState *)(b + sizeof(DrHead));
        int k, bx = o->x0, pw = -1;
        /* drawn within a rectangle at view scale 1: piece k's box is the first one's moved by k * dx, the first one's
         * the op's less the others' reach (op_box) - the pieces whose box misses the rectangle draw no pixel there */
        if (gc_on && (o->flags & DRF_BOX) && a->dx > 0 && DBL_HI(&st->xs) == 0x3FF00000u && !DBL_LO(&st->xs))
            pw = (o->x1 - o->x0) - (a->n - 1) * a->dx;
        if (a->km && a->col == 0xFFFFFF && a->ka >= -1 && a->dx > 0 && ((const DrHead *)b)->iok) {
            /* whole-pixel places (the keys: ceil(x - 0.5) = (kx + 1) >> 1): the row in one set-up (gfx.c blit_srow) */
            const DrHead *hd = (const DrHead *)b;
            const Sprite *sp = &G.spr[a->spr];
            int cx = ((a->kx + 1) >> 1) - sp->ox + hd->ixo, cy = ((a->ky + 1) >> 1) - sp->oy + (hd->ifyo - hd->trow);
            if (a->ka < 0) break;                          /* (alpha <= 1/64: nothing drawn) */
            if (blit_srow(a->spr, a->gid, cx, a->dx, 0, a->n, cy, a->ka)) break;
        }
        for (k = 0; k < a->n; k++) {
            if (pw >= 0 && (bx + k * a->dx >= gc_x1 || bx + k * a->dx + pw <= gc_x0)) continue;
            draw_sprite_ext(a->spr, a->sub, (double)(a->i0 + k) * a->dx + a->xx, a->y, 1, 1, 0, a->col, a->alpha);
        }
        break;
    }
    case DR_BG: {
        const ABg *a = (const ABg *)p;
        draw_background_general(a->bg, a->rl, a->rt, a->rw, a->rh, a->x, a->y, a->xs, a->ys, a->col, a->alpha);
        break;
    }
    case DR_TILE: draw_background_tile(&((const ATile *)p)->t); break;
    case DR_RECT: {
        const ARect *a = (const ARect *)p;
        if (o->wbi >= 0 && fr_box && dr_base == g_fb320 && !gc_on && (dr_rec || !fr_cmp || (o->flags & DRF_WCAP))) {
            /* a white box drawn whole over what came before it (at once, a frame drawn whole, or one that takes its
             * picture): what is under it, now */
            w200_capture_under(o->wbi);
            wb_cap[o->wbi] = 1;
        }
        prim_rect(a->x1, a->y1, a->x2, a->y2, a->col, a->alpha, a->outline);
        break;
    }
    case DR_RECTC: {
        const ARectC *a = (const ARectC *)p;
        prim_rect_color(a->x1, a->y1, a->x2, a->y2, a->c1, a->c2, a->c3, a->c4, a->alpha, a->outline);
        break;
    }
    case DR_POLY: {
        const APoly *a = (const APoly *)p;
        double x[64], y[64];
        int i;
        for (i = 0; i < a->n; i++) { x[i] = a->xy[2 * i]; y[i] = a->xy[2 * i + 1]; }
        prim_poly(x, y, a->n, a->col, a->alpha);
        break;
    }
    case DR_DOTS: {
        const ADots *a = (const ADots *)p;
        prim_dots(a->xy, a->n, a->r, a->col, a->alpha);
        break;
    }
    case DR_LINE: {
        const ALine *a = (const ALine *)p;
        prim_line(a->x1, a->y1, a->x2, a->y2, a->col, a->alpha);
        break;
    }
    case DR_LINEW: {
        const ALine *a = (const ALine *)p;
        prim_line_width(a->x1, a->y1, a->x2, a->y2, a->w, a->col, a->alpha);
        break;
    }
    case DR_ELL: {
        const ARect *a = (const ARect *)p;
        prim_ellipse(a->x1, a->y1, a->x2, a->y2, a->col, a->alpha, a->outline);
        break;
    }
    case DR_POINT: {
        const ARect *a = (const ARect *)p;
        prim_point(a->x1, a->y1, a->col, a->alpha);
        break;
    }
    case DR_TRI: {
        const ATri *a = (const ATri *)p;
        prim_triangle_color(a->x1, a->y1, a->x2, a->y2, a->x3, a->y3, a->c1, a->c2, a->c3, a->alpha, a->outline);
        break;
    }
    case DR_CLEAR: {
        const ARect *a = (const ARect *)p;
        gfx_clear(a->col, a->alpha);
        break;
    }
    case DR_TEXT: {
        const AText *a = (const AText *)p;
        g_draw_text(a->x, a->y, a->s, a->xs, a->ys, a->rot, a->col, a->alpha);   /* (plain, or with the 320x200 hooks) */
        break;
    }
    case DR_SURF: {
        const ASurf *a = (const ASurf *)p;
        surface_draw(a->id, a->x, a->y, a->xs, a->ys, a->rot, a->col, a->alpha);
        break;
    }
    case DR_FILL: {
        const AFill *a = (const AFill *)p;
        int y0 = gc_on ? gc_y0 : 0, y1 = gc_on ? gc_y1 : T.h, x0 = gc_on ? gc_x0 : 0, x1 = gc_on ? gc_x1 : T.w, y;
        if (x0 == 0 && x1 == T.w) memset(T.pix + y0 * T.w, (int)a->v, (size_t)(y1 - y0) * T.w);
        else for (y = y0; y < y1; y++) memset(T.pix + y * T.w + x0, (int)a->v, (size_t)(x1 - x0));
        break;
    }
    case DR_COMP: {
        const AComp *a = (const AComp *)p;
        dr_comp_draw(a->which, (const uint8_t *)(a + 1) + ((a->nkey + 7) & ~7) + sizeof(AComp2));
        break;
    }
    case DR_USER: {
        const AUser *a = (const AUser *)p;
        a->fn(a + 1);
        break;
    }
    }
}

/* DRF_CLIP of a blit, decided when first needed (blit_exact with the op's own transform) */
static void text_measure(const DrList *L, DrOp *o);
static int op_clip(const DrList *L, DrOp *o) {
    if ((o->flags & DRF_CLIPQ) && o->kind == DR_TEXT) { text_measure(L, o); return o->flags & DRF_CLIP; }
    if (o->flags & DRF_CLIPQ) {
        const uint8_t *b = L->ar + o->off;
        const DrHead *h = (const DrHead *)b;
        const DrState *s = (const DrState *)(b + sizeof(DrHead));
        const void *p = b + sizeof(DrHead) + sizeof(DrState);
        int ok = 0;
        switch (o->kind) {
        case DR_SPR: {
            const ASpr *a = (const ASpr *)p;
            ok = blit_exact_p(&a->x, &a->y, &a->ox, &a->oy, &a->rl, &a->rt, &a->rw, &a->rh, &a->xs, &a->ys, &a->rot, s, h) ||
                 (g_dr_axis && blit_axis_p(&a->x, &a->y, &a->xs, &a->ys, &a->rot, s, h) && dsmall_p(&a->ox) && dsmall_p(&a->oy) &&
                  dsmall_p(&a->rl) && dsmall_p(&a->rt) && dsmall_p(&a->rw) && dsmall_p(&a->rh));
            break;
        }
        case DR_SPRX: {
            const ASprX *a = (const ASprX *)p;
            const Sprite *sp = &G.spr[a->spr];
            ok = iok_(sp->ox) && iok_(sp->oy) && iok_(sp->w) && iok_(sp->h) &&
                 (blit_exact_p(&a->x, &a->y, NULL, NULL, NULL, NULL, NULL, NULL, &a->xs, &a->ys, &a->rot, s, h) ||
                  (g_dr_axis && blit_axis_p(&a->x, &a->y, &a->xs, &a->ys, &a->rot, s, h)));
            break;
        }
        case DR_SROW: {
            /* (every piece's x has the first one's fraction: exact when the first and last are) */
            static const double one = 1.0, zero = 0.0;
            const ASRow *a = (const ASRow *)p;
            const Sprite *sp = &G.spr[a->spr];
            ok = iok_(sp->ox) && iok_(sp->oy) && iok_(sp->w) && iok_(sp->h) &&
                 blit_exact_p(&a->x0, &a->y, NULL, NULL, NULL, NULL, NULL, NULL, &one, &one, &zero, s, h) &&
                 blit_exact_p(&a->xl, &a->y, NULL, NULL, NULL, NULL, NULL, NULL, &one, &one, &zero, s, h);
            break;
        }
        case DR_BG: { const ABg *a = (const ABg *)p; ok = blit_exact_p(&a->x, &a->y, &a->rl, &a->rt, &a->rl, &a->rt, &a->rw, &a->rh, &a->xs, &a->ys, NULL, s, h); break; }
        case DR_TILE: {
            const RTile *t = &((const ATile *)p)->t;
            ok = iok_(t->sx) && iok_(t->sy) && iok_(t->w) && iok_(t->h) &&
                 blit_exact_p(&t->x, &t->y, NULL, NULL, NULL, NULL, NULL, NULL, &t->scx, &t->scy, NULL, s, h);
            break;
        }
        case DR_USER: {
            /* (its recorder's word for the drawing, where an unrotated blit is drawn exactly within rectangles: blit_axis_p) */
            const AUser *a = (const AUser *)p;
            ok = g_dr_axis && !g_w200_xcov && dmid_p(&s->xs) && dmid_p(&s->ys) && dsmall_p(&h->xo) && dsmall_p(&h->yo) &&
                 dsmall_p(&a->x0) && dsmall_p(&a->y0) && dsmall_p(&a->x1) && dsmall_p(&a->y1);
            break;
        }
        case DR_SURF: { const ASurf *a = (const ASurf *)p; ok = iok_(a->w) && iok_(a->h) && blit_exact_p(&a->x, &a->y, NULL, NULL, NULL, NULL, NULL, NULL, &a->xs, &a->ys, &a->rot, s, h); break; }
        }
        o->flags = (uint8_t)((o->flags & ~DRF_CLIPQ) | (ok ? DRF_CLIP : 0));
    }
    return o->flags & DRF_CLIP;
}

/* ---------------------------------------------------------------- boxes */
/* target box (continuous coordinates) -> frame pixels with margin m (not clipped: see DrOp) */
static void set_box(DrOp *o, const DrHead *h, const DrState *s, double X0, double Y0, double X1, double Y1, int m) {
    double t;
    int x0, y0, x1, y1;
    if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
    /* (far away, or not a number: the whole target) */
    if (!(X0 > -30000) || !(Y0 > -30000) || !(X1 < 30000) || !(Y1 < 30000)) { X0 = -m; Y0 = -m; X1 = s->tw + m; Y1 = h->th + m; }
    x0 = (int)floor(X0) - m; y0 = (int)floor(Y0) - m; x1 = (int)ceil(X1) + m; y1 = (int)ceil(Y1) + m;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    if (o->flags & DRF_FIXBOX) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > s->tw) x1 = s->tw;
        if (y1 > h->th) y1 = h->th;
    }
    o->x0 = x0; o->x1 = x1;
    o->y0 = y0 + h->trow; o->y1 = y1 + h->trow;
    o->flags |= DRF_BOX;
}
/* rect_box without floating point (most boxes: unrotated, scales and view scales 1/2, 1 or 2, values below 2^20):
 * the same rectangle from the integer parts, a pixel wider on each side for what the fractions add.  0: not such a
 * box (rect_box does it) */
static int rect_box_int(DrOp *o, const DrHead *h, const DrState *s, double x, double y, double ox, double oy, double rl,
                        double rt, double rw, double rh, double xs, double ys, int m) {
    int k1, n1, k2, n2, k3, n3, k4, n4, ix, iy, iox, ioy, irl, irt, irw, irh, gx, gy, a0, a1, b0, b1, t;
    if (!dpow2(xs, &k1, &n1) || !dpow2(ys, &k2, &n2) || !dpow2(s->xs, &k3, &n3) || !dpow2(s->ys, &k4, &n4) || n3 || n4 ||
        k1 < -1 || k1 > 1 || k2 < -1 || k2 > 1 || k3 < -1 || k3 > 1 || k4 < -1 || k4 > 1)
        return 0;
    if (!dfloor_i(x, &ix) || !dfloor_i(y, &iy) || !dfloor_i(ox, &iox) || !dfloor_i(oy, &ioy) || !dfloor_i(rl, &irl) ||
        !dfloor_i(rt, &irt) || !dfloor_i(rw, &irw) || !dfloor_i(rh, &irh) || !dfloor_i(h->xo, &gx) || !dfloor_i(h->yo, &gy))
        return 0;
    if (ix < -(1 << 20) || ix > (1 << 20) || iy < -(1 << 20) || iy > (1 << 20) || irw < 0 || irh < 0 || irw > (1 << 16) ||
        irh > (1 << 16) || iox < -(1 << 16) || iox > (1 << 16) || ioy < -(1 << 16) || ioy > (1 << 16) ||
        irl < -(1 << 16) || irl > (1 << 16) || irt < -(1 << 16) || irt > (1 << 16))
        return 0;
    /* (u - ox) * xs for u in [rl, rl + rw], ox in [iox, iox + 1): bounds from the integer parts, scaled by powers of two
     * (floor for the low side, ceiling for the high one), then + x, * view scale, + view offset, each with its own
     * integer part's slack; m pixels more */
    a0 = irl - iox - 1; a1 = irl + irw - iox + 1;
    b0 = irt - ioy - 1; b1 = irt + irh - ioy + 1;
#define LO(v, k) ((k) > 0 ? (v) * 2 : (k) < 0 ? ((v) >> 1) : (v))
#define HI(v, k) ((k) > 0 ? (v) * 2 : (k) < 0 ? (((v) + 1) >> 1) : (v))
    a0 = LO(a0, k1); a1 = HI(a1, k1);
    b0 = LO(b0, k2); b1 = HI(b1, k2);
    if (n1) { t = a0; a0 = -a1; a1 = -t; }
    if (n2) { t = b0; b0 = -b1; b1 = -t; }
    a0 += ix; a1 += ix + 1; b0 += iy; b1 += iy + 1;
    a0 = LO(a0, k3); a1 = HI(a1, k3);
    b0 = LO(b0, k4); b1 = HI(b1, k4);
#undef LO
#undef HI
    a0 += gx - m; a1 += gx + 1 + m; b0 += gy - m; b1 += gy + 1 + m;
    o->x0 = a0; o->x1 = a1;
    o->y0 = b0 + h->trow; o->y1 = b1 + h->trow;
    o->flags |= DRF_BOX;
    return 1;
}
/* rect_box_int with x, y, the scales and the view's parts read from their bits, the floors of ox, oy, rl, rt, rw, rh
 * given (the same box) */
static int rect_box_fast(DrOp *o, const DrHead *h, const DrState *s, const double *x, const double *y, int iox, int ioy,
                         int irl, int irt, int irw, int irh, const double *xs, const double *ys, int m) {
    int k1, n1, k2, n2, k3, n3, k4, n4, ix, iy, gx, gy, a0, a1, b0, b1, t;
    if (!dpow2_p(xs, &k1, &n1) || !dpow2_p(ys, &k2, &n2) || !dpow2_p(&s->xs, &k3, &n3) || !dpow2_p(&s->ys, &k4, &n4) ||
        n3 || n4 || k1 < -1 || k1 > 1 || k2 < -1 || k2 > 1 || k3 < -1 || k3 > 1 || k4 < -1 || k4 > 1)
        return 0;
    if (!dfloor_p(x, &ix) || !dfloor_p(y, &iy) || !dfloor_p(&h->xo, &gx) || !dfloor_p(&h->yo, &gy)) return 0;
    if (ix < -(1 << 20) || ix > (1 << 20) || iy < -(1 << 20) || iy > (1 << 20) || irw < 0 || irh < 0 || irw > (1 << 16) ||
        irh > (1 << 16) || iox < -(1 << 16) || iox > (1 << 16) || ioy < -(1 << 16) || ioy > (1 << 16) ||
        irl < -(1 << 16) || irl > (1 << 16) || irt < -(1 << 16) || irt > (1 << 16))
        return 0;
    a0 = irl - iox - 1; a1 = irl + irw - iox + 1;
    b0 = irt - ioy - 1; b1 = irt + irh - ioy + 1;
#define LO(v, k) ((k) > 0 ? (v) * 2 : (k) < 0 ? ((v) >> 1) : (v))
#define HI(v, k) ((k) > 0 ? (v) * 2 : (k) < 0 ? (((v) + 1) >> 1) : (v))
    a0 = LO(a0, k1); a1 = HI(a1, k1);
    b0 = LO(b0, k2); b1 = HI(b1, k2);
    if (n1) { t = a0; a0 = -a1; a1 = -t; }
    if (n2) { t = b0; b0 = -b1; b1 = -t; }
    a0 += ix; a1 += ix + 1; b0 += iy; b1 += iy + 1;
    a0 = LO(a0, k3); a1 = HI(a1, k3);
    b0 = LO(b0, k4); b1 = HI(b1, k4);
#undef LO
#undef HI
    a0 += gx - m; a1 += gx + 1 + m; b0 += gy - m; b1 += gy + 1 + m;
    o->x0 = a0; o->x1 = a1;
    o->y0 = b0 + h->trow; o->y1 = b1 + h->trow;
    o->flags |= DRF_BOX;
    return 1;
}
/* a whole number at least |*v| * r (r < 2^17), from the top 21 bits of v; -1: |v| is 2^10 or more, or not a number */
static int scale_ceil(const double *v, int r) {
    const uint32_t hi = DBL_HI(v) & 0x7FFFFFFFu;
    const int e = (int)(hi >> 20) - 1023;
    if (e >= 10) return -1;
    if (e < -30) return 1;                          /* (zero, subnormal, tiny: below 1) */
    return (int)(((uint64_t)(unsigned)r * (((hi & 0xFFFFFu) | 0x100000u) + 1)) >> (20 - e)) + 1;
}
/* rect_box of a turned sprite without floating point (its sine and cosine were most of a turned tear's box without a
 * 387: Napstablook's ~25 a frame): the square about (x, y) that holds the circle through the sprite's farthest corner -
 * r, its distance from the origin, rounded up, times the larger |scale| - holds the rectangle at any turn, so it holds
 * rect_box's box (a few more cells may count as changed: the same pixels drawn).  View scales 1/2, 1 or 2, places
 * below 2^20, scales below 2^10; 0: rect_box does it */
static int turned_box_fast(DrOp *o, const DrHead *h, const DrState *s, const double *x, const double *y, int r,
                           const double *xs, const double *ys, int m) {
    int k3, n3, k4, n4, ix, iy, gx, gy, a0, a1, b0, b1, R, R2;
    if (r < 0 || r > (1 << 16) || !dpow2_p(&s->xs, &k3, &n3) || !dpow2_p(&s->ys, &k4, &n4) || n3 || n4 || k3 < -1 || k3 > 1 ||
        k4 < -1 || k4 > 1)
        return 0;
    if ((R = scale_ceil(xs, r)) < 0 || (R2 = scale_ceil(ys, r)) < 0) return 0;
    if (R2 > R) R = R2;
    if (R > (1 << 20) || !dfloor_p(x, &ix) || !dfloor_p(y, &iy) || !dfloor_p(&h->xo, &gx) || !dfloor_p(&h->yo, &gy)) return 0;
    if (ix < -(1 << 20) || ix > (1 << 20) || iy < -(1 << 20) || iy > (1 << 20)) return 0;
    /* the room's x in [ix - R, ix + 1 + R), y alike; in view pixels as rect_box_fast */
    a0 = ix - R - 1; a1 = ix + R + 2;
    b0 = iy - R - 1; b1 = iy + R + 2;
#define LO(v, k) ((k) > 0 ? (v) * 2 : (k) < 0 ? ((v) >> 1) : (v))
#define HI(v, k) ((k) > 0 ? (v) * 2 : (k) < 0 ? (((v) + 1) >> 1) : (v))
    a0 = LO(a0, k3); a1 = HI(a1, k3);
    b0 = LO(b0, k4); b1 = HI(b1, k4);
#undef LO
#undef HI
    a0 += gx - m; a1 += gx + 1 + m; b0 += gy - m; b1 += gy + 1 + m;
    o->x0 = a0; o->x1 = a1;
    o->y0 = b0 + h->trow; o->y1 = b1 + h->trow;
    o->flags |= DRF_BOX;
    return 1;
}
/* a sprite's farthest corner from its origin, rounded up (turned_box_fast), kept by sprite */
static int spr_corner_r(int spr) {
    static int32_t *rr;
    const Sprite *sp;
    if (!rr) rr = (int32_t *)xcalloc((size_t)G.nspr + 1, sizeof(int32_t));
    if (spr < 0 || spr >= G.nspr) return -1;
    if (!rr[spr]) {
        int64_t cx0, cx1, cy0, cy1, r2, r = 0;
        sp = &G.spr[spr];
        cx0 = -(int64_t)sp->ox; cx1 = (int64_t)sp->w - sp->ox; cy0 = -(int64_t)sp->oy; cy1 = (int64_t)sp->h - sp->oy;
        if (cx0 * cx0 < cx1 * cx1) cx0 = cx1;
        if (cy0 * cy0 < cy1 * cy1) cy0 = cy1;
        r2 = cx0 * cx0 + cy0 * cy0;
        if (r2 > ((int64_t)1 << 32)) r = 1 << 17;   /* (too big: rect_box) */
        else while (r * r < r2) r++;
        rr[spr] = (int32_t)r + 1;
    }
    return rr[spr] - 1;
}
/* a transformed rectangle (room units): corners (u - ox) * xs, (v - oy) * ys turned by rot about (x, y) */
static void rect_box(DrOp *o, const DrHead *h, const DrState *s, double x, double y, double ox, double oy, double rl,
                     double rt, double rw, double rh, double xs, double ys, double rot, int m) {
    double cx[4], cy[4], X0 = 1e300, Y0 = 1e300, X1 = -1e300, Y1 = -1e300, ca = 1, sa = 0;
    int i;
    if (dzero(rot) && rect_box_int(o, h, s, x, y, ox, oy, rl, rt, rw, rh, xs, ys, m)) return;
    cx[0] = (rl - ox) * xs; cy[0] = (rt - oy) * ys;
    cx[1] = (rl + rw - ox) * xs; cy[1] = cy[0];
    cx[2] = cx[0]; cy[2] = (rt + rh - oy) * ys;
    cx[3] = cx[1]; cy[3] = cy[2];
    if (!dzero(rot)) { double r = rot * M_PI / 180.0; ca = cos(r); sa = sin(r); m += 2; }
    for (i = 0; i < 4; i++) {
        double px = x + cx[i] * ca + cy[i] * sa, py = y - cx[i] * sa + cy[i] * ca;
        double X = px * s->xs + h->xo, Y = py * s->ys + h->yo;
        if (X < X0) X0 = X;
        if (X > X1) X1 = X;
        if (Y < Y0) Y0 = Y;
        if (Y > Y1) Y1 = Y;
    }
    set_box(o, h, s, X0, Y0, X1, Y1, m);
}
/* pts_box with a pad of 1.5 view pixels, without floating point (view scales 1/2, 1, 2; values below 2^20): from the
 * integer parts, a pixel wider on each side for what the fractions add.  0: not such a box */
static int pts_box_fast(DrOp *o, const DrHead *h, const DrState *s, const double *xy, int n, int m) {
    int k1, n1, k2, n2, gx, gy, i, a0 = 0, a1 = 0, b0 = 0, b1 = 0, x0, y0, x1, y1, pd;
    if (n <= 0 || !dpow2_p(&s->xs, &k1, &n1) || !dpow2_p(&s->ys, &k2, &n2) || n1 || n2 || k1 < -1 || k1 > 1 || k2 < -1 ||
        k2 > 1 || !dfloor_p(&h->xo, &gx) || !dfloor_p(&h->yo, &gy) || gx < -(1 << 20) || gx > (1 << 20) ||
        gy < -(1 << 20) || gy > (1 << 20))
        return 0;
    for (i = 0; i < n; i++) {
        int ix, iy, lx, hx, ly, hy;
        if (!dfloor_p(&xy[2 * i], &ix) || !dfloor_p(&xy[2 * i + 1], &iy) || ix < -(1 << 20) || ix > (1 << 20) ||
            iy < -(1 << 20) || iy > (1 << 20))
            return 0;
        /* v * 2^k for v in [iv, iv + 1): floor >= LO(iv), below HI(iv + 1) */
        lx = k1 > 0 ? ix * 2 : k1 < 0 ? ix >> 1 : ix;
        hx = k1 > 0 ? (ix + 1) * 2 : k1 < 0 ? (ix + 2) >> 1 : ix + 1;
        ly = k2 > 0 ? iy * 2 : k2 < 0 ? iy >> 1 : iy;
        hy = k2 > 0 ? (iy + 1) * 2 : k2 < 0 ? (iy + 2) >> 1 : iy + 1;
        if (!i || lx < a0) a0 = lx;
        if (!i || hx > a1) a1 = hx;
        if (!i || ly < b0) b0 = ly;
        if (!i || hy > b1) b1 = hy;
    }
    pd = k1 > 0 || k2 > 0 ? 3 : 2;              /* (1.5 * the larger view scale, rounded up) */
    x0 = a0 + gx - pd - m; x1 = a1 + gx + 1 + pd + m;
    y0 = b0 + gy - pd - m; y1 = b1 + gy + 1 + pd + m;
    if (o->flags & DRF_FIXBOX) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > s->tw) x1 = s->tw;
        if (y1 > h->th) y1 = h->th;
    }
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    o->x0 = x0; o->x1 = x1;
    o->y0 = y0 + h->trow; o->y1 = y1 + h->trow;
    o->flags |= DRF_BOX;
    return 1;
}
static void pts_box(DrOp *o, const DrHead *h, const DrState *s, const double *xy, int n, double pad, int m) {
    double X0 = 1e300, Y0 = 1e300, X1 = -1e300, Y1 = -1e300;
    int i;
    for (i = 0; i < n; i++) {
        double X = xy[2 * i] * s->xs + h->xo, Y = xy[2 * i + 1] * s->ys + h->yo;
        if (X < X0) X0 = X;
        if (X > X1) X1 = X;
        if (Y < Y0) Y0 = Y;
        if (Y > Y1) Y1 = Y;
    }
    if (n <= 0) { o->x0 = o->x1 = o->y0 = o->y1 = 0; o->flags |= DRF_BOX; return; }
    pad *= fabs(s->xs) > fabs(s->ys) ? fabs(s->xs) : fabs(s->ys);
    set_box(o, h, s, X0 - pad, Y0 - pad, X1 + pad, Y1 + pad, m);
}
/* the text's extent: the widest line and the line count, the font's largest glyph as margin */
static void text_box(DrOp *o, const DrHead *h, const DrState *s, const AText *a) {
    Font *f = (s->font >= 0 && s->font < G.nfont) ? &G.font[s->font] : (G.nfont ? &G.font[0] : NULL);
    double W = 0, w = 0, H, mx = 0, my = 0, ax, ay;
    if (f && !f->glyphs) font_glyphs_load(f);       /* (a Japanese font's first use) */
    int nl = 1, i;
    const char *p = a->s;
    if (!f) { o->x0 = o->x1 = o->y0 = o->y1 = 0; o->flags |= DRF_BOX; return; }
    while (*p) {
        int c;
        Glyph *gl;
        if (*p == '\n' || (*p == '#' && (p == a->s || p[-1] != '\\'))) { if (w > W) W = w; w = 0; nl++; p++; continue; }
        c = utf8_next(&p);
        if (c == '\\' && *p == '#') continue;
        gl = font_glyph(f, c);
        if (gl) w += gl->shift;
    }
    if (w > W) W = w;
    {
        /* the font's largest glyph (worked out once a font) */
        static int fm_font = -1, fm_x, fm_y;
        if (fm_font != (int)(f - G.font)) {
            fm_x = fm_y = 0;
            for (i = 0; i < f->nglyphs; i++) {
                const Glyph *g = &f->glyphs[i];
                int e = g->w + (g->offset < 0 ? -g->offset : g->offset);
                if (e > fm_x) fm_x = e;
                if (g->h > fm_y) fm_y = g->h;
            }
            fm_font = (int)(f - G.font);
        }
        mx = fm_x;
        my = fm_y;
    }
    H = nl * (double)f->line_h;
    ax = s->halign == 1 ? -W / 2 : s->halign == 2 ? -W : 0;
    ay = s->valign == 1 ? -H / 2 : s->valign == 2 ? -H : 0;
    /* (the low-res battle fonts draw at the pens with glyphs of their own: 8 target pixels more; a laid-out speech-bubble
     * letter, gfx.c lr_bubble_letter, is drawn its shift away: the box moved by it - widened by it, 6.24's first try, the
     * boxes of a bubble's letters covered much of the screen and the frame drew far more again: ~25 ms of a 386's
     * battle frame) */
    {
        double bx = a->x;
        if (lr_esc(a->s) && s->xs != 0) bx += lr_esc_dx(a->s) / s->xs;
        rect_box(o, h, s, bx, a->y, -(ax - mx - 1), -(ay - 2), 0, 0, W + 2 * mx + 2, H + my + 4, a->xs, a->ys, a->rot, 8);
    }
}
/* A text op drawn with half-size glyphs only (the overworld's text: a dialogue's letters, one op each): its box is the
 * union of its glyphs' pixels, found by the drawing code itself (gfx.c g_text_measure), and it can be drawn again
 * within rectangles (draw_glyph_half keeps to gc_*: each pixel its own).  Any other text (the low-res font, whose
 * glyphs depend on the letter before; rotated or other scales) keeps the wide box of text_box and is drawn whole.
 * Decides DRF_CLIPQ and makes the box (the op's state is set: dr_frame_end puts the frame's back) */
extern int g_text_measure, g_tm_x0, g_tm_y0, g_tm_x1, g_tm_y1, g_tm_bad;
static void text_measure(const DrList *L, DrOp *o) {
    const uint8_t *b = L->ar + o->off;
    const DrHead *h = (const DrHead *)b;
    const DrState *s = (const DrState *)(b + sizeof(DrHead));
    const AText *a = (const AText *)(b + sizeof(DrHead) + sizeof(DrState));
    st_set(b);
    g_tm_x0 = g_tm_y0 = 1 << 30;
    g_tm_x1 = g_tm_y1 = -(1 << 30);
    g_tm_bad = 0;
    g_text_measure = 1;
    draw_text_plain(a->x, a->y, a->s, a->xs, a->ys, a->rot, a->col, a->alpha);
    g_text_measure = 0;
    o->flags &= (uint8_t)~(DRF_CLIPQ | DRF_CLIP);
    if (g_tm_bad) { text_box(o, h, s, a); return; }
    o->flags |= DRF_CLIP | DRF_BOX;
    if (g_tm_x1 <= g_tm_x0 || g_tm_y1 <= g_tm_y0) { o->x0 = o->x1 = 0; o->y0 = o->y1 = h->trow; return; }   /* (nothing drawn) */
    o->x0 = g_tm_x0 - 1; o->x1 = g_tm_x1 + 1;
    o->y0 = g_tm_y0 - 1 + h->trow; o->y1 = g_tm_y1 + 1 + h->trow;
}
/* a battle frame's text op (fr_bt): its box, the rows moved as win200.c's map moves them - the glyph rows of a line
 * starting on frame row r go on the frame rows that screen rows inv[r], inv[r] + 1, ... show; a low-res font's line
 * can sit up to a few screen rows lower (w200_text_line keeps lines of a block apart): 16 rows to spare.  Drawn whole.
 * The low-res fonts' ops: the frame's union of their boxes (bt_lr, made before the matching) */
static int bt_lr_ok, bt_lr[4];
/* ffast.c (Lite's cells): the frame box text drawn now would cover, as text_box makes it for a recorded op */
int dr_text_bounds(double x, double y, const char *str, double xs, double ys, double rot, int *x0, int *y0, int *x1, int *y1) {
    static AText *a;
    static size_t acap;
    size_t n = strlen(str);
    DrHead h;
    DrState s;
    DrOp o;
    if (sizeof(AText) + n + 1 > acap) {
        acap = sizeof(AText) + n + 64;
        a = (AText *)xrealloc(a, acap);
    }
    memset(a, 0, sizeof(AText));
    a->x = x; a->y = y; a->xs = xs; a->ys = ys; a->rot = rot; a->alpha = 1; a->len = (int)n;
    memcpy(a->s, str, n + 1);
    memset(&h, 0, sizeof h);
    memset(&s, 0, sizeof s);
    memset(&o, 0, sizeof o);
    h.xo = g_xo; h.yo = g_yo; h.fyo = g_yo; h.trow = 0; h.th = (int16_t)T.h;
    s.xs = g_xs; s.ys = g_ys; s.tw = (int16_t)T.w;
    s.font = (int16_t)g_draw_font; s.halign = (int16_t)g_halign; s.valign = (int16_t)g_valign;
    o.kind = DR_TEXT;
    text_box(&o, &h, &s, a);
    *x0 = o.x0; *y0 = o.y0; *x1 = o.x1; *y1 = o.y1;
    return 1;
}
static void text_box_bt(const DrList *L, DrOp *o) {
    int y0, y1, s0, s1, lr;
    text_measure(L, o);
    lr = !(o->flags & DRF_CLIP);                /* (text_measure: not measured - the low-res fonts, other scales) */
    o->flags &= (uint8_t)~(DRF_CLIP | DRF_CLIPQ);
    y0 = o->y0 < 0 ? 0 : o->y0;
    y1 = o->y1 > 240 ? 240 : o->y1;
    if (y1 <= y0 || g_w200_inv[y0] >= 200) { o->y0 = o->y1 = 0; o->x1 = o->x0; }
    else {
        s0 = g_w200_inv[y0];
        s1 = s0 + (y1 - y0) + 16;
        if (s1 > 199) s1 = 199;
        o->y0 = g_w200_map[s0] < y0 ? g_w200_map[s0] : y0;
        o->y1 = g_w200_map[s1] + 1 > y1 ? g_w200_map[s1] + 1 : y1;
    }
    o->flags |= DRF_BOX;
    o->ox0 = (int16_t)o->x0; o->oy0 = (int16_t)o->y0; o->ox1 = (int16_t)o->x1; o->oy1 = (int16_t)o->y1;
    if (lr) o->wbi = -2;                        /* (a low-res op: its box becomes the union, bt_union) */
}
static void op_box(const DrList *L, DrOp *o);
/* in compare, once the ops are matched (a matched text op has its match's own box, moved): the low-res ops' boxes the
 * union of their own boxes, the others their own */
static void bt_union(DrList *B) {
    int i;
    bt_lr_ok = 0;
    for (i = 0; i < B->n; i++) {
        DrOp *o = &B->op[i];
        if (o->kind != DR_TEXT) continue;
        if (!(o->flags & DRF_BOX)) op_box(B, o);
        o->x0 = o->ox0; o->y0 = o->oy0; o->x1 = o->ox1; o->y1 = o->oy1;
        if (o->wbi != -2) continue;
        if (!bt_lr_ok) { bt_lr[0] = o->x0; bt_lr[1] = o->y0; bt_lr[2] = o->x1; bt_lr[3] = o->y1; bt_lr_ok = 1; }
        else {
            if (o->x0 < bt_lr[0]) bt_lr[0] = o->x0;
            if (o->y0 < bt_lr[1]) bt_lr[1] = o->y0;
            if (o->x1 > bt_lr[2]) bt_lr[2] = o->x1;
            if (o->y1 > bt_lr[3]) bt_lr[3] = o->y1;
        }
    }
    if (!bt_lr_ok) return;
    for (i = 0; i < B->n; i++) {
        DrOp *o = &B->op[i];
        if (o->kind != DR_TEXT || o->wbi != -2) continue;
        o->x0 = bt_lr[0]; o->y0 = bt_lr[1]; o->x1 = bt_lr[2]; o->y1 = bt_lr[3];
    }
}
static void op_box(const DrList *L, DrOp *o) {
    dc_box++;
    const uint8_t *b = L->ar + o->off;
    const DrHead *h = (const DrHead *)b;
    const DrState *s = (const DrState *)(b + sizeof(DrHead));
    const void *p = b + sizeof(DrHead) + sizeof(DrState);
    switch (o->kind) {
    case DR_SPR: {
        const ASpr *a = (const ASpr *)p;
        int iox, ioy, irl, irt, irw, irh;
        if (dzero_p(&a->rot) && dfloor_p(&a->ox, &iox) && dfloor_p(&a->oy, &ioy) && dfloor_p(&a->rl, &irl) &&
            dfloor_p(&a->rt, &irt) && dfloor_p(&a->rw, &irw) && dfloor_p(&a->rh, &irh) &&
            rect_box_fast(o, h, s, &a->x, &a->y, iox, ioy, irl, irt, irw, irh, &a->xs, &a->ys, 2))
            break;
        rect_box(o, h, s, a->x, a->y, a->ox, a->oy, a->rl, a->rt, a->rw, a->rh, a->xs, a->ys, a->rot, 2);
        break;
    }
    case DR_SPRX: {
        const ASprX *a = (const ASprX *)p;
        const Sprite *sp = &G.spr[a->spr];
        if (dzero_p(&a->rot) ? rect_box_fast(o, h, s, &a->x, &a->y, sp->ox, sp->oy, 0, 0, sp->w, sp->h, &a->xs, &a->ys, 2)
                             : turned_box_fast(o, h, s, &a->x, &a->y, spr_corner_r(a->spr), &a->xs, &a->ys, 2 + 2))
            break;
        rect_box(o, h, s, a->x, a->y, sp->ox, sp->oy, 0, 0, sp->w, sp->h, a->xs, a->ys, a->rot, 2);
        break;
    }
    case DR_SROW: {
        /* the first piece's box and the last one's, joined */
        static const double one = 1.0;
        const ASRow *a = (const ASRow *)p;
        const Sprite *sp = &G.spr[a->spr];
        DrOp t = *o;
        if (!rect_box_fast(o, h, s, &a->x0, &a->y, sp->ox, sp->oy, 0, 0, sp->w, sp->h, &one, &one, 2))
            rect_box(o, h, s, a->x0, a->y, sp->ox, sp->oy, 0, 0, sp->w, sp->h, 1, 1, 0, 2);
        if (!rect_box_fast(&t, h, s, &a->xl, &a->y, sp->ox, sp->oy, 0, 0, sp->w, sp->h, &one, &one, 2))
            rect_box(&t, h, s, a->xl, a->y, sp->ox, sp->oy, 0, 0, sp->w, sp->h, 1, 1, 0, 2);
        if (t.x0 < o->x0) o->x0 = t.x0;
        if (t.y0 < o->y0) o->y0 = t.y0;
        if (t.x1 > o->x1) o->x1 = t.x1;
        if (t.y1 > o->y1) o->y1 = t.y1;
        break;
    }
    case DR_BG: {
        const ABg *a = (const ABg *)p;
        int irl, irt, irw, irh;
        if (dfloor_p(&a->rl, &irl) && dfloor_p(&a->rt, &irt) && dfloor_p(&a->rw, &irw) && dfloor_p(&a->rh, &irh) &&
            rect_box_fast(o, h, s, &a->x, &a->y, irl, irt, irl, irt, irw, irh, &a->xs, &a->ys, 2))
            break;
        rect_box(o, h, s, a->x, a->y, a->rl, a->rt, a->rl, a->rt, a->rw, a->rh, a->xs, a->ys, 0, 2);
        break;
    }
    case DR_TILE: {
        const RTile *t = &((const ATile *)p)->t;
        if (rect_box_fast(o, h, s, &t->x, &t->y, t->sx, t->sy, t->sx, t->sy, t->w, t->h, &t->scx, &t->scy, 2)) break;
        rect_box(o, h, s, t->x, t->y, t->sx, t->sy, t->sx, t->sy, t->w, t->h, t->scx, t->scy, 0, 2);
        break;
    }
    case DR_RECT: case DR_RECTC: case DR_ELL: {
        const ARect *a = (const ARect *)p;
        double xy[4];
        /* (x1, y1, x2, y2 lie in this order in ARect and ARectC) */
        if (pts_box_fast(o, h, s, o->kind == DR_RECTC ? &((const ARectC *)p)->x1 : &a->x1, 2, 2)) break;
        xy[0] = a->x1; xy[1] = a->y1; xy[2] = a->x2; xy[3] = a->y2;
        if (o->kind == DR_RECTC) { const ARectC *c = (const ARectC *)p; xy[0] = c->x1; xy[1] = c->y1; xy[2] = c->x2; xy[3] = c->y2; }
        pts_box(o, h, s, xy, 2, 1.5, 2);
        break;
    }
    case DR_POLY: {
        const APoly *a = (const APoly *)p;
        pts_box(o, h, s, a->xy, a->n, 0, 2);
        break;
    }
    case DR_DOTS: {
        const ADots *a = (const ADots *)p;
        pts_box(o, h, s, a->xy, a->n, a->r + 1.5, 2);
        break;
    }
    case DR_LINE: case DR_LINEW: {
        const ALine *a = (const ALine *)p;
        double xy[4];
        xy[0] = a->x1; xy[1] = a->y1; xy[2] = a->x2; xy[3] = a->y2;
        pts_box(o, h, s, xy, 2, a->w / 2 + 1, 3);
        break;
    }
    case DR_POINT: {
        const ARect *a = (const ARect *)p;
        double xy[2];
        xy[0] = a->x1; xy[1] = a->y1;
        pts_box(o, h, s, xy, 1, 1.5, 2);
        break;
    }
    case DR_TRI: {
        const ATri *a = (const ATri *)p;
        double xy[6];
        xy[0] = a->x1; xy[1] = a->y1; xy[2] = a->x2; xy[3] = a->y2; xy[4] = a->x3; xy[5] = a->y3;
        pts_box(o, h, s, xy, 3, 1, 3);
        break;
    }
    case DR_TEXT:
        if (fr_bt) { text_box_bt(L, o); break; }
        if (o->flags & DRF_CLIPQ) text_measure(L, o);
        else text_box(o, h, s, (const AText *)p);   /* (decided not clippable: as before; a clippable one has its box) */
        break;
    case DR_SURF: {
        const ASurf *a = (const ASurf *)p;
        rect_box(o, h, s, a->x, a->y, 0, 0, 0, 0, a->w, a->h, a->xs, a->ys, a->rot, 2);
        break;
    }
    case DR_COMP: {
        const AComp *a = (const AComp *)p;
        const AComp2 *c = (const AComp2 *)((const uint8_t *)(a + 1) + ((a->nkey + 7) & ~7));
        set_box(o, h, s, c->x0, c->y0, c->x1, c->y1, 0);
        break;
    }
    case DR_USER: {
        const AUser *a = (const AUser *)p;
        double xy[4];
        xy[0] = a->x0; xy[1] = a->y0; xy[2] = a->x1; xy[3] = a->y1;
        pts_box(o, h, s, xy, 2, 1, 2);
        break;
    }
    default:    /* DR_CLEAR, DR_FILL: the whole target */
        set_box(o, h, s, 0, 0, s->tw, h->th, 0);
        break;
    }
}

/* ---------------------------------------------------------------- the changed places: 8x8 cells of the frame */
#define CW 8
#define NCX 40
#define NCY 30
static uint64_t dm[NCY];
static int ty0_, ty1_, tx1_;          /* the target in frame pixels: rows [ty0_, ty1_), columns [0, tx1_) */
static inline uint64_t cmask(int x0, int x1) {         /* cells of columns [x0, x1) (pixels, x1 > x0) */
    int a = x0 >> 3, b = (x1 + 7) >> 3;
    return (b - a >= 64 ? ~0ull : ((1ull << (b - a)) - 1)) << a;
}
/* a summary of dm, for dm_hits' first test: the rows [dm_r0, dm_r1) that have changed cells and the union of their
 * columns - kept up to date by dm_mark / dm_mark_less (a superset is enough), made again (dm_sum) after other writes */
static int dm_sum_ok, dm_r0, dm_r1;
static uint32_t dm_clo, dm_chi;
static void dm_sum(void) {
    int r;
    dm_r0 = NCY; dm_r1 = 0; dm_clo = dm_chi = 0;
    for (r = 0; r < NCY; r++) {
        const uint32_t *w = (const uint32_t *)&dm[r];
        if (w[0] | w[1]) { if (r < dm_r0) dm_r0 = r; dm_r1 = r + 1; dm_clo |= w[0]; dm_chi |= w[1]; }
    }
    dm_sum_ok = 1;
}
static inline void dm_sum_add(int ra, int rb, uint64_t m) {
    if (!dm_sum_ok) return;
    if (ra < dm_r0) dm_r0 = ra;
    if (rb > dm_r1) dm_r1 = rb;
    dm_clo |= (uint32_t)m; dm_chi |= (uint32_t)(m >> 32);
}
static void dm_mark(int x0, int y0, int x1, int y1) {
    int r;
    uint64_t m;
    if (x0 < 0) x0 = 0;
    if (y0 < ty0_) y0 = ty0_;
    if (x1 > tx1_) x1 = tx1_;
    if (y1 > ty1_) y1 = ty1_;
    if (x1 <= x0 || y1 <= y0) return;
    m = cmask(x0, x1);
    for (r = y0 >> 3; r < (y1 + 7) >> 3; r++) dm[r] |= m;
    dm_sum_add(y0 >> 3, (y1 + 7) >> 3, m);
}
static int dm_hits(int x0, int y0, int x1, int y1) {
    int r, a, b, r1;
    uint32_t lo, hi;
    dc_hits++;
    if (x0 < 0) x0 = 0;
    if (y0 < ty0_) y0 = ty0_;
    if (x1 > tx1_) x1 = tx1_;
    if (y1 > ty1_) y1 = ty1_;
    if (x1 <= x0 || y1 <= y0) return 0;
    /* (cmask's cells as two 32-bit words: a 386 has no 64-bit shifts) */
    a = x0 >> 3; b = (x1 + 7) >> 3;
    if (b > 64) b = 64;
    lo = a >= 32 ? 0 : (b >= 32 ? ~0u : (1u << b) - 1) & ~((1u << a) - 1);
    hi = b <= 32 ? 0 : (b >= 64 ? ~0u : (1u << (b - 32)) - 1) & (a > 32 ? ~((1u << (a - 32)) - 1) : ~0u);
    if (!dm_sum_ok) dm_sum();
    if (!((lo & dm_clo) | (hi & dm_chi))) return 0;
    r1 = (y1 + 7) >> 3;
    if (r1 > dm_r1) r1 = dm_r1;
    r = y0 >> 3;
    if (r < dm_r0) r = dm_r0;
    for (; r < r1; r++) {
        const uint32_t *w = (const uint32_t *)&dm[r];
        if ((w[0] & lo) | (w[1] & hi)) return 1;
    }
    return 0;
}
static int dm_covers(int x0, int y0, int x1, int y1) {
    int r;
    uint64_t m;
    if (x0 < 0) x0 = 0;
    if (y0 < ty0_) y0 = ty0_;
    if (x1 > tx1_) x1 = tx1_;
    if (y1 > ty1_) y1 = ty1_;
    if (x1 <= x0 || y1 <= y0) return 1;
    m = cmask(x0, x1);
    for (r = y0 >> 3; r < (y1 + 7) >> 3; r++) if ((dm[r] & m) != m) return 0;
    return 1;
}
static inline int pop32(uint32_t v) {
    v = v - ((v >> 1) & 0x55555555u);
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (int)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
}
static int dm_count(void) {
    int r, n = 0;
    for (r = 0; r < NCY; r++) { const uint32_t *w = (const uint32_t *)&dm[r]; n += pop32(w[0]) + pop32(w[1]); }
    return n;
}
/* the marked cells as rectangles (runs of a cell row, merged with the same run in the row below), clipped to the
 * target rows [ty0, ty1) */
typedef struct { int x0, y0, x1, y1; } DrRect;
static DrRect drr[NCX * NCY / 2 + 8];
static int ndrr;
static void dm_rects(int ty0, int ty1) {
    int r, k, open[NCX], nopen = 0;
    ndrr = 0;
    for (r = 0; r < NCY; r++) {
        uint32_t w[2];
        int c = 0, nopen2 = 0, open2[NCX];
        w[0] = (uint32_t)dm[r];
        w[1] = (uint32_t)(dm[r] >> 32) & 0xFFu;
        while (c < NCX) {
            int a, b;
            a = c < 32 && (w[0] >> c) ? c + __builtin_ctz(w[0] >> c) : (w[1] >> (c < 32 ? 0 : c - 32)) ? (c < 32 ? 32 : c) + __builtin_ctz(w[1] >> (c < 32 ? 0 : c - 32)) : 64;
            if (a >= NCX) break;
            b = a < 32 && (~w[0] >> a) ? a + __builtin_ctz(~w[0] >> a) : (~w[1] >> (a < 32 ? 0 : a - 32)) ? (a < 32 ? 32 : a) + __builtin_ctz(~w[1] >> (a < 32 ? 0 : a - 32)) : 64;
            if (b > NCX) b = NCX;
            c = b;
            for (k = 0; k < nopen; k++)
                if (drr[open[k]].x0 == a * CW && drr[open[k]].x1 == b * CW) break;
            if (k < nopen) {
                drr[open[k]].y1 = (r + 1) * CW;
                open2[nopen2++] = open[k];
            } else {
                drr[ndrr].x0 = a * CW; drr[ndrr].x1 = b * CW; drr[ndrr].y0 = r * CW; drr[ndrr].y1 = (r + 1) * CW;
                open2[nopen2++] = ndrr++;
            }
        }
        for (k = 0; k < nopen2; k++) open[k] = open2[k];
        nopen = nopen2;
    }
    for (k = 0; k < ndrr; k++) {
        if (drr[k].y0 < ty0) drr[k].y0 = ty0;
        if (drr[k].y1 > ty1) drr[k].y1 = ty1;
        if (drr[k].x1 > 320) drr[k].x1 = 320;
    }
}

/* the runs of set cells of a row of 40: [ra[k], rb[k]) - 32-bit scans with bsf (a 386 has no 64-bit shifts); from the
 * 20th on one run to the end */
const uint64_t *gc_mask;
int gc_mrow;
int cells_runs(uint64_t m, int *ra, int *rb) {
    uint32_t w0 = (uint32_t)m, w1 = (uint32_t)(m >> 32) & 0xFFu;
    int n = 0, c = 0;
    while (c < NCX) {
        int a, b;
        uint32_t v;
        if (c < 32 && (v = w0 >> c)) a = c + __builtin_ctz(v);
        else if ((v = w1 >> (c < 32 ? 0 : c - 32))) a = (c < 32 ? 32 : c) + __builtin_ctz(v);
        else break;
        if (a >= NCX) break;
        if (n == 19) { ra[n] = a; rb[n] = NCX; return n + 1; }
        if (a < 32 && (v = ~w0 >> a)) b = a + __builtin_ctz(v);
        else if ((v = ~w1 >> (a < 32 ? 0 : a - 32))) b = (a < 32 ? 32 : a) + __builtin_ctz(v);
        else b = NCX;
        if (b > NCX) b = NCX;
        ra[n] = a;
        rb[n] = b;
        n++;
        c = b;
    }
    return n;
}

/* ---------------------------------------------------------------- comparing */
static int sx_, sy_;                /* the scroll of this frame: last frame's pixel (x, y) is now at (x + sx_, y + sy_) */
/* The columns a sideways scroll uncovered, [sx0_, sx1_) in every row of the target (none: equal), are drawn apart from
 * the changed cells, to the pixel: as cells they put a changed cell in every cell row, and each op touching them was
 * then drawn 8 columns wide in all 240 rows (and the present compared them) - most of a 386's frame.  Their rectangles
 * (srr) are the strip less the changed cells, made once those are known (after the closure); ops are drawn within
 * them as within the cells' rectangles. */
static int sx0_, sx1_;
static DrRect srr[5 * NCY + 2];   /* (every piece fits: a strip up to 63 columns = 9 cells, 5 runs a cell row) */
static int nsrr;
static inline int strip_hits(int x0, int y0, int x1, int y1) {
    return sx1_ > sx0_ && x0 < sx1_ && x1 > sx0_ && y0 < ty1_ && y1 > ty0_;
}
static void strip_rects(void) {
    int r;
    nsrr = 0;
    if (sx1_ <= sx0_) return;
    for (r = ty0_ >> 3; r < (ty1_ + 7) >> 3 && r < NCY; r++) {
        uint64_t m = cmask(sx0_, sx1_) & ~dm[r];
        int ra[20], rb[20], n, k, y0 = r * 8 > ty0_ ? r * 8 : ty0_, y1 = r * 8 + 8 < ty1_ ? r * 8 + 8 : ty1_;
        if (!m) continue;
        n = cells_runs(m, ra, rb);
        for (k = 0; k < n; k++) {
            int x0 = ra[k] * 8 > sx0_ ? ra[k] * 8 : sx0_, x1 = rb[k] * 8 < sx1_ ? rb[k] * 8 : sx1_, j;
            if (x0 >= x1) continue;
            /* (the rectangle above, if it has the same columns and ends here: longer) */
            for (j = nsrr - 1; j >= 0 && srr[j].y1 == y0; j--)
                if (srr[j].x0 == x0 && srr[j].x1 == x1) break;
            if (j >= 0 && srr[j].y1 == y0) { srr[j].y1 = y1; continue; }
            if (nsrr == 5 * NCY + 2) { srr[nsrr - 1].x0 = sx0_; srr[nsrr - 1].x1 = sx1_; srr[nsrr - 1].y1 = ty1_; return; }   /* (unreachable) */
            srr[nsrr].x0 = x0; srr[nsrr].x1 = x1; srr[nsrr].y0 = y0; srr[nsrr].y1 = y1;
            nsrr++;
        }
    }
}
/* the signature: every compared word but the head's (a rotate and an xor each), made when first needed: the matching
 * tries ops against their neighbours (the waterfall's and the lava's ~100 moving pieces a frame) and ops that differ
 * anywhere almost always differ in it.  0 = not made yet (a made one is never 0) */
static inline uint32_t op_sig(const DrList *L, DrOp *o) {
    if (!o->sig) {
        const uint32_t *w = (const uint32_t *)(L->ar + o->off + sizeof(DrHead) + sizeof(DrState));
        uint32_t n = (o->clen - (uint32_t)(sizeof(DrHead) + sizeof(DrState))) >> 2, k, h = (uint32_t)o->kind * 0x9E3779B1u;
        /* (a filter only - ops with equal signatures are compared whole - so the arguments' first 8 words, where ops
         * differ: sprite, frame, position; a rectangle's corners; a letter's position) */
        if (n > 8) n = 8;
        for (k = 0; k < n; k++) h = ((h << 5) | (h >> 27)) ^ w[k];
        o->sig = h | 1;
    }
    return o->sig;
}
static inline int words_eq(const uint32_t *a, const uint32_t *b, int n) {
#if defined(__i386__) && !defined(__PIC__)
    int left;
    if (n <= 0) return 1;
    __asm__ __volatile__("cld\n\trepe cmpsl" : "=c"(left), "+S"(a), "+D"(b) : "0"(n) : "cc", "memory");
    return !left && a[-1] == b[-1];
#else
    int k;
    for (k = 0; k < n; k++) if (a[k] != b[k]) return 0;
    return 1;
#endif
}
static int op_same(const DrList *A, const DrOp *a, const DrList *B, const DrOp *b) {
    dc_same++;
    const uint8_t *pa, *pb;
    const DrHead *ha, *hb;
    if (a->kind != b->kind || a->len != b->len || a->clen != b->clen ||
        ((a->flags ^ b->flags) & (DRF_DITHER | DRF_ANYPOS | DRF_FIXBOX | DRF_COVER)) || (a->sig && b->sig && a->sig != b->sig))
        return 0;
    if ((b->flags & DRF_DITHER) && ((sx_ | sy_) & 3)) return 0;
    pa = A->ar + a->off;
    pb = B->ar + b->off;
    ha = (const DrHead *)pa;
    hb = (const DrHead *)pb;
    if (!(b->flags & DRF_ANYPOS)) {
        if (ha->iok && hb->iok) {          /* (whole numbers: no floating point, which UTNOFPU.EXE does in software) */
            if (hb->ixo != ha->ixo + sx_ || hb->ifyo != ha->ifyo + sy_) return 0;
        } else if (ha->iok != hb->iok || !(hb->xo == ha->xo + sx_) || !(hb->fyo == ha->fyo + sy_)) return 0;
    }
    {
        /* the state and the arguments, one run of 4-byte words (blobs are 8-byte multiples): on a 386 repe cmpsl,
         * 9 clocks a word where the loop took ~15 (ops that differ mostly differ in the signature already) */
        const uint32_t *wa = (const uint32_t *)(pa + sizeof(DrHead));
        const uint32_t *wb = (const uint32_t *)(pb + sizeof(DrHead));
        int n = (int)((a->clen - sizeof(DrHead)) >> 2);
        return words_eq(wa, wb, n);
    }
}
static int dbg_n;
static void dbg_args(const DrList *L, const DrOp *o) {
    const uint8_t *b = L->ar + o->off;
    const DrHead *h = (const DrHead *)b;
    const DrState *st = (const DrState *)(b + sizeof(DrHead));
    const void *p = b + sizeof(DrHead) + sizeof(DrState);
    fprintf(stderr, "      head %.6g %.6g %.6g st %g %g f %d |", h->xo, h->fyo, h->yo, st->xs, st->ys, st->font);
    if (o->kind == DR_RECT) { const ARect *a = (const ARect *)p; fprintf(stderr, " rect %.9g %.9g %.9g %.9g a %.9g c %06x o %d", a->x1, a->y1, a->x2, a->y2, a->alpha, (unsigned)a->col, a->outline); }
    if (o->kind == DR_BG) { const ABg *a = (const ABg *)p; fprintf(stderr, " bg %d %.9g %.9g %.9g %.9g x %.9g y %.9g s %g %g a %g", a->bg, a->rl, a->rt, a->rw, a->rh, a->x, a->y, a->xs, a->ys, a->alpha); }
    if (o->kind == DR_SPRX) { const ASprX *a = (const ASprX *)p; fprintf(stderr, " sprx %d sub %.9g x %.9g y %.9g s %g %g r %g a %g", a->spr, a->sub, a->x, a->y, a->xs, a->ys, a->rot, a->alpha); }
    if (o->kind == DR_SROW) { const ASRow *a = (const ASRow *)p; fprintf(stderr, " srow %d sub %.9g xx %.9g i0 %d n %d dx %d y %.9g a %g", a->spr, a->sub, a->xx, a->i0, a->n, a->dx, a->y, a->alpha); }
    if (o->kind == DR_SPR) { const ASpr *a = (const ASpr *)p; fprintf(stderr, " spr %d ext %d sub %.9g x %.9g y %.9g s %g %g r %g a %g", a->spr, a->ext, a->sub, a->x, a->y, a->xs, a->ys, a->rot, a->alpha); }
    fprintf(stderr, "\n");
}
/* the cells (rows of NCX bits) an op paints whole, whatever was under them (DRF_COVER ops) */
/* the pixels (frame pixels) an opaque rectangle op surely paints: [x0, x1) x [y0, y1), not cut to the target; 0 if
 * not known.  (prim_rect fills [ceil(X0 - 0.5), ceil(X1 - 0.5)) with X1 at x2 + 1: a pixel inside it on each side) */
static int rect_px(const uint8_t *b, int *x0, int *y0, int *x1, int *y1) {
    const DrHead *h = (const DrHead *)b;
    const DrState *s = (const DrState *)(b + sizeof(DrHead));
    const ARect *a = (const ARect *)(b + sizeof(DrHead) + sizeof(DrState));
    {
        /* whole numbers at view scale 1 (most: an overlay over the screen): the same values without floating point */
        int ix1, iy1, ix2, iy2, gx, gy;
        if (DBL_HI(&s->xs) == 0x3FF00000u && !DBL_LO(&s->xs) && DBL_HI(&s->ys) == 0x3FF00000u && !DBL_LO(&s->ys) &&
            dint_p(&a->x1, &ix1) && dint_p(&a->y1, &iy1) && dint_p(&a->x2, &ix2) && dint_p(&a->y2, &iy2) &&
            dint_p(&h->xo, &gx) && dint_p(&h->yo, &gy)) {
            int X0 = (ix1 < ix2 ? ix1 : ix2) + gx, X1 = (ix1 < ix2 ? ix2 : ix1) + 1 + gx;
            int Y0 = (iy1 < iy2 ? iy1 : iy2) + gy, Y1 = (iy1 < iy2 ? iy2 : iy1) + 1 + gy;
            if (!(X0 > -30000 && X1 < 30000 && Y0 > -30000 && Y1 < 30000)) return 0;
            *x0 = X0 + 1; *x1 = X1 - 1; *y0 = Y0 + 1 + h->trow; *y1 = Y1 - 1 + h->trow;
            return 1;
        }
    }
    double X0 = (a->x1 < a->x2 ? a->x1 : a->x2) * s->xs + h->xo, X1 = ((a->x1 < a->x2 ? a->x2 : a->x1) + 1) * s->xs + h->xo;
    double Y0 = (a->y1 < a->y2 ? a->y1 : a->y2) * s->ys + h->yo, Y1 = ((a->y1 < a->y2 ? a->y2 : a->y1) + 1) * s->ys + h->yo;
    if (!(s->xs > 0) || !(s->ys > 0) || !(X0 > -30000 && X1 < 30000 && Y0 > -30000 && Y1 < 30000)) return 0;
    *x0 = (int)ceil(X0) + 1; *x1 = (int)floor(X1) - 1; *y0 = (int)ceil(Y0) + 1 + h->trow; *y1 = (int)floor(Y1) - 1 + h->trow;
    return 1;
}
static void op_cover(const DrList *L, const DrOp *o, uint64_t *out) {
    dc_cover++;
    const uint8_t *b = L->ar + o->off;
    const DrHead *h = (const DrHead *)b;
    const DrState *s = (const DrState *)(b + sizeof(DrHead));
    const void *p = b + sizeof(DrHead) + sizeof(DrState);
    int x0, y0, x1, y1, r;
    memset(out, 0, sizeof(uint64_t) * NCY);
    switch (o->kind) {
    case DR_FILL: case DR_CLEAR: x0 = 0; y0 = h->trow; x1 = s->tw; y1 = h->trow + h->th; break;
    case DR_RECT:
        if (!rect_px(b, &x0, &y0, &x1, &y1)) return;
        (void)p;
        break;
    case DR_COMP: {
        extern void dr_comp_cover(int which, const void *arg, int trow, int tw, int th, uint64_t *out);
        const AComp *a = (const AComp *)p;
        dr_comp_cover(a->which, (const uint8_t *)(a + 1) + ((a->nkey + 7) & ~7) + sizeof(AComp2), h->trow, s->tw, h->th, out);
        return;
    }
    default: return;
    }
    /* the cells wholly inside [x0, x1) x [y0, y1), within the target */
    if (x0 < 0) x0 = 0;
    if (y0 < h->trow) y0 = h->trow;
    if (x1 > s->tw) x1 = s->tw;
    if (y1 > h->trow + h->th) y1 = h->trow + h->th;
    {
        int ca = (x0 + 7) >> 3, cb = x1 >> 3;
        uint64_t m;
        if (cb <= ca) return;
        m = (cb - ca >= 64 ? ~0ull : ((1ull << (cb - ca)) - 1)) << ca;
        for (r = (y0 + 7) >> 3; r < (y1 >> 3) && r < NCY; r++) out[r] = m;
    }
}
/* op_cover of this frame's ops, made once a frame (both passes of compare() ask for it) */
#define NCOVC 24
static int covc_op[NCOVC], covc_n, cov_umin, cov_umin_a, cmp_why;
static uint64_t covc_m[NCOVC][NCY];
static void op_cover_c(const DrList *L, const DrOp *o, uint64_t *out) {
    int k, idx = (int)(o - L->op);
    for (k = 0; k < covc_n; k++)
        if (covc_op[k] == idx) { memcpy(out, covc_m[k], sizeof covc_m[k]); return; }
    op_cover(L, o, out);
    if (covc_n < NCOVC) { covc_op[covc_n] = idx; memcpy(covc_m[covc_n], out, sizeof covc_m[covc_n]); covc_n++; }
}
/* box (frame pixels) into the changed cells, less the cells in cov */
static void dm_mark_less(int x0, int y0, int x1, int y1, const uint64_t *cov) {
    int r;
    uint64_t m;
    if (x0 < 0) x0 = 0;
    if (y0 < ty0_) y0 = ty0_;
    if (x1 > tx1_) x1 = tx1_;
    if (y1 > ty1_) y1 = ty1_;
    if (x1 <= x0 || y1 <= y0) return;
    m = cmask(x0, x1);
    for (r = y0 >> 3; r < (y1 + 7) >> 3; r++) dm[r] |= m & ~cov[r];
    dm_sum_add(y0 >> 3, (y1 + 7) >> 3, m);
}
/* DR_DOTS ops (a snow field's simplified dots, -snowlite): a field whose op changed marks only the dots that moved -
 * the boxes of the dots that differ from the paired op of the last frame - instead of the whole field.  Pairs: the
 * k-th unmatched DOTS op of each frame, when both frames have as many, no scroll, the same transform and state and
 * the same count, colour, alpha and radius; the other dots draw the same pixels in both frames (opaque or not, a dot
 * that did not move stamps the same place).  Everything else: the whole boxes, as for any op. */
#define DP_MAX 64
static int dp_n, dp_b[DP_MAX], dp_a[DP_MAX];
static const ADots *dots_args(const DrList *L, const DrOp *o) { return (const ADots *)(L->ar + o->off + sizeof(DrHead) + sizeof(DrState)); }
static void dots_pair(const DrList *A, const DrList *B) {
    int i, nb = 0, na = 0, k;
    dp_n = 0;
    if (sx_ || sy_) return;
    for (i = 0; i < B->n; i++) if (B->op[i].kind == DR_DOTS && B->op[i].m < 0 && nb < DP_MAX) dp_b[nb++] = i;
    for (i = 0; i < A->n; i++) if (A->op[i].kind == DR_DOTS && A->op[i].m < 0 && na < DP_MAX) dp_a[na++] = i;
    if (!nb || nb != na) return;
    for (k = 0; k < nb; k++) {
        const DrOp *b = &B->op[dp_b[k]], *a = &A->op[dp_a[k]];
        const uint8_t *pb = B->ar + b->off, *pa = A->ar + a->off;
        const DrHead *hb = (const DrHead *)pb, *ha = (const DrHead *)pa;
        const ADots *db = dots_args(B, b), *da = dots_args(A, a);
        if (b->len != a->len || memcmp(pb + sizeof(DrHead), pa + sizeof(DrHead), sizeof(DrState)) ||
            hb->xo != ha->xo || hb->yo != ha->yo || hb->trow != ha->trow || hb->th != ha->th ||
            db->n != da->n || db->col != da->col || memcmp(&db->alpha, &da->alpha, 8) || memcmp(&db->r, &da->r, 8)) {
            dp_b[k] = dp_a[k] = -1;
        }
    }
    dp_n = nb;
}
/* the k of a paired DOTS op (index i of list B or A), or -1 */
static int dots_partner(int i, int inb) {
    int k;
    for (k = 0; k < dp_n; k++) if ((inb ? dp_b[k] : dp_a[k]) == i) return k;
    return -1;
}
/* the boxes of op o's dots that differ from those of p (same count), with the given cover */
static void dots_mark_moved(const DrList *L, const DrOp *o, const DrList *PL, const DrOp *p, const uint64_t *cov) {
    const uint8_t *b = L->ar + o->off;
    const DrHead *h = (const DrHead *)b;
    const DrState *s = (const DrState *)(b + sizeof(DrHead));
    const ADots *d = dots_args(L, o), *e = dots_args(PL, p);
    double pad = (d->r + 1.5) * (fabs(s->xs) > fabs(s->ys) ? fabs(s->xs) : fabs(s->ys));
    int i;
    for (i = 0; i < d->n; i++) {
        double X, Y;
        if (!memcmp(&d->xy[2 * i], &e->xy[2 * i], 16)) continue;
        X = d->xy[2 * i] * s->xs + h->xo; Y = d->xy[2 * i + 1] * s->ys + h->yo;
        if (!(X > -30000 && X < 30000 && Y > -30000 && Y < 30000)) { dm_mark_less(o->x0, o->y0, o->x1, o->y1, cov); return; }
        dm_mark_less((int)floor(X - pad) - 2, (int)floor(Y - pad) - 2 + h->trow, (int)ceil(X + pad) + 2, (int)ceil(Y + pad) + 2 + h->trow, cov);
    }
}
#define LOOK 12
int g_dr_samelist = 1;
static unsigned long st_samelist;
static int lists_same(const DrList *A, const DrList *B) {
    const DrOp *a = A->op, *b = B->op;
    uint16_t k, n;
    if (!g_dr_samelist || A->n != B->n || A->used != B->used || A->n <= 0 || A->n > 600 || (A->used & 3)) return 0;
    n = (uint16_t)A->n;
    for (k = 0; k < n; k++, a++, b++)
        if (a->kind != b->kind || a->len != b->len || a->clen != b->clen || a->off != b->off ||
            ((a->flags ^ b->flags) & (DRF_DITHER | DRF_ANYPOS | DRF_FIXBOX | DRF_COVER)))
            return 0;
    return words_eq((const uint32_t *)A->ar, (const uint32_t *)B->ar, (int)(A->used >> 2));
}
/* The changed places of this frame against the last one (0: everything is to be drawn).  First the ops are matched
 * (the same op, moved by the scroll, in the same order); then the boxes of the unmatched ones are marked - less the
 * cells that a matched op after them paints whole: there the pixel is that op's (and what follows), as last frame. */
static int compare(void) {
    DrList *A = PREV, *B = CUR;
    int i = 0, j = 0, k, r;
    uint64_t cov[NCY], c1[NCY];
    memset(dm, 0, sizeof dm);
    dm_sum_ok = 0;
    sx_ = sy_ = 0;
    sx0_ = sx1_ = 0;
    nsrr = 0;
    dbg_n = 0;
    ty0_ = B->trow; ty1_ = B->trow + B->th; tx1_ = B->tw;
    cmp_why = 1;
    if (!A->valid || A->tw != B->tw) return 0;
    if (A->bt != B->bt) return 0;
    cmp_why = 2;
    if (A->vok != B->vok) return 0;
    if (B->vok) {
        double dx = B->vxo - A->vxo, dy = B->vfyo - A->vfyo;
        cmp_why = 3;
        if (A->vxs != B->vxs || A->vys != B->vys) return 0;
        cmp_why = 4;
        if (!(dx > -64 && dx < 64 && dy > -64 && dy < 64) || dx != floor(dx) || dy != floor(dy)) return 0;
        sx_ = (int)dx;
        sy_ = (int)dy;
        if (B->bt && (sx_ || sy_)) return 0;
    }
    cmp_why = 0;
    covc_n = 0;
    if (!sx_ && !sy_ && lists_same(A, B)) {
        DrOp *a = A->op, *b = B->op;
        uint16_t q, n = (uint16_t)B->n;
        for (q = 0; q < n; q++, a++, b++) {
            if (b->flags & DRF_FIXBOX) op_box(B, b);
            else {
                if (!(a->flags & DRF_BOX)) op_box(A, a);
                b->x0 = a->x0; b->x1 = a->x1;
                b->y0 = a->y0; b->y1 = a->y1;
                b->flags |= DRF_BOX;
                if (fr_bt && b->kind == DR_TEXT) {
                    b->ox0 = a->ox0; b->ox1 = a->ox1;
                    b->oy0 = a->oy0; b->oy1 = a->oy1;
                    b->wbi = a->wbi;
                    b->flags = (uint8_t)(b->flags & ~(DRF_CLIP | DRF_CLIPQ));
                }
            }
            if ((b->flags & DRF_CLIPQ) && !(a->flags & DRF_CLIPQ))
                b->flags = (uint8_t)((b->flags & ~(DRF_CLIPQ | DRF_CLIP)) | (a->flags & DRF_CLIP));
            a->m = q;
            b->m = q;
        }
        st_same += n;
        st_samelist++;
        if (fr_bt) bt_union(B);
        fr_unmatched = 0;
        cov_umin = B->n;
        cov_umin_a = A->n;
        goto uncovered;
    }
    for (k = 0; k < A->n; k++) A->op[k].m = -1;
    for (k = 0; k < B->n; k++) B->op[k].m = -1;
    while (i < B->n) {
        DrOp *b = &B->op[i];
        /* (an op put again by dr_reissue is the last frame's op at its place: not compared) */
        if (j < A->n && ((__builtin_expect(B->pre_any != 0, 0) && !sx_ && !sy_ && B->pre[i] == j + 1) || op_same(A, &A->op[j], B, b))) {
            DrOp *a = &A->op[j];
            if (b->flags & DRF_FIXBOX) op_box(B, b);
            else {
                if (!(a->flags & DRF_BOX)) op_box(A, a);
                b->x0 = a->x0 + sx_; b->x1 = a->x1 + sx_;
                b->y0 = a->y0 + sy_; b->y1 = a->y1 + sy_;
                b->flags |= DRF_BOX;
                if (fr_bt && b->kind == DR_TEXT) {
                    /* (its own box and kind: bt_union) */
                    b->ox0 = (int16_t)(a->ox0 + sx_); b->ox1 = (int16_t)(a->ox1 + sx_);
                    b->oy0 = (int16_t)(a->oy0 + sy_); b->oy1 = (int16_t)(a->oy1 + sy_);
                    b->wbi = a->wbi;
                    b->flags = (uint8_t)(b->flags & ~(DRF_CLIP | DRF_CLIPQ));
                }
            }
            /* (blit_exact's answer: the same arguments, positions moved by whole pixels) */
            if ((b->flags & DRF_CLIPQ) && !(a->flags & DRF_CLIPQ))
                b->flags = (uint8_t)((b->flags & ~(DRF_CLIPQ | DRF_CLIP)) | (a->flags & DRF_CLIP));
            a->m = i;
            b->m = j;
            st_same++;
            i++;
            j++;
            continue;
        }
        /* ops of the last frame gone before this one? (signatures first, here: op_same only where they agree) */
        {
            uint32_t bs = op_sig(B, b);
            int ke = A->n - 1 < j + LOOK ? A->n - 1 : j + LOOK;
            for (k = j + 1; k <= ke; k++)
                if (op_sig(A, &A->op[k]) == bs && op_same(A, &A->op[k], B, b)) break;
            if (k <= ke) { j = k; continue; }
        }
        /* ops new before the last frame's next one? */
        if (j < A->n) {
            uint32_t as = op_sig(A, &A->op[j]);
            int ke = B->n - 1 < i + LOOK ? B->n - 1 : i + LOOK;
            for (k = i + 1; k <= ke; k++)
                if (op_sig(B, &B->op[k]) == as && op_same(A, &A->op[j], B, &B->op[k])) break;
            if (k <= ke) { i = k; continue; }
            j++;
        }
        i++;
    }
    if (fr_bt) bt_union(B);
    /* this frame's unmatched ops, last first, with the cells matched ops after them paint whole (covers are made only
     * after the first unmatched op: nothing before it uses them) */
    memset(cov, 0, sizeof cov);
    fr_unmatched = 0;
    dots_pair(A, B);
    {
        int umin = B->n, umin_a = A->n;
        for (i = 0; i < B->n; i++) if (B->op[i].m < 0) { umin = i; break; }
        for (j = 0; j < A->n; j++) if (A->op[j].m < 0) { umin_a = j; break; }
        cov_umin = umin;
        cov_umin_a = umin_a;
    }
    for (i = B->n - 1; i >= 0; i--) {
        DrOp *b = &B->op[i];
        if (b->m < 0) fr_unmatched++;
        if (b->m >= 0) {
            if ((b->flags & DRF_COVER) && i > cov_umin) {
                op_cover_c(B, b, c1);
                for (r = 0; r < NCY; r++) cov[r] |= c1[r];
            }
            continue;
        }
        if (!(b->flags & DRF_BOX)) op_box(B, b);
        if (g_dr_stat > 1 && dbg_n++ < 60) { fprintf(g_dr_log ? g_dr_log : stderr, "   new #%d kind %d box %d,%d-%d,%d\n", i, b->kind, (int)b->x0, (int)b->y0, (int)b->x1, (int)b->y1); dbg_args(B, b); }
        if (b->kind == DR_DOTS && dp_n) {
            int k = dots_partner(i, 1);
            if (k >= 0 && dp_a[k] >= 0) { dots_mark_moved(B, b, A, &A->op[dp_a[k]], cov); continue; }
        }
        dm_mark_less(b->x0, b->y0, b->x1, b->y1, cov);
    }
    /* the last frame's unmatched ops (where they were, moved by the scroll), with the cells painted whole by matched ops
     * that came after them there */
    memset(cov, 0, sizeof cov);
    for (j = A->n - 1; j >= 0; j--) {
        DrOp *a = &A->op[j];
        if (a->m >= 0) {
            DrOp *b = &B->op[a->m];
            if ((b->flags & DRF_COVER) && j > cov_umin_a) {
                op_cover_c(B, b, c1);
                for (r = 0; r < NCY; r++) cov[r] |= c1[r];
            }
            continue;
        }
        if (!(a->flags & DRF_BOX)) op_box(A, a);
        if (g_dr_stat > 1 && dbg_n++ < 60) { fprintf(g_dr_log ? g_dr_log : stderr, "   old #%d kind %d box %d,%d-%d,%d\n", j, a->kind, (int)a->x0, (int)a->y0, (int)a->x1, (int)a->y1); dbg_args(A, a); }
        if (a->kind == DR_DOTS && dp_n) {
            int k = dots_partner(j, 0);
            /* (no scroll when paired: the old boxes are where they were) */
            if (k >= 0 && dp_b[k] >= 0) { dots_mark_moved(A, a, B, &B->op[dp_b[k]], cov); continue; }
        }
        dm_mark_less(a->x0 + sx_, a->y0 + sy_, a->x1 + sx_, a->y1 + sy_, cov);
    }
uncovered:
    /* what the scroll uncovered */
    /* (columns the sideways scroll uncovered; rows of this target the last one's rows, moved, do not reach - the
     * vertical scroll, or the 320x200 window cut elsewhere) */
    if (sx_ > 0) { sx0_ = 0; sx1_ = sx_; }
    if (sx_ < 0) { sx0_ = B->tw + sx_; sx1_ = B->tw; }
    {
        int a0 = A->trow + sy_, a1 = A->trow + A->th + sy_;
        if (a0 > B->trow) dm_mark(0, B->trow, B->tw, a0);
        if (a1 < B->trow + B->th) dm_mark(0, a1, B->tw, B->trow + B->th);
    }
    return 1;
}
/* A frame with 320x200 boxes: what is under each white box (w200_capture_under) is taken when its fill is drawn - the
 * closure then has every cell of the box drawn again first - or kept from the last frame where the box is the same and
 * nothing drawn before it there changed: no op without a match before it touches the box in either frame (matched ops
 * keep their order), and both frames begin with the fill of the whole target.  Then the pixels under it are the last
 * frame's, whatever later ops (its text) do.  Any other white box has its cells drawn again. */
/* does op o of this frame paint every cell of the box [x0, x1) x [y0, y1) whole (the frame's first fill, an opaque
 * rectangle over the screen)? */
static int op_covers_box(const DrList *L, const DrOp *o, int x0, int y0, int x1, int y1) {
    uint64_t c[NCY], m;
    int r;
    if (o->kind == DR_FILL) return 1;
    if (!(o->flags & DRF_COVER)) return 0;
    if (o->kind == DR_RECT) {
        /* (its pixels: the cells it paints whole leave out the frame's edges) */
        int a0, b0, a1, b1;
        if (!rect_px(L->ar + o->off, &a0, &b0, &a1, &b1)) return 0;
        if (x0 < 0) x0 = 0;
        if (y0 < ty0_) y0 = ty0_;
        if (x1 > tx1_) x1 = tx1_;
        if (y1 > ty1_) y1 = ty1_;
        if (x1 <= x0 || y1 <= y0) return 1;
        /* (rect_px leaves out a pixel more than prim_rect can miss on each side: ceil(X0 - 0.5) <= ceil(X0), and
         * ceil(X1 - 0.5) >= floor(X1)) */
        return a0 - 1 <= x0 && b0 - 1 <= y0 && a1 + 1 >= x1 && b1 + 1 >= y1;
    }
    op_cover_c(L, o, c);
    if (x0 < 0) x0 = 0;
    if (y0 < ty0_) y0 = ty0_;
    if (x1 > tx1_) x1 = tx1_;
    if (y1 > ty1_) y1 = ty1_;
    if (x1 <= x0 || y1 <= y0) return 1;
    m = cmask(x0, x1);
    for (r = y0 >> 3; r < (y1 + 7) >> 3; r++) if ((c[r] & m) != m) return 0;
    return 1;
}
static void box_plan(void) {
    DrList *A = PREV, *B = CUR;
    int i, j;
    wbc_n = 0;
    for (i = 0; i < B->n; i++) {
        DrOp *b = &B->op[i];
        int keep, clean;
        if (b->wbi < 0) continue;
        if (!(b->flags & DRF_BOX)) op_box(B, b);
        /* (both frames begin with the same op painting the box's cells whole, nothing moved) */
        clean = !sx_ && !sy_ && i > 0 && B->op[0].m == 0 && op_covers_box(B, &B->op[0], b->x0, b->y0, b->x1, b->y1);
        keep = clean && b->m >= 0 && A->op[b->m].wbi >= 0 && wbc_n < DR_WB && w200_under_kept(b->wbi, A->op[b->m].wbi);
        for (j = 1; keep && j < i; j++) {
            const DrOp *o = &B->op[j];
            if (o->m < 0 && o->x0 < b->x1 && b->x0 < o->x1 && o->y0 < b->y1 && b->y0 < o->y1) keep = 0;
        }
        for (j = 1; keep && j < b->m; j++) {
            const DrOp *o = &A->op[j];
            if (o->m < 0 && o->x0 + sx_ < b->x1 && b->x0 < o->x1 + sx_ && o->y0 + sy_ < b->y1 && b->y0 < o->y1 + sy_) keep = 0;
        }
        if (g_dr_stat > 1) {
            int why = !clean ? 1 : b->m < 0 ? 2 : A->op[b->m].wbi < 0 ? 3 : !w200_under_kept(b->wbi, A->op[b->m].wbi) ? 4 : keep ? 0 : 5;
            fprintf(g_dr_log ? g_dr_log : stderr, "   white #%d wbi %d m %d keep %d why %d first kind %d m %d\n", i, (int)b->wbi, (int)b->m, keep, why, (int)B->op[0].kind, (int)B->op[0].m);
            if (why == 1) { fprintf(g_dr_log ? g_dr_log : stderr, "     first flags %d box %d,%d-%d,%d; white box %d,%d-%d,%d\n", B->op[0].flags, (int)B->op[0].x0, (int)B->op[0].y0, (int)B->op[0].x1, (int)B->op[0].y1, (int)b->x0, (int)b->y0, (int)b->x1, (int)b->y1); dbg_args(B, &B->op[0]); }
            if (why == 5) {
                for (j = 0; j < i; j++) { const DrOp *o = &B->op[j]; if (o->m < 0 && o->x0 < b->x1 && b->x0 < o->x1 && o->y0 < b->y1 && b->y0 < o->y1) { fprintf(g_dr_log ? g_dr_log : stderr, "     new #%d kind %d box %d,%d-%d,%d\n", j, o->kind, (int)o->x0, (int)o->y0, (int)o->x1, (int)o->y1); dbg_args(B, o); } }
                for (j = 0; j < b->m; j++) { const DrOp *o = &A->op[j]; if (o->m < 0 && o->x0 + sx_ < b->x1 && b->x0 < o->x1 + sx_ && o->y0 + sy_ < b->y1 && b->y0 < o->y1 + sy_) { fprintf(g_dr_log ? g_dr_log : stderr, "     old #%d kind %d box %d,%d-%d,%d\n", j, o->kind, (int)o->x0, (int)o->y0, (int)o->x1, (int)o->y1); dbg_args(A, o); } }
            }
        }
        if (keep) wbc_op[wbc_n++] = i;
        else { b->flags |= DRF_WCAP; dm_mark(b->x0, b->y0, b->x1, b->y1); }
    }
}
/* every op that is drawn whole and touches a changed place: its box changes too (until nothing grows) */
static void closure(void) {
    DrList *B = CUR;
    static int *lst, cap;
    int i, k, n = 0, grew, pass = 0;
    /* (the ops that may be drawn whole, once; each pass keeps those not marked yet and not found clippable: a marked
     * one's box is changed already, as the passes over every op found) */
    if (cap < B->n) { cap = B->n + 64; lst = (int *)xrealloc(lst, sizeof(int) * (size_t)cap); }
    for (i = 0; i < B->n; i++) if ((B->op[i].flags & (DRF_CLIP | DRF_WCAP)) != DRF_CLIP) lst[n++] = i;
    do {
        int w = 0;
        grew = 0;
        for (k = 0; k < n; k++) {
            DrOp *b = &B->op[lst[k]];
            if (!(b->flags & DRF_BOX)) op_box(B, b);
            if ((dm_hits(b->x0, b->y0, b->x1, b->y1) || strip_hits(b->x0, b->y0, b->x1, b->y1)) &&
                ((b->flags & DRF_WCAP) || !op_clip(B, b))) {
                if (!dm_covers(b->x0, b->y0, b->x1, b->y1)) {
                    dm_mark(b->x0, b->y0, b->x1, b->y1); grew = 1;
                    if (g_dr_stat > 2) fprintf(g_dr_log ? g_dr_log : stderr, "   closure pass %d: op #%d kind %d box %d,%d-%d,%d flags %d -> cells %d\n", pass, lst[k], b->kind, (int)b->x0, (int)b->y0, (int)b->x1, (int)b->y1, b->flags, dm_count());
                }
                continue;
            }
            if ((b->flags & (DRF_CLIP | DRF_WCAP)) == DRF_CLIP) continue;
            lst[w++] = lst[k];
        }
        n = w;
    } while (grew && n && ++pass < 16);
}

/* ---------------------------------------------------------------- the frame */
static int fr_on;                   /* this frame is recorded */
static int fr_spoiled;              /* something drawn past the record: no comparison with this frame */
void dr_spoil(void) { fr_spoiled = 1; }
/* ---- -lite: a fade by the palette (gfx.c lite_fade).  A one-colour sprite over the whole screen is noted when its
 * Draw comes (at: the ops recorded before it; has_op: an op of its own follows, the two-step picture).  If, at the
 * frame's end, nothing but such covers was recorded from the first of them on, their ops are dropped and the palette
 * is blended instead. */
#define PF_MAX 8
static uint32_t pf_rgb[PF_MAX];
static int pf_a[PF_MAX], pf_at, pf_ops, pf_n, pf_fail;
int dr_pfade_note(uint32_t rgb, int a256, int has_op) {
    if (dr_rec != 1) return 0;
    if (pf_n == PF_MAX) { pf_fail = 1; return 0; }
    if (!pf_n) { pf_at = CUR->n; pf_ops = 0; }
    pf_rgb[pf_n] = rgb; pf_a[pf_n] = a256; pf_n++;
    pf_ops += has_op != 0;
    return 1;
}
/* ---- -lite: a decorative instance's picture kept for some frames (draw.c lite_hold_draw). */
static uint32_t hold_for, hold_epoch = 1, hold_epoch_r = 1;
uint32_t dr_gen(void) { return dr_rec == 1 && fr_on ? CUR->gen : 0; }
/* room 1 (a decoration fixed to the room: draw.c lite_hold_tab): a scroll of the view does not end its hold - its ops
 * are put again with this frame's view (dr_reissue rehead), the same room picture where the view now shows it */
uint32_t dr_hold_epoch(int room) {
    DrList *A = PREV, *B = CUR;
    if (dr_rec != 1 || !fr_on) return 0;
    if (hold_for != B->gen) {
        int bad, moved;
        hold_for = B->gen;
        bad = !A->valid || A->gen + 1 != B->gen || A->vok != B->vok || A->tw != B->tw || A->trow != B->trow || A->th != B->th ||
              (B->vok && (DBL_HI(&A->vxs) != DBL_HI(&B->vxs) || DBL_LO(&A->vxs) != DBL_LO(&B->vxs) ||
                          DBL_HI(&A->vys) != DBL_HI(&B->vys) || DBL_LO(&A->vys) != DBL_LO(&B->vys)));
        moved = B->vok && (DBL_HI(&A->vxo) != DBL_HI(&B->vxo) || DBL_LO(&A->vxo) != DBL_LO(&B->vxo) ||
                           DBL_HI(&A->vfyo) != DBL_HI(&B->vfyo) || DBL_LO(&A->vfyo) != DBL_LO(&B->vfyo));
        if (bad || moved) hold_epoch++;
        if (bad) hold_epoch_r++;
    }
    return room ? hold_epoch_r : hold_epoch;
}
int dr_mark(void) { return CUR->n; }
void dr_truncate(int n) {
    DrList *B = CUR;
    if (n >= 0 && n < B->n) { B->used = B->op[n].off; B->n = n; }
}
unsigned long g_st_hold[2];         /* debug: pictures kept, pictures made */
int dr_reissue(uint32_t gen, int op0, int nops, int doit, int rehead) {
    extern unsigned gt_gen;
    DrList *A = PREV, *B = CUR;
    uint32_t bytes = 0;
    int k;
    if (dr_rec != 1 || !fr_on || !gen || !A->valid || A->gen != gen || A->gen + 1 != B->gen || op0 < 0 || nops < 0 || op0 + nops > A->n) return 0;
    if (rehead && (tp_gen != gt_gen || tp_pix != T.pix || tp_w != T.w || tp_hh != T.h || tp_ab != g_alphablend)) tp_make();
    for (k = 0; k < nops; k++) {
        const DrOp *a = &A->op[op0 + k];
        if (a->kind == DR_TEXT || a->kind == DR_COMP || a->wbi >= 0 || (a->flags & DRF_WCAP)) return 0;
        if (rehead) {
            /* (put with this frame's view: only where the op was drawn into the same target at the same scale, through
             * the room's view - a whole-number offset, as the scroll compare needs) */
            const DrHead *h = (const DrHead *)(A->ar + a->off);
            const DrState *st = (const DrState *)(A->ar + a->off + sizeof(DrHead));
            if (!h->iok || !tp_h.iok || h->trow != tp_h.trow || h->th != tp_h.th || st->tw != tp_s.tw ||
                memcmp(&st->xs, &tp_s.xs, sizeof st->xs) || memcmp(&st->ys, &tp_s.ys, sizeof st->ys) ||
                (a->flags & (DRF_ANYPOS | DRF_FIXBOX)))
                return 0;
        }
        bytes += a->len;
    }
    if (B->n + nops >= 560 || B->used + bytes > 100u * 1024u) return 0;
    if (!doit) return 1;
    if (B->n + nops > B->cap) {
        while (B->n + nops > B->cap) B->cap = B->cap ? B->cap * 2 : 128;
        B->op = (DrOp *)xrealloc(B->op, sizeof(DrOp) * B->cap);
    }
    if (B->n + nops > B->pcap) {
        B->pcap = B->cap;
        B->pre = (int16_t *)xrealloc(B->pre, sizeof(int16_t) * B->pcap);
    }
    if (!B->pre_any) {
        if (B->n) memset(B->pre, 0, sizeof(int16_t) * (size_t)B->n);
        B->pre_any = 1;
    }
    for (k = 0; k < nops; k++) {
        const DrOp *a = &A->op[op0 + k];
        uint8_t *b = (uint8_t *)ar_room(B, a->len);
        DrOp *o = &B->op[B->n];
        memcpy(b, A->ar + a->off, a->len);
        *o = *a;
        if (rehead) {
            memcpy(b, &tp_h, sizeof tp_h);
            o->flags = (uint8_t)(o->flags & ~DRF_BOX);       /* (its box: where it is now) */
        }
        o->m = -1;
        B->pre[B->n++] = (int16_t)(op0 + k + 1);
        o->off = B->used;
        B->used += o->len;
    }
    return 1;
}
unsigned long g_st_pfade[2];        /* debug: frames faded by the palette, frames whose covers had to be drawn */
static void pf_decide(int recorded) {
    extern void gfx_pfade_set(int n, const uint32_t *rgb, const int *a256);
    DrList *B = CUR;
    if (g_dr_stat && pf_n) fprintf(g_dr_log ? g_dr_log : stderr, "PF frame %u: %d covers (a %d ..), %d ops of theirs, %d ops after the first, recorded %d fail %d\n",
                                   (unsigned)g_frame, pf_n, pf_a[0], pf_ops, (int)(B->n - pf_at), recorded, pf_fail);
    if (recorded && pf_n && !pf_fail && B->n - pf_at == pf_ops) {
        if (pf_ops) { B->used = B->op[pf_at].off; B->n = pf_at; }
        gfx_pfade_set(pf_n, pf_rgb, pf_a);
        g_st_pfade[0]++;
    } else {
        gfx_pfade_set(0, pf_rgb, pf_a);
        if (pf_n) g_st_pfade[1]++;
    }
    pf_n = 0; pf_fail = 0;
}
/* ---- the base picture: the frame as its first base_n ops draw it, kept while those ops stay as they were (the same
 * ops, in the same places, no scroll).  Where they paint every pixel of a cell (base_cov), a changed cell is copied
 * from it instead of drawn again by them (Hotland: the tiles and seven dark rectangles under the lava, dithered); its
 * cells are made when first needed (base_ok).  Only ops that can be drawn within rectangles are taken (an op drawn
 * whole into it would draw over cells already made). */
int g_dr_base = 1;                      /* -nodrbase (test): no base picture */
static uint8_t *base_pix;
static int base_n, base_n_keep, base_trow, base_th, base_tw;
static uint64_t base_ok[NCY], base_cov[NCY];
static unsigned long st_base_cells, st_base_made, st_base_new;
/* after every frame's matching (compare: the ops of this frame against the last one's): the base stays only while its
 * ops are matched where they were - checked on every frame, also those then drawn whole; a frame not compared drops it */
static int base_P;                     /* this frame: its first ops matched in place */
static int base_stable, base_lastP;     /* frames the matched prefix has not shrunk */
static void base_check(DrList *B, int compared) {
    int P;
    if (!compared || !g_dr_base || fr_box || sx_ || sy_ || g_dr_opt != 1) { base_n = 0; base_P = 0; base_stable = 0; return; }
    for (P = 0; P < B->n && B->op[P].m == P; P++) ;
    base_P = P;
    if (base_n && (P < base_n || B->trow != base_trow || B->th != base_th || B->tw != base_tw)) base_n = 0;
}
/* an op whose pixels are blends or dither patterns (several times a copy's cost a pixel) */
static int op_blends(const DrList *L, const DrOp *o) {
    const uint8_t *p = L->ar + o->off + sizeof(DrHead) + sizeof(DrState);
    if (o->flags & DRF_DITHER) return 1;
    switch (o->kind) {
    case DR_RECT: { int q = ((const ARect *)p)->qa; return q >= 0 && q < 256; }
    case DR_SPRX: { int q = ((const ASprX *)p)->ka; return q == -3 || (q >= 0 && q < 256); }
    case DR_SROW: { int q = ((const ASRow *)p)->ka; return q == -3 || (q >= 0 && q < 256); }
    case DR_SPR: case DR_BG: case DR_TILE: case DR_RECTC: case DR_POLY: case DR_TRI: case DR_ELL: case DR_SURF: {
        /* (their alpha below 1) */
        const double *a = o->kind == DR_SPR ? &((const ASpr *)p)->alpha : o->kind == DR_BG ? &((const ABg *)p)->alpha :
                          o->kind == DR_TILE ? &((const ATile *)p)->t.alpha : o->kind == DR_RECTC ? &((const ARectC *)p)->alpha :
                          o->kind == DR_POLY ? &((const APoly *)p)->alpha : o->kind == DR_TRI ? &((const ATri *)p)->alpha :
                          o->kind == DR_ELL ? &((const ARect *)p)->alpha : &((const ASurf *)p)->alpha;
        return dlt1_p(a);
    }
    case DR_DOTS: return dlt1_p(&((const ADots *)p)->alpha);
    case DR_USER: return (((const AUser *)p)->uflags & DRU_BLEND) != 0;
    }
    return 0;
}
/* ops [0, base_n) of this frame come from the base picture where it covers (0: no base) */
static int base_use(DrList *B) {
    int P = base_P, i, any = 0, r, cheap = 1;
    uint64_t c1[NCY];
    if (base_n) return base_n;
    if (!g_dr_base || fr_box || sx_ || sy_ || g_dr_opt != 1) return 0;
    /* a new one: the ops before the first that changed, up to one that cannot be drawn within rectangles - when they
     * have stayed so for a few frames and some of them blend or dither (drawn again cell by cell they cost several
     * times a copy; opaque blits not: Waterfall's falls, whose frames change every fifth frame) */
    if (P < base_lastP) base_stable = 0;
    base_lastP = P;
    if (++base_stable < 4) return 0;
    for (i = 0; i < P; i++) {
        DrOp *o = &B->op[i];
        if (o->kind == DR_TEXT || o->wbi >= 0 || (o->flags & DRF_WCAP)) break;
        if (o->kind != DR_COMP && !op_clip(B, o)) break;
        if (op_blends(B, o)) cheap = 0;
    }
    P = i;
    if (P < 2 || cheap) return 0;
    memset(base_cov, 0, sizeof base_cov);
    for (i = 0; i < P; i++)
        if (B->op[i].flags & DRF_COVER) {
            op_cover(B, &B->op[i], c1);
            for (r = 0; r < NCY; r++) base_cov[r] |= c1[r];
        }
    for (r = 0; r < NCY; r++) if (base_cov[r]) any = 1;
    if (!any) return 0;
    if (!base_pix) base_pix = (uint8_t *)xmalloc(320 * 240);
    memset(base_ok, 0, sizeof base_ok);
    base_n = P;
    base_trow = B->trow; base_th = B->th; base_tw = B->tw;
    st_base_new++;
    return base_n;
}
/* the cells of m (frame rows [y0, y1)) from the base picture to the frame */
static void base_copy(const uint64_t *m, int y0, int y1) {
    int r, ra[20], rb[20], n, k, y;
    for (r = y0 >> 3; r < NCY && r * 8 < y1; r++) {
        int a = r * 8 > y0 ? r * 8 : y0, e = r * 8 + 8 < y1 ? r * 8 + 8 : y1;
        if (!m[r]) continue;
        n = cells_runs(m[r], ra, rb);
        for (k = 0; k < n; k++) {
            int x0 = ra[k] * 8, x1 = rb[k] * 8 > 320 ? 320 : rb[k] * 8;
            for (y = a; y < e; y++) memcpy(g_fb320 + y * 320 + x0, base_pix + y * 320 + x0, (size_t)(x1 - x0));
        }
    }
}
/* ---- the top layer: a run of ops [lay_s0, lay_s1) that stay as they were and only put their own pixels down (copies,
 * opaque blits and fills: what they leave a pixel does not depend on what was there), over something that changes -
 * Core's tiles and rails over its glow, new every frame.  Their composite is kept as a picture with the pixels they
 * set (lay_runs, per frame row) - found by drawing them over two different fills: a pixel they set is the same in
 * both - and copied where they would be drawn again. */
int g_dr_layer;                         /* -drlayer (test): its ops change too often in the rooms tried (Core) */
static uint8_t *lay_pix, *lay_tmp;      /* the layer's ops drawn over 0s and over 255s (its pixels: where both agree) */
static uint16_t *lay_runs;
static uint32_t lay_srow[241], lay_runcap;
static int lay_s0, lay_s1, lay_ok, lay_trow, lay_th, lay_tw, lay_c0, lay_c1, lay_stable;
static uint64_t lay_bad[NCY];           /* cells where an op of the layer changed since it was made: drawn as usual */
static int lay_made_room;               /* layers made in this room */
static unsigned long st_lay_new, st_lay_used;
static int op_clip(const DrList *L, DrOp *o);
/* an op of a layer: puts only its own pixels down, and can be drawn within rectangles (its cells drawn again alone) */
static int op_paints(const DrList *L, const DrOp *o);
static int lay_op(DrList *L, DrOp *o) { return op_paints(L, o) && (o->kind == DR_COMP || op_clip(L, o)); }
/* an op that only puts its own pixels down */
static int op_paints(const DrList *L, const DrOp *o) {
    const uint8_t *p = L->ar + o->off + sizeof(DrHead) + sizeof(DrState);
    if (o->wbi >= 0 || (o->flags & (DRF_WCAP | DRF_DITHER))) return 0;
    switch (o->kind) {
    case DR_COMP: return 1;
    case DR_SPRX: return ((const ASprX *)p)->ka == 256;
    case DR_SROW: return ((const ASRow *)p)->ka == 256;
    case DR_RECT: return ((const ARect *)p)->qa == 256;
    case DR_SPR: { const double *a = &((const ASpr *)p)->alpha; return DBL_HI(a) == 0x3FF00000u && !DBL_LO(a); }
    case DR_TILE: { const double *a = &((const ATile *)p)->t.alpha; return DBL_HI(a) == 0x3FF00000u && !DBL_LO(a); }
    case DR_BG: { const double *a = &((const ABg *)p)->alpha; return DBL_HI(a) == 0x3FF00000u && !DBL_LO(a); }
    }
    return 0;
}
static void lay_mark(uint64_t *bad, int x0, int y0, int x1, int y1) {
    int r;
    uint64_t m;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 320) x1 = 320;
    if (y1 > 240) y1 = 240;
    if (x1 <= x0 || y1 <= y0) return;
    m = cmask(x0, x1);
    for (r = y0 >> 3; r < (y1 + 7) >> 3; r++) bad[r] |= m;
}
/* after the matching (base_check's frames): the layer stays while its ops are matched - followed through the matching
 * (lay_idx: their places in this frame's list), in order; an op of it changed where it was (between its neighbours'
 * new places as between their old ones) spoils its cells, old and new (lay_bad); ops drawn between its ops now (the
 * player walking past a rail) spoil theirs for this frame (lay_fbad) - those cells are drawn as usual */
#define LAYMAX 256
static int lay_idx[LAYMAX], lay_n, lay_skip;
static uint64_t lay_fbad[NCY];
static void lay_check(DrList *B, int compared) {
    int i, j, a = -1, best0 = 0, best1 = 0, changed = 0;
    lay_skip = 0;
    if (!compared || !g_dr_layer || fr_box || sx_ || sy_ || g_dr_opt != 1 || base_n) { lay_ok = 0; lay_stable = 0; return; }
    if (lay_ok) {
        DrList *A = PREV;
        int nb = 0, r, nw[LAYMAX], res[LAYMAX], why = 0;
        if (B->trow != lay_trow || B->th != lay_th || B->tw != lay_tw) { lay_ok = 0; why = 1; }
        for (j = 0; lay_ok && j < lay_n; j++) {
            int ia = lay_idx[j];
            if (ia >= A->n) { lay_ok = 0; why = 2; break; }
            nw[j] = A->op[ia].m;
        }
        /* changed in place: the op at the same distance from the nearest one before it that has its place now (or
         * after it, for the first ones) */
        for (j = 0; lay_ok && j < lay_n; j++) {
            int ib = -1, k;
            DrOp *b, *ao;
            if (nw[j] >= 0) { res[j] = nw[j]; continue; }
            if (j > 0) ib = res[j - 1] + (lay_idx[j] - lay_idx[j - 1]);
            else {
                for (k = 1; k < lay_n && nw[k] < 0; k++) ;
                if (k < lay_n) ib = nw[k] - (lay_idx[k] - lay_idx[0]);
            }
            if (ib < 0 || ib >= B->n || B->op[ib].m >= 0) { lay_ok = 0; why = 3; break; }
            res[j] = ib;
            /* (it leaves the layer: drawn as usual from now on, between the layer's ops, its cells stale for good - an
             * animated one would have the layer made again every few frames) */
            b = &B->op[ib];
            ao = &A->op[lay_idx[j]];
            if (!(b->flags & DRF_BOX)) op_box(B, b);
            if (!(ao->flags & DRF_BOX)) op_box(A, ao);
            lay_mark(lay_bad, b->x0, b->y0, b->x1, b->y1);
            lay_mark(lay_bad, ao->x0, ao->y0, ao->x1, ao->y1);
            nw[j] = -2;
        }
        if (lay_ok) {
            int q = 0;
            for (j = 0; j < lay_n; j++) if (nw[j] != -2) nw[q++] = nw[j];
            lay_n = q;
            if (lay_n < 4) { lay_ok = 0; why = 6; }
        }
        for (j = 1; lay_ok && j < lay_n; j++) if (nw[j] <= nw[j - 1]) { lay_ok = 0; why = 4; }
        if (lay_ok) {
            /* the ops between them that are not the layer's: their cells this frame (drawn within them) */
            memset(lay_fbad, 0, sizeof lay_fbad);
            for (j = 0; j + 1 < lay_n; j++)
                for (i = nw[j] + 1; i < nw[j + 1]; i++) {
                    DrOp *o = &B->op[i];
                    if (o->kind != DR_COMP && !op_clip(B, o)) lay_skip = 1;
                    if (!(o->flags & DRF_BOX)) op_box(B, o);
                    lay_mark(lay_fbad, o->x0, o->y0, o->x1, o->y1);
                }
            for (j = 0; j < lay_n; j++) lay_idx[j] = nw[j];
            lay_s0 = nw[0];
            lay_s1 = nw[lay_n - 1] + 1;
            for (r = 0; r < NCY; r++) nb += __builtin_popcountll(lay_bad[r]);
            if (nb > NCX * NCY / 2) { lay_ok = 0; why = 5; }      /* (stale over half: not worth it) */
        }
        if (lay_ok) return;
        if (g_dr_stat > 1) fprintf(g_dr_log ? g_dr_log : stderr, "   layer %d-%d dropped (why %d)\n", lay_s0, lay_s1, why);
        lay_stable = 0;
    }
    /* a candidate: the longest run of matched painting ops after an op that changed */
    for (i = 0; i <= B->n; i++) {
        int ok = i < B->n && B->op[i].m == i && changed && lay_op(B, &B->op[i]);
        if (i < B->n && B->op[i].m < 0) changed = 1;
        if (ok) { if (a < 0) a = i; }
        else if (a >= 0) { if (i - a > best1 - best0) { best0 = a; best1 = i; } a = -1; }
    }
    if (best1 - best0 < 8 || best1 - best0 > LAYMAX) { lay_stable = 0; return; }
    if (best0 == lay_c0 && best1 == lay_c1) lay_stable++;
    else { lay_c0 = best0; lay_c1 = best1; lay_stable = 1; }
}
/* ops [s0, s1) of B drawn whole into buf (the target's rows of a frame) */
static void lay_draw(DrList *B, int s0, int s1, uint8_t *buf) {
    int i;
    gfx_flush();
    dr_base = buf;
    for (i = s0; i < s1; i++) op_draw(B, &B->op[i]);
    gfx_flush();
    dr_base = g_fb320;
}
/* every byte of v nonzero ((v - 0x01010101) & ~v & 0x80808080 is nonzero exactly when some byte is 0) */
static inline int lay_alldiff(uint32_t v) { return !((v - 0x01010101u) & ~v & 0x80808080u); }
/* the layer's runs from its two pictures */
static void lay_runs_make(void) {
    uint32_t k = 0;
    int y;
    for (y = 0; y < 240; y++) {
        const uint8_t *a = lay_pix + y * 320, *b = lay_tmp + y * 320;
        int x = 0;
        lay_srow[y] = k;
        while (x < 320) {
            int st;
            uint32_t va, vb;
            /* (4 pixels a step while they all differ / all agree: a byte loop costs a 386 ~10 clocks a pixel) */
            while (x + 4 <= 320 && (memcpy(&va, a + x, 4), memcpy(&vb, b + x, 4), lay_alldiff(va ^ vb))) x += 4;
            while (x < 320 && a[x] != b[x]) x++;
            if (x >= 320) break;
            st = x;
            while (x + 4 <= 320 && (memcpy(&va, a + x, 4), memcpy(&vb, b + x, 4), va == vb)) x += 4;
            while (x < 320 && a[x] == b[x]) x++;
            if (k >= lay_runcap) {
                lay_runcap = lay_runcap ? lay_runcap * 2 : 2048;
                lay_runs = (uint16_t *)xrealloc(lay_runs, sizeof(uint16_t) * 2 * lay_runcap);
            }
            lay_runs[2 * k] = (uint16_t)st;
            lay_runs[2 * k + 1] = (uint16_t)(x - st);
            k++;
        }
    }
    lay_srow[240] = k;
}
static int replay_ops(DrList *B, int i0, int i1);
/* the layer from ops [lay_c0, lay_c1) (lay_check's candidate, stable for a few frames), or the one there, its stale
 * cells drawn again: 1 if there is one to use this frame */
static int lay_make(DrList *B) {
    int y;
    if (lay_ok) return !lay_skip;
    /* (made after a second of the same candidate, at most 4 times a room: two pictures of its ops cost a 386 ~2 frames) */
    if (!g_dr_layer || lay_stable < 30 || lay_made_room >= 4 || lay_c1 - lay_c0 < 8 || lay_c1 - lay_c0 > LAYMAX ||
        lay_c1 > B->n)
        return 0;
    lay_made_room++;
    if (!lay_pix && !(lay_pix = (uint8_t *)malloc(320 * 240))) return 0;   /* (8 MB: no room, no layer) */
    if (!lay_tmp && !(lay_tmp = (uint8_t *)malloc(320 * 240))) return 0;
    memset(lay_pix, 0, 320 * 240);
    memset(lay_tmp, 0xFF, 320 * 240);
    lay_draw(B, lay_c0, lay_c1, lay_pix);
    lay_draw(B, lay_c0, lay_c1, lay_tmp);
    lay_runs_make();
    lay_s0 = lay_c0; lay_s1 = lay_c1;
    lay_n = lay_c1 - lay_c0;
    for (y = 0; y < lay_n; y++) lay_idx[y] = lay_c0 + y;
    lay_trow = B->trow; lay_th = B->th; lay_tw = B->tw;
    memset(lay_bad, 0, sizeof lay_bad);
    memset(lay_fbad, 0, sizeof lay_fbad);
    lay_ok = 1;
    st_lay_new++;
    return 1;
}
/* the layer's pixels to the frame: rows [y0, y1), within the cells of m (NULL: everywhere) */
static void lay_copy(const uint64_t *m, int y0, int y1) {
    int y;
    for (y = y0; y < y1; y++) {
        uint32_t kk = lay_srow[y], k1 = lay_srow[y + 1];
        uint8_t *d = g_fb320 + y * 320;
        const uint8_t *s = lay_pix + y * 320;
        if (kk == k1) continue;
        if (!m) {
            for (; kk < k1; kk++) memcpy(d + lay_runs[2 * kk], s + lay_runs[2 * kk], lay_runs[2 * kk + 1]);
        } else {
            int ra[20], rb[20], n = 0, j;
            if (m[y >> 3]) n = cells_runs(m[y >> 3], ra, rb);
            for (j = 0; j < n; j++) {
                int xa = ra[j] * 8, xb = rb[j] * 8 > 320 ? 320 : rb[j] * 8;
                uint32_t q;
                for (q = kk; q < k1; q++) {
                    int x0 = lay_runs[2 * q], x1 = x0 + lay_runs[2 * q + 1];
                    if (x0 >= xb) break;
                    if (x0 < xa) x0 = xa;
                    if (x1 > xb) x1 = xb;
                    if (x1 > x0) memcpy(d + x0, s + x0, (size_t)(x1 - x0));
                }
            }
        }
    }
}
void dr_room_change(void) {
    int k;
    PREV->valid = 0; CUR->valid = 0; dr_rest = 0; dr_rests = 0; dr_bad = 0; dr_heavy = 0;
    { extern void gfx_fb320_home(void); gfx_fb320_home(); }
    base_n = 0;
    if (base_pix) { free(base_pix); base_pix = NULL; }
    lay_ok = 0; lay_stable = 0; lay_c0 = lay_c1 = 0; lay_made_room = 0;
    { extern void draw_room_free(void), w200_room_free(void); draw_room_free(); w200_room_free(); }
    if (lay_pix) { free(lay_pix); lay_pix = NULL; }
    if (lay_tmp) { free(lay_tmp); lay_tmp = NULL; }
    if (lay_runs) { free(lay_runs); lay_runs = NULL; lay_runcap = 0; }
    /* (8 MB PCs: a busy room's records give their memory back when the next room starts; the next frames grow them
     * again as far as they need) */
    for (k = 0; k < 2; k++) {
        DrList *L = &dls[k];
        if (L->acap > 32768) { free(L->ar); L->ar = NULL; L->acap = 0; L->used = 0; }
        if (L->cap > 512) { free(L->op); L->op = NULL; L->cap = 0; L->n = 0; }
        if (L->pcap > 512) { free(L->pre); L->pre = NULL; L->pcap = 0; }
    }
}
void dr_invalidate(void) { PREV->valid = 0; CUR->valid = 0; base_n = base_n_keep = 0; hold_epoch++; }
void dr_frame_begin(void) {
    DrList *L = CUR;
    int nv = 0, v;
    extern int g_lowres_room;
    fr_on = 0;
    fr_full = 0;
    fr_spoiled = 0;
    dr_rec = 0;
    pf_n = 0; pf_fail = 0;
    L->n = 0;
    L->used = 0;
    L->valid = 0;
    L->vok = 0;
    L->pre_any = 0;
    base_n_keep = base_n;
    base_n = 0;                  /* (kept only by a frame that is recorded: below) */
    if (!g_dr_opt || g_null_render) return;
    {
        static int room = -1;
        if (R.index != room) { room = R.index; dr_room_change(); }
    }
    if (dr_rest > 0) { dr_rest--; PREV->valid = 0; return; }
    {
        /* While the view moves sideways the frame is drawn at once: the column it uncovers puts a changed cell in every
         * row, and on a 386 the work per row costs more than the copying it saves (Snowdin's walks: rig, 29 ms a frame
         * against 26).  Up and down moves, and a view standing still, are recorded. */
        static uint32_t vxl[2] = {1, 1};
        uint32_t lo = 0, hi = 0;
        int moved;
        if (R.views_enabled && R.view[0].visible) { lo = DBL_LO(&R.view[0].x); hi = DBL_HI(&R.view[0].x); }
        moved = lo != vxl[0] || hi != vxl[1];
        vxl[0] = lo; vxl[1] = hi;
        if (moved && g_dr_opt == 1 && !g_dr_check && !g_dr_side) { PREV->valid = 0; return; }
    }
    if (R.views_enabled)
        for (v = 0; v < 8; v++) if (R.view[v].visible && R.view[v].w > 0 && R.view[v].h > 0) nv++;
    if (nv > 1 || g_screen.w != 320 || T.pix != g_screen.pix || g_ffast_on || g_ffast_active || gfx_sharp_frame()) {
        PREV->valid = 0;
        return;
    }
    fr_box = 0;
    fr_bt = 0;
    if (w200_active() && !w200_cut()) {
        /* the whole frame drawn for 320x200: an overworld frame with message boxes (dialogue, menus - glyphs recorded
         * only in case the boxes need more than 200 rows) is recorded (fr_box); a squashed screen and a battle (their
         * glyphs needed, or drawn with rows moved) are not; a fixed screen in a window has no hook to mind */
        if (w200_follow()) {
            if (g_w200_glyph == 2) { PREV->valid = 0; return; }
            fr_box = 1;
        } else if (g_w200_glyph == 2 && g_dr_battle && T.h == 240 && g_screen.h == 240) fr_bt = 1;
        else if (g_w200_glyph) { PREV->valid = 0; return; }
    } else if (g_w200_glyph) { PREV->valid = 0; return; }
    (void)g_lowres_room;
    g_w200_dr = fr_box;
    fr_on = 1;
    dr_rec = 1;
    { extern int w200_map_drawn(void); L->bt = fr_bt ? w200_map_drawn() : 0; }
    base_n = base_n_keep;
    dr_base = g_fb320;
    L->trow = (int)((g_screen.pix - g_fb320) / 320);
    L->tw = g_screen.w;
    L->th = g_screen.h;
    { static uint32_t gen; L->gen = ++gen; }
}
void dr_view(void) {
    DrList *L = CUR;
    if (!fr_on || L->vok) return;
    L->vok = 1;
    L->vxs = g_xs; L->vys = g_ys; L->vxo = g_xo; L->vfyo = g_yo + (int)((T.pix - g_fb320) / 320);
}
/* draw what is recorded, as it is, and draw at once from now on (the frame is then drawn whole) */
void dr_flush(void) {
    DrList *L = CUR;
    int i;
    Target save = T;
    double sxs = g_xs, sys = g_ys, sxo = g_xo, syo = g_yo, sa = g_draw_alpha;
    uint32_t sc = g_draw_color;
    int sf = g_draw_font, sh = g_halign, sv = g_valign, scp = g_circle_prec, sab = g_alphablend;
    if (dr_rec != 1) return;
    dr_rec = 0;
    dr_replaying = 1;
    dr_base = g_fb320;
    for (i = 0; i < L->n; i++) op_draw(L, &L->op[i]);
    dr_replaying = 0;
    T = save;
    gfx_set_transform(sxs, sys, sxo, syo);
    g_draw_alpha = sa; g_draw_color = sc; g_draw_font = sf; g_halign = sh; g_valign = sv; g_circle_prec = scp; g_alphablend = sab;
    fr_full = 1;
    dr_rec = 2;
}
/* too many ops: what is recorded is drawn, and from now on this frame is drawn at once and not kept */
static void dr_overflow(void) {
    if (dr_rec == 1) dr_flush();          /* (the op just recorded included) */
    else if (dr_rec == 2) {
        DrList *L = CUR;
        dr_rec = 0;
        dr_replaying = 1;
        op_draw(L, &L->op[L->n - 1]);
        dr_replaying = 0;
    }
    dr_rec = 0;
    g_w200_dr = 0;            /* (fills drawn at once from now on take what is under them themselves) */
    fr_spoiled = 1;
    /* (the next frames would be as many - a monster's dust: recording 1500 ops costs a 386 more than a frame - so the
     * place rests, longer each time: 1, 4, 16, 64 s) */
    dr_rest = DR_REST << (2 * dr_rests);
    if (dr_rests < 3) dr_rests++;
}
/* the scroll: the frame's rows [trow, trow + th) moved by (sx_, sy_) - the whole frame, by moving where it starts
 * (gfx_fb320_shift: rows outside the target count as unknown anyway, compare() has them drawn again when a target
 * reaches them); -nofbmove: the target's rows copied */
int g_fb_move = 1;
static Target *fr_save;              /* dr_frame_end's saved target: moved with the frame */
static void shift_frame(const DrList *B) {
    int d = sy_ * 320 + sx_;
    if (!d) return;
    if (g_fb_move) {
        extern ptrdiff_t gfx_fb320_shift(ptrdiff_t d);
        uint8_t *old = g_fb320;
        ptrdiff_t delta = gfx_fb320_shift(d);
        if (fr_save && fr_save->pix >= old && fr_save->pix < old + 320 * 240) fr_save->pix += delta;
        dr_base = g_fb320;
        return;
    }
    {
        uint8_t *lo = g_fb320 + B->trow * 320, *hi = lo + B->th * 320;
        if (d > 0) memmove(lo + d, lo, (size_t)(hi - lo - d));
        else memmove(lo, lo - d, (size_t)(hi - lo + d));
    }
}
static uint8_t *chk_prev, *chk_out;
/* plat_dos.c's present: 1 when the frame differs from the last drawn one (moved by the scroll) only in the cells of
 * dr_pres_mask (frame cells; set at the frame's end, taken by the next present) */
int dr_pres_ok;
uint64_t dr_pres_mask[NCY];
int dr_pres_sx, dr_pres_sy;             /* the scroll the mask is relative to (last drawn frame's pixel -> + this) */
int dr_pres_x0, dr_pres_x1;             /* the columns the sideways scroll uncovered (drawn new in every row; not in the
                                         * mask): none when equal */
/* ops [i0, i1) of B drawn again within the changed cells (dm; dm_rects made): layer copies row by row within them,
 * ops that can be drawn within rectangles once a rectangle, others whole; the number drawn */
static int replay_ops(DrList *B, int i0, int i1) {
    int i, k, n = 0;
    for (i = i0; i < i1; i++) {
        DrOp *b = &B->op[i];
        int hd, hs;
        if (!(b->flags & DRF_BOX)) op_box(B, b);
        hd = dm_hits(b->x0, b->y0, b->x1, b->y1);
        hs = nsrr && strip_hits(b->x0, b->y0, b->x1, b->y1);
        if (!hd && !hs) continue;
        n++;
        if (b->kind == DR_COMP) {
            /* a layer copy: once, each row within its changed cells; then within the strip's rectangles */
            if (hd) {
                gc_mask = dm;
                gc_mrow = ((const DrHead *)(B->ar + b->off))->trow;
                op_draw(B, b);
                gc_mask = NULL;
                st_draws_frame++;
            }
            for (k = 0; hs && k < nsrr; k++) {
                gc_x0 = srr[k].x0; gc_x1 = srr[k].x1; gc_y0 = srr[k].y0 - B->trow; gc_y1 = srr[k].y1 - B->trow;
                gc_on = 1;
                op_draw(B, b);
                gc_on = 0;
                st_draws_frame++;
            }
            continue;
        }
        /* (an op drawn whole: the closure put its box in the changed cells, the strip's rectangles leave them out) */
        if ((b->flags & DRF_WCAP) || !op_clip(B, b)) { op_draw(B, b); continue; }
        for (k = 0; hs && k < nsrr; k++) {
            int x0 = srr[k].x0 > b->x0 ? srr[k].x0 : b->x0, x1 = srr[k].x1 < b->x1 ? srr[k].x1 : b->x1;
            int y0 = srr[k].y0 > b->y0 ? srr[k].y0 : b->y0, y1 = srr[k].y1 < b->y1 ? srr[k].y1 : b->y1;
            if (x0 >= x1 || y0 >= y1) continue;
            gc_x0 = x0; gc_x1 = x1; gc_y0 = y0 - B->trow; gc_y1 = y1 - B->trow;
            gc_on = 1;
            op_draw(B, b);
            gc_on = 0;
            st_draws_frame++;
        }
        for (k = 0; hd && k < ndrr; k++) {
            int x0 = drr[k].x0 > b->x0 ? drr[k].x0 : b->x0, x1 = drr[k].x1 < b->x1 ? drr[k].x1 : b->x1;
            if (x1 > B->tw) x1 = B->tw;
            int y0 = drr[k].y0 > b->y0 ? drr[k].y0 : b->y0, y1 = drr[k].y1 < b->y1 ? drr[k].y1 : b->y1;
            if (x0 >= x1 || y0 >= y1) continue;
            gc_x0 = x0; gc_x1 = x1; gc_y0 = y0 - B->trow; gc_y1 = y1 - B->trow;
            gc_on = 1;
            op_draw(B, b);
            gc_on = 0;
            st_draws_frame++;
        }
    }
    return n;
}
void dr_frame_end(void) {
    DrList *B = CUR;
    int i, k, cmp, cells = NCX * NCY, replayed = 0;
    Target save = T;
    double sxs = g_xs, sys = g_ys, sxo = g_xo, syo = g_yo, sa = g_draw_alpha;
    uint32_t sc = g_draw_color;
    int sf = g_draw_font, sh = g_halign, sv = g_valign, scp = g_circle_prec, sab = g_alphablend;
    int gm = g_w200_glyph, sq = 0;
    dr_pres_ok = 0;
    if (!fr_on) {
        extern int gfx_pfade_active(void);
        dr_rec = 0;
        if (!g_null_render && (pf_n || gfx_pfade_active())) pf_decide(0);
        return;
    }
    fr_save = &save;
    {
        extern int gfx_pfade_active(void);
        if (pf_n || gfx_pfade_active()) pf_decide(dr_rec == 1 && !fr_full);
    }
    dr_rec = 0;
    if (fr_box && !fr_full) {
        /* boxes that need more than 200 rows: their glyphs are needed (squashed frame), so the frame is drawn whole
         * with win200.c's hooks; else the glyphs are not used and the text is drawn plain */
        sq = w200_will_squash();
        if (!sq && gm) w200_glyph_mode(0);
    }
    st_frames++;
    st_ops += (unsigned long)B->n;
    if (g_dr_check) {
        if (!chk_prev) { chk_prev = (uint8_t *)xmalloc(320 * 240); chk_out = (uint8_t *)xmalloc(320 * 240); }
        memcpy(chk_prev, g_fb320, 320 * 240);
    }
    if (fr_full) {
        st_full++;
        B->valid = 1;
        cmp = 0;
        base_n = 0;
        lay_ok = 0;
        lay_stable = 0;
    } else {
        cmp = !sq && g_dr_opt == 1 && compare();
        base_check(B, !sq && g_dr_opt == 1 && cmp_why == 0);
        lay_check(B, !sq && g_dr_opt == 1 && cmp_why == 0);
        if (cmp) {
            if (fr_box) box_plan();
            closure();
            strip_rects();
            cells = dm_count();
            {
                int tc = ((B->tw + 7) / 8) * ((B->trow + B->th + 7) / 8 - B->trow / 8);
                /* most of the target: drawn whole (fewer set-ups) */
                if (cells * 4 > tc * 3) cmp = 0;
                /* not worth it here (see dr_rest): three such frames in a row */
                /* (6.34: in a battle, also where the last frame drew three in four of its ops again: bullets all over a
                 * small picture - Napstablook's tears, Toriel's fire - redraw most of it, cut to many rectangles; the
                 * comparison and the cut set-ups cost a 386 more than drawing it at once: DOS harness, nap20t 18.1 ->
                 * 14.7 ms of drawing with a 387, tor22 17.8 -> 16.2) */
                if (g_dr_opt == 1 && !lay_ok && !(lay_stable >= 1 && lay_c1 - lay_c0 >= 8 && lay_made_room < 4) &&
                    ((!g_dr_relax && fr_unmatched > 32 && (gfx_room_battle() ? fr_unmatched * 2 > B->n : fr_unmatched * 3 > B->n * 2)) ||
                     cells * 2 > tc ||
                     (!g_dr_relax && gfx_room_battle() && fr_unmatched > 4 && rep_ops > 8 && rep_last * 4 > rep_ops * 3))) {
                    /* (a place that stays so rests longer each time: 1, 4, 16, 64 s) */
                    if (++dr_bad >= 3) { dr_rest = DR_REST << (2 * dr_rests); dr_bad = 0; if (dr_rests < 3) dr_rests++; }
                } else { dr_bad = 0; dr_rests = 0; }
            }
        }
        if (!cmp) nsrr = 0;          /* (drawn whole: no strip) */
        dr_replaying = 1;
        dr_base = g_fb320;
        fr_cmp = cmp;
        if (cmp && fr_box)
            /* the white boxes that keep what was under them in the last frame (drawn again only within changed cells,
             * if at all: their text) */
            for (k = 0; k < wbc_n; k++) {
                const DrOp *b = &B->op[wbc_op[k]];
                w200_copy_under_prev(b->wbi, PREV->op[b->m].wbi);
            }
        if (!cmp && cmp_why == 0 && !sq && lay_make(B)) {
            /* drawn whole, the layer's ops as its picture */
            uint64_t good[NCY];
            int r, anybad = 0;
            for (i = 0; i < lay_s0; i++) op_draw(B, &B->op[i]);
            gfx_flush();
            for (r = 0; r < NCY; r++) {
                uint64_t bad = lay_bad[r] | lay_fbad[r];
                good[r] = ~bad & ((1ull << NCX) - 1);
                dm[r] = bad;
                anybad |= bad != 0;
            }
            dm_sum_ok = 0;
            lay_copy(anybad ? good : NULL, B->trow, B->trow + B->th);
            if (anybad) {
                /* (where the layer is stale or something is drawn between its ops: its ops and those, there) */
                dm_rects(B->trow, B->trow + B->th);
                replay_ops(B, lay_s0, lay_s1);
                gfx_flush();
            }
            for (i = lay_s1; i < B->n; i++) op_draw(B, &B->op[i]);
            replayed = B->n - (lay_s1 - lay_s0);
            st_full++;
            st_lay_used++;
            cells = NCX * NCY;
        } else if (!cmp) {
            for (i = 0; i < B->n; i++) op_draw(B, &B->op[i]);
            replayed = B->n;
            st_full++;
            cells = NCX * NCY;
        } else if (cells && sx1_ == sx0_ && lay_make(B)) {
            /* the changed cells: the ops before the layer, its picture, the ops after it */
            st_draws_frame = 0;
            shift_frame(B);
            uint64_t all[NCY], good[NCY];
            int r, anybad = 0;
            dm_rects(B->trow, B->trow + B->th);
            replayed += replay_ops(B, 0, lay_s0);
            gfx_flush();
            memcpy(all, dm, sizeof dm);
            for (r = 0; r < NCY; r++) {
                uint64_t bad = lay_bad[r] | lay_fbad[r];
                good[r] = dm[r] & ~bad;
                dm[r] &= bad;
                anybad |= dm[r] != 0;
            }
            dm_sum_ok = 0;
            lay_copy(good, B->trow, B->trow + B->th);
            if (anybad) {
                /* (the changed cells where the layer is stale: its ops there) */
                dm_rects(B->trow, B->trow + B->th);
                replayed += replay_ops(B, lay_s0, lay_s1);
                gfx_flush();
            }
            memcpy(dm, all, sizeof dm);
            dm_sum_ok = 0;
            dm_rects(B->trow, B->trow + B->th);
            replayed += replay_ops(B, lay_s1, B->n);
            st_lay_used++;
            memcpy(dr_pres_mask, dm, sizeof dm);
            dr_pres_sx = sx_; dr_pres_sy = sy_; dr_pres_x0 = sx0_; dr_pres_x1 = sx1_;
            dr_pres_ok = 1;
        } else if (cells || nsrr) {
            int bn;
            st_draws_frame = 0;
            shift_frame(B);
            bn = base_use(B);
            if (bn) {
                /* ops [0, bn) from the base picture in the cells it covers (made there first where it is not yet),
                 * drawn again elsewhere; then the rest of the ops in every changed cell */
                uint64_t all[NCY], use[NCY], need[NCY];
                int r, any_need = 0, any_rest = 0;
                memcpy(all, dm, sizeof dm);
                for (r = 0; r < NCY; r++) {
                    use[r] = dm[r] & base_cov[r];
                    need[r] = use[r] & ~base_ok[r];
                    dm[r] &= ~use[r];
                    any_need |= need[r] != 0;
                    any_rest |= dm[r] != 0;
                }
                dm_sum_ok = 0;
                if (any_need) {
                    uint64_t rest[NCY];
                    memcpy(rest, dm, sizeof dm);
                    memcpy(dm, need, sizeof dm);
                    dm_sum_ok = 0;
                    gfx_flush();
                    dm_rects(B->trow, B->trow + B->th);
                    dr_base = base_pix;
                    replayed += replay_ops(B, 0, bn);
                    gfx_flush();
                    dr_base = g_fb320;
                    for (r = 0; r < NCY; r++) { base_ok[r] |= need[r]; st_base_made += (unsigned long)__builtin_popcountll(need[r]); }
                    memcpy(dm, rest, sizeof dm);
                    dm_sum_ok = 0;
                }
                if (any_rest) {
                    dm_rects(B->trow, B->trow + B->th);
                    replayed += replay_ops(B, 0, bn);
                    gfx_flush();
                }
                base_copy(use, B->trow, B->trow + B->th);
                for (r = 0; r < NCY; r++) st_base_cells += (unsigned long)__builtin_popcountll(use[r]);
                memcpy(dm, all, sizeof dm);
                dm_sum_ok = 0;
                dm_rects(B->trow, B->trow + B->th);
                replayed += replay_ops(B, bn, B->n);
            } else {
                dm_rects(B->trow, B->trow + B->th);
                replayed += replay_ops(B, 0, B->n);
            }
            memcpy(dr_pres_mask, dm, sizeof dm);
            dr_pres_sx = sx_; dr_pres_sy = sy_; dr_pres_x0 = sx0_; dr_pres_x1 = sx1_;
            dr_pres_ok = 1;
        } else {
            shift_frame(B);
            memset(dr_pres_mask, 0, sizeof dr_pres_mask);
            dr_pres_sx = sx_; dr_pres_sy = sy_; dr_pres_x0 = sx0_; dr_pres_x1 = sx1_;
            dr_pres_ok = 1;
        }
        gfx_flush();
        dr_replaying = 0;
        B->valid = 1;
    }
    st_cells += (unsigned long)cells;
    st_replayed += (unsigned long)replayed;
    if (cmp) { rep_last = replayed; rep_ops = B->n; }
    else rep_last = rep_ops = 0;
    /* (round 11) a battle whose recorded frames cost more op draws than drawing them whole - each op drawn again in
     * several of the changed rectangles: Lost Souls' ring of ~120 fire bullets (rip90: 28 rectangles, 1.8 draws an op;
     * the DOS harness drew that window 17 ms a frame faster at once, Undyne the Undying's 3 ms).  Three such frames in
     * a row rest the recording as above (the pixels are the same either way). */
    if (cmp && cells && g_dr_opt == 1 && !g_dr_relax && gfx_room_battle() && B->n > 32 && st_draws_frame * 2 > B->n * 3) {
        if (++dr_heavy >= 3) { dr_rest = DR_REST << (2 * dr_rests); dr_heavy = 0; if (dr_rests < 3) dr_rests++; }
    } else if (cmp) dr_heavy = 0;
    if (g_dr_check && !fr_full) {
        /* the same ops drawn whole over the last frame, as drawing at once would have: the same target pixels? */
        static unsigned long bad;
        int y, x, nd = 0, fx = -1, fy = -1;
        memcpy(chk_out, chk_prev, 320 * 240);
        dr_base = chk_out;
        dr_replaying = 1;
        { extern void gfx_lr_forget(void); gfx_lr_forget(); }
        {
            /* (the screen target is the scratch frame meanwhile: win200.c's hooks draw only into the screen target) */
            uint8_t *sp = g_screen.pix;
            g_screen.pix = chk_out + (sp - g_fb320);
            for (i = 0; i < B->n; i++) op_draw(B, &B->op[i]);
            gfx_flush();
            g_screen.pix = sp;
        }
        dr_replaying = 0;
        dr_base = g_fb320;
        int bx0 = 999, by0 = 999, bx1 = -1, by1 = -1;
        for (y = B->trow; y < B->trow + B->th; y++)
            for (x = 0; x < B->tw; x++)
                if (chk_out[y * 320 + x] != g_fb320[y * 320 + x]) {
                    if (!nd) { fx = x; fy = y; }
                    nd++;
                    if (x < bx0) bx0 = x;
                    if (x > bx1) bx1 = x;
                    if (y < by0) by0 = y;
                    if (y > by1) by1 = y;
                }
        if (nd && g_dr_stat > 1) {
            fprintf(stderr, "   differing pixels in %d,%d-%d,%d; dirty rects:", bx0, by0, bx1 + 1, by1 + 1);
            for (k = 0; k < ndrr; k++) fprintf(stderr, " %d,%d-%d,%d", drr[k].x0, drr[k].y0, drr[k].x1, drr[k].y1);
            fprintf(stderr, "\n");
        }
        if (nd && ++bad <= 50) {
            fprintf(stderr, "DRCHECK frame %u room %s: %d pixels differ (first %d,%d), ops %d, scroll %d,%d, cells %d\n",
                    (unsigned)g_frame, G.room[R.index].name->s, nd, fx, fy, B->n, sx_, sy_, cells);
            /* the ops whose box holds the first one */
            for (i = B->n - 1; i >= 0; i--) {
                const DrOp *o = &B->op[i];
                if (fx >= o->x0 && fx < o->x1 && fy >= o->y0 && fy < o->y1) {
                    fprintf(stderr, "   op there: #%d kind %d flags %d box %d,%d-%d,%d m %d\n", i, o->kind, o->flags, (int)o->x0, (int)o->y0, (int)o->x1, (int)o->y1, (int)o->m);
                    if (g_dr_stat > 1) dbg_args(B, o);
                }
            }
            fprintf(stderr, "   pixel: dr %d whole %d last frame %d\n", g_fb320[fy * 320 + fx], chk_out[fy * 320 + fx], chk_prev[fy * 320 + fx]);
        }
    }
    if (g_dr_stat)
        fprintf(g_dr_log ? g_dr_log : stderr, "DR frame %u ops %d scroll %d,%d cells %d replayed %d rects %d draws %d why %d v %.9g %.9g / %.9g %.9g unm %d calls box %lu cover %lu same %lu far %lu exact %lu hits %lu%s\n", (unsigned)g_frame, B->n, sx_, sy_,
                cells, replayed, ndrr, st_draws_frame, cmp_why, B->vxo, B->vfyo, PREV->vxo, PREV->vfyo, fr_unmatched, dc_box, dc_cover, dc_same, dc_far, dc_exact, dc_hits, fr_full ? " (flushed)" : cmp ? "" : " (whole)");
    if (g_dr_stat && nsrr) fprintf(g_dr_log ? g_dr_log : stderr, "   strip %d-%d in %d rects\n", sx0_, sx1_, nsrr);
    if (g_dr_stat > 2) {
        /* (test) every op of the frame: kind, box, record bytes, matched */
        for (i = 0; i < B->n; i++) {
            const DrOp *o = &B->op[i];
            fprintf(g_dr_log ? g_dr_log : stderr, "   op #%d kind %d len %d clen %d box %d,%d-%d,%d m %d flags %d\n", i, o->kind, o->len, o->clen, (int)o->x0, (int)o->y0, (int)o->x1, (int)o->y1, (int)o->m, o->flags);
        }
    }
    dc_box = dc_cover = dc_same = dc_far = dc_exact = dc_hits = 0;
    T = save;
    fr_save = NULL;
    gfx_set_transform(sxs, sys, sxo, syo);
    g_draw_alpha = sa; g_draw_color = sc; g_draw_font = sf; g_halign = sh; g_valign = sv; g_circle_prec = scp; g_alphablend = sab;
    if (fr_spoiled) { B->valid = 0; dr_pres_ok = 0; }
    if (fr_box && !fr_full && !sq && gm) w200_glyph_mode(gm);
    g_w200_dr = 0;
    fr_cmp = 0;
    dcur ^= 1;
    fr_on = 0;
}
void dr_report(FILE *f) {
    if (!st_frames) return;
    fprintf(f, "retained frame: %lu frames, %lu ops (%lu as last frame), %.1f%% of the cells drawn, %lu ops drawn, %lu whole\n",
            st_frames, st_ops, st_same, 100.0 * st_cells / ((double)st_frames * NCX * NCY), st_replayed, st_full);
    fprintf(f, "retained frame base picture: %lu made, %lu cells copied, %lu cells drawn into it\n", st_base_new, st_base_cells, st_base_made);
    fprintf(f, "retained frame top layer: %lu made, used in %lu frames\n", st_lay_new, st_lay_used);
    fprintf(f, "retained frame memory: records %lu + %lu KB, ops %lu + %lu KB, sprite reach %lu KB\n",
            (unsigned long)dls[0].acap / 1024, (unsigned long)dls[1].acap / 1024, (unsigned long)(dls[0].cap * sizeof(DrOp)) / 1024,
            (unsigned long)(dls[1].cap * sizeof(DrOp)) / 1024, (unsigned long)(spr_reach_n * 4) / 1024);
}
