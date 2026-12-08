/* The text code of gfx.c, included there twice.  TX_HOOK 0: the code as it is, under its own names
 * (draw_text_plain is the entry).  TX_HOOK 1: the same code with the hooks of the 320x200 modes
 * (win200.c), names ending in _w200, entry draw_text_w200 - gfx.h's draw_text_raw takes it only while
 * such a mode records glyphs or draws them with their rows moved (g_w200_glyph), so the text code that
 * runs otherwise is exactly what it was. */
/* a glyph image's top-left corner lands at (dx, dy) on the target (target pixels; the glyph's
 * own pixels are half a target pixel): its half-size copy, cells rounded to whole pixels */
/* (c2x, c2y: floor(2 dx + 0.5), floor(2 dy + 0.5) for dx = gx g_xs + g_xo, dy alike - the corner in half pixels, from the
 * caller's doubles or its exact fixed-point values) */
static void TX(draw_glyph_half)(const GlyphHalf *gh, const GlyphImg *gi, int c2x, int c2y, double gx, double gy,
                                uint8_t fixed, int a256) {
    int cx = c2x + 1 - gh->px, cy = c2y + 1 - gh->py, X, Y;
    cx = cx >= 0 ? cx / 2 : -((1 - cx) / 2);    /* floor(./2) */
    cy = cy >= 0 ? cy / 2 : -((1 - cy) / 2);
    if (g_text_measure) {
        /* (dr.c: the box of the pixels it would draw, nothing drawn) */
        if (cx < g_tm_x0) g_tm_x0 = cx;
        if (cy < g_tm_y0) g_tm_y0 = cy;
        if (cx + gh->w > g_tm_x1) g_tm_x1 = cx + gh->w;
        if (cy + gh->h > g_tm_y1) g_tm_y1 = cy + gh->h;
        return;
    }
#if TX_HOOK
    /* 320x200 modes: the glyph recorded, or drawn with each row on the frame row the screen shows (no sharp
     * text while they run, so sharp_record keeps its one caller and stays inlined there) */
    int rec = 0;
    if (w200_glyph_half(gh, cx, cy, fixed, a256)) return;
#else
    int rec = g_sharp_on && a256 >= 256 && T.pix == g_fb320 &&
              sharp_record(gh, gi, cx, cy, gx * g_xs + g_xo, gy * g_ys + g_yo, fixed);   /* (its dx, dy: only here) */
#endif
    if (gc_on) {
        /* dr.c: drawn again within [gc_x0, gc_x1) x [gc_y0, gc_y1) only - each pixel is its own (the mask's, or a
         * blend of it with the pixel there), so the same pixels there as drawn whole */
        int r0 = gc_y0 - cy, r1 = gc_y1 - cy;
        if (r0 < 0) r0 = 0;
        if (r1 > gh->h) r1 = gh->h;
        for (Y = r0; Y < r1; Y++) {
            int r = cy + Y, x0 = gh->span[2 * Y], x1 = gh->span[2 * Y + 1];
            const uint8_t *m = gh->pix + Y * gh->w;
            uint8_t *d;
            if (x0 >= x1 || r < 0 || r >= T.h) continue;
            if (cx + x0 < gc_x0) x0 = gc_x0 - cx;
            if (cx + x1 > gc_x1) x1 = gc_x1 - cx;
            if (cx + x0 < 0) x0 = -cx;
            if (cx + x1 > T.w) x1 = T.w - cx;
            d = T.pix + r * T.w + cx;
            if (a256 >= 256) { for (X = x0; X < x1; X++) if (m[X]) d[X] = fixed; }
            else for (X = x0; X < x1; X++) if (m[X]) d[X] = blend_idx(fixed, d[X], a256);
        }
        if (rec) sharp_record_post();
        return;
    }
    if (a256 >= 256 && cx >= 0 && cx + 4 * gh->nw <= T.w) {
        /* opaque and the glyph's words inside the row: 4 pixels at a time, (w & ~m) | (c & m) -
         * the same pixels as the loop below (bytes outside the mask are written back as read) */
        uint32_t c4 = fixed * 0x01010101u;
        const uint32_t *wm = gh->wmask;
        for (Y = 0; Y < gh->h; Y++, wm += gh->nw) {
            int r = cy + Y, i;
            uint8_t *d;
            if (gh->span[2 * Y] >= gh->span[2 * Y + 1] || r < 0 || r >= T.h) continue;
            d = T.pix + r * T.w + cx;
            for (i = 0; i < gh->nw; i++) {
                uint32_t m = wm[i], v;
                if (!m) continue;
                memcpy(&v, d + 4 * i, 4);
                v = (v & ~m) | (c4 & m);
                memcpy(d + 4 * i, &v, 4);
            }
        }
        if (rec) sharp_record_post();
        return;
    }
    for (Y = 0; Y < gh->h; Y++) {
        int r = cy + Y, x0 = gh->span[2 * Y], x1 = gh->span[2 * Y + 1];
        const uint8_t *m = gh->pix + Y * gh->w;
        uint8_t *d;
        if (x0 >= x1 || r < 0 || r >= T.h) continue;
        if (cx + x0 < 0) x0 = -cx;
        if (cx + x1 > T.w) x1 = T.w - cx;
        d = T.pix + r * T.w + cx;
        if (a256 >= 256) { for (X = x0; X < x1; X++) if (m[X]) d[X] = fixed; }
        else for (X = x0; X < x1; X++) if (m[X]) d[X] = blend_idx(fixed, d[X], a256);
    }
    if (rec) sharp_record_post();
}


