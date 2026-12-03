/* drawing, sprite, background, surface and tile builtins */
#include "fixed.h"
#include "bi.h"
#include "gfx.h"

static double sub_of(int argc, RValue *a, int i) {
    double s = AN(argc, a, i);
    /* s < 0 from the sign bit (no compare call without a 387): -0 and nan are not below 0 */
    if (UT_FIXED_PATHS ? ((dbits(s) >> 63) && !dzero(s) && !dnan(s)) : s < 0) {
        if (g_self) s = g_self->image_index;
    }
    return s;
}
static uint32_t ucol(int argc, RValue *a, int i) {
    double v = AN(argc, a, i);
    int k;
    /* colours are whole numbers: (int64_t) of one below 2^30 is just its value */
    if (UT_FIXED_PATHS && dint(v, &k)) return (uint32_t)k & 0xFFFFFF;
    return (uint32_t)(int64_t)v & 0xFFFFFF;
}

BI(draw_sprite) {
    UNUSED;
    draw_sprite_ext(AI(argc, a, 0), sub_of(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), 1, 1, 0, 0xFFFFFF, g_draw_alpha);
}
extern int g_null_render;
BI(draw_sprite_ext) {
    UNUSED;
    if (g_null_render) return;      /* a skipped frame: nothing to draw, and reading the arguments changes nothing */
    draw_sprite_ext(AI(argc, a, 0), sub_of(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
                    AN(argc, a, 6), ucol(argc, a, 7), AN(argc, a, 8));
}
BI(draw_sprite_part) {
    double l = AN(argc, a, 2), t = AN(argc, a, 3);
    UNUSED;
    draw_sprite_general(AI(argc, a, 0), sub_of(argc, a, 1), l, t, AN(argc, a, 4), AN(argc, a, 5),
                        AN(argc, a, 6), AN(argc, a, 7), l, t, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
}
BI(draw_sprite_part_ext) {
    double l = AN(argc, a, 2), t = AN(argc, a, 3);
    UNUSED;
    draw_sprite_general(AI(argc, a, 0), sub_of(argc, a, 1), l, t, AN(argc, a, 4), AN(argc, a, 5),
                        AN(argc, a, 6), AN(argc, a, 7), l, t, AN(argc, a, 8), AN(argc, a, 9), 0,
                        ucol(argc, a, 10), AN(argc, a, 11));
}
static void stretched(int spr, double sub, double x, double y, double w, double h, uint32_t col, double alpha) {
    Sprite *s;
    if (spr < 0 || spr >= G.nspr) return;
    s = &G.spr[spr];
    if (s->w <= 0 || s->h <= 0) return;
    draw_sprite_general(spr, sub, 0, 0, s->w, s->h, x, y, 0, 0, w / s->w, h / s->h, 0, col, alpha);
}
BI(draw_sprite_stretched) {
    UNUSED;
    stretched(AI(argc, a, 0), sub_of(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
              0xFFFFFF, g_draw_alpha);
}
BI(draw_sprite_stretched_ext) {
    UNUSED;
    stretched(AI(argc, a, 0), sub_of(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
              ucol(argc, a, 6), AN(argc, a, 7));
}
BI(draw_sprite_tiled) {
    int spr = AI(argc, a, 0);
    Sprite *s;
    double x, y, x0, y0;
    UNUSED;
    if (spr < 0 || spr >= G.nspr) return;
    s = &G.spr[spr];
    if (s->w <= 0 || s->h <= 0) return;
    x0 = fmod(AN(argc, a, 2), s->w);
    if (x0 > 0) x0 -= s->w;
    y0 = fmod(AN(argc, a, 3), s->h);
    if (y0 > 0) y0 -= s->h;
    for (y = y0; y < R.h; y += s->h)
        for (x = x0; x < R.w; x += s->w)
            draw_sprite_ext(spr, sub_of(argc, a, 1), x + s->ox, y + s->oy, 1, 1, 0, 0xFFFFFF, g_draw_alpha);
}
BI(draw_self) {
    UNUSED;
    if (g_self && g_self->sprite_index >= 0) draw_sprite_inst(g_self);   /* (draw_sprite_ext with its values; < 0: nothing) */
}
BI(draw_background) {
    int b = AI(argc, a, 0);
    UNUSED;
    if (b >= 0 && b < G.nbg)
        draw_background_general(b, 0, 0, G.bg[b].w, G.bg[b].h, AN(argc, a, 1), AN(argc, a, 2), 1, 1, 0xFFFFFF, g_draw_alpha);
}
BI(draw_background_ext) {
    int b = AI(argc, a, 0);
    UNUSED;
    if (b >= 0 && b < G.nbg)
        draw_background_general(b, 0, 0, G.bg[b].w, G.bg[b].h, AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3),
                                AN(argc, a, 4), ucol(argc, a, 6), AN(argc, a, 7));
}
BI(draw_background_part) {
    UNUSED;
    draw_background_general(AI(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4),
                            AN(argc, a, 5), AN(argc, a, 6), 1, 1, 0xFFFFFF, g_draw_alpha);
}
BI(draw_background_part_ext) {
    UNUSED;
    draw_background_general(AI(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4),
                            AN(argc, a, 5), AN(argc, a, 6), AN(argc, a, 7), AN(argc, a, 8), ucol(argc, a, 9),
                            AN(argc, a, 10));
}
BI(draw_background_stretched) {
    int b = AI(argc, a, 0);
    UNUSED;
    if (b >= 0 && b < G.nbg && G.bg[b].w > 0 && G.bg[b].h > 0)
        draw_background_general(b, 0, 0, G.bg[b].w, G.bg[b].h, AN(argc, a, 1), AN(argc, a, 2),
                                AN(argc, a, 3) / G.bg[b].w, AN(argc, a, 4) / G.bg[b].h, 0xFFFFFF, g_draw_alpha);
}
BI(draw_background_stretched_ext) {
    int b = AI(argc, a, 0);
    UNUSED;
    if (b >= 0 && b < G.nbg && G.bg[b].w > 0 && G.bg[b].h > 0)
        draw_background_general(b, 0, 0, G.bg[b].w, G.bg[b].h, AN(argc, a, 1), AN(argc, a, 2),
                                AN(argc, a, 3) / G.bg[b].w, AN(argc, a, 4) / G.bg[b].h, ucol(argc, a, 5), AN(argc, a, 6));
}
BI(draw_background_tiled) {
    int b = AI(argc, a, 0);
    double x, y, x0, y0, w, h;
    UNUSED;
    if (b < 0 || b >= G.nbg || G.bg[b].w <= 0 || G.bg[b].h <= 0) return;
    w = G.bg[b].w;
    h = G.bg[b].h;
    x0 = fmod(AN(argc, a, 1), w);
    if (x0 > 0) x0 -= w;
    y0 = fmod(AN(argc, a, 2), h);
    if (y0 > 0) y0 -= h;
    for (y = y0; y < R.h; y += h)
        for (x = x0; x < R.w; x += w)
            draw_background_general(b, 0, 0, w, h, x, y, 1, 1, 0xFFFFFF, g_draw_alpha);
}

/* ---------------------------------------------------------------- text */
static GMStr *sarg(int argc, RValue *a, int i) {
    if (i >= argc) { str_ref(g_empty_str); return g_empty_str; }
    return rv_tostr(&a[i]);
}
BI(draw_text) {
    GMStr *s = sarg(argc, a, 2);
    UNUSED;
    draw_text_raw(AN(argc, a, 0), AN(argc, a, 1), s->s, 1, 1, 0, g_draw_color, g_draw_alpha);
    str_unref(s);
}
BI(draw_text_transformed) {
    GMStr *s = sarg(argc, a, 2);
    UNUSED;
    draw_text_raw(AN(argc, a, 0), AN(argc, a, 1), s->s, AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
                  g_draw_color, g_draw_alpha);
    str_unref(s);
}
BI(draw_text_color) {
    GMStr *s = sarg(argc, a, 2);
    UNUSED;
    draw_text_raw(AN(argc, a, 0), AN(argc, a, 1), s->s, 1, 1, 0, ucol(argc, a, 3), AN(argc, a, 7));
    str_unref(s);
}
BI(draw_text_transformed_color) {
    GMStr *s = sarg(argc, a, 2);
    UNUSED;
    draw_text_raw(AN(argc, a, 0), AN(argc, a, 1), s->s, AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
                  ucol(argc, a, 6), AN(argc, a, 10));
    str_unref(s);
}
/* word wrap into lines separated by '\n' */
static char *wrap_text(const char *s, double maxw) {
    size_t n = strlen(s);
    char *out = (char *)xmalloc(n * 2 + 2), *line = (char *)xmalloc(n + 2);
    size_t o = 0;
    const char *p = s;
    while (1) {
        /* take one hard line */
        size_t ll = 0;
        while (*p && *p != '\n' && !(*p == '#' && (p == s || p[-1] != '\\'))) line[ll++] = *p++;
        line[ll] = 0;
        if (maxw < 0) {
            memcpy(out + o, line, ll);
            o += ll;
        } else {
            /* break at spaces */
            size_t st = 0;
            while (st < ll) {
                size_t best = 0, i;
                int fitted = 0;
                for (i = st; i <= ll; i++) {
                    if (i == ll || line[i] == ' ') {
                        char save = line[i];
                        double w;
                        line[i] = 0;
                        w = text_width(line + st);
                        line[i] = save;
                        if (w <= maxw || !fitted) {
                            best = i;
                            fitted = 1;
                            if (w > maxw) break;
                        } else break;
                    }
                }
                if (!fitted || best <= st) best = ll;
                memcpy(out + o, line + st, best - st);
                o += best - st;
                st = best;
                while (st < ll && line[st] == ' ') st++;
                if (st < ll) out[o++] = '\n';
            }
        }
        if (!*p) break;
        out[o++] = '\n';
        p++;
    }
    out[o] = 0;
    free(line);
    return out;
}
static void text_ext(double x, double y, const char *s, double sep, double w, double xs, double ys, double rot,
                     uint32_t col, double alpha) {
    char *wr = wrap_text(s, w);
    Font *f = cur_font();
    double lh = sep >= 0 ? sep : (f ? f->line_h : 16);
    char *p = wr, *q;
    int nl = 1, i = 0;
    int sv = g_valign;
    double rad = rot * M_PI / 180.0, ca = cos(rad), sa = sin(rad);
    double off = 0;
    for (q = wr; *q; q++) if (*q == '\n') nl++;
    if (g_valign == 1) off = -nl * lh / 2;
    else if (g_valign == 2) off = -nl * lh;
    g_valign = 0;
    while (1) {
        double ly = (off + i * lh) * ys;
        q = strchr(p, '\n');
        if (q) *q = 0;
        draw_text_raw(x + ly * sa, y + ly * ca, p, xs, ys, rot, col, alpha);
        if (!q) break;
        p = q + 1;
        i++;
    }
    g_valign = sv;
    free(wr);
}
BI(draw_text_ext) {
    GMStr *s = sarg(argc, a, 2);
    UNUSED;
    text_ext(AN(argc, a, 0), AN(argc, a, 1), s->s, AN(argc, a, 3), AN(argc, a, 4), 1, 1, 0, g_draw_color, g_draw_alpha);
    str_unref(s);
}
BI(draw_text_ext_transformed) {
    GMStr *s = sarg(argc, a, 2);
    UNUSED;
    text_ext(AN(argc, a, 0), AN(argc, a, 1), s->s, AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5), AN(argc, a, 6),
             AN(argc, a, 7), g_draw_color, g_draw_alpha);
    str_unref(s);
}
BI(string_width_ext) {
    GMStr *s = sarg(argc, a, 0);
    char *wr = wrap_text(s->s, AN(argc, a, 2)), *p = wr, *q;
    double best = 0;
    while (1) {
        double w;
        q = strchr(p, '\n');
        if (q) *q = 0;
        w = text_width(p);
        if (w > best) best = w;
        if (!q) break;
        p = q + 1;
    }
    ret_real(ret, best);
    free(wr);
    str_unref(s);
}
BI(string_height_ext) {
    GMStr *s = sarg(argc, a, 0);
    char *wr = wrap_text(s->s, AN(argc, a, 2)), *q;
    Font *f = cur_font();
    double sep = AN(argc, a, 1);
    int n = 1;
    for (q = wr; *q; q++) if (*q == '\n') n++;
    ret_real(ret, n * (sep >= 0 ? sep : (f ? f->line_h : 16)));
    free(wr);
    str_unref(s);
}

/* ---------------------------------------------------------------- state */
BI(draw_set_color) { UNUSED; g_draw_color = ucol(argc, a, 0); }
BI(draw_get_color) { UNUSED; ret_real(ret, g_draw_color); }
BI(draw_set_alpha) { UNUSED; g_draw_alpha = AN(argc, a, 0); }
BI(draw_get_alpha) { UNUSED; ret_real(ret, g_draw_alpha); }
BI(draw_set_font) { UNUSED; g_draw_font = AI(argc, a, 0); }
BI(draw_set_halign) { UNUSED; g_halign = AI(argc, a, 0); }
BI(draw_set_valign) { UNUSED; g_valign = AI(argc, a, 0); }
BI(draw_set_circle_precision) { UNUSED; g_circle_prec = AI(argc, a, 0); }
BI(draw_enable_alphablend) { UNUSED; g_alphablend = AI(argc, a, 0) != 0; }   /* (0 / 1: bit 1 is DITHER_ALPHA's) */
BI(texture_set_interpolation) { UNUSED; }
BI(draw_set_blend_mode) { UNUSED; }
BI(draw_texture_flush) { UNUSED; }

/* ---------------------------------------------------------- primitives */
BI(draw_rectangle) {
    UNUSED;
    prim_rect(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), g_draw_color, g_draw_alpha, AI(argc, a, 4));
}
BI(draw_rectangle_color) {
    UNUSED;
    prim_rect_color(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), ucol(argc, a, 4), ucol(argc, a, 5),
                    ucol(argc, a, 6), ucol(argc, a, 7), g_draw_alpha, AI(argc, a, 8));
}
BI(draw_roundrect) {
    UNUSED;
    prim_rect(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), g_draw_color, g_draw_alpha, AI(argc, a, 4));
}
BI(draw_line) {
    UNUSED;
    prim_line(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), g_draw_color, g_draw_alpha);
}
BI(draw_line_color) {
    UNUSED;
    prim_line(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), ucol(argc, a, 4), g_draw_alpha);
}
BI(draw_line_width) {
    UNUSED;
    prim_line_width(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), g_draw_color, g_draw_alpha);
}
BI(draw_line_width_color) {
    UNUSED;
    prim_line_width(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), ucol(argc, a, 5),
                    g_draw_alpha);
}
/* (outline: 0 or 1 - prim_ellipse takes 2 for the simplified snow dots, gfx.c ELL_DOT) */
BI(draw_circle) {
    UNUSED;
    prim_circle(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), g_draw_color, g_draw_alpha, AI(argc, a, 3) != 0);
}
BI(draw_circle_color) {
    UNUSED;
    prim_circle(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), ucol(argc, a, 3), g_draw_alpha, AI(argc, a, 5) != 0);
}
BI(draw_ellipse) {
    UNUSED;
    prim_ellipse(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), g_draw_color, g_draw_alpha, AI(argc, a, 4) != 0);
}
BI(draw_ellipse_color) {
    UNUSED;
    prim_ellipse(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), ucol(argc, a, 4), g_draw_alpha,
                 AI(argc, a, 6) != 0);
}
BI(draw_triangle) {
    UNUSED;
    prim_triangle_color(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
                        g_draw_color, g_draw_color, g_draw_color, g_draw_alpha, AI(argc, a, 6));
}
BI(draw_triangle_color) {
    UNUSED;
    prim_triangle_color(AN(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
                        ucol(argc, a, 6), ucol(argc, a, 7), ucol(argc, a, 8), g_draw_alpha, AI(argc, a, 9));
}
BI(draw_point) { UNUSED; prim_point(AN(argc, a, 0), AN(argc, a, 1), g_draw_color, g_draw_alpha); }
BI(draw_point_color) { UNUSED; prim_point(AN(argc, a, 0), AN(argc, a, 1), ucol(argc, a, 2), g_draw_alpha); }
BI(draw_clear) { UNUSED; gfx_clear(ucol(argc, a, 0), 1); }
BI(draw_clear_alpha) { UNUSED; gfx_clear(ucol(argc, a, 0), AN(argc, a, 1)); }
BI(draw_getpixel) { ret_real(ret, gfx_getpixel(AN(argc, a, 0), AN(argc, a, 1))); }

/* ------------------------------------------------------------- surfaces */
BI(surface_create) { ret_real(ret, surface_create(AI(argc, a, 0), AI(argc, a, 1))); }
BI(surface_free) { UNUSED; surface_free(AI(argc, a, 0)); }
BI(surface_exists) { ret_real(ret, surface_exists(AI(argc, a, 0))); }
BI(surface_get_width) { ret_real(ret, surface_w(AI(argc, a, 0))); }
BI(surface_get_height) { ret_real(ret, surface_h(AI(argc, a, 0))); }
BI(surface_set_target) { ret_real(ret, surface_set(AI(argc, a, 0))); }
BI(surface_reset_target) { UNUSED; surface_reset(); }
BI(draw_surface) { UNUSED; surface_draw(AI(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), 1, 1, 0, 0xFFFFFF, g_draw_alpha); }
BI(draw_surface_ext) {
    UNUSED;
    surface_draw(AI(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3), AN(argc, a, 4), AN(argc, a, 5),
                 ucol(argc, a, 6), AN(argc, a, 7));
}
BI(draw_surface_stretched) {
    int id = AI(argc, a, 0);
    UNUSED;
    if (surface_w(id) > 0)
        surface_draw(id, AN(argc, a, 1), AN(argc, a, 2), AN(argc, a, 3) / surface_w(id), AN(argc, a, 4) / surface_h(id),
                     0, 0xFFFFFF, g_draw_alpha);
}
BI(application_surface_enable) { UNUSED; }
BI(application_surface_draw_enable) { UNUSED; }

/* ------------------------------------------------------------- sprites */
static Sprite *spr_arg(int argc, RValue *a, int i) {
    int s = AI(argc, a, i);
    return (s >= 0 && s < G.nspr) ? &G.spr[s] : NULL;
}
BI(sprite_get_width) { Sprite *s = spr_arg(argc, a, 0); ret_real(ret, s ? s->w : 0); }
BI(sprite_get_height) { Sprite *s = spr_arg(argc, a, 0); ret_real(ret, s ? s->h : 0); }
BI(sprite_get_number) { Sprite *s = spr_arg(argc, a, 0); ret_real(ret, s ? s->nframes : 0); }
BI(sprite_get_xoffset) { Sprite *s = spr_arg(argc, a, 0); ret_real(ret, s ? s->ox : 0); }
BI(sprite_get_yoffset) { Sprite *s = spr_arg(argc, a, 0); ret_real(ret, s ? s->oy : 0); }
BI(sprite_get_name) {
    Sprite *s = spr_arg(argc, a, 0);
    if (s && s->name) { str_ref(s->name); ret_str(ret, s->name); }
    else ret_cstr(ret, "<undefined>");
}
BI(sprite_exists) { Sprite *s = spr_arg(argc, a, 0); ret_real(ret, s && s->nframes > 0); }
BI(sprite_prefetch) { UNUSED; }
BI(sprite_replace) { UNUSED; ret_real(ret, 0); }
BI(sprite_collision_mask) {
    Sprite *s = spr_arg(argc, a, 0);
    UNUSED;
    if (!s) return;
    s->sep_masks = AI(argc, a, 1) ? 1 : 0;
    if (AI(argc, a, 2) == 1) { s->bl = 0; s->bt = 0; s->br = s->w - 1; s->bb = s->h - 1; }
    else if (AI(argc, a, 2) == 2) { s->bl = AI(argc, a, 3); s->bt = AI(argc, a, 4); s->br = AI(argc, a, 5); s->bb = AI(argc, a, 6); }
    if (AI(argc, a, 7) != 0) s->sep_masks = 0;
    {
        Instance *in;
        for (in = g_inst_first; in; in = in->next) in->bc_ok = 0;
    }
}
extern double g_fbscale_public(void);
int g_spr_static, g_spr_cap;   /* sprites from GAME.DAT, allocated slots (data.c) */
BI(sprite_create_from_surface) {
    int surf = AI(argc, a, 0), w = AI(argc, a, 3), h = AI(argc, a, 4);
    double x = AN(argc, a, 1), y = AN(argc, a, 2);
    uint8_t *pix;
    Sprite *s;
    int gid, i, si;
    if (w <= 0 || h <= 0 || G.nspr >= 0x7FFF) { ret_real(ret, -1); return; }
    if (surf == 0) {
        /* application surface: coordinates are in window space; sample the screen */
        double sx = (double)g_screen.w / (G.win_w > 0 ? G.win_w : 640);
        uint8_t *scr;
        int sh;
        w200_screen(&scr, &sh);      /* the whole frame (a 320x200 mode may draw only part of it) */
        pix = (uint8_t *)xcalloc((size_t)w * h, 1);
        for (i = 0; i < w * h; i++) {
            int px = (int)((x + i % w) * sx), py = (int)((y + i / w) * sx);
            if (px >= 0 && py >= 0 && px < g_screen.w && py < sh) pix[i] = scr[py * g_screen.w + px];
            if (!pix[i]) pix[i] = 1;
        }
    } else {
        pix = grab_region(surf, x, y, w, h);
    }
    if (AI(argc, a, 5)) {
        uint8_t bk = pix[(h - 1) * w];
        for (i = 0; i < w * h; i++) if (pix[i] == bk) pix[i] = 0;
    }
    gid = gfx_new_dynamic(w, h, pix);
    /* reuse the slot of a deleted runtime sprite; grow the table only when all are in use
     * (the True Lab entrance makes one every frame and deletes the previous one) */
    for (si = g_spr_static; si < G.nspr; si++)
        if (G.spr[si].dynamic && !G.spr[si].nframes) break;
    if (si == G.nspr) {
        if (G.nspr >= g_spr_cap) {
            G.spr = (Sprite *)xrealloc(G.spr, sizeof(Sprite) * (g_spr_cap + 256));
            memset(G.spr + g_spr_cap, 0, sizeof(Sprite) * 256);
            g_spr_cap += 256;
        }
        G.nspr++;
    }
    s = &G.spr[si];
    memset(s, 0, sizeof(*s));
    s->name = g_empty_str;
    s->w = w;
    s->h = h;
    s->ox = AI(argc, a, 7);
    s->oy = AI(argc, a, 8);
    s->br = w - 1;
    s->bb = h - 1;
    s->nframes = 1;
    s->frames = (int *)xmalloc(sizeof(int));
    s->frames[0] = gid;
    s->dynamic = 1;
    g_spr_gen++;
    ret_real(ret, si);
}
BI(sprite_delete) {
    Sprite *s = spr_arg(argc, a, 0);
    UNUSED;
    if (s && s->dynamic && s->nframes) {
        int g = s->frames[0];
        if (g >= 0 && g < G.ngfx && G.gfx[g].pix) { free(G.gfx[g].pix); G.gfx[g].pix = NULL; }
        free(s->frames);
        s->frames = NULL;
        s->nframes = 0;     /* the slot is reused by the next sprite_create_from_surface */
        g_spr_gen++;
    }
}
BI(background_get_width) { int b = AI(argc, a, 0); ret_real(ret, (b >= 0 && b < G.nbg) ? G.bg[b].w : 0); }
BI(background_get_height) { int b = AI(argc, a, 0); ret_real(ret, (b >= 0 && b < G.nbg) ? G.bg[b].h : 0); }
BI(background_exists) { int b = AI(argc, a, 0); ret_real(ret, b >= 0 && b < G.nbg); }
BI(font_exists) { int f = AI(argc, a, 0); ret_real(ret, f >= 0 && f < G.nfont); }

/* ---------------------------------------------------------------- tiles */
BI(tile_layer_hide) {
    extern uint32_t g_tile_epoch;
    g_tile_epoch++;
    double d = AN(argc, a, 0);
    int i;
    UNUSED;
    for (i = 0; i < R.ntiles; i++) if (R.tiles[i].depth == d) R.tiles[i].visible = 0;
}
BI(tile_layer_show) {
    extern uint32_t g_tile_epoch;
    g_tile_epoch++;
    double d = AN(argc, a, 0);
    int i;
    UNUSED;
    for (i = 0; i < R.ntiles; i++) if (R.tiles[i].depth == d) R.tiles[i].visible = 1;
}
BI(tile_layer_shift) {
    extern uint32_t g_tile_epoch;
    g_tile_epoch++;
    double d = AN(argc, a, 0), dx = AN(argc, a, 1), dy = AN(argc, a, 2);
    int i;
    UNUSED;
    if (UT_FIXED_PATHS && !dnan(d)) {
        /* depth == d through the ordering key; a shift by +0 only turns -0 into +0 */
        uint64_t kd = dkey(d);
        int zx = dbits(dx) == 0, zy = dbits(dy) == 0;
        for (i = 0; i < R.ntiles; i++)
            if (dkey(R.tiles[i].depth) == kd && !dnan(R.tiles[i].depth)) {
                if (!zx) R.tiles[i].x += dx;
                else if (dzero(R.tiles[i].x)) R.tiles[i].x = 0.0;
                if (!zy) R.tiles[i].y += dy;
                else if (dzero(R.tiles[i].y)) R.tiles[i].y = 0.0;
            }
        return;
    }
    for (i = 0; i < R.ntiles; i++) if (R.tiles[i].depth == d) { R.tiles[i].x += dx; R.tiles[i].y += dy; }
}
BI(tile_layer_delete) {
    extern uint32_t g_tile_epoch;
    g_tile_epoch++;
    double d = AN(argc, a, 0);
    int i, j = 0;
    UNUSED;
    for (i = 0; i < R.ntiles; i++) if (R.tiles[i].depth != d) R.tiles[j++] = R.tiles[i];
    R.ntiles = j;
}

const BiEntry bi_draw[] = {
    REG(draw_sprite), REG(draw_sprite_ext), REG(draw_sprite_part), REG(draw_sprite_part_ext),
    REG(draw_sprite_stretched), REG(draw_sprite_stretched_ext), REG(draw_sprite_tiled), REG(draw_self),
    REG(draw_background), REG(draw_background_ext), REG(draw_background_part), REG(draw_background_part_ext),
    REG(draw_background_stretched), REG(draw_background_stretched_ext), REG(draw_background_tiled),
    REG(draw_text), REG(draw_text_transformed), REG(draw_text_color), {"draw_text_colour", f_draw_text_color},
    REG(draw_text_transformed_color), {"draw_text_transformed_colour", f_draw_text_transformed_color},
    REG(draw_text_ext), REG(draw_text_ext_transformed), REG(string_width_ext), REG(string_height_ext),
    REG(draw_set_color), {"draw_set_colour", f_draw_set_color}, REG(draw_get_color), {"draw_get_colour", f_draw_get_color},
    REG(draw_set_alpha), REG(draw_get_alpha), REG(draw_set_font), REG(draw_set_halign), REG(draw_set_valign),
    REG(draw_set_circle_precision), REG(draw_enable_alphablend), REG(texture_set_interpolation),
    REG(draw_set_blend_mode), REG(draw_texture_flush),
    REG(draw_rectangle), REG(draw_rectangle_color), {"draw_rectangle_colour", f_draw_rectangle_color},
    REG(draw_roundrect), REG(draw_line), REG(draw_line_color), {"draw_line_colour", f_draw_line_color},
    REG(draw_line_width), REG(draw_line_width_color), {"draw_line_width_colour", f_draw_line_width_color},
    REG(draw_circle), REG(draw_circle_color), {"draw_circle_colour", f_draw_circle_color}, REG(draw_ellipse),
    REG(draw_ellipse_color), {"draw_ellipse_colour", f_draw_ellipse_color}, REG(draw_triangle),
    REG(draw_triangle_color), {"draw_triangle_colour", f_draw_triangle_color}, REG(draw_point),
    REG(draw_point_color), {"draw_point_colour", f_draw_point_color}, REG(draw_clear), REG(draw_clear_alpha),
    REG(draw_getpixel),
    REG(surface_create), REG(surface_free), REG(surface_exists), REG(surface_get_width), REG(surface_get_height),
    REG(surface_set_target), REG(surface_reset_target), REG(draw_surface), REG(draw_surface_ext),
    REG(draw_surface_stretched), REG(application_surface_enable), REG(application_surface_draw_enable),
    REG(sprite_get_width), REG(sprite_get_height), REG(sprite_get_number), REG(sprite_get_xoffset),
    REG(sprite_get_yoffset), REG(sprite_get_name), REG(sprite_exists), REG(sprite_prefetch), REG(sprite_replace),
    REG(sprite_collision_mask), REG(sprite_create_from_surface), REG(sprite_delete),
    REG(background_get_width), REG(background_get_height), REG(background_exists), REG(font_exists),
    REG(tile_layer_hide), REG(tile_layer_show), REG(tile_layer_shift), REG(tile_layer_delete),
    {NULL, NULL}
};
