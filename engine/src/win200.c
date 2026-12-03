/* 200-line output (the 320x200 video modes): which 200 of the 320x240 frame's rows the screen shows.
 *
 * The game draws its 320x240 frame as always and sees nothing of this (views, coordinates and
 * state are untouched; only the picture is cut or squashed on its way to the screen):
 *  - rooms whose view follows the player (the overworld): a 200-row window of the frame around
 *    the player (crop), moving only when the player nears its edges.  Rows outside the window are
 *    not drawn: the screen target is cut to the window while no message box or menu is up.
 *    Message boxes and menus (the game's white-framed black boxes) are shown at the screen edge
 *    they belong to, and while they are up the window goes to their own position; if they need
 *    more than 200 rows the frame is squashed while they are up;
 *  - fixed screens (battles, title, shops, game over, credits...): the 200 rows that hold the
 *    picture when it fits (moved only when new content needs it), otherwise the frame is squashed
 *    to 200 rows (battles: the HUD line and the buttons keep their rows, only the gaps between them
 *    go).  In a squashed frame every opaque text glyph keeps its full height at its new place, so
 *    text is never cut or thinned.
 * All decisions use integer arithmetic only (UTNOFPU.EXE). */
#include "gm.h"
#include "gfx.h"
#include "fixed.h"
#include "dr.h"

extern int g_null_render;   /* gfx.c: a skipped frame (Draw events run, nothing is drawn) */
int g_w200;              /* the screen shows 200 lines (plat_dos.c: a 320x200 mode is in use; SDL: -mode 320x200) */
int g_w200_noclip;       /* test: draw every row even where nothing is shown (-w200noclip) */
int g_w200_log;          /* debug (-w200log): every drawn frame's choice on stderr */
int g_w200_glyph;        /* gfx.c: text glyphs are recorded (1) or drawn with their rows moved (2) this frame */

static int w_on;         /* the frame being drawn (or the last one drawn) goes out in 200 rows */
static int w_room = -2;  /* the room the state below belongs to */
static int w_follow;     /* the room's view followed an instance when it began: crop window */
static int w_fobj = -1;  /* the object it followed */
static int w_y0 = 20;    /* crop: the first frame row shown */
static int w_y0_set;     /* w_y0 already placed in this room */
static int w_sq;         /* fixed screen squashed (kept until the room changes): 1 rows [w_sa, w_sb), 2 battle */
static int w_sa, w_sb;   /* fixed screen: the squashed rows */
static int w_lo, w_hi;   /* fixed screen: the rows that held a picture since the room began */
static int w_c0, w_c1;   /* the frame rows drawn this frame */
static int w_clip;       /* this frame is drawn into rows [w_c0, w_c1) only */
static int w_ui;         /* the last drawn frame had boxes: draw everything (and record glyphs) */
static int w_grab;       /* the room reads the screen back (sprite_create_from_surface): never clip */
static int w_rec;        /* record text glyphs this frame */
static int w_kind;       /* the last drawn frame: 0 window (w_y0) with boxes, 1 squashed (w_map), 2 half rows */
static int w_interact = -2;   /* global slot of "interact" (the player is frozen while it is not 0) */
static int w_hold;        /* ticks the window still stays where a box put it after the box is gone */
uint8_t g_w200_map[200];      /* squashed: the frame row each screen row shows */
uint8_t g_w200_inv[241];      /* squashed: the first screen row whose frame row is >= r */
#define w_map g_w200_map
#define w_inv g_w200_inv
/* battles: the map is known before the frame is drawn (it never changes in the room), so text
 * glyphs are drawn with each row on the frame row that shows it (gfx.c, g_w200_glyph 2) - whole,
 * in the painter's order, and at no cost */
static int w_pre;
static int w_map_id = -1;     /* which map w_map / w_inv hold (rebuilt only when it changes) */
static int w_vy = 1 << 30;    /* the view's y in the last frame (a jump snaps the window) */

/* ---- boxes: a filled white rectangle and a filled black one 3 pixels inside it (every message
 * box and menu box of the game is drawn so) */
#define WB_MAX 24
typedef struct { int x0, x1, y0, y1; uint32_t under; } WBox;  /* [x0, x1) x [y0, y1), frame pixels; under: offset in wb_mem */
static WBox wb_white[WB_MAX], wb_box[WB_MAX];
static int wb_nw, wb_n, wb_shift[WB_MAX], wb_cut;
static int wb_rows0[201], *wb_rows, wb_rows_cap;  /* screen row -> boxes that touch it */
static uint8_t *wb_mem;                            /* what each white rectangle covered */
static size_t wb_mem_n, wb_mem_cap;
/* dr.c (the retained frame, see w200_capture_under below) */
int g_w200_dr;
static int w_lastwhite = -1;                       /* the white box the last w200_fill call recorded */
static WBox wbp_white[WB_MAX];                     /* the last drawn frame's white boxes and the pictures under them */
static int wbp_nw;
static uint8_t *wbp_mem;
static size_t wbp_mem_n, wbp_mem_cap;


/* ---- glyphs of the frame (squash): where the ink is, the pixels it covered, its colour */
typedef struct {
    const uint8_t *mask;         /* ink where non-zero; mw x mh, row stride ms */
    int mw, mh, ms, x, y;        /* frame position of mask (0, 0) */
    uint32_t pre;                /* offset in wg_pre: the mw x mh pixels before the glyph (ink places only) */
    uint8_t col, ok;
    int lf, x2, so;              /* a low-res font's glyph: font + 1, pen x (y: its line's top); so: screen row of y */
    uint8_t ex, cov;             /* ex: its ink was drawn again for its mask (w200_glyph_ex); cov: a fill was drawn over
                                  * its box after it (w200_cover): its ink may be the fill's, so it stays as drawn */
} WGlyph;
static WGlyph *wg;
static int wg_n, wg_cap, wg_lists;   /* wg_lists: the per-row glyph lists are in use */
static uint8_t *wg_pre;
static size_t wg_pre_n, wg_pre_cap;
static int *wg_er, wg_er_first[241], *wg_dr, wg_dr_first[201], wg_er_cap, wg_dr_cap;
/* masks of this frame's glyphs whose ink was taken from the frame (rotated text, w200_glyph_ex); a frame that has
 * such glyphs builds its squash lists anew (their masks are not the font's: equal pointers in two frames would not
 * mean equal masks) */
static uint8_t *wx_pool;
static int wx_drop;             /* a room change gives the pool back at the next drawn frame (the last drawn frame's
                                 * glyph records point into it until then: the F1 menu shows that frame) */
static size_t wx_n;
static int wx_used;
extern int g_w200_xcov;
/* the lines of low-res font text drawn this frame (w200_text_line) */
#define WL_MAX 48
static struct { int font, t, s, x2; } wl[WL_MAX];
static int wl_n;