/* glyph g with its ink box's top-left pixel at (x, y), colour ci, alpha a256 (blend_setup done) */
TX_PUT_ATTR static void TX(lr_put)(const LrGlyph *g, int x, int y, uint8_t ci, int a256) {
    const uint8_t *r = lr_rows + g->row;
    int Y, X, need = g->w > 4 ? 8 : 4;
    if (a256 >= 256 && x >= 0 && x + need <= T.w && y >= 0 && y + g->h <= T.h) {
        /* inside: (w & ~m) | (c & m), 4 pixels at a time */
        uint32_t c4 = ci * 0x01010101u, m, v;
        uint8_t *d = T.pix + y * T.w + x;
        for (Y = 0; Y < g->h; Y++, d += T.w) {
            m = lr_nib[r[Y] & 15];
            memcpy(&v, d, 4);
            v = (v & ~m) | (c4 & m);
            memcpy(d, &v, 4);
            if (r[Y] >> 4) {
                m = lr_nib[r[Y] >> 4];
                memcpy(&v, d + 4, 4);
                v = (v & ~m) | (c4 & m);
                memcpy(d + 4, &v, 4);
            }
        }
        return;
    }
    for (Y = 0; Y < g->h; Y++) {
        uint8_t *d;
        if (y + Y < 0 || y + Y >= T.h) continue;
        d = T.pix + (y + Y) * T.w;
        for (X = 0; X < g->w; X++)
            if ((r[Y] >> X & 1) && x + X >= 0 && x + X < T.w) d[x + X] = a256 >= 256 ? ci : blend_idx(ci, d[x + X], a256);
    }
}
/* Character c of low-res font lf with the pen at (x2, y2) half pixels of the target (twice the
 * frame position, rounded): the integration point, independent of the frame size and of how the
 * caller spaces the lines.  nx2: the next character's pen position on this line if known, else -1.
 * Returns 0 if the font has no glyph for c. */
