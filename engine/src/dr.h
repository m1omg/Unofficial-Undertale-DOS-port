/* dr.h - the retained frame (dr.c): a frame's draw calls recorded, compared with the last drawn frame's, and only the
 * places where something differs drawn again (and, later, sent to the screen). */
#ifndef DR_H
#define DR_H
#include <stdint.h>

/* dr_rec: 0 drawing as always; 1 the draw calls of the screen target are recorded, not drawn (drawn at dr_frame_end);
 * 2 recorded and drawn at once (after something read the frame, -drimm) */
extern int dr_rec;
extern int g_dr_opt;          /* main.c: 0 off (-nodr), 1 on, 2 every frame drawn whole from its record (-drfull) */
extern int g_dr_check;        /* -drcheck: each frame also drawn whole into a scratch frame and compared */
extern int g_dr_stat;         /* -drstat: per-frame line on stderr */

enum {
    DR_SPR,          /* draw_sprite_general's arguments */
    DR_BG,           /* draw_background_general */
    DR_TILE,         /* draw_background_tile (a copy of the tile) */
    DR_RECT,         /* prim_rect */
    DR_RECTC,        /* prim_rect_color */
    DR_POLY,         /* prim_poly */
    DR_LINE,         /* prim_line */
    DR_LINEW,        /* prim_line_width */
    DR_ELL,          /* prim_ellipse (prim_circle) */
    DR_POINT,        /* prim_point */
    DR_TRI,          /* prim_triangle_color */
    DR_CLEAR,        /* gfx_clear */
    DR_TEXT,         /* the text entry (draw_text_plain) */
    DR_SURF,         /* surface_draw */
    DR_FILL,         /* draw.c: the frame's first fill (memset of the target) */
    DR_COMP,         /* draw.c: a cached layer copied to the target (tile cache, foreground tiles, room background) */
    DR_SPRX,         /* draw_sprite_ext's arguments (draw_sprite_inst's: the same call) */
    DR_SROW,         /* a row of copies of a sprite frame at scale 1 (dr_op_srow) */
    DR_DOTS,         /* prim_dots: a field of dots */
    DR_USER,         /* dr_op_user: a picture drawn by the code that recorded it */
    DR_NKIND
};

void dr_frame_begin(void);        /* draw.c game_draw_body, before anything is drawn */
void dr_frame_end(void);          /* draw.c, after the last draw call of the frame: the frame is drawn */
void dr_view(void);               /* draw.c: the first view's transform is set (the scroll is measured with it) */
void dr_flush(void);              /* something reads the frame or draws into another target: draw what is recorded */
void dr_invalidate(void);         /* the frame was drawn over by something else (the F1 menu): no last frame */
void dr_room_change(void);
void dr_spoil(void);              /* something was drawn that the record lacks: the next frame is drawn whole */

/* recording (gfx.c's entry points, draw.c's layers) */
/* the sprite blocks (gfx.c fills them with integer copies of its doubles: no 387 load / store) */
typedef struct { int spr, ext; double sub, rl, rt, rw, rh, x, y, ox, oy, xs, ys, rot, alpha; uint32_t col; int gid; uint32_t gser; int pad2; } DrSpr;
/* DrSprX: gfx.c fills spr, sub, x, y, xs, ys, rot, alpha, col; dr.c the rest.  Compared (dr.c op_same): spr .. ac -
 * a blit that only moves its frame by whole pixels (scale +-1, unrotated, view scale 1 at whole view offsets) by
 * where its pixels go (kx, ky; xc, yc 0), others by x and y (xc, yc); alpha by what the blit does with it (ka; ac 0)
 * where that is sure, else as it is (ac).  Drawn from x, y and alpha. */
typedef struct { int spr, kx; double sub; int ky, ka; double xs, ys, rot; uint32_t col; int gid; uint32_t gser; int pad2;
                 double xc, yc, ac, x, y, alpha; } DrSprX;
void dr_op_spr(DrSpr *a);         /* draw_sprite_general's call */
void dr_op_sprx(DrSprX *a);       /* draw_sprite_ext's (draw_sprite_inst's) */
/* draw_sprite_ext(spr, sub, (i0 + k) * dx + xx, y, 1, 1, 0, col, alpha) for k = 0 .. n - 1, in that order (the sum in
 * doubles, as a loop over a double i would make it) - one op */