static uint8_t c_white, c_black;
static int colors_ok;
static void colors(void) {
    if (!colors_ok) { c_white = rgb_index(255, 255, 255); c_black = rgb_index(0, 0, 0); colors_ok = 1; }
}

/* ---- the screen target cut to the drawn rows (draw.c adds w200_yoff() to its transforms) */
int w200_yoff(void) { return w_clip ? -w_c0 : 0; }
int w200_cut(void) { return w_clip; }
int w200_active(void) { return w_on; }
int w200_frame_y0(void) { return w_clip ? w_c0 : 0; }

static int interact_on(void) {
    if (w_interact == -2) w_interact = game_var_slot("interact");
    if (w_interact < 0 || w_interact >= G.nslots) return 0;
    {
        const RValue *v = &g_globals[w_interact];
        return v->type == VT_REAL && !dzero(v->r);
    }
}

/* the followed instance's sprite (the player) in view pixels: rows [*y0, *y1), columns [*x0, *x1);
 * 0 if there is none */
static int focus_box(int *x0, int *x1, int *y0, int *y1) {
    Instance *in;
    int ix, iy, vx, vy, top = 0, left = 0, h = 0, w = 0, obj = R.view[0].obj >= 0 ? R.view[0].obj : w_fobj;
    if (obj < 0) return 0;
    in = inst_resolve_first(obj);
    if (!in || !dfloor_i(in->x, &ix) || !dfloor_i(in->y, &iy) || !dfloor_i(R.view[0].x, &vx) || !dfloor_i(R.view[0].y, &vy))
        return 0;
    if (in->sprite_index >= 0 && in->sprite_index < G.nspr && done(in->image_yscale) && done(in->image_xscale)) {
        const Sprite *s = &G.spr[in->sprite_index];
        top = -s->oy;
        left = -s->ox;
        h = s->h;
        w = s->w;
    }
    *x0 = ix - vx + left;
    *x1 = *x0 + w;
    *y0 = iy - vy + top;
    *y1 = *y0 + h;
    return 1;
}

static void map_battle(void);
static void map_uniform(int a, int b);
extern int g_lite, g_w200_tg2;      /* (gfx.c: scaled 1:1 glyphs go on the map's rows too - w200_text_glyph2) */
/* draw.c, before the frame is drawn (also for skipped frames: the window moves in game time) */
void w200_begin(int lowres, int native_lo, int sharp) {
    if (R.index != w_room) {
        w_room = R.index;
        wx_drop = 1;             /* (the masks of rotated text: only while a room shows such text) */
        /* (the pictures under the last room's boxes, both frames': given back - a dialogue's boxes keep ~50 KB that an
         * 8 MB PC wants for its caches) */
        if (!wb_nw) { free(wb_mem); wb_mem = NULL; wb_mem_cap = wb_mem_n = 0; }
        free(wbp_mem); wbp_mem = NULL; wbp_mem_cap = wbp_mem_n = 0; wbp_nw = 0;
        /* rooms drawn 1:1 whose view follows an instance (the player): the overworld.  Decided when
         * the room begins: cutscenes that stop the view following keep the window */
        w_follow = native_lo && R.views_enabled && R.view[0].visible && R.view[0].obj >= 0;
        w_fobj = R.view[0].obj;
        w_y0_set = 0;
        w_hold = 0;
        w_sq = 0;
        w_grab = 0;
        w_ui = 0;
        w_vy = 1 << 30;
    }
    w_clip = 0;
    w_rec = 0;
    w_pre = 0;
    g_w200_tg2 = 0;
    w200_glyph_mode(0);
    if (!g_w200 || !lowres || sharp || g_screen.w != 320 || g_screen.h != 240) {
        wb_nw = wb_n = wb_cut = 0;
        wg_n = 0;
        w_on = 0;
        return;
    }
    colors();
    if (w_follow && !native_lo) w_follow = 0;    /* (the room's views changed to another scale) */
    if (w_follow) {
        int px0 = 0, px1 = 0, py0 = 0, py1 = 0, has = focus_box(&px0, &px1, &py0, &py1), f = (py0 + py1) / 2, t, vy = 0, k, step = 4;
        dfloor_i(R.view[0].y, &vy);
        /* The window starts with the player in its middle and then moves only when the middle of the
         * player leaves its central 80 rows, at most 4 rows a frame (each move redraws the whole
         * screen); it jumps with the view (room start, teleports). */
        if (!has || f < 0 || f >= 240) t = w_y0_set ? w_y0 : 20;
        else if (!w_y0_set) t = f - 100;
        else if (f - 60 < w_y0) t = f - 60;
        else if (f - 140 > w_y0) t = f - 140;
        else t = w_y0;
        /* While boxes are up (last frame), the window goes (8 rows a frame) to where their edge puts
         * them: the screen is then the original one less 40 rows on the far side, and the one being
         * talked to stays in view.  The player stays whole, and clear of boxes shown elsewhere (the
         * game puts boxes on the other side of the player). */
        if (has && w_y0_set && !g_null_render && wb_n) {
            int top = 0;
            for (k = 0; k < wb_n; k++)
                if (wb_box[k].y0 - wb_shift[k] < 100) top = 1;
            t = top ? 40 : 0;
            for (k = 0; k < wb_n; k++) {
                if (top && wb_box[k].y0 - wb_shift[k] < 100 && wb_shift[k] < t) t = wb_shift[k];
                if (!top && wb_shift[k] > t) t = wb_shift[k];
            }
            for (k = 0; k < wb_n; k++) {
                const WBox *b = &wb_box[k];
                if (b->x0 >= px1 || b->x1 <= px0 || wb_shift[k] == t) continue;
                if (b->y0 - wb_shift[k] >= 100) {         /* at the bottom: the player above it */
                    int lo = py1 - (b->y0 - wb_shift[k]);
                    if (t < lo) t = lo;
                } else {                                  /* at the top: the player below it */
                    int hi = py0 - (b->y1 - wb_shift[k]);
                    if (t > hi) t = hi;
                }
            }
            if (t > py0) t = py0;
            if (t < py1 - 200) t = py1 - 200;
            step = 8;
            w_hold = 20;
        } else if (has && w_y0_set && py0 >= w_y0 && py1 <= w_y0 + 200 && (w_hold > 0 || interact_on())) {
            /* Between the pages of a conversation the box is gone for a few frames, and the window went
             * back towards the player each time and returned with the next page: the picture bobbed up
             * and down.  It now stays while the player is frozen (and 20 ticks after a box closed), as
             * long as the player is whole inside it. */
            t = w_y0;
            if (w_hold > 0) w_hold--;
        }
        if (t < 0) t = 0;
        if (t > 40) t = 40;
        if (!w_y0_set || vy - w_vy > 16 || w_vy - vy > 16) w_y0 = t;
        else if (t > w_y0 + step) w_y0 += step;
        else if (t < w_y0 - step) w_y0 -= step;
        else w_y0 = t;
        w_y0_set = 1;
        w_vy = vy;
    }
    if (!g_null_render) {    /* the boxes and glyphs of the frame now drawn */
        /* (the last frame's white boxes and what was under them, for dr.c) */
        uint8_t *t = wbp_mem;
        size_t tc = wbp_mem_cap;
        memcpy(wbp_white, wb_white, sizeof(WBox) * (size_t)wb_nw);
        wbp_nw = wb_nw;
        wbp_mem = wb_mem; wbp_mem_cap = wb_mem_cap; wbp_mem_n = wb_mem_n;
        wb_mem = t; wb_mem_cap = tc;
        wb_nw = wb_n = wb_cut = 0;
        wb_mem_n = 0;
        wg_n = 0;
        wg_pre_n = 0;
        wl_n = 0;
        if (wx_drop) { free(wx_pool); wx_pool = NULL; wx_drop = 0; }
        wx_n = 0;
        wx_used = 0;
        g_w200_xcov = 0;
    }
    if (g_null_render) { w_on = 1; return; }
    w_on = 1;
    if (g_flowey_low_rows) return;   /* full, fixed frame, with ordinary glyphs */
    if (w_follow) {
        /* a box or a frozen player (dialogue, menus): every row is drawn and text is recorded, in
         * case boxes need more than 200 rows */
        int ui = w_ui || interact_on();
        w_rec = ui;
        if (!ui && !w_grab && !g_w200_noclip) {
            w_c0 = w_y0 & ~3;           /* a multiple of 4: dither patterns stay where they were */
            w_c1 = w_y0 + 200;
            if (w_c1 > 240) w_c1 = 240;
            w_clip = 1;
            g_screen.pix = g_fb320 + w_c0 * 320;
            g_screen.h = w_c1 - w_c0;
            T = g_screen;
        }
    } else if (w_sq == 2) {
        map_battle();
        w_pre = 1;
    } else if (w_sq == 1 && g_lite) {
        map_uniform(w_sa, w_sb);
        w_pre = 1;
        g_w200_tg2 = 1;
    } else w_rec = w_sq == 1;    /* a squashed fixed screen: glyphs are put back whole (shown in a window: no need) */
    w200_glyph_mode(w_rec ? 1 : w_pre ? 2 : 0);   /* gfx.c: 1 record the glyphs, 2 draw them with rows moved */
}