TX_STATIC int TX(lr_draw_char)(const LrFontDef *lf, int c, int x2, int y2, int nx2, uint8_t ci, int a256) {
    const LrGlyph *g;
    int top = y2 >> 1, lfi = (int)(lf - lr_fontdefs), prev, left, right, k;
    if (c < 32 || c > 126) return 0;
    g = &lf->g[c - 32];
    prev = lr_prev.pix == T.pix && lr_prev.frame == g_frame && lr_prev.lf == lfi && lr_prev.top == top &&
           x2 > lr_prev.x2 && x2 - lr_prev.x2 <= 3 * lf->pitch;
    for (k = 0; k < 2; k++) {
        /* a wider form: a blank column after the last glyph, and before the next one at its
         * natural place (the usual pitch: the distance from the last glyph, else the font's) */
        const LrGlyph *wg = lf->alt[k] ? &lf->alt[k][c - 32] : NULL;
        int nx = nx2 >= 0 ? nx2 : x2 + (prev ? x2 - lr_prev.x2 : lf->pitch);
        if (!wg || !wg->w) continue;
        left = ((x2 + wg->b) >> 1) + wg->x0;
        right = left + wg->w - 1;
        if ((!prev || left >= lr_prev.right + 2) && right + 2 <= (nx >> 1)) { g = wg; break; }
    }
    left = ((x2 + g->b) >> 1) + g->x0;
    if (!prev) lr_prev.right = -32768;
    lr_prev.pix = T.pix;
    lr_prev.frame = g_frame;
    lr_prev.lf = lfi;
    lr_prev.top = top;
    lr_prev.x2 = x2;
    if (g->w) {
#if TX_HOOK
        if (!w200_lr_put(g, lfi, x2, left, top, ci, a256))   /* 320x200 modes: recorded, or drawn row by row */
#endif
        TX(lr_put)(g, left, top + g->y0, ci, a256);
        lr_prev.right = left + g->w - 1;
        g_st_lrglyphs++;
    }
    return 1;
}

/* a speech-bubble letter (gfx.c lr_bubble_letter): character c in form (0 the reg forms, 1 the plain ones) with the pen
 * at (x2, y2), moved dx pixels - the layout's place for it */
static int TX(lr_draw_form)(const LrFontDef *lf, int c, int form, int dx, int x2, int y2, uint8_t ci, int a256) {
    const LrGlyph *g;
    int top = y2 >> 1, lfi = (int)(lf - lr_fontdefs), left;
    if (c < 32 || c > 126 || !lf->reg) return 0;
    g = form == 0 ? &lf->reg[c - 32] : &lf->g[c - 32];
    left = ((x2 + g->b) >> 1) + g->x0 + dx;
    lr_prev.pix = T.pix;
    lr_prev.frame = g_frame;
    lr_prev.lf = lfi;
    lr_prev.top = top;
    lr_prev.x2 = x2;
    lr_prev.right = -32768;
    if (g->w) {
#if TX_HOOK
        if (!w200_lr_put(g, lfi, x2, left, top, ci, a256))
#endif
        TX(lr_put)(g, left, top + g->y0, ci, a256);
        lr_prev.right = left + g->w - 1;
        g_st_lrglyphs++;
    }
    return 1;
}

