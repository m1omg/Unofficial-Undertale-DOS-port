#ifndef GFX_H
#define GFX_H
#include "gm.h"

typedef struct Target { uint8_t *pix; int w, h; } Target;
extern Target T, g_screen;
extern uint8_t *g_fb320, *g_fb640;
extern int g_hires_all;
extern double g_xs, g_ys, g_xo, g_yo;
extern uint32_t g_draw_color;
extern double g_draw_alpha;
extern int g_draw_font, g_halign, g_valign, g_circle_prec, g_alphablend;
/* alpha drawn as screen-door dots (the 386 quality's g_dither_alpha) - unless the op asks for a real blend: bit 1 of
 * g_alphablend (kept in the op's record, so a replay draws it the same way), set only by the fog of Scenery effects:
 * Reduced (natives.c), whose blended picture stays the same under a scroll and is then not drawn again */
extern int g_dither_alpha;
#define DITHER_ALPHA (g_dither_alpha && !(g_alphablend & 2))
extern int pal_r[256], pal_g[256], pal_b[256];

uint8_t rgb_index(int r, int g, int b);
void gfx_set_budget(size_t b);
size_t gfx_mem_used(void);
void gfx_frame_tick(void);
int gfx_new_dynamic(int w, int h, uint8_t *pix);
void gfx_set_transform(double xs, double ys, double xo, double yo);
void gfx_push_identity(void);
void gfx_pop_transform(void);
void gfx_select_screen(int w, int h);

void blit_image(const uint8_t *pix, int w, int h, int tx, int ty,
                double rl, double rt, double rw, double rh,
                double x, double y, double ox, double oy, double xs, double ys, double rot,
                uint32_t col, double alpha, int mask_mode);
void draw_sprite_general(int spr, double sub, double rl, double rt, double rw, double rh,
                         double x, double y, double ox, double oy, double xs, double ys, double rot,
                         uint32_t col, double alpha);
void draw_sprite_ext(int spr, double sub, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha);
struct RTile;
void draw_background_tile(const struct RTile *t);   /* a room tile: draw_background_general with the tile's values */
struct Instance;
void draw_sprite_inst(const struct Instance *in);    /* an instance's own sprite: draw_sprite_ext with its values */
void draw_background_general(int bg, double rl, double rt, double rw, double rh, double x, double y,
                             double xs, double ys, uint32_t col, double alpha);

void prim_rect(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline);
void prim_rect_color(double x1, double y1, double x2, double y2, uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4,
                     double alpha, int outline);
void prim_poly(const double *x, const double *y, int n, uint32_t col, double alpha);
void prim_dots(const double *xy, int n, double r, uint32_t col, double alpha);   /* simplified snow dots (el_dot) */
void prim_line(double x1, double y1, double x2, double y2, uint32_t col, double alpha);
void prim_line_width(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha);
void prim_ellipse(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline);
#define ELL_DOT 2          /* prim_ellipse outline: a simplified snow dot (gfx.c el_dot) */
extern int g_snow_simple;
extern int g_text_still;    /* shaking text drawn still: 0 no, 1 in battles, 2 everywhere (natives.c) */
int gfx_room_battle(void);
void prim_circle(double x, double y, double r, uint32_t col, double alpha, int outline);
void prim_point(double x, double y, uint32_t col, double alpha);
void prim_triangle_color(double x1, double y1, double x2, double y2, double x3, double y3,
                         uint32_t c1, uint32_t c2, uint32_t c3, double alpha, int outline);
void gfx_clear(uint32_t col, double alpha);
void gfx_flush(void);   /* apply deferred full-screen blends */
/* fn overwrites every pixel of the current target: held back until something draws or reads there (gfx_flush), and
 * not made at all when a fill of the whole target comes first */
void gfx_hold_copy(void (*fn)(void));

Glyph *font_glyph(Font *f, int ch);
int utf8_next(const char **p);
Font *cur_font(void);
/* battle text in 640x480 rooms drawn at 320x240 (gfx.c): BT_FONT the low-res fonts (lrfont.h), BT_SHARP sharp
 * text, BT_REDUCED the half-size glyph copies */
enum { BT_FONT = 0, BT_SHARP = 1, BT_REDUCED = 2 };
extern int g_battle_text;
void gfx_set_battle_text(int mode);
/* the integration point of the low-res fonts: gfx_lr_font gives the low-res font of a game font in the
 * current room (NULL: none, or not a battle room), lr_draw_char draws one character with the pen at (x2, y2)
 * half pixels of the target, nx2 = the next character's pen x if known (else -1), palette colour ci, alpha
 * a256 (256 opaque; else blend_setup done); 0 if the font lacks the character */
typedef struct LrFontDef LrFontDef;
const LrFontDef *gfx_lr_font(const Font *f);
int lr_draw_char(const LrFontDef *lf, int c, int x2, int y2, int nx2, uint8_t ci, int a256);
/* the speech-bubble letters (6.24, gfx.c lr_bubble_letter): a text writer's letter in fnt_plain in a battle room is
 * drawn from the font's reg forms, laid out with its whole line (natives.c writer_text, none in this tree: the writer's letters and
 * their pens as its Draw event places them).  The draw call's one-letter string becomes LR_ESC, 0x20 + form,
 * 0x40 + shift in pixels, the letter (what the recorded frame keeps, dr.c); gfxtext.h draws it.  -oldbubblefont: off */