/* draw.c, after the frame is drawn: the screen target is the whole frame again */
void w200_end_draw(void) {
    if (!w_clip) return;
    if (T.pix == g_screen.pix) { T.pix = g_fb320; T.h = 240; }
    g_screen.pix = g_fb320;
    g_screen.h = 240;
}

/* ---- the retained frame (dr.c) in a frame with boxes: the boxes are found as the frame is recorded; the picture under
 * a white one is taken when dr.c draws that op (w200_capture_under), or - where nothing under it changed - kept from
 * the last frame (w200_copy_under_prev).  g_w200_dr: dr.c records this frame (room is kept, nothing read yet). */
int w200_take_white(void) { int k = w_lastwhite; w_lastwhite = -1; return k; }
int w200_follow(void) { return w_on && w_follow; }
void w200_capture_under(int k) {
    const WBox *b;
    int y;
    if (k < 0 || k >= wb_nw) return;
    b = &wb_white[k];
    if (b->under == 0xFFFFFFFFu) return;
    gfx_flush();                          /* (a fill held back: down before its pixels are read) */
    for (y = b->y0; y < b->y1; y++)
        memcpy(wb_mem + b->under + (size_t)(y - b->y0) * (b->x1 - b->x0), g_fb320 + y * 320 + b->x0, b->x1 - b->x0);
}
/* can white box k of this frame keep what was under the last frame's white box pk (the same box, its picture taken)? */
int w200_under_kept(int k, int pk) {
    const WBox *b, *p;
    if (k < 0 || k >= wb_nw) return 0;
    b = &wb_white[k];
    if (b->under == 0xFFFFFFFFu) return 1;          /* (nothing kept for it) */
    if (pk < 0 || pk >= wbp_nw) return 0;
    p = &wbp_white[pk];
    return p->under != 0xFFFFFFFFu && p->x0 == b->x0 && p->x1 == b->x1 && p->y0 == b->y0 && p->y1 == b->y1;
}
void w200_copy_under_prev(int k, int pk) {
    const WBox *b, *p;
    if (!w200_under_kept(k, pk)) return;
    b = &wb_white[k];
    if (b->under == 0xFFFFFFFFu) return;
    p = &wbp_white[pk];
    memcpy(wb_mem + b->under, wbp_mem + p->under, (size_t)(b->x1 - b->x0) * (b->y1 - b->y0));
}
static int boxes_place(int *ua, int *ub);
/* will w200_finish squash this frame (its boxes need more than 200 rows)?  Then the glyphs are needed */
int w200_will_squash(void) {
    int ua, ub;
    return w_on && w_follow && wb_n && !boxes_place(&ua, &ub);
}

/* ---- recording (gfx.c) */
/* gfx.c prim_rect: would w200_fill look at a rectangle drawn now (a screen that follows the player; a fixed screen -
 * a battle - finds no boxes: its dry run is spared) */
int w200_wants_boxes(void) { return w_on && w_follow && !g_null_render; }
void w200_fill(int c0, int c1, int r0, int r1, uint8_t ci, int a256) {
    WBox b;
    int i;
    w_lastwhite = -1;
    if (dr_replaying) return;     /* (dr.c: found when the frame was recorded) */
    if (!w_on || !w_follow || g_null_render || a256 < 256 || T.pix != g_screen.pix || (ci != c_white && ci != c_black)) return;
    /* frame pixels, not clipped (the inset test needs the whole rectangle) */
    b.x0 = c0;
    b.x1 = c1;
    b.y0 = r0 + w200_frame_y0();
    b.y1 = r1 + w200_frame_y0();
    if (b.x1 - b.x0 < 16 || b.y1 - b.y0 < 16) return;
    if (ci == c_white) {
        if (wb_nw == WB_MAX) return;
        b.under = 0xFFFFFFFFu;
        if (!w_clip && b.x0 >= 0 && b.x1 <= 320 && b.y0 >= 0 && b.y1 <= 240) {
            /* what it covers: where the window shows the box's own rows, the picture under it */
            size_t n = (size_t)(b.x1 - b.x0) * (b.y1 - b.y0);
            int y;
            if (wb_mem_n + n > wb_mem_cap) {
                wb_mem_cap = (wb_mem_n + n) * 2 + 16384;
                wb_mem = (uint8_t *)xrealloc(wb_mem, wb_mem_cap);
            }
            b.under = (uint32_t)wb_mem_n;
            if (!g_w200_dr) gfx_flush();
            if (!g_w200_dr)
                for (y = b.y0; y < b.y1; y++)
                    memcpy(wb_mem + wb_mem_n + (size_t)(y - b.y0) * (b.x1 - b.x0), g_fb320 + y * 320 + b.x0, b.x1 - b.x0);
            wb_mem_n += n;
        }
        if (g_w200_dr) w_lastwhite = wb_nw;
        wb_white[wb_nw++] = b;
        return;
    }
    for (i = 0; i < wb_nw; i++) {
        const WBox *w = &wb_white[i];
        if (w->x0 + 3 == b.x0 && w->x1 - 3 == b.x1 && w->y0 + 3 == b.y0 && w->y1 - 3 == b.y1) {
            /* drawn while the frame was cut to the window, or partly off the frame: not moved (the
             * next frames are drawn whole) */
            if (w->under == 0xFFFFFFFFu) wb_cut = 1;
            else if (wb_n < WB_MAX) wb_box[wb_n++] = *w;
            break;
        }
    }
}