static void TX(draw_text_raw_body)(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha);
void TX_ENTRY(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha) {
    char lrb_s[8];
    /* a writer's letter in a speech bubble: the laid-out letter (gfx.c), recorded so as the frame keeps it */
    if (g_lr_bubble && s[0] && !s[1] && lr_bubble_letter(x, s, xs, ys, rot, lrb_s)) s = lrb_s;
#if !TX_HOOK
    if (dr_rec && T.pix == g_screen.pix) { if (!g_null_render) dr_op_text_p(&x, &y, s, &xs, &ys, &rot, col, &alpha); return; }
#else
    /* a recorded frame with 320x200 boxes (dr.c fr_box): recorded as the plain text is; dr.c draws it through
     * g_draw_text, with these hooks when the frame is squashed (its glyphs needed), plain when not */
    if (dr_rec && T.pix == g_screen.pix && (g_w200_glyph == 1 || g_w200_glyph == 2)) { if (!g_null_render) dr_op_text_p(&x, &y, s, &xs, &ys, &rot, col, &alpha); return; }
    if (dr_rec) dr_spoil();      /* (dr.c records nothing else of this text) */
#endif
    if (g_lcell_on && T.pix == g_screen.pix && !g_null_render) {
        /* (Lite's cells: the text's box, as dr.c boxes it, and a few pixels more) */
        extern int dr_text_bounds(double x, double y, const char *str, double xs, double ys, double rot, int *x0, int *y0, int *x1, int *y1);
        extern void lcell_px(int x0, int y0, int x1, int y1);
        int bx0, by0, bx1, by1;
        dr_text_bounds(x, y, s, xs, ys, rot, &bx0, &by0, &bx1, &by1);
        lcell_px(bx0 - 4, by0 - 4, bx1 + 4, by1 + 4);
    }
    PROF_PUSH(P_TEXT);
    g_st_tcalls++;
    g_st_tchars += strlen(s);
    TX(draw_text_raw_body)(x, y, s, xs, ys, rot, col, alpha);
    PROF_POP();
}
static void TX(draw_text_raw_body)(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha) {
    Font *f = cur_font();
    if (g_null_render) return;
    Gfx *g;
    const uint8_t *pix;
    GlyphImg *gimgs;
    double line_y = 0;
    double ca = 1, sa = 0;    /* cos(0) and sin(0) are exactly 1 and 0 */
    int nlines = 1;
    const char *p;
    /* unrotated text at a power-of-two scale from a position that is a multiple of 1/4096: the
     * glyph positions below are then exact, and are worked out in fixed point (fixed.h) with the
     * same values the double code gives - no double arithmetic per glyph */
    int fxm, kxs = 0, kys = 0, nxs = 0, nys = 0, lwi, cxi = 0, half, ha256 = 256;
    uint8_t hfixed = 1;
    int64_t fxx = 0, fyy = 0, fly = 0;
    const LrFontDef *lrf;
    int lrx, kgx = 0, kgy = 0, ngx = 0, ngy = 0;
    int64_t gxo = 0, gyo = 0;
    int lrb_form = -1, lrb_dx = 0;
    int cxn0 = 0, rot0 = dzero(rot);         /* (the pen's double would be -0; ca and sa are exactly 1 and 0) */
    double ly_line = 0;                      /* line_y * ys on this line */
    if (lr_esc(s)) {
        /* a laid-out speech-bubble letter: its form and shift, then the letter as any other */
        lrb_form = s[1] - 0x10;
        lrb_dx = lr_esc_dx(s);
        s += 4;
    }
    if (!f || f->gfx < 0) return;
    fxm = UT_FIXED_PATHS && dzero(rot) && dpow2(xs, &kxs, &nxs) && dpow2(ys, &kys, &nys) && dfix(x, &fxx) && dfix(y, &fyy);
    /* half-size text: the filtered glyph copies above (alpha as the blit would take it) */
    half = !g_thin_text && (dzero(rot) || fmod(rot, 360.0) == 0) && dmul_half(xs, g_xs) && dmul_half(ys, g_ys);
    if (half) {
        if (UT_FIXED_PATHS && done(alpha)) ha256 = 256;
        else {
            if (alpha <= 1.0 / 64) return;
            ha256 = (int)(alpha * 256 + 0.5);
        }
        if (ha256 >= 252 || !g_alphablend) ha256 = 256;
        hfixed = col_index(col & 0xFFFFFF);
        if (!hfixed) hfixed = 1;
        if (!g_text_measure) {
            gfx_flush();
            if (ha256 < 256) blend_setup(ha256);
        }
    }
    /* in battle rooms the low-res font, for text of one line (lines of a string are the game
     * font's height apart, too close for it) */
    lrf = half && g_lr_text ? gfx_lr_font(f) : NULL;
    if (lrf)
        for (p = s; *p; p++)
            if (*p == '\n' || (*p == '#' && (p == s || p[-1] != '\\'))) { lrf = NULL; break; }
    /* its pen positions in fixed point too when the view transform is exact */
    lrx = lrf && fxm && dpow2(g_xs, &kgx, &ngx) && !ngx && dpow2(g_ys, &kgy, &ngy) && !ngy && dfix(g_xo, &gxo) && dfix(g_yo, &gyo);
    if (!dzero(rot)) {                       /* (rot != 0, a NaN too, from the bits) */
        double rad = rot * M_PI / 180.0;
        ca = cos(rad);
        sa = sin(rad);
    }
    g = &G.gfx[f->gfx];
    if (!half && !lrf && !g_null_render && dzero(rot) && stc_text(f, x, y, s, xs, ys, col, alpha, TX(draw_text_raw_body))) return;
    gimgs = NULL;    /* the low-res fonts need no glyph images (only for a character they lack) */
    if (!lrf && !(gimgs = font_glyph_imgs((int)(f - G.font), f, 0))) return;
    pix = NULL;
    if (g_valign == 1 || g_valign == 2) {   /* the line count only moves vertically aligned text */
        double total_h;
        for (p = s; *p; p++)
            if (*p == '\n' || (*p == '#' && (p == s || p[-1] != '\\'))) nlines++;
        if (fxm) {
            int64_t th = (int64_t)nlines * f->line_h * FX_ONE;
            fly = g_valign == 1 ? -th / 2 : -th;
        } else {
            total_h = nlines * f->line_h;
            if (g_valign == 1) line_y = -total_h / 2;
            else line_y = -total_h;
        }
    }
    p = s;
    while (1) {
        const char *q = p;
        lwi = 0;
        /* measure line (its width only matters for centred or right-aligned text) */
        while ((g_halign == 1 || g_halign == 2) && *q && *q != '\n' && !(*q == '#' && (q == s || q[-1] != '\\'))) {
            const char *r = q;
            int c = utf8_next(&r);
            Glyph *gl;
            if (c == '\\' && *r == '#') { q = r; continue; }
            gl = font_glyph(f, c);
            if (gl) lwi += gl->shift;
            q = r;
        }
        /* -floor(lw / 2) and -lw on the integer width (the pen as a whole number in both ways: the double code's sums
         * of whole numbers are these; its cx is -0 where the integer is 0 after a minus, which only the low-res
         * font's pen below reads before a shift is added) */
        cxi = g_halign == 1 ? -(lwi >= 0 ? lwi / 2 : -((-lwi + 1) / 2)) : g_halign == 2 ? -lwi : 0;
        cxn0 = (g_halign == 1 || g_halign == 2) && !cxi;
        if (!fxm) ly_line = line_y * ys;
        while (*p && *p != '\n' && !(*p == '#' && (p == s || p[-1] != '\\'))) {
            int c = utf8_next(&p);
            Glyph *gl;
            if (c == '\\' && *p == '#') continue;
            gl = font_glyph(f, c);
            if (!gl) continue;
            if (lrf) {
                /* the pen (no glyph offset) on the target in half pixels: 2 * (pos * scale + origin), rounded */
                int x2, y2;
                if (g_text_measure) { g_tm_bad = 1; return; }   /* (dr.c: the low-res font is not measured) */
                if (lrx) {
                    int64_t px = fxx + (nxs ? -1 : 1) * fx_scale((int64_t)cxi * FX_ONE, kxs), py = fyy + (nys ? -1 : 1) * fx_scale(fly, kys);
                    x2 = (int)((fx_scale(px, kgx) + gxo + FX_HALF / 2) >> 23);
                    y2 = (int)((fx_scale(py, kgy) + gyo + FX_HALF / 2) >> 23);
                } else {
                    double lx = (fxm || !cxn0 ? tx_int_dbl(cxi) : -0.0) * xs, ly = (fxm ? fx_to_d(fly) : line_y) * ys;
                    x2 = ifloor(2 * ((x + lx * ca + ly * sa) * g_xs + g_xo) + 0.5);
                    y2 = ifloor(2 * ((y - lx * sa + ly * ca) * g_ys + g_yo) + 0.5);
                }
                if ((lrb_form >= 0 ? TX(lr_draw_form)(lrf, c, lrb_form, lrb_dx, x2, y2, hfixed, ha256)
                                   : TX(lr_draw_char)(lrf, c, x2, y2, *p && *p != '\n' && *p != '#' ? x2 + gl->shift : -1, hfixed, ha256)) ||
                    (!gimgs && !(gimgs = font_glyph_imgs((int)(f - G.font), f, 0)))) {
                    cxi += gl->shift;
                    cxn0 = 0;
                    continue;
                }
            }
            if (gl->w > 0 && gl->h > 0) {
                double gx, gy;
                int64_t gxf = 0, gyf = 0;
                g_st_tglyphs++;
                if (fxm) {
                    /* gx = x + lx * 1 + ly * 0, gy = y - lx * 0 + ly * 1: exact sums */
                    int64_t lxf = fx_scale((int64_t)(cxi + gl->offset) * FX_ONE, kxs), lyf = fx_scale(fly, kys);
                    gxf = fxx + (nxs ? -lxf : lxf);
                    gyf = fyy + (nys ? -lyf : lyf);
                    gx = fx_to_d(gxf);
                    gy = fx_to_d(gyf);
                } else {
                    /* (cx + offset: a whole number, -0 + offset as offset) */
                    double lx = tx_int_dbl(cxi + gl->offset) * xs, ly = ly_line;
#if UT_FIXED_PATHS
                    /* unturned (ca 1 and sa 0 exactly), lx and ly finite: x + lx * 1 + ly * 0 is x + lx but where that
                     * is a zero (its sign), y - lx * 0 + ly * 1 is y + ly but where y is a zero: four multiplications
                     * and two sums fewer, library calls of the no-FPU program */
                    if (rot0 && ((DBL_HI(&lx) & 0x7FF00000u) != 0x7FF00000u) && ((DBL_HI(&ly) & 0x7FF00000u) != 0x7FF00000u)) {
                        gx = x + lx;
                        if (dzero(gx)) gx = x + lx * ca + ly * sa;
                        gy = dzero(y) ? y - lx * sa + ly * ca : y + ly;
                    } else
#endif
                    {
                        gx = x + lx * ca + ly * sa;
                        gy = y - lx * sa + ly * ca;
                    }
                }
                /* (no half-size copies for glyphs: they are a few pixels wide, where the
                 * per-pixel loop is already cheap) */
                if (gl >= f->glyphs && gl < f->glyphs + f->nglyphs && !gimgs[gl - f->glyphs].pix &&
                    !glyph_full[f - G.font])
                    gimgs = font_glyph_imgs((int)(f - G.font), f, 1);   /* first non-ASCII glyph */
                if (half && gimgs && gl >= f->glyphs && gl < f->glyphs + f->nglyphs && gimgs[gl - f->glyphs].pix) {
                    /* the glyph rectangle's corner: x * g_xs + g_xo (ox = the rectangle's left) */
                    const GlyphImg *gi = &gimgs[gl - f->glyphs];
                    int c2x, c2y;
                    if (fxm && gt_fixed()) {
                        /* floor(2 (gx g_xs + g_xo) + 0.5) in fixed point: the doubles' values are exact here (fixed.h) -
                         * the same numbers without four products, four sums and two floors of soft float a glyph */
                        c2x = fx_floor(fx_scale(fx_scale(gxf, gt_kx) + gt_xo, 1) + FX_HALF);
                        c2y = fx_floor(fx_scale(fx_scale(gyf, gt_ky) + gt_yo, 1) + FX_HALF);
                        SELFCHECK(c2x == (int)floor(2 * (gx * g_xs + g_xo) + 0.5) && c2y == (int)floor(2 * (gy * g_ys + g_yo) + 0.5), "glyph corner");
                    } else {
                        c2x = (int)floor(2 * (gx * g_xs + g_xo) + 0.5);
                        c2y = (int)floor(2 * (gy * g_ys + g_yo) + 0.5);
                    }
                    TX(draw_glyph_half)(glyph_half((int)(f - G.font), f, (int)(gl - f->glyphs), gi), gi, c2x, c2y, gx, gy,
                                        hfixed, ha256);
                } else if (g_text_measure) {
                    /* (dr.c: a glyph blit, exact within rectangles - unrotated, power-of-two scales, exact values - and
                     * its box; else the text is not measured) */
                    if (!glyph_blit_exact(gx, gy, xs, ys, rot)) { g_tm_bad = 1; return; }
                    {
                        double X0 = gx * g_xs + g_xo, Y0 = gy * g_ys + g_yo;
                        double X1 = X0 + gl->w * xs * g_xs, Y1 = Y0 + gl->h * ys * g_ys, t;
                        int a0, a1, b0, b1;
                        if (X1 < X0) { t = X0; X0 = X1; X1 = t; }
                        if (Y1 < Y0) { t = Y0; Y0 = Y1; Y1 = t; }
                        if (!(X0 > -30000 && X1 < 30000 && Y0 > -30000 && Y1 < 30000)) { g_tm_bad = 1; return; }
                        a0 = (int)floor(X0) - 1; a1 = (int)ceil(X1) + 1; b0 = (int)floor(Y0) - 1; b1 = (int)ceil(Y1) + 1;
                        if (a0 < g_tm_x0) g_tm_x0 = a0;
                        if (b0 < g_tm_y0) g_tm_y0 = b0;
                        if (a1 > g_tm_x1) g_tm_x1 = a1;
                        if (b1 > g_tm_y1) g_tm_y1 = b1;
                    }
                } else if (gimgs && gl >= f->glyphs && gl < f->glyphs + f->nglyphs && gimgs[gl - f->glyphs].pix) {
                    GlyphImg *gi = &gimgs[gl - f->glyphs];
#if TX_HOOK
                    int xrec = 0;     /* a rotated glyph whose ink is taken from the frame (w200_xglyph_begin) */
                    int put2 = 0;     /* drawn on the map's rows (w200_text_glyph2): no blit */
                    if (g_w200_glyph == 1) {
                        if (dzero(rot)) w200_text_glyph(gi, gl, gx, gy, xs, ys, rot, col, alpha);
                        else xrec = w200_xglyph_begin(gl, gx, gy, xs, ys, rot, col, alpha);
                    } else if (g_w200_tg2 && g_w200_glyph == 2 && dzero(rot)) put2 = w200_text_glyph2(gi, gl, gx, gy, xs, ys, col, alpha);
#endif
                    g_srow = gi->srow;
                    g_runs = gi->runs;
#if TX_HOOK
                    if (!put2)
#endif
                    {
                        BlitArgs ba;   /* the glyph's box as doubles from their bits (int_dbl): the same values */
                        ba.rl = int_dbl(gl->x); ba.rt = int_dbl(gl->y); ba.rw = int_dbl(gl->w); ba.rh = int_dbl(gl->h);
                        ba.x = gx; ba.y = gy; ba.ox = ba.rl; ba.oy = ba.rt; ba.xs = xs; ba.ys = ys; ba.rot = rot;
                        ba.alpha = alpha; ba.col = col; ba.mask_mode = 1;
                        ba.iw = 1; ba.irl = gl->x; ba.irt = gl->y; ba.irw = gl->w; ba.irh = gl->h; ba.iox = gl->x; ba.ioy = gl->y;
                        blit_image_q(gi->pix, gi->w, gi->h, gl->x, gl->y, &ba);
                    }
#if TX_HOOK
                    if (xrec) w200_xglyph_end();
#endif
                } else if ((pix = gfx_pixels(f->gfx)) != NULL) {
                    /* a glyph outside its page (none in practice): from the page, as before */
                    g_srow = g->srow;
                    g_runs = g->runs;
                    {
                        BlitArgs ba;
                        ba.rl = int_dbl(gl->x); ba.rt = int_dbl(gl->y); ba.rw = int_dbl(gl->w); ba.rh = int_dbl(gl->h);
                        ba.x = gx; ba.y = gy; ba.ox = ba.rl; ba.oy = ba.rt; ba.xs = xs; ba.ys = ys; ba.rot = rot;
                        ba.alpha = alpha; ba.col = col; ba.mask_mode = 1;
                        ba.iw = 1; ba.irl = gl->x; ba.irt = gl->y; ba.irw = gl->w; ba.irh = gl->h; ba.iox = gl->x; ba.ioy = gl->y;
                        blit_image_q(pix, g->w, g->h, 0, 0, &ba);
                    }
                }
                g_srow = NULL;
                g_runs = NULL;
            }
            cxi += gl->shift;
            cxn0 = 0;
        }
        if (!*p) break;
        p++;
        if (fxm) fly += (int64_t)f->line_h * FX_ONE;
        else line_y += f->line_h;
    }
}