#define LR_ESC 0x1F
#define WT_MAX 256
typedef struct {
    unsigned serial;                  /* a new one for every text parsed */
    int id, n, nlines;                /* the writer; letters (spaces too); lines */
    double spc;                       /* its spacing */
    double xoff;                      /* where it draws a letter apart from its shake: myx + xoff (shake 43: 10) */
    unsigned char ch[WT_MAX], line[WT_MAX];
    double x[WT_MAX], y[WT_MAX];      /* the letters' pens (room), as the writer's myx and myy when it draws them */
} WrText;
const WrText *writer_text(Instance *in);
int writer_pen(Instance *in, double *x, double *y);
int lr_bubble_letter(double x, const char *s, double xs, double ys, double rot, char *out);
extern int g_lr_bubble;
/* a laid-out letter's string: LR_ESC, 0x10 + form, the shift's low and high nibbles + 1, the letter (all but the letter
 * control characters: no font has glyphs for them - text measured as a string sees the one letter) */
static inline int lr_esc(const char *s) { return (unsigned char)s[0] == LR_ESC && s[1] && s[2] && s[3] && s[4] && !s[5]; }
static inline int lr_esc_dx(const char *s) { return (signed char)(((s[2] - 1) & 0xF) | (((s[3] - 1) & 0xF) << 4)); }
/* sharp text (gfx.c): text of 640x480 rooms drawn at 320x240 is redrawn at full size on a 640 screen */
void gfx_sharp_begin(int on);
void gfx_sharp_finish(void);
int gfx_sharp_frame(void);
const uint32_t *gfx_sharp_sigs(void);
void gfx_sharp_apply(int y, uint8_t *a, uint8_t *b);
void gfx_sharp_compose(const uint8_t *fb, uint8_t *out);
/* 200-line output (win200.c): which 200 of the frame's 240 rows the screen shows */
extern int g_w200, g_w200_noclip, g_w200_log, g_w200_glyph;
void w200_begin(int lowres, int native_lo, int sharp);
void w200_end_draw(void);
void w200_finish(void);
int w200_active(void);
int w200_yoff(void);
int w200_cut(void);
const uint8_t *w200_row(int o, uint8_t *buf);
int w200_rows(int *y0, const uint8_t **map);
void w200_compose(uint8_t *out);
/* Sample the 200-row squash at the centre of each pair, snapped to a drawn (even) frame row. */
extern uint8_t g_w200_map[200], g_w200_inv[241];
static inline int w200_flowey_row(int row) { return g_w200_map[2 * row + 1] & ~1; }
void w200_fill(int c0, int c1, int r0, int r1, uint8_t ci, int a256);
int w200_glyph(const uint8_t *mask, int mw, int mh, int ms, int x, int y, uint8_t col);
void w200_glyph_line(int font, int x2);
int w200_text_line(int font, int t, int x2);
void w200_screen(uint8_t **pix, int *h);
/* text: the text code, or its copy with the 320x200 modes' hooks while one records glyphs or draws them
 * with their rows moved (gfx.c, gfxtext.h) */
void draw_text_plain(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha);
void draw_text_w200(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha);
extern void (*g_draw_text)(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha);
void w200_glyph_mode(int mode);      /* sets g_w200_glyph and g_draw_text */
static inline void draw_text_raw(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha) {
    g_draw_text(x, y, s, xs, ys, rot, col, alpha);
}
double text_width(const char *s);
double text_height(const char *s);

int surface_create(int w, int h);
void surface_free(int id);
int surface_exists(int id);
int surface_w(int id);
int surface_h(int id);
int surface_set(int id);
void surface_reset(void);
void surface_draw(int id, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha);
uint8_t *grab_region(int surf, double x, double y, int w, int h);
uint32_t gfx_getpixel(double x, double y);

/* the reduced picture of the Flowey fight (ffast.c) */
extern int g_flowey_fast, g_ffast_active, g_flowey_low_rows, g_flowey_half_draw;
static inline int flowey_row_step(void) {
    return 1 + (g_flowey_half_draw && T.pix == g_screen.pix);
}
int ffast_frame(int lowres, int native_lo);
int ffast_sprite(int spr, int f, int gid, double rl, double rt, double rw, double rh, double x, double y,
                 double ox, double oy, double xs, double ys, double rot, uint32_t col, double alpha);
void ffast_flush(void);
extern int g_ffast_on;
void ffast_cover(double x1, double y1, double x2, double y2, double alpha, int outline);
void ffast_bg_begin(Instance **dl, int n);
int ffast_bg_before(Instance *in);
void ffast_bg_barrier(void);
extern int g_ffast_capture, g_ffast_nopost, g_ffast_novine, g_ffast_texvine;
void ffast_capture_linew(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha);
int ffast_post_take(Instance ***list);
int ffast_post_due(void);
void ffast_post_begin(void);
void ffast_post_end(void);
int ffast_hidden(void);
#endif