/* ---- glyphs whose ink is taken from the frame (gfx.c w200_xglyph_*: rotated text): this frame's masks (wx_pool,
 * declared at the top) */
#define WX_POOL (16 * 1024)
#define WX_SCRATCH (64 * 64)      /* the pool's first bytes: the box of the glyph being drawn (w200_xglyph_box) */
uint8_t *w200_mask_get(int n) {
    uint8_t *p;
    if (!wx_pool) wx_pool = (uint8_t *)xmalloc(WX_POOL);
    if (wx_n < WX_SCRATCH) wx_n = WX_SCRATCH;
    if (n <= 0 || wx_n + (size_t)n > WX_POOL) return NULL;
    p = wx_pool + wx_n;
    wx_n += (size_t)n;
    return p;
}
/* room for a glyph's box (64 x 64) while its mask is made */
uint8_t *w200_xglyph_box(void) {
    if (!wx_pool) wx_pool = (uint8_t *)xmalloc(WX_POOL);
    return wx_pool;
}
/* a new record: mask (0, 0) on frame pixel (x, y); *pre gets room for the mw x mh pixels it covered */
static WGlyph *wg_new(const uint8_t *mask, int mw, int mh, int ms, int x, int y, uint8_t col, uint8_t **pre) {
    WGlyph *e;
    if (wg_n == wg_cap) {
        wg_cap = wg_cap ? wg_cap * 2 : 128;
        wg = (WGlyph *)xrealloc(wg, sizeof(WGlyph) * wg_cap);
    }
    if (wg_pre_n + (size_t)mw * mh > wg_pre_cap) {
        wg_pre_cap = (wg_pre_n + (size_t)mw * mh) * 2 + 4096;
        wg_pre = (uint8_t *)xrealloc(wg_pre, wg_pre_cap);
    }
    e = &wg[wg_n++];
    e->mask = mask;
    e->mw = mw;
    e->mh = mh;
    e->ms = ms;
    e->x = x;
    e->y = y;
    e->col = col;
    e->ok = 1;
    e->lf = 0;
    e->ex = 0;
    e->cov = 0;
    e->pre = (uint32_t)wg_pre_n;
    *pre = wg_pre + wg_pre_n;
    wg_pre_n += (size_t)mw * mh;
    return e;
}
/* an opaque glyph about to be drawn: mask (0, 0) lands on target pixel (x, y); 1 if recorded */
int w200_glyph(const uint8_t *mask, int mw, int mh, int ms, int x, int y, uint8_t col) {
    int j;
    uint8_t *pre;
    if (!w_rec || g_null_render || T.pix != g_screen.pix || mw <= 0 || mh <= 0 || mw > 64 || mh > 64) return 0;
    y += w200_frame_y0();
    if (x >= 320 || y >= 240 || x + mw <= 0 || y + mh <= 0) return 0;
    wg_new(mask, mw, mh, ms, x, y, col, &pre);
    {
        /* the glyph's part inside the frame, found once.  Only the pixels under its ink are ever read back
         * (w200_row), so whole rows are copied: a byte test per pixel cost ~19 ms a frame of the intro menu on a
         * 386DX-40.  The bytes outside the part are set too, so that the records of two frames compare equal
         * (squash_lists) when the glyphs are. */
        int i0 = x < 0 ? -x : 0, i1 = x + mw > 320 ? 320 - x : mw, j0 = y < 0 ? -y : 0, j1 = y + mh > 240 ? 240 - y : mh;
        if (i0 >= i1 || j0 >= j1) memset(pre, 0, (size_t)mw * mh);
        else {
            if (j0 > 0) memset(pre, 0, (size_t)j0 * mw);
            if (j1 < mh) memset(pre + (size_t)j1 * mw, 0, (size_t)(mh - j1) * mw);
            gfx_flush();
            for (j = j0; j < j1; j++) {
                uint8_t *pr = pre + j * mw;
                if (i0) memset(pr, 0, i0);
                memcpy(pr + i0, g_fb320 + (y + j) * 320 + x + i0, i1 - i0);
                if (i1 < mw) memset(pr + i1, 0, mw - i1);
            }
        }
    }
    return 1;
}
/* a glyph already drawn whose ink (mask, mw x mh, inside the target) was taken from the frame: before holds the target's
 * pixels it covered before it was drawn; 1 if recorded */
int w200_glyph_ex(const uint8_t *mask, int mw, int mh, int x, int y, uint8_t col, const uint8_t *before) {
    WGlyph *e;
    uint8_t *pre;
    if (!w_rec || g_null_render || T.pix != g_screen.pix || mw <= 0 || mh <= 0 || mw > 64 || mh > 64) return 0;
    y += w200_frame_y0();
    if (x < 0 || y < 0 || x + mw > 320 || y + mh > 240) return 0;
    e = wg_new(mask, mw, mh, mw, x, y, col, &pre);
    e->ex = 1;
    memcpy(pre, before, (size_t)mw * mh);
    wx_used = g_w200_xcov = 1;
    return 1;
}
/* gfx.c fill_fb_box while g_w200_xcov: a box fill [c0, c1) x [r0, r1) of the target after such glyphs.  Over one, its
 * ink may now be the fill's too (the naming screen's white fade drawn over the white name: the ink is still white, but
 * what it covered is not what is under it now), so that glyph stays as drawn. */