void dr_op_srow(int spr, double sub, double xx, int i0, int n, int dx, double y, uint32_t col, double alpha);
int blit_srow(int spr, int gid, int cx, int step, int k0, int k1, int cy, int a256);   /* gfx.c */
void dr_op_bg(int bg, double rl, double rt, double rw, double rh, double x, double y, double xs, double ys,
              uint32_t col, double alpha);
struct RTile;
void dr_op_tile(const struct RTile *t);
void dr_op_rect(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline);
void dr_op_rectc(double x1, double y1, double x2, double y2, uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4,
                 double alpha, int outline);
void dr_op_poly(const double *x, const double *y, int n, uint32_t col, double alpha);
void dr_op_line(double x1, double y1, double x2, double y2, uint32_t col, double alpha);
void dr_op_linew(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha);
void dr_op_ellipse(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline);
void dr_op_point(double x, double y, uint32_t col, double alpha);
void dr_op_dots(const double *xy, int n, double r, uint32_t col, double alpha);
void dr_op_tri(double x1, double y1, double x2, double y2, double x3, double y3, uint32_t c1, uint32_t c2, uint32_t c3,
               double alpha, int outline);
void dr_op_clear(uint32_t col, double alpha);
void dr_op_text(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha);
/* a run of the current list's ops kept to be appended again as recorded (natives.c: a writer's letters while nothing
 * they come from changed): dr_pos where the list is, dr_run_save ops n0.. and arena bytes u0.. kept in run (made or
 * grown), dr_run_put appends them (0: not now - not recording plainly, or the list would overflow; nothing done) */
typedef struct DrRun DrRun;
void dr_pos(int *n, uint32_t *used);
DrRun *dr_run_save(DrRun *run, int n0, uint32_t u0);
int dr_run_put(const DrRun *run);
int dr_run_same(const DrRun *run, int n0, uint32_t u0);   /* (tests) ops n0.. and bytes u0.. are the run's */
void dr_op_text_p(const double *x, const double *y, const char *s, const double *xs, const double *ys, const double *rot,
                  uint32_t col, const double *alpha);
void dr_op_surf(int id, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha);
/* A picture made of many draw calls recorded as one op, drawn by its recorder (natives.c: an object's whole drawing).
 * key (nkey bytes, no padding left unset): everything its pixels depend on besides the transform, the target and the
 * drawing state - what is compared with the last frame's op.  [x0, x1] x [y0, y1] (room coordinates): a box that
 * holds every pixel it draws.  fn(key) draws it, when the op changed or something under or over it did: with the
 * transform, the target and the state as when it was recorded and - when only a rectangle is drawn again - gfx.c's
 * clip (gc_on ..) set.  flags: DRU_CLIP: within a clip fn draws exactly the pixels it draws whole there (unrotated
 * sprite blits at ordinary scales and positions do, and fills); DRU_BLEND: its pixels blend or dither (an alpha
 * below 1). */
typedef void (*DrUserFn)(const void *key);
#define DRU_CLIP 1
#define DRU_BLEND 2
void dr_op_user(DrUserFn fn, const void *key, int nkey, double x0, double y0, double x1, double y1, int flags);
void dr_op_fill(uint8_t v);
/* a layer copy (draw.c): which = the composite's kind, key / nkey what its pixels are (compared), arg / narg what the
 * copy needs (not compared), [x0, x1) x [y0, y1) its box on the target; draw.c's dr_comp_draw replays it */
void dr_op_comp(int which, const void *key, int nkey, const void *arg, int narg, int x0, int y0, int x1, int y1);
void dr_comp_draw(int which, const void *arg);   /* draw.c */

/* gfx.c: the clip of a replayed op (target pixels); gc_on 0 = none */
extern int gc_on, gc_x0, gc_y0, gc_x1, gc_y1;
/* draw.c's layer copies drawn again within changed cells: gc_mask (rows of 40 cells, frame rows; gc_mrow = the frame row
 * of target row 0), or NULL */
extern const uint64_t *gc_mask;
extern int gc_mrow;
int cells_runs(uint64_t m, int *ra, int *rb);   /* dr.c: runs of set cells (bsf), up to 20 */
extern int dr_replaying;       /* an op is drawn from its record: win200.c's box hook stays quiet */
extern int dr_dry;             /* gfx.c: prim_rect only finds its box (for win200.c's hook), draws nothing */
#include <stdio.h>
void dr_report(FILE *f);
#endif