int g_w200_xcov;
void w200_cover(int c0, int c1, int r0, int r1) {
    int i, y0;
    if (g_null_render || T.pix != g_screen.pix) return;
    y0 = w200_frame_y0();
    r0 += y0;
    r1 += y0;
    for (i = 0; i < wg_n; i++) {
        WGlyph *e = &wg[i];
        if (e->ex && c0 < e->x + e->mw && c1 > e->x && r0 < e->y + e->mh && r1 > e->y) e->cov = 1;
    }
}
/* the glyph just recorded is one of low-res font `font` (its mask starts at its line's top), pen at x2 */
void w200_glyph_line(int font, int x2) {
    wg[wg_n - 1].lf = font + 1;
    wg[wg_n - 1].x2 = x2;
}

/* ---- lines of the low-res battle fonts (gfx.c lr_draw_char) in a squashed frame: the screen row of
 * a line's top.  Its glyphs keep their full height, and the lines of one block (one font, starting
 * within 6 pixels of the same left edge, 7-13 frame rows apart: the text of a bubble) stay at least
 * 9 screen rows apart (the fonts use rows 0-8 of a line), pushed down from where the map puts them if
 * need be: half a row per 10-row line, within the bubbles' room below their last line */
int w200_text_line(int font, int t, int x2) {
    int k, b = -1, s;
    for (k = wl_n - 1; k >= 0; k--)      /* a line placed already: its other characters (shaking ones too) */
        if (wl[k].font == font && t - wl[k].t <= 2 && wl[k].t - t <= 2) return wl[k].s + t - wl[k].t;
    s = t < 0 ? t : t >= 240 ? t - 40 : w_inv[t];
    for (k = 0; k < wl_n; k++)           /* the line above it in its block */
        if (wl[k].font == font && t - wl[k].t >= 7 && t - wl[k].t <= 13 && x2 - wl[k].x2 <= 12 && wl[k].x2 - x2 <= 12 &&
            (b < 0 || wl[k].t > wl[b].t))
            b = k;
    if (b >= 0) {
        int p = t - wl[b].t < 9 ? t - wl[b].t : 9;
        if (s < wl[b].s + p) s = wl[b].s + p;
    }
    if (wl_n < WL_MAX) {
        wl[wl_n].font = font;
        wl[wl_n].t = t;
        wl[wl_n].s = s;
        wl[wl_n].x2 = x2;
        wl_n++;
    }
    return s;
}
/* a glyph is put back only if all its ink is still there at the end of the frame */
static void glyph_check(WGlyph *e) {
    int i, j, x = e->x, y = e->y, mw = e->mw, mh = e->mh;
    int i0 = x < 0 ? -x : 0, i1 = x + mw > 320 ? 320 - x : mw, j0 = y < 0 ? -y : 0, j1 = y + mh > 240 ? 240 - y : mh;
    uint8_t col = e->col;
    if (e->cov) { e->ok = 0; return; }
    e->ok = 1;
    for (j = j0; j < j1; j++) {
        const uint8_t *m = e->mask + j * e->ms, *f = g_fb320 + (y + j) * 320 + x;
        for (i = i0; i < i1; i++)
            if (m[i] && f[i] != col) { e->ok = 0; return; }
    }
}
static void glyphs_check(void) {
    int k;
    for (k = 0; k < wg_n; k++) glyph_check(&wg[k]);
}
/* the game reads the screen back (bi_draw.c: sprite_create_from_surface): the whole frame, and such
 * rooms are drawn whole from now on (rows outside the window hold an older picture) */
void w200_screen(uint8_t **pix, int *h) {
    if (w_on) w_grab = 1;
    if (w_clip) { *pix = g_fb320; *h = 240; }
    else { *pix = g_screen.pix; *h = g_screen.h; }
}

/* ---- fixed screens: the rows holding the picture */
static int row_plain(const uint8_t *p) {
    uint32_t v = p[0] * 0x01010101u, a, b, c, d;
    int i;
    for (i = 0; i < 320; i += 16) {    /* 16 bytes a test */
        memcpy(&a, p + i, 4);
        memcpy(&b, p + i + 4, 4);
        memcpy(&c, p + i + 8, 4);
        memcpy(&d, p + i + 12, 4);
        if ((a ^ v) | (b ^ v) | (c ^ v) | (d ^ v)) return 0;
    }
    return 1;
}
static int rows_plain(int a, int b) {
    int y;
    for (y = a; y < b; y++)
        if (!row_plain(g_fb320 + y * 320)) return 0;
    return 1;
}
/* every other row of [a, b), the other half in the next frame: the per-frame look at the rows a fixed
 * screen does not show (a picture 2 rows or more tall is seen in its first frame) */
static int rows_plain_half(int a, int b) {
    int y;
    for (y = a + ((a ^ (int)g_frame) & 1); y < b; y += 2)
        if (!row_plain(g_fb320 + y * 320)) return 0;
    return 1;
}
/* the battle screen: the HUD line at 200-209 and the buttons at 216-236 with nothing in the gaps */
static int battle_layout(void) {
    return !row_plain(g_fb320 + 216 * 320) && !row_plain(g_fb320 + 236 * 320) && !row_plain(g_fb320 + 205 * 320) &&
           rows_plain(195, 199) && rows_plain(210, 215) && rows_plain(237, 240);
}
static void map_inverse(void);
static void map_uniform(int a, int b) {     /* frame rows [a, b) onto the 200 screen rows */
    int o, n = b - a;
    if (w_map_id == a * 256 + b) return;
    w_map_id = a * 256 + b;
    for (o = 0; o < 200; o++) w_map[o] = (uint8_t)(a + (2 * o + 1) * n / 400);
    map_inverse();
}
static void map_battle(void) {
    /* rows 0-194 (monsters, the box) into 166 rows; the HUD band keeps its rows but its gaps
     * (195-198, 210-212 and 214-215, 238-239) */
    static const uint8_t band[34] = {199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 213, 216, 217, 218, 219, 220,
                                     221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237};
    int o;
    if (w_map_id == 1) return;
    w_map_id = 1;
    for (o = 0; o < 166; o++) w_map[o] = (uint8_t)((2 * o + 1) * 195 / 332);
    for (o = 0; o < 34; o++) w_map[166 + o] = band[o];
    map_inverse();
}
static void map_inverse(void) {
    int r, o = 0;
    for (r = 0; r <= 240; r++) {
        while (o < 200 && w_map[o] < r) o++;
        w_inv[r] = (uint8_t)o;
    }
}

/* boxes into groups that share columns; each group keeps its edge (top or bottom of the screen)
 * when it fits; 0 if some group needs more than 200 rows */
static int boxes_place(int *ua, int *ub) {
    int g[WB_MAX], i, j, k, ok = 1;
    *ua = 240;
    *ub = 0;
    for (i = 0; i < wb_n; i++) g[i] = i;
    for (i = 0; i < wb_n; i++)
        for (j = 0; j < wb_n; j++)
            if (g[i] != g[j] && wb_box[i].x0 < wb_box[j].x1 && wb_box[j].x0 < wb_box[i].x1) {
                int a = g[i], b = g[j];
                for (k = 0; k < wb_n; k++) if (g[k] == b) g[k] = a;
            }
    for (i = 0; i < wb_n; i++) {
        int y0 = 240, y1 = 0, s;
        if (g[i] != i) continue;
        for (k = 0; k < wb_n; k++)
            if (g[k] == i) {
                if (wb_box[k].y0 < y0) y0 = wb_box[k].y0;
                if (wb_box[k].y1 > y1) y1 = wb_box[k].y1;
            }
        if (y0 < *ua) *ua = y0;
        if (y1 > *ub) *ub = y1;
        s = y0 + y1 < 240 ? 0 : 40;          /* the edge the group is drawn at */
        if (s < y1 - 200) s = y1 - 200;
        if (s > y0) s = y0;
        if (y1 - y0 > 200) ok = 0;
        for (k = 0; k < wb_n; k++) if (g[k] == i) wb_shift[k] = s;
    }
    return ok;
}

/* test (UT_W200CHECK=1): every frame's box lists against a direct count, on stderr when they differ and when the last
 * box is at the window's place (the case the lists were wrong in until 2026-11-18: a General Protection Fault) */
static int w_check = -1;
static void lists_check(int n) {
    int o, k, i, bad = 0;
    for (o = 0; o < 200; o++) {
        for (k = 0, i = wb_rows0[o]; k < wb_n; k++) {
            int a = o + wb_shift[k], b = o + w_y0;
            if (wb_shift[k] == w_y0) continue;
            if (!((a >= wb_box[k].y0 && a < wb_box[k].y1) || (b >= wb_box[k].y0 && b < wb_box[k].y1))) continue;
            if (i >= wb_rows0[o + 1] || wb_rows[i] != k) bad++;
            i++;
        }
        if (i != wb_rows0[o + 1]) bad++;
    }
    if (wb_rows0[0] != 0 || wb_rows0[200] != n) bad++;
    if (bad || (n && wb_shift[wb_n - 1] == w_y0))
        fprintf(stderr, "W200 boxes %d, the last %s, %d rows listed, %d wrong (frame %u)\n", wb_n,
                wb_shift[wb_n - 1] == w_y0 ? "at the window's place" : "moved", n, bad, (unsigned)g_frame);
}

/* the lists the screen rows are made from */
static void lists_build(void) {
    int k, o, n;
    /* boxes moved off the window's rows: per screen row the boxes that touch it (where the window
     * shows a box's own rows, or the box is put); a box at the window's place needs nothing */
    if (w_kind == 0 && wb_n) {
        int pass, pos[200];
        n = 0;
        memset(wb_rows0, 0, sizeof wb_rows0);
        for (pass = 0; pass < 2; pass++) {
            for (k = 0; k < wb_n; k++) {
                if (wb_shift[k] == w_y0) continue;
                for (o = 0; o < 200; o++) {
                    int a = o + wb_shift[k], b = o + w_y0;
                    if (!((a >= wb_box[k].y0 && a < wb_box[k].y1) || (b >= wb_box[k].y0 && b < wb_box[k].y1))) continue;
                    if (!pass) { wb_rows0[o + 1]++; n++; }
                    else wb_rows[pos[o]++] = k;
                }
            }
            /* (after the counting pass: the rows' starts, and room for the list - also when the last box is one at
             * the window's place, skipped above: this was inside the loop at its last box, so then the starts and
             * pos[] were never made and the second pass wrote through garbage - a General Protection Fault) */
            if (!pass) {
                if (wb_rows_cap < n + 1) {
                    wb_rows_cap = n + 64;
                    wb_rows = (int *)xrealloc(wb_rows, sizeof(int) * wb_rows_cap);
                }
                for (o = 0; o < 200; o++) wb_rows0[o + 1] += wb_rows0[o];
                for (o = 0; o < 200; o++) pos[o] = wb_rows0[o];
            }
        }
        if (w_check < 0) w_check = getenv("UT_W200CHECK") != NULL;
        if (w_check) lists_check(n);
    }
    /* glyphs (squashed): per frame row the glyphs whose ink is removed, per screen row the ones drawn */
    wg_lists = w_kind == 1 && wg_n;
    if (wg_lists) {
        int ne = 0, nd = 0, r;
        memset(wg_er_first, 0, sizeof wg_er_first);
        memset(wg_dr_first, 0, sizeof wg_dr_first);
        wl_n = 0;
        for (k = 0; k < wg_n; k++) {
            WGlyph *e = &wg[k];
            e->so = e->lf ? w200_text_line(e->lf - 1, e->y, e->x2) : e->y < 0 ? e->y : w_inv[e->y > 240 ? 240 : e->y];
        }
        for (k = 0; k < wg_n; k++) {
            const WGlyph *e = &wg[k];
            int top;
            if (!e->ok) continue;
            for (r = e->y; r < e->y + e->mh; r++) if (r >= 0 && r < 240) { wg_er_first[r + 1]++; ne++; }
            top = e->so;
            for (o = top; o < top + e->mh; o++) if (o >= 0 && o < 200) { wg_dr_first[o + 1]++; nd++; }
        }
        if (wg_er_cap < ne + 1) { wg_er_cap = ne * 2 + 64; wg_er = (int *)xrealloc(wg_er, sizeof(int) * wg_er_cap); }
        if (wg_dr_cap < nd + 1) { wg_dr_cap = nd * 2 + 64; wg_dr = (int *)xrealloc(wg_dr, sizeof(int) * wg_dr_cap); }
        for (r = 0; r < 240; r++) wg_er_first[r + 1] += wg_er_first[r];
        for (o = 0; o < 200; o++) wg_dr_first[o + 1] += wg_dr_first[o];
        {
            int pe[240], pd[200];
            for (r = 0; r < 240; r++) pe[r] = wg_er_first[r];
            for (o = 0; o < 200; o++) pd[o] = wg_dr_first[o];
            for (k = 0; k < wg_n; k++) {
                const WGlyph *e = &wg[k];
                int top;
                if (!e->ok) continue;
                for (r = e->y; r < e->y + e->mh; r++) if (r >= 0 && r < 240) wg_er[pe[r]++] = k;
                top = e->so;
                for (o = top; o < top + e->mh; o++) if (o >= 0 && o < 200) wg_dr[pd[o]++] = k;
            }
        }
    }
}

/* main.c, after the frame is drawn and before it is shown: what the 200 rows are */
/* ---- squashed frames with glyphs put back (the title and intro menus, the settings, shops, the STAT page...):
 * w200_row's composition of a screen row depends only on the frame row it shows and on the glyph lists.  A menu
 * waiting for a key was composed again in full every frame: on a 386DX-40 that was ~90 ms of the intro menu's
 * frame (rig, mode Y), the per-pixel glyph checks another ~15.  Now the frame rows are compared with the copy
 * of the last composition (c_fb); while the glyphs recorded are the same, only the glyphs on changed rows are
 * checked again, the lists are kept, and a screen row is composed again only when its frame row changed.  The
 * rows are exactly what they were; it only skips doing the same work twice. */
static uint8_t *c_fb, *c_out, c_outok[200];   /* frame rows of the last composition, composed screen rows */
static WGlyph *c_g;                            /* the glyph records (with ok and so) the lists were made from */
static int c_gn, c_gcap, c_valid;
static uint8_t *c_pre, c_map[200];
static size_t c_pren, c_precap;
/* dr.c, at a room change: the composition's copies back (141 KB; made again by the next squashed frame) */
void w200_room_free(void) { free(c_fb); c_fb = NULL; free(c_out); c_out = NULL; c_valid = 0; }
unsigned long g_st_w200reuse, g_st_w200rows;   /* debug: screen rows reused / composed */
/* 1 if n bytes at a and b are the same.  DJGPP's memcmp compares a byte at a time in C (~30 clocks a byte on a 386:
 * comparing the frame with it cost more than the composition it saves); here 4 bytes a step with repe cmpsl */
static int mem_same(const void *a, const void *b, size_t n) {
#if defined(__i386__)
    size_t nd = n >> 2, left;
    const uint8_t *sa = (const uint8_t *)a, *sb = (const uint8_t *)b;
    if (nd) {
        __asm__ __volatile__("cld\n\trepe cmpsl" : "=c"(left), "+S"(sa), "+D"(sb) : "0"(nd) : "cc", "memory");
        if (left || ((const uint32_t *)sa)[-1] != ((const uint32_t *)sb)[-1]) return 0;
    }
    for (n &= 3; n; n--) if (*sa++ != *sb++) return 0;
    return 1;
#else
    return memcmp(a, b, n) == 0;
#endif
}
static int glyph_recs_equal(const WGlyph *a, const WGlyph *b, int n) {
    int k;
    for (k = 0; k < n; k++, a++, b++)
        if (a->mask != b->mask || a->mw != b->mw || a->mh != b->mh || a->ms != b->ms || a->x != b->x || a->y != b->y ||
            a->pre != b->pre || a->col != b->col || a->lf != b->lf || (a->lf && a->x2 != b->x2))
            return 0;
    return 1;
}
static void squash_lists(void) {
    uint8_t dirty[240];
    int r, k, same_rec, same_set, o;
    if (!c_fb) {
        c_fb = (uint8_t *)xmalloc(320 * 240);
        c_out = (uint8_t *)xmalloc(320 * 200);
        c_valid = 0;
    }
    if (wx_used) c_valid = 0;     /* glyphs with masks of this frame (w200_glyph_ex): nothing of the last one reused */
    for (r = 0; r < 240; r++) dirty[r] = !c_valid || !mem_same(c_fb + r * 320, g_fb320 + r * 320, 320);
    same_rec = c_valid && wg_n == c_gn && wg_pre_n == c_pren && glyph_recs_equal(wg, c_g, wg_n) &&
               mem_same(wg_pre, c_pre, wg_pre_n);
    if (same_rec) {
        /* a glyph's check reads only its own rows of the frame */
        for (k = 0; k < wg_n; k++) {
            WGlyph *e = &wg[k];
            int y0 = e->y < 0 ? 0 : e->y, y1 = e->y + e->mh > 240 ? 240 : e->y + e->mh, d = 0;
            for (r = y0; r < y1 && !d; r++) d = dirty[r];
            if (d) glyph_check(e);
            else e->ok = c_g[k].ok;
        }
    } else glyphs_check();
    same_set = same_rec && mem_same(w_map, c_map, 200);
    for (k = 0; same_set && k < wg_n; k++) if (wg[k].ok != c_g[k].ok) same_set = 0;
    if (same_set) {
        for (k = 0; k < wg_n; k++) wg[k].so = c_g[k].so;   /* (made by lists_build from the same records) */
        wg_lists = 1;                                      /* the lists of the last frame are this frame's */
    } else {
        lists_build();
        if (c_gcap < wg_n) { c_gcap = wg_n + 64; c_g = (WGlyph *)xrealloc(c_g, sizeof(WGlyph) * c_gcap); }
        memcpy(c_g, wg, sizeof(WGlyph) * wg_n);
        c_gn = wg_n;
        if (c_precap < wg_pre_n) { c_precap = wg_pre_n + 4096; c_pre = (uint8_t *)xrealloc(c_pre, c_precap); }
        memcpy(c_pre, wg_pre, wg_pre_n);
        c_pren = wg_pre_n;
        memcpy(c_map, w_map, 200);
        memset(c_outok, 0, sizeof c_outok);
    }
    for (r = 0; r < 240; r++)
        if (dirty[r]) {
            memcpy(c_fb + r * 320, g_fb320 + r * 320, 320);
            o = w_inv[r];
            if (o < 200 && w_map[o] == r) c_outok[o] = 0;
        }
    c_valid = 1;
}

void w200_finish(void) {
    int ua, ub;
    if (!w_on || g_null_render) return;
    w_kind = 0;
    if (g_flowey_low_rows) {
        map_uniform(0, 240);
        w_kind = 2;
        wg_lists = 0;
        return;
    }
    if (w_follow) {
        w_ui = wb_n > 0 || wb_cut;
        if (wb_n && !boxes_place(&ua, &ub)) {
            /* the boxes need more than 200 rows (the STAT page): the rows they span, squashed */
            map_uniform(ua, ub);
            w_kind = 1;
        }
    } else {
        int was = w_sq, had = w_y0_set;
        if (w_sq != 2 && battle_layout()) w_sq = 2;
        if (w_sq != 2) {
            /* the rows that have held some picture since the room began: shown whole in a window
             * when they fit in 200 rows, else squashed (with a margin, so that the picture does not
             * change scale for every row it grows by).  Only rows outside what is shown are looked at. */
            int sa = w_sq ? w_sa : w_y0, sb = w_sq ? w_sb : w_y0 + 200;
            if (!w_y0_set || !rows_plain_half(0, sa) || !rows_plain_half(sb, 240)) {
                int lo = 0, hi = 239;
                while (lo < 240 && row_plain(g_fb320 + lo * 320)) lo++;
                while (hi > lo && row_plain(g_fb320 + hi * 320)) hi--;
                if (lo < 240) {
                    if (w_y0_set) {
                        if (w_lo < lo) lo = w_lo;
                        if (w_hi > hi) hi = w_hi;
                    }
                    w_lo = lo;
                    w_hi = hi;
                    if (hi - lo + 1 > 200) {
                        w_sq = 1;
                        w_sa = lo - 8 < 0 ? 0 : lo - 8;
                        w_sb = hi + 9 > 240 ? 240 : hi + 9;
                    } else if (!w_y0_set || lo < w_y0 || hi >= w_y0 + 200) {
                        int y = lo - (200 - (hi - lo + 1)) / 2;
                        w_y0 = y < 0 ? 0 : y > 40 ? 40 : y;
                        if (w_y0 > lo) w_y0 = lo;
                        if (w_y0 + 200 <= hi) w_y0 = hi - 199;
                    }
                    w_y0_set = 1;
                } else if (!w_y0_set) w_y0 = 20;
            }
        }
        if (w_sq && !was && !w_rec) {
            /* a squash begins with a frame whose glyphs were not recorded (they are only while the
             * screen is squashed): this frame still goes out in the window, squashed from the next */
            if (!had) w_y0 = 20;
        } else if (w_sq == 1 || w_sq == 2) {
            if (!w_pre) { if (w_sq == 1) map_uniform(w_sa, w_sb); else map_battle(); }
            w_kind = 1;
        }
    }
    if (w_kind == 1 && wg_n) squash_lists();   /* (the glyphs' checks are only used by a squashed frame) */
    else lists_build();
    if (g_w200_log) {
        int k;
        fprintf(stderr, "w200 %u %s %s y0 %d clip %d-%d sq %d boxes %d:", (unsigned)g_frame, G.room[R.index].name->s,
                w_follow ? "follow" : "fixed", w_y0, w_clip ? w_c0 : 0, w_clip ? w_c1 : 240, w_kind ? (w_follow ? 9 : w_sq) : 0, wb_n);
        for (k = 0; k < wb_n; k++) fprintf(stderr, " %d,%d-%d,%d@%d", wb_box[k].x0, wb_box[k].y0, wb_box[k].x1, wb_box[k].y1, wb_shift[k]);
        fprintf(stderr, " glyphs %d\n", wg_n);
    }
}

/* screen row o (0-199) of the last drawn frame: the frame row itself, or buf with the boxes moved
 * to their edges / the glyphs put back at their full size */
const uint8_t *w200_row(int o, uint8_t *buf) {
    int k, i, j;
    if (w_kind == 2) return g_fb320 + w200_flowey_row(o / 2) * 320;
    if (w_kind == 0) {
        int r = w_y0 + o;
        const uint8_t *src = g_fb320 + r * 320;
        if (!wb_n || wb_rows0[o] == wb_rows0[o + 1]) return src;
        memcpy(buf, src, 320);
        /* the picture under the boxes where the window shows their rows, then the boxes at their edge */
        for (k = wb_rows0[o]; k < wb_rows0[o + 1]; k++) {
            const WBox *b = &wb_box[wb_rows[k]];
            if (r >= b->y0 && r < b->y1)
                memcpy(buf + b->x0, wb_mem + b->under + (size_t)(r - b->y0) * (b->x1 - b->x0), b->x1 - b->x0);
        }
        for (k = wb_rows0[o]; k < wb_rows0[o + 1]; k++) {
            const WBox *b = &wb_box[wb_rows[k]];
            int fr = o + wb_shift[wb_rows[k]];
            if (fr >= b->y0 && fr < b->y1) memcpy(buf + b->x0, g_fb320 + fr * 320 + b->x0, b->x1 - b->x0);
        }
        return buf;
    } else {
        int r = w_map[o];
        const uint8_t *src = g_fb320 + r * 320;
        if (!wg_lists || (wg_er_first[r] == wg_er_first[r + 1] && wg_dr_first[o] == wg_dr_first[o + 1])) return src;
        if (c_valid && c_outok[o]) { g_st_w200reuse++; return c_out + o * 320; }   /* (squash_lists) */
        g_st_w200rows++;
        memcpy(buf, src, 320);
        /* the glyphs' ink on this frame row out, the pixels they covered back */
        for (k = wg_er_first[r]; k < wg_er_first[r + 1]; k++) {
            const WGlyph *e = &wg[wg_er[k]];
            const uint8_t *m = e->mask + (r - e->y) * e->ms, *pre = wg_pre + e->pre + (r - e->y) * e->mw;
            int i0 = e->x < 0 ? -e->x : 0, i1 = e->x + e->mw > 320 ? 320 - e->x : e->mw;
            uint8_t *d = buf + e->x;
            for (i = i0; i < i1; i++)
                if (m[i]) d[i] = pre[i];
        }
        /* then the glyphs that this screen row shows, whole */
        for (k = wg_dr_first[o]; k < wg_dr_first[o + 1]; k++) {
            const WGlyph *e = &wg[wg_dr[k]];
            const uint8_t *m;
            int i0 = e->x < 0 ? -e->x : 0, i1 = e->x + e->mw > 320 ? 320 - e->x : e->mw;
            uint8_t *d = buf + e->x, col = e->col;
            j = o - e->so;
            m = e->mask + j * e->ms;
            for (i = i0; i < i1; i++)
                if (m[i]) d[i] = col;
        }
        if (c_valid && wg_lists) { memcpy(c_out + o * 320, buf, 320); c_outok[o] = 1; }
        return buf;
    }
}

/* the screen rows come straight from frame rows (no box moved, no glyph put back): rows *y0 + o
 * of a window (*map NULL) or *map[o] of a squashed frame; 0 when w200_row has to make them */
int w200_rows(int *y0, const uint8_t **map) {
    if (!w_on || w_kind == 2) return 0;
    if (w_kind == 0) {
        int k;
        /* (boxes where the window shows them - the window went to their edge: the usual case while one is up - need
         * nothing, lists_build: the rows are the frame's) */
        for (k = 0; k < wb_n; k++) if (wb_shift[k] != w_y0) return 0;
        *y0 = w_y0;
        *map = NULL;
        return 1;
    }
    if (wg_lists) return 0;
    *y0 = 0;
    *map = w_map;
    return 1;
}
/* plat_dos.c: the screen rows come through the battle's map (fixed in the room) */
int w200_battle_map(void) { return w_on && w_kind == 1 && w_map_id == 1 && !wg_lists; }
int w200_map_drawn(void) { return w_on && w_pre && w_map_id > 0 ? w_map_id : 0; }
/* the 200 rows into out (320x200): frame dumps, the SDL window, the F1 menu */
void w200_compose(uint8_t *out) {
    int o;
    for (o = 0; o < 200; o++) {
        const uint8_t *p = w200_row(o, out + o * 320);
        if (p != out + o * 320) memcpy(out + o * 320, p, 320);
    }
}
