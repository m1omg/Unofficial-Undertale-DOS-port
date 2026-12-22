/* 8-bit software renderer */
#include "gm.h"
#include "gfx.h"
#include "prof.h"
#include "dr.h"
#define DMIN(a, b) ((a) < (b) ? (a) : (b))
/* x87-friendly float->int (avoids libm calls and control-word reloads) */
static inline int fround(double x) {
    union { double d; int32_t i[2]; } u;
    u.d = x + 6755399441055744.0;
    return u.i[0];
}
static inline int ifloor(double x) { int i = fround(x); return i - (i > x); }
static inline int iceil(double x) { int i = fround(x); return i + (i < x); }
#if UT_INT_DBLOPS
/* iceil and ifloor from the bits, the same ints for |x| < 2^30 (else the double way): the double code is three library
 * calls of the no-FPU program (an add, a conversion, a comparison) */
static inline int iceil_x(double x) {
    uint32_t hi = DBL_HI(&x), lo = DBL_LO(&x), a = hi & 0x7FFFFFFF, mh, ip, fr;
    int e = (int)(a >> 20) - 1023, sh;
    if (e > 29) return iceil(x);
    if (e < 0) return !(a | lo) || (int32_t)hi < 0 ? 0 : 1;
    mh = (a & 0xFFFFF) | 0x100000;
    sh = 52 - e;
    if (sh >= 32) { ip = mh >> (sh - 32); fr = (mh & ((1u << (sh - 32)) - 1)) | lo; }
    else { ip = (mh << (32 - sh)) | (lo >> sh); fr = lo & ((1u << sh) - 1); }
    return (int32_t)hi < 0 ? -(int)ip : (int)ip + (fr != 0);
}
static inline int ifloor_x(double x) {
    uint32_t hi = DBL_HI(&x), lo = DBL_LO(&x), a = hi & 0x7FFFFFFF, mh, ip, fr;
    int e = (int)(a >> 20) - 1023, sh;
    if (e > 29) return ifloor(x);
    if (e < 0) return !(a | lo) || (int32_t)hi >= 0 ? 0 : -1;
    mh = (a & 0xFFFFF) | 0x100000;
    sh = 52 - e;
    if (sh >= 32) { ip = mh >> (sh - 32); fr = (mh & ((1u << (sh - 32)) - 1)) | lo; }
    else { ip = (mh << (32 - sh)) | (lo >> sh); fr = lo & ((1u << sh) - 1); }
    return (int32_t)hi < 0 ? -(int)ip - (fr != 0) : (int)ip;
}
#else
#define iceil_x iceil
#define ifloor_x ifloor
#endif
#define DMAX(a, b) ((a) > (b) ? (a) : (b))

#include <stddef.h>
#include "copyrun.h"
#include "fixed.h"
int zlib_inflate(const uint8_t *src, int srclen, uint8_t *dst, int dstlen);

/* ------------------------------------------------------------ state */
Target T;                 /* current target */
Target g_screen;          /* main framebuffer (current resolution) */
uint8_t *g_fb320, *g_fb640;
/* The 320x240 frame lies in a block with FB_SLACK bytes of room on each side: dr.c moves a scrolled frame by moving
 * where it starts in the block (gfx_fb320_shift) instead of copying its 76,800 bytes (a 386: ~1.4 ms a scrolled
 * frame); when the frame would leave the block it is copied back to the middle.  g_fb320 is therefore only valid
 * until the next shift: nothing keeps it, or a pointer into the frame, across dr_frame_end. */
#define FB_SLACK (20 * 1024)
static uint8_t *fb320_mem;
int g_hires_all = 0;      /* render 320-view rooms at 640x480 too */
static int gfx_static, gfx_cap;   /* images from GFX.DAT, allocated slots */
double g_xs = 1, g_ys = 1, g_xo = 0, g_yo = 0;
/* ffast.c: Lite's cells (the boxes of what a frame drew over the kept picture) */
extern int g_lcell_on;
void lcell_full(void);
void lcell_room(double X0, double Y0, double X1, double Y1, int m);
void lcell_sprite(int spr, double rl, double rt, double rw, double rh, double x, double y, double ox, double oy, double xs,
                  double ys, double rot);
void lcell_poly(const double *x, const double *y, int n, int step, double pad);
static void lcell_pts(const double *x, const double *y, int n, int step, double pad) {
    extern const char *g_lc_what;
    g_lc_what = "shape";
    lcell_poly(x, y, n, step, pad);
}
static double sv_xs, sv_ys, sv_xo, sv_yo;
static int sv_saved;

uint32_t g_draw_color = 0xFFFFFF;
double g_draw_alpha = 1;
int g_draw_font = -1;
int g_halign = 0, g_valign = 0;
int g_circle_prec = 24;
int g_alphablend = 1;

int pal_r[256], pal_g[256], pal_b[256];
static int exact_hash_key[1024];
static uint8_t exact_hash_val[1024];

static DFile *gfx_file;   /* GFX.DAT (dfile.c) */
static size_t gfx_mem, gfx_budget = 6 * 1024 * 1024;
int g_gfxloadlog;   /* -gfxloadlog (test): each image read, on stdout */
static uint32_t gfx_clock = 1;

/* ----------------------------------------------------------- colors */
static void exact_init(void) {
    int i;
    for (i = 0; i < 1024; i++) exact_hash_key[i] = -1;
    for (i = 255; i >= 1; i--) {
        int key = pal_r[i] | (pal_g[i] << 8) | (pal_b[i] << 16);
        int h = ((key * 2654435761u) >> 22) & 1023;
        while (exact_hash_key[h] != -1 && exact_hash_key[h] != key) h = (h + 1) & 1023;
        exact_hash_key[h] = key;
        exact_hash_val[h] = (uint8_t)i;
    }
}

uint8_t rgb_index(int r, int g, int b) {
    int key, h;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    key = r | (g << 8) | (b << 16);
    h = ((key * 2654435761u) >> 22) & 1023;
    while (exact_hash_key[h] != -1) {
        if (exact_hash_key[h] == key) return exact_hash_val[h];
        h = (h + 1) & 1023;
    }
    return G.inv565[((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)];
}
uint8_t col_index(uint32_t c) { return rgb_index(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF); }
uint32_t index_col(uint8_t i) { return pal_r[i] | (pal_g[i] << 8) | (pal_b[i] << 16); }

/* premultiplied blend tables: entry = r<<24 | b<<13 | g<<3. The sums fit in 8 bits per channel. A table
 * depends on the alpha alone (the palette is fixed), so how many are kept changes no pixel; fading
 * bullets (the True Lab's) use 20+ alphas a frame, which made 4 kept tables rebuild every few blits */
#ifdef UT_COMPACT
#define NBLEND 8
#else
#define NBLEND 32
#endif
/* (the tables made at the first blend - 64 KB the game's start keeps for an 8 MB PC: the 386 quality dithers most of
 * its alphas; without the memory, one table made again for each alpha) */
typedef struct { int a; uint32_t use; uint32_t s[256], d[256]; } BlendTab;
static BlendTab *btab, btab1;
static int nblend;
static uint8_t bslot[257];        /* alpha -> its table + 1 (0: none; checked against btab[].a) */
static uint32_t bclock;
static const uint32_t *bl_s, *bl_d;
/* blit_image_q asks for an alpha's tables with blend_later and they are made at their first use (blend_need): a
 * dithered blit (the 386 quality) never reads them, and Asgore's 90 fading particles - each its own alpha, past the
 * 32 kept tables - had two tables of 256 made for every one of them, every frame (~25 % of that battle's drawing) */
static int bl_pend = -1;          /* the alpha asked for and not made yet (-1: none) */
/* Keep green's high six bits in place and red and blue's high five exactly
 * 16 bits above their RGB565 positions. Each contribution is truncated to
 * a byte *before* adding the two colours, as in the original blend. */
static inline uint32_t blend_part(uint32_t rg, uint32_t b) {
    return (rg & 0xFF000000u) | ((b << 5) & 0x1FE000u) | ((rg >> 5) & 0x7F8u);
}
static inline unsigned blend_565(uint32_t v) {
    return ((v >> 16) & 0xF81F) | (v & 0x07E0);
}
static void blend_make(int a);
static void blend_setup(int a) { bl_pend = -1; blend_make(a); }
static inline void blend_later(int a) { bl_pend = a; }
static inline void blend_need(void) { if (__builtin_expect(bl_pend >= 0, 0)) { int a = bl_pend; bl_pend = -1; blend_make(a); } }
static void blend_make(int a) {
    int i, best = 0;
    if (!btab) {
        nblend = NBLEND;
        if (!(btab = (BlendTab *)calloc(NBLEND, sizeof *btab))) { btab = &btab1; nblend = 1; }
    }
    if ((unsigned)a <= 256 && bslot[a] && btab[bslot[a] - 1].a == a && btab[bslot[a] - 1].use) {
        i = bslot[a] - 1;
        btab[i].use = ++bclock; bl_s = btab[i].s; bl_d = btab[i].d;
        return;
    }
    for (i = 1; i < nblend; i++) if (btab[i].use < btab[best].use) best = i;
    if ((unsigned)a <= 256) bslot[a] = (uint8_t)(best + 1);
    btab[best].a = a;
    btab[best].use = ++bclock;
    for (i = 0; i < 256; i++) {
        /* Red and green share a multiply. A channel times a weight in [0,256]
         * fits in 16 bits, and subtracting from the full weight cannot borrow
         * across lanes. Keep the low bits until after the subtraction. */
        const uint32_t rg = ((uint32_t)pal_r[i] << 16) | pal_g[i], blue = pal_b[i];
        const uint32_t sr = rg * a, sb = blue * a;
        btab[best].s[i] = blend_part(sr, sb);
        btab[best].d[i] = blend_part((rg << 8) - sr, (blue << 8) - sb);
    }
    bl_s = btab[best].s;
    bl_d = btab[best].d;
}
static inline uint8_t blend_sum(uint32_t v) {
    return G.inv565[blend_565(v)];
}
/* requires blend_setup(a) to have been called for this alpha */
static inline uint8_t blend_idx(uint8_t s, uint8_t d, int a) {
    (void)a;
    blend_need();
    return blend_sum(bl_s[s] + bl_d[d]);
}

/* ---- alpha maps.  For one alpha, m[(s << 8) | d] = blend_sum(bl_s[s] + bl_d[d]): the value the
 * per-pixel blend computes, from one table read (24 -> 8 instructions a pixel).  A row (source
 * colour s) is built when 64 pixels of that colour went the long way, so a colour that hardly
 * occurs never costs its 256 blends; once a map has served AM_FULL pixels the missing rows are
 * built and the loops drop the per-pixel "row there?" test.  Maps are taken only by large blits
 * (the True Lab fog is a full-screen translucent sprite: 1.85M -> 0.6M instructions a frame). */
#ifdef UT_COMPACT
#define NAMAP 1
#else
#define NAMAP 2
#endif
#define AM_MIN_AREA 4096
#define AM_FULL 200000
typedef struct { int a; uint32_t use; uint8_t *m; uint32_t px; int nok; uint8_t ok[256], miss[256]; } AMap;
static AMap amap[NAMAP];
static uint32_t am_clock;
int g_no_amap;                    /* test switch -noamap: always blend per pixel */
static void am_row(AMap *am, int s) {
    uint8_t *row = am->m + (s << 8);
    uint32_t sp;
    blend_need();
    sp = bl_s[s];
    int d;
    for (d = 0; d < 256; d++) row[d] = blend_sum(sp + bl_d[d]);
    am->ok[s] = 1;
    am->nok++;
}
/* the map of alpha a (blend_setup(a) is current), or NULL: no map for this alpha and the blit is small.  Small
 * blits of one alpha add up (am_small): Hotland's lava rows are 20 x 20 pieces at alpha 0.5 and 0.75, each below
 * AM_MIN_AREA, and were all blended pixel by pixel (~50 clocks a pixel on a 386); a map holds the same values */
static uint32_t am_small[257];
unsigned long g_st_amaps;   /* debug: blend maps allocated */
static AMap *am_get(int a, long area) {
    int i, best = 0;
    AMap *am;
    if (g_no_amap) return NULL;
    for (i = 0; i < NAMAP; i++)
        if (amap[i].m && amap[i].a == a) { am = &amap[i]; goto found; }
    if (area < AM_MIN_AREA) {
        if ((unsigned)a > 256u || (am_small[a] += (uint32_t)area) < AM_MIN_AREA * 4u) return NULL;
        am_small[a] = 0;
    }
    for (i = 1; i < NAMAP; i++) if (amap[i].use < amap[best].use) best = i;
    am = &amap[best];
    if (!am->m) {
        am->m = (uint8_t *)malloc(65536);
        if (!am->m) return NULL;
        g_st_amaps++;
    }
    am->a = a;
    am->px = 0;
    am->nok = 0;
    memset(am->ok, 0, sizeof am->ok);
    memset(am->miss, 0, sizeof am->miss);
found:
    am->use = ++am_clock;
    if (am->nok < 256) {
        am->px += (uint32_t)area;
        /* (the fog of Scenery effects: Reduced, g_alphablend bit 1: its strength holds for many frames, but after a
         * scroll only the strip it uncovers is drawn - the map made whole at once, ~65000 blends once a strength) */
        if (am->px >= AM_FULL || (g_alphablend & 2)) { for (i = 0; i < 256; i++) if (!am->ok[i]) am_row(am, i); }
    }
    return am;
}
/* the same for a run without transparent pixels (every source byte is blended, as the loop it replaces does).  (Always
 * inline: called once a row, and GCC stopped inlining it into blit_image_q when the fractional geometry grew - Asriel's
 * battles 1 to 4.5 ms a frame slower without a 387.) */
static inline __attribute__((always_inline)) void am_run_full_op(const uint8_t *m, uint8_t *dst, const uint8_t *sp, int n);
static inline __attribute__((always_inline)) void am_run_opaque(AMap *am, uint8_t *dst, const uint8_t *sp, int n,
                                                                const uint8_t *lut) {
    const uint8_t *m = am->m;
    int k;
    blend_need();
    if (am->nok == 256) {
        if (lut) { for (k = 0; k < n; k++) dst[k] = m[((unsigned)lut[sp[k]] << 8) | dst[k]]; }
        else am_run_full_op(m, dst, sp, n);
        return;
    }
    for (k = 0; k < n; k++) {
        unsigned p = lut ? lut[sp[k]] : sp[k];
        if (am->ok[p]) dst[k] = m[(p << 8) | dst[k]];
        else {
            dst[k] = blend_sum(bl_s[p] + bl_d[dst[k]]);
            if (++am->miss[p] >= 64) am_row(am, p);
        }
    }
}
#if defined(__i386__) && !defined(__PIC__)
/* the complete-map loop of am_run by hand: the source byte goes to AH, the destination byte to AL, and
 * EAX is the map index (8 instructions a pixel where the compiler makes 12) */
static void am_run_full(const uint8_t *m, uint8_t *dst, const uint8_t *sp, int n) {
    if (n <= 0) return;
    __asm__ volatile(
        "leal (%%esi,%%ecx),%%esi\n\t"
        "leal (%%edi,%%ecx),%%edi\n\t"
        "negl %%ecx\n\t"
        "xorl %%eax,%%eax\n"
        "1:\tmovb (%%esi,%%ecx),%%ah\n\t"
        "testb %%ah,%%ah\n\t"
        "jz 2f\n\t"
        "movb (%%edi,%%ecx),%%al\n\t"
        "movb (%%ebx,%%eax),%%al\n\t"
        "movb %%al,(%%edi,%%ecx)\n"
        "2:\tincl %%ecx\n\t"
        "jnz 1b"
        : "+S"(sp), "+D"(dst), "+c"(n) : "b"(m) : "eax", "memory", "cc");
}
/* the same for a source without transparent pixels (an opaque graphic blended: Hotland's lava, ~16000 pixels a
 * frame): four pixels a step from one 32-bit read of the source, no tests - ~16 clocks a pixel on a 386 where the loop
 * above takes ~30 */
static inline __attribute__((always_inline)) void am_run_full_op(const uint8_t *m, uint8_t *dst, const uint8_t *sp, int n) {
    int n4 = n & ~3, k;
    if (n4 > 0) {
        const uint8_t *s4 = sp + n4;
        uint8_t *d4 = dst + n4;
        int c = -n4;
        __asm__ volatile(
            "xorl %%eax,%%eax\n"
            "1:\tmovl (%%esi,%%ecx),%%edx\n\t"
            "movb (%%edi,%%ecx),%%al\n\t"
            "movb %%dl,%%ah\n\t"
            "movb (%%ebx,%%eax),%%al\n\t"
            "movb %%al,(%%edi,%%ecx)\n\t"
            "movb 1(%%edi,%%ecx),%%al\n\t"
            "movb %%dh,%%ah\n\t"
            "movb (%%ebx,%%eax),%%al\n\t"
            "movb %%al,1(%%edi,%%ecx)\n\t"
            "shrl $16,%%edx\n\t"
            "movb 2(%%edi,%%ecx),%%al\n\t"
            "movb %%dl,%%ah\n\t"
            "movb (%%ebx,%%eax),%%al\n\t"
            "movb %%al,2(%%edi,%%ecx)\n\t"
            "movb 3(%%edi,%%ecx),%%al\n\t"
            "movb %%dh,%%ah\n\t"
            "movb (%%ebx,%%eax),%%al\n\t"
            "movb %%al,3(%%edi,%%ecx)\n\t"
            "addl $4,%%ecx\n\t"
            "jnz 1b"
            : "+c"(c) : "S"(s4), "D"(d4), "b"(m) : "eax", "edx", "memory", "cc");
    }
    for (k = n4; k < n; k++) dst[k] = m[((unsigned)sp[k] << 8) | dst[k]];
}
#else
static void am_run_full(const uint8_t *m, uint8_t *dst, const uint8_t *sp, int n) {
    int k;
    for (k = 0; k < n; k++) { unsigned p = sp[k]; if (p) dst[k] = m[(p << 8) | dst[k]]; }
}
static inline __attribute__((always_inline)) void am_run_full_op(const uint8_t *m, uint8_t *dst, const uint8_t *sp, int n) {
    int k;
    for (k = 0; k < n; k++) dst[k] = m[((unsigned)sp[k] << 8) | dst[k]];
}
#endif
/* n pixels of source sp (0 = transparent) over dst through map am; lut: tint table or NULL */
static void am_run(AMap *am, uint8_t *dst, const uint8_t *sp, int n, const uint8_t *lut) {
    const uint8_t *m = am->m;
    int k;
    blend_need();
    if (am->nok == 256) {
        if (lut) { for (k = 0; k < n; k++) { unsigned p = sp[k]; if (p) dst[k] = m[((unsigned)lut[p] << 8) | dst[k]]; } }
        else am_run_full(m, dst, sp, n);
        return;
    }
    for (k = 0; k < n; k++) {
        unsigned p = sp[k];
        if (!p) continue;
        if (lut) p = lut[p];
        if (am->ok[p]) dst[k] = m[(p << 8) | dst[k]];
        else {
            dst[k] = blend_sum(bl_s[p] + bl_d[dst[k]]);
            if (++am->miss[p] >= 64) am_row(am, p);
        }
    }
}

/* tint lookup tables (cache) */
#ifdef UT_COMPACT
#define NTINT 32
#else
#define NTINT 64
#endif
/* (have: the entries made so far - a table is made entry by entry as blits need them: a tinted blit of a sprite reads
 * only the indices its image holds (gfx_used), and Asriel's stars change their colour every frame, ~21 tables of 255
 * nearest-colour searches a frame for images of ~20 colours.  Each entry is made by the same formula, so an entry has
 * the same value whenever it is made) */
static struct { uint32_t col; uint32_t use; uint32_t have[8]; uint8_t lut[256]; } tints[NTINT];
/* (a colour's table by a hash of the colour, checked: Asriel's battle tints ~25 colours a frame - a rainbow trail and the
 * walls - and 16 kept tables were made anew ~24 times a frame, ~5 K instructions each) */
static uint8_t tint_hash[256];
static uint32_t tint_clock;
static const uint32_t tint_all[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
static int tint_entry(uint32_t col) {
    int i, best = 0;
    const unsigned h = (col * 2654435761u) >> 24;
    i = tint_hash[h];
    if (tints[i].use && tints[i].col == col) { tints[i].use = ++tint_clock; return i; }
    for (i = 0; i < NTINT; i++)
        if (tints[i].use && tints[i].col == col) { tints[i].use = ++tint_clock; tint_hash[h] = (uint8_t)i; return i; }
    for (i = 1; i < NTINT; i++)
        if (tints[i].use < tints[best].use) best = i;
    tint_hash[h] = (uint8_t)best;
    tints[best].col = col;
    tints[best].use = ++tint_clock;
    memset(tints[best].have, 0, sizeof tints[best].have);
    tints[best].lut[0] = 0;
    tints[best].have[0] = 1;
    return best;
}
/* the entries of mask made in table t */
static void tint_fill(int t, const uint32_t *mask) {
    const uint32_t col = tints[t].col;
    const int cr = col & 0xFF, cg = (col >> 8) & 0xFF, cb = (col >> 16) & 0xFF;
    int w;
    for (w = 0; w < 8; w++) {
        uint32_t miss = mask[w] & ~tints[t].have[w];
        int i;
        tints[t].have[w] |= miss;
        if (miss == ~0u)                                /* (a whole word: straight through) */
            for (i = w * 32; i < w * 32 + 32; i++) {
                const int r = pal_r[i] * cr / 255, g = pal_g[i] * cg / 255, b = pal_b[i] * cb / 255;
                const uint8_t k = rgb_index(r, g, b);
                tints[t].lut[i] = k ? k : 1;
            }
        else
            while (miss) {
                const int r0 = (i = w * 32 + __builtin_ctz(miss), pal_r[i] * cr / 255), g = pal_g[i] * cg / 255,
                          b = pal_b[i] * cb / 255;
                const uint8_t k = rgb_index(r0, g, b);
                tints[t].lut[i] = k ? k : 1;
                miss &= miss - 1;
            }
    }
}
static const uint8_t *tint_lut_m(uint32_t col, const uint32_t *mask) {
    const int t = tint_entry(col);
    tint_fill(t, mask);
    return tints[t].lut;
}
static const uint8_t *tint_lut(uint32_t col) { return tint_lut_m(col, tint_all); }
/* the palette indices an image holds (a static one: GFX.DAT's), kept by its id in 1024 slots */
/* (6.39: the tables of round 7 made at their first use, as 6.24 did for the big ones - not in every room's memory on an
 * 8 MB PC; if one cannot be made, the path drawn before it, the same pictures) */
#ifdef UT_COMPACT
#define USED_COUNT 128
#else
#define USED_COUNT 1024
#endif
static struct GUsed { int gid1; uint32_t m[8]; } *gused;
static const uint32_t *gfx_used(int gid, const uint8_t *pix, int w, int h) {
    struct GUsed *e;
    int n;
    if (gid < 0 || gid >= gfx_static || !pix) return tint_all;
    if (!gused && !(gused = (struct GUsed *)calloc(USED_COUNT, sizeof *gused))) return tint_all;   /* (all entries: as before) */
    e = &gused[gid & (USED_COUNT - 1)];
    if (e->gid1 != gid + 1) {
        memset(e->m, 0, sizeof e->m);
        for (n = 0; n < w * h; n++) e->m[pix[n] >> 5] |= 1u << (pix[n] & 31);
        e->gid1 = gid + 1;
    }
    return e->m;
}

/* ----------------------------------------------------------- gfx cache */
void gfx_init(void) {
    char path[300];
    uint8_t hdr[12];
    uint32_t n, i;
    for (i = 0; i < 256; i++) {
        pal_r[i] = G.pal[i * 3];
        pal_g[i] = G.pal[i * 3 + 1];
        pal_b[i] = G.pal[i * 3 + 2];
    }
    exact_init();
    sprintf(path, "%sGFX.DAT", g_data_dir);
    gfx_file = df_open(path, 2);
    if (!gfx_file) fatal("cannot open %s", path);
    if (df_read(gfx_file, 0, hdr, 12) != 12 || memcmp(hdr, "UTGFX001", 8)) fatal("bad GFX.DAT");
    memcpy(&n, hdr + 8, 4);
    G.ngfx = n;
    G.gfx = (Gfx *)xcalloc(n + 512, sizeof(Gfx));
    gfx_static = n;
    gfx_cap = n + 512;
    {
        /* Expand the packed directory backwards in its final allocation.
         * sizeof(Gfx) >= 24, so unread records are never overwritten. */
        uint8_t *dir = (uint8_t *)G.gfx;
        if (df_read(gfx_file, 12, dir, n * 24) != n * 24) fatal("bad GFX.DAT directory");
        for (i = n; i-- > 0; ) {
            uint8_t e[24];
            Gfx *g = &G.gfx[i];
            memcpy(e, dir + (size_t)i * 24, sizeof e);
            memset(g, 0, sizeof *g);
            memcpy(&g->off, e, 4);
            memcpy(&g->csize, e + 4, 4);
            memcpy(&g->w, e + 8, 2);
            memcpy(&g->h, e + 10, 2);
            memcpy(&g->tx, e + 12, 2);
            memcpy(&g->ty, e + 14, 2);
            memcpy(&g->bw, e + 16, 2);
            memcpy(&g->bh, e + 18, 2);
            g->kind = e[20];
        }
    }
    /* the 640x480 frame (300 KB) is made when a 640 frame is first drawn: the 386/486 quality
     * profile draws every room at 320x240 and never needs it.  Nothing draws before the first
     * frame selects its screen. */
    fb320_mem = (uint8_t *)xcalloc(320 * 240 + 2 * FB_SLACK, 1);
    g_fb320 = fb320_mem + FB_SLACK;
    g_screen.pix = g_fb320;
    g_screen.w = 320;
    g_screen.h = 240;
    T = g_screen;
}
void gfx_set_budget(size_t b) { gfx_budget = b; }
/* the frame's pixels moved by d bytes (the last frame's pixel i is now pixel i + d; the pixels that come in are what lay
 * there - those the scroll uncovered, drawn again by the caller): the frame's start moves by -d in its block, or the
 * frame is copied back to the block's middle.  The screen target and T follow it.  Returns how far the start moved. */
/* the frame back at the middle of its block, its pixels as they are (dr.c, a new room): after scrolls by 1-3 pixels
 * the frame can start off a 4-byte boundary, and every word a whole-frame fill or copy then touches costs a 386 two
 * bus cycles */
void gfx_fb320_home(void) {
    uint8_t *home = fb320_mem + FB_SLACK, *old = g_fb320;
    ptrdiff_t delta = home - old;
    if (!delta) return;
    gfx_flush();
    memmove(home, old, 320 * 240);
    if (g_screen.pix >= old && g_screen.pix < old + 320 * 240) g_screen.pix += delta;
    if (T.pix >= old && T.pix < old + 320 * 240) T.pix += delta;
    g_fb320 = home;
}
ptrdiff_t gfx_fb320_shift(ptrdiff_t d) {
    const size_t N = 320 * 240;
    uint8_t *old = g_fb320, *nb = g_fb320 - d;
    ptrdiff_t delta;
    if (!d) return 0;
    gfx_flush();                 /* (a pending fill holds a pointer into the frame) */
    if (nb < fb320_mem || nb + N > fb320_mem + N + 2 * FB_SLACK) {
        nb = fb320_mem + FB_SLACK;
        if (d > 0) memmove(nb + d, old, N - (size_t)d);
        else memmove(nb, old - d, N - (size_t)(-d));
    }
    delta = nb - old;
    if (g_screen.pix >= old && g_screen.pix < old + N) g_screen.pix += delta;
    if (T.pix >= old && T.pix < old + N) T.pix += delta;
    g_fb320 = nb;
    return delta;
}
size_t gfx_mem_used(void) { return gfx_mem; }
size_t gfx_budget_bytes(void) { return gfx_budget; }

/* build per-row runs of opaque (non-zero) pixels.  One pass into a scratch list, skipping four
 * pixels at a time through empty and solid stretches: font pages are 256x1024 and mostly empty,
 * and the old two pixel-by-pixel passes cost about a second on a 386 when a battle started. */
static uint16_t *span_tmp;
static uint32_t span_tmpcap;
static int dot_gid = -1;                 /* rows_dots borrows span_tmp until the next build_spans */
/* 1 if a pixel is 0 (transparent).  DJGPP's memchr tests a byte at a time in C: ~30 ms for one 320x240 background
 * on a 386DX-40 (rig, room entries); here 8 bytes a step with the zero-byte test of build_spans */
static __attribute__((unused)) int pix_has_zero(const uint8_t *p, size_t n) {
    size_t i = 0;
    uint32_t a, b;
    for (; i + 8 <= n; i += 8) {
        memcpy(&a, p + i, 4);
        memcpy(&b, p + i + 4, 4);
        if (((a - 0x01010101u) & ~a & 0x80808080u) | ((b - 0x01010101u) & ~b & 0x80808080u)) return 1;
    }
    for (; i < n; i++) if (!p[i]) return 1;
    return 0;
}
static size_t build_spans(Gfx *g) {
    int y, w = g->w;
    uint32_t k = 0, n;
    const uint8_t *p;
    if (!g->pix || (g->flags & 2)) return 0;
    dot_gid = -1;
    g->srow = (uint32_t *)xmalloc(sizeof(uint32_t) * (g->h + 1));
    for (y = 0, p = g->pix; y < g->h; y++, p += w) {
        int x = 0;
        g->srow[y] = k;
        while (x < w) {
            int st;
            uint32_t v;
            while (x + 4 <= w && (memcpy(&v, p + x, 4), v == 0)) x += 4;
            while (x < w && !p[x]) x++;
            if (x >= w) break;
            st = x;
            /* no zero byte in v: (v - 0x01010101) & ~v & 0x80808080 == 0 */
            while (x + 4 <= w && (memcpy(&v, p + x, 4), !((v - 0x01010101u) & ~v & 0x80808080u))) x += 4;
            while (x < w && p[x]) x++;
            if (k + 1 > span_tmpcap) {
                span_tmpcap = span_tmpcap ? span_tmpcap * 2 : 8192;
                span_tmp = (uint16_t *)xrealloc(span_tmp, sizeof(uint16_t) * 2 * span_tmpcap);
            }
            span_tmp[2 * k] = (uint16_t)st;
            span_tmp[2 * k + 1] = (uint16_t)(x - st);
            k++;
        }
    }
    g->srow[g->h] = k;
    n = k ? k : 1;
    g->runs = (uint16_t *)xmalloc(sizeof(uint16_t) * 2 * n);
    if (k) memcpy(g->runs, span_tmp, sizeof(uint16_t) * 2 * k);
    return sizeof(uint32_t) * (g->h + 1) + sizeof(uint16_t) * 2 * n;
}
static size_t span_bytes(const Gfx *g) {
    if (!g->srow) return 0;
    return sizeof(uint32_t) * (g->h + 1) + sizeof(uint16_t) * 2 * (g->srow[g->h] ? g->srow[g->h] : 1);
}

/* half-size copies of static images (see blit_half): halves[gid][parity y * 2 + parity x], the
 * four-entry blocks allocated only for images that are drawn at half size */
/* nm: for a narrow copy with holes (16 columns or fewer: blit_half tests each pixel), a byte a pixel: 0xFF where the
 * copy's pixel is 0, else 0 - four pixels at a time are then (d & nm) | s, the bytes the test writes */
typedef struct { uint8_t *pix, *nm; uint32_t *srow; uint16_t *runs; int w, h; size_t bytes; } Half;
typedef uint32_t __attribute__((may_alias, aligned(1))) u32u;
static Half **halves;
static size_t half_mem;            /* the bytes of all half-size copies (also counted in gfx_mem) */
static void half_free(int gid) {
    int k;
    if (!halves || gid < 0 || gid >= gfx_static || !halves[gid]) return;
    for (k = 0; k < 4; k++) {
        Half *hv = &halves[gid][k];
        if (!hv->pix) continue;
        gfx_mem -= hv->bytes;
        half_mem -= hv->bytes;
        free(hv->pix);
        free(hv->nm);
        free(hv->srow);
        free(hv->runs);
        memset(hv, 0, sizeof *hv);
    }
}
/* the least recently used image not drawn in the last two frames out of the cache; the bytes freed (0: none) */
/* The game's images now in memory (loaded from GFX.DAT; not those made at run time, which are never evicted): the
 * eviction looks at these few hundred instead of every image of the game (~12000 - a scan per image evicted, ~5 % of a
 * frame of the Flowey fight's attacks on an 8 MB 486).  It takes the same one as the scan did: the oldest use, the
 * lowest number among equals. */
static int *ld_list, *ld_pos, ld_n;
static void ld_add(int gid) {
    int k;
    if (!ld_list) {
        ld_list = (int *)xmalloc(sizeof(int) * (size_t)gfx_static);
        ld_pos = (int *)xmalloc(sizeof(int) * (size_t)gfx_static);
        for (k = 0; k < gfx_static; k++) ld_pos[k] = -1;
    }
    if (gid < 0 || gid >= gfx_static) return;
    k = ld_pos[gid];
    if (k >= 0 && k < ld_n && ld_list[k] == gid) return;      /* (listed already) */
    ld_pos[gid] = ld_n;
    ld_list[ld_n++] = gid;
}
static void ld_del(int gid) {
    int k;
    if (gid < 0 || gid >= gfx_static || !ld_list) return;
    k = ld_pos[gid];
    if (k < 0 || k >= ld_n || ld_list[k] != gid) return;
    ld_list[k] = ld_list[--ld_n];
    ld_pos[ld_list[k]] = k;
    ld_pos[gid] = -1;
}
static size_t gfx_evict_one(void) {
    int i, k, best = -1;
    uint32_t bl = 0xFFFFFFFFu;
    size_t before = gfx_mem;
    for (k = 0; k < ld_n; k++) {
        const Gfx *g = &G.gfx[i = ld_list[k]];
        if (!g->pix) { ld_del(i); k--; continue; }       /* (its pixels freed elsewhere: sprite_delete) */
        if (!(g->flags & 1) && g->lru + 2 < gfx_clock && (g->lru < bl || (g->lru == bl && i < best))) {
            bl = g->lru;
            best = i;
        }
    }
#ifdef UT_SELFCHECK
    {
        int ref = -1;
        uint32_t rl = 0xFFFFFFFFu;
        for (i = 0; i < G.ngfx; i++)
            if (G.gfx[i].pix && !(G.gfx[i].flags & 1) && G.gfx[i].lru < rl && G.gfx[i].lru + 2 < gfx_clock) { rl = G.gfx[i].lru; ref = i; }
        SELFCHECK(ref == best, "gfx_evict_one list");
    }
#endif
    if (best < 0) return 0;
    ld_del(best);
    half_free(best);
    gfx_mem -= (size_t)G.gfx[best].w * G.gfx[best].h + span_bytes(&G.gfx[best]);
    free(G.gfx[best].pix);
    free(G.gfx[best].srow);
    free(G.gfx[best].runs);
    G.gfx[best].pix = NULL;
    G.gfx[best].srow = NULL;
    G.gfx[best].runs = NULL;
    return before - gfx_mem;
}
/* main.c mem_guard: give back at least `bytes` (as far as images not in use allow); what was freed.  The bodies' kept
 * turned pictures go first (tk2: drawn again at once when they are next needed) */
static size_t tk2_release(size_t bytes);
static size_t rk_release(size_t bytes);
size_t gfx_release(size_t bytes) {
    size_t done = tk2_release(bytes), n;
    if (done < bytes) done += rk_release(bytes - done);
    while (done < bytes && (n = gfx_evict_one()) > 0) done += n;
    return done;
}
size_t mem_shortfall(size_t need);    /* main.c */
/* main.c mem_guard: the budget down by what the guard had the cache give back (not below 512 KB) */
void gfx_lower_budget(size_t by) {
    size_t floor = 512u * 1024;
    gfx_budget = gfx_budget > floor + by ? gfx_budget - by : (gfx_budget > floor ? floor : gfx_budget);
}
static void gfx_evict(size_t need) {
    size_t s;
    while (gfx_mem + need > gfx_budget)
        if (!gfx_evict_one()) return;
    /* the cache's budget was set from the free memory at the start; when instances or other data have taken
     * memory since (a monster's dust: a thousand instances), loading into the budget would make the DPMI host
     * page to disk (CWSDPMI.SWP) on an 8 MB PC: then older images go first */
    /* (what this frees is taken by the load itself: not counted as given back) */
    if ((s = mem_shortfall(need)) > 0) gfx_release(s);
}

void gfx_frame_tick(void) { gfx_clock++; }

unsigned long g_st_loadms, g_st_loads, g_st_loadbytes;
extern uint32_t plat_time_ms(void);
uint8_t *gfx_pixels(int gid) {
    Gfx *g;
    if (gid < 0 || gid >= G.ngfx) return NULL;
    g = &G.gfx[gid];
    if (!g->pix) {
        uint32_t lt0;
        size_t sz = (size_t)g->w * g->h;
        uint8_t *cbuf;
        if (!sz) return NULL;
        lt0 = plat_time_ms();
        {
            /* (test) UT_GFXLOAD: each graphic read, with the frame */
            static int lg = -1;
            extern int g_gfxloadlog;
            if (lg < 0) lg = getenv("UT_GFXLOAD") != NULL;
            if (lg) {
                /* (the sprite whose frame it is, when one is) */
                const char *sn = "";
                int si, fi;
                for (si = 0; si < G.nspr && !sn[0]; si++)
                    if (G.spr[si].frames && G.spr[si].name)
                        for (fi = 0; fi < G.spr[si].nframes; fi++)
                            if (G.spr[si].frames[fi] == gid) { sn = G.spr[si].name->s; break; }
                fprintf(stderr, "[gfxload] frame %u gfx %d %dx%d kind %d (%u bytes packed) %s\n", (unsigned)g_frame, gid, g->w, g->h, g->kind,
                        (unsigned)g->csize, sn);
            }
            if (g_gfxloadlog) printf("[gfxload] frame %u gfx %d %dx%d (%u bytes packed, cache %lu KB of %lu)\n", (unsigned)g_frame, gid, g->w, g->h,
                                     (unsigned)g->csize, (unsigned long)(gfx_mem / 1024), (unsigned long)(gfx_budget / 1024));
        }
        PROF_PUSH(P_GFXLOAD);
        gfx_evict(sz);
        cbuf = (uint8_t *)xmalloc(g->csize);
        if (df_read(gfx_file, g->off, cbuf, g->csize) != g->csize) fatal("GFX.DAT read error");
        g->pix = (uint8_t *)xmalloc(sz);
        if (!(g->flags & 1)) ld_add(gid);
        if (zlib_inflate(cbuf, g->csize, g->pix, (int)sz) != (int)sz) fatal("GFX.DAT inflate error (gfx %d)", gid);
        free(cbuf);
        gfx_mem += sz;
        {   /* opaque: no 0 pixel (the inflate saw no 0 written: the same as scanning the image) */
            extern int zlib_inflate_zero(void);
            if (g->kind != 2 && !zlib_inflate_zero()) g->flags |= 2;
            else g->flags &= ~2;
            SELFCHECK(zlib_inflate_zero() == pix_has_zero(g->pix, sz), "inflate zero byte");
        }
        g->flags &= ~4;
        if ((g->flags & 2) && sz) {
            /* one colour (4 bytes a step: a backdrop with a long plain top was a byte loop to its first change) */
            size_t q = 1;
            uint32_t c4 = g->pix[0] * 0x01010101u, v;
            while (q + 4 <= sz && (memcpy(&v, g->pix + q, 4), v == c4)) q += 4;
            while (q < sz && g->pix[q] == g->pix[0]) q++;
            if (q == sz) { g->flags |= 4; g->solid = g->pix[0]; }
        }
        gfx_mem += build_spans(g);
        g_st_loads++;
        g_st_loadbytes += sz;
        g_st_loadms += plat_time_ms() - lt0;
        g_io[1].n++; g_io[1].bytes += g->csize; g_io[1].ms += plat_time_ms() - lt0;
        PROF_POP();
        audio_pump();
    }
    g->lru = gfx_clock;
    return g->pix;
}

/* runtime-created graphic (sprite_create_from_surface etc.).  Slots of deleted ones are
 * reused (a game may create one every frame); the table only grows when all are in use. */
static void gfx_dyn_serial_set(int id);
int gfx_new_dynamic(int w, int h, uint8_t *pix) {
    int id;
    Gfx *g;
    for (id = gfx_static; id < G.ngfx; id++)
        if ((G.gfx[id].flags & 1) && !G.gfx[id].pix) break;
    if (id == G.ngfx) {
        if (G.ngfx >= gfx_cap) {
            G.gfx = (Gfx *)xrealloc(G.gfx, sizeof(Gfx) * (gfx_cap + 512));
            memset(G.gfx + gfx_cap, 0, sizeof(Gfx) * 512);
            gfx_cap += 512;
        }
        G.ngfx++;
    }
    g = &G.gfx[id];
    memset(g, 0, sizeof(*g));
    g->w = w;
    g->h = h;
    g->bw = w;
    g->bh = h;
    g->pix = pix;
    g->flags = 1;
    gfx_dyn_serial_set(id);
    return id;
}
/* dr.c: what a graphic's pixels are - 0 for the game's own, a number of its own for each one made at run time */
static uint32_t *gfx_ser_tab, gfx_ser_n, gfx_ser_next = 1;
static void gfx_dyn_serial_set(int id) {
    if ((uint32_t)id >= gfx_ser_n) {
        uint32_t n = (uint32_t)id + 512;
        gfx_ser_tab = (uint32_t *)xrealloc(gfx_ser_tab, sizeof(uint32_t) * n);
        memset(gfx_ser_tab + gfx_ser_n, 0, sizeof(uint32_t) * (n - gfx_ser_n));
        gfx_ser_n = n;
    }
    gfx_ser_tab[id] = gfx_ser_next++;
}
uint32_t gfx_serial(int gid) { return (uint32_t)gid < gfx_ser_n ? gfx_ser_tab[gid] : 0; }

/* ------------------------------------------------------- transforms */
unsigned gt_gen = 1;            /* changes with the view transform (geo_whole's cached test; dr.c's too) */
void gfx_set_transform(double xs, double ys, double xo, double yo) {
    g_xs = xs; g_ys = ys; g_xo = xo; g_yo = yo;
    gt_gen++;
}
void gfx_push_identity(void) {
    sv_xs = g_xs; sv_ys = g_ys; sv_xo = g_xo; sv_yo = g_yo;
    sv_saved = 1;
    gt_gen++;
    g_xs = g_ys = 1;
    g_xo = g_yo = 0;
}
void gfx_pop_transform(void) {
    if (sv_saved) { g_xs = sv_xs; g_ys = sv_ys; g_xo = sv_xo; g_yo = sv_yo; sv_saved = 0; gt_gen++; }
}

/* ------------------------------------------------------------ blitting */
#define MODE_DIRECT 0
#define MODE_LUT 1
#define MODE_ALPHA 2
#define MODE_MASK 3   /* source nonzero -> fixed color */
#define MODE_MASK_ALPHA 4

static int colmap[2048];
static double rcol_a[640], rcol_c[640];   /* rotated blits: per-column terms */
#if UT_FIXED_PATHS
static int64_t rcol_af[640], rcol_cf[640]; /* the same as 2^-40 fixed point */
#endif
static void fill_fb_rect(double X0, double Y0, double X1, double Y1, uint8_t ci, int a256);
static void fill_fb_box(int c0, int c1, int r0, int r1, uint8_t ci, int a256);
extern int g_w200_xcov;                                 /* win200.c: rotated text was recorded this frame */
void w200_cover(int c0, int c1, int r0, int r1);
static int firstcol[4097];
unsigned long g_st_blits, g_st_pix[6], g_st_fill, g_st_rot;
int g_blit_opaque;   /* set by callers when the source has no transparent pixels */
int g_null_render;   /* frame-skip: run Draw events for their side effects, but draw nothing */
/* dr.c: an op drawn again restricted to a rectangle of the target (only the paths that are exact so read it: the
 * axis-aligned blit's box, the fills, gfx_clear; draw.c's layer copies) */
int gc_on, gc_x0, gc_y0, gc_x1, gc_y1;
/* dr.c: draw_text_plain only finds the box of the pixels it would draw (half-size glyphs; g_tm_bad: some other kind) */
int g_text_measure, g_tm_x0, g_tm_y0, g_tm_x1, g_tm_y1, g_tm_bad;
/* a glyph's blit is exact when drawn within a rectangle (dr.c blit_exact for its arguments: unrotated, power-of-two
 * scales on the target, the position and the view's offset multiples of 2^-12; the glyph's own box is whole numbers) */
static int glyph_blit_exact(double gx, double gy, double xs, double ys, double rot) {
    int k1, n1, k2, n2, k3, n3, k4, n4;
    int64_t f;
    if (!dzero(rot) || !dpow2(xs, &k1, &n1) || !dpow2(ys, &k2, &n2) || !dpow2(g_xs, &k3, &n3) || !dpow2(g_ys, &k4, &n4) ||
        k1 + k3 < -2 || k1 + k3 > 2 || k2 + k4 < -2 || k2 + k4 > 2)
        return 0;
    return dfix(gx, &f) && dfix(gy, &f) && dfix(g_xo, &f) && dfix(g_yo, &f);
}
int dr_dry;          /* prim_rect is run only for its box (win200.c's hook) while the frame is recorded */
int g_no_fastfill;   /* debug: disable deferred blends / solid-sprite fills */
unsigned long g_st_runs, g_st_runpx, g_st_rowsw;   /* debug: runs blitted, their pixels, rows walked */
unsigned long g_st_opx, g_st_ppx;                   /* debug: opaque-row pixels, per-pixel-tested pixels */
static const uint32_t *g_srow;   /* opaque runs of the source, set by callers (may be NULL) */
static const uint16_t *g_runs;
int g_dither_alpha;              /* screen-door transparency instead of blending (slow CPUs) */
static const uint8_t bayer4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
/* the screen door's dots by threshold (a256 >> 4) and row mod 4: dd_mask bit c set when column c mod 4 is a dot
 * (bayer4 below thr), dd_next[c] the columns from c to the next dot (4 when the row has none: never used).  A dithered
 * loop steps from dot to dot instead of testing every pixel: the same pixels (Asriel's afterimages at alpha 0.06 ..
 * 0.48 write one pixel in 16 .. 7 in 16) */
static uint8_t dd_mask[17][4], dd_next[17][4][4], dd_order[16], dd_ok;
static void dd_init(void) {
    int t, r, c, d;
    for (t = 0; t <= 16; t++)
        for (r = 0; r < 4; r++) {
            dd_mask[t][r] = 0;
            for (c = 0; c < 4; c++) {
                if (bayer4[r][c] < t) dd_mask[t][r] |= (uint8_t)(1 << c);
                for (d = 1; d <= 4 && !(bayer4[r][(c + d) & 3] < t); d++) {}
                dd_next[t][r][c] = (uint8_t)(d > 4 ? 4 : d);
            }
        }
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++) dd_order[bayer4[r][c]] = (uint8_t)(4 * r + c);
    dd_ok = 1;
}

/* pixels x0..x1-1 of row d (absolute row y) whose 4x4 dither threshold is below thr become ci.
 * Within a row the pattern repeats every 4 pixels, so the middle is done a word at a time with a
 * fixed byte mask: (w & ~m) | (ci & m) - the same pixels as the per-pixel test. */
unsigned long g_dith_spans;      /* draw.c: was anything dithered while the tile cache was drawn? */
static void dither_span(uint8_t *d, int x0, int x1, int y, uint8_t ci, int thr) {
    const uint8_t *brow = bayer4[y & 3];
    g_dith_spans++;
    uint32_t m = 0, v, w;
    int k;
    for (k = 0; k < 4; k++)
        if (brow[k] < thr) m |= 0xFFu << (8 * k);
    if (!m || x0 >= x1) return;
    if (m == 0xFFFFFFFFu) { memset(d + x0, ci, x1 - x0); return; }
    k = x0;
    for (; k < x1 && (k & 3); k++)
        if (brow[k & 3] < thr) d[k] = ci;
    v = (ci * 0x01010101u) & m;
    {
        /* four words a step, ~m and v in registers: the one-word loop cost a 386 ~32 clocks a word (v reloaded from
         * the stack, two reads of the word, a taken jump each), ~12 now - a full-screen dithered fill (Hotland's and the
         * Core's dark overlays, fades) is 19200 words.  The same bytes: (w & ~m) | v. */
        typedef uint32_t __attribute__((may_alias, aligned(1))) u32u;
        u32u *q = (u32u *)(d + k);
        uint32_t nm = ~m;
        int n4 = (x1 - k) >> 2;
        k += n4 << 2;
        for (; n4 >= 4; n4 -= 4, q += 4) {
            uint32_t w0 = q[0], w1 = q[1];
            q[0] = (w0 & nm) | v;
            q[1] = (w1 & nm) | v;
            w0 = q[2];
            w1 = q[3];
            q[2] = (w0 & nm) | v;
            q[3] = (w1 & nm) | v;
        }
        for (; n4 > 0; n4--, q++) {
            w = *q;
            *q = (w & nm) | v;
        }
    }
    for (; k < x1; k++)
        if (brow[k & 3] < thr) d[k] = ci;
}

/* runs of one source row are sorted and disjoint: index of the first run in [k0,k1) ending right of
 * column a.  Font pages hold many glyphs side by side, so a linear walk from the row start skipped
 * dozens of runs per glyph row. */
static int fc_min_n = 16;
unsigned long g_st_geo[3];   /* debug: blits set up with doubles / with exact integers / skipped as far off */
static uint32_t first_run_after(uint32_t k0, uint32_t k1, int a) {
    if (k1 - k0 > 4 && (int)g_runs[2 * k0] + (int)g_runs[2 * k0 + 1] <= a) {
        uint32_t lo = k0, hi = k1;
        while (lo < hi) {
            uint32_t mid = (lo + hi) >> 1;
            if ((int)g_runs[2 * mid] + (int)g_runs[2 * mid + 1] <= a) lo = mid + 1;
            else hi = mid;
        }
        k0 = lo;
    }
    return k0;
}

/* The two commonest blits get their own small row loops: inside the general blit (about forty live
 * values) every row cost ~110 instructions of bookkeeping on a 386 compiler target, three times the
 * copy itself for Snowdin's 40-60 px wide tiles.  The row -> source-row rule is the general loop's. */
static void __attribute__((noinline)) rows_runs_direct(const uint8_t *pix, int w, int ty, int r0, int r1,
                                                       int32_t vf, int32_t dvf, int iv0, int iv1, int sa, int sb,
                                                       int colbase) {
    const uint32_t *srow = g_srow;
    const uint16_t *runs = g_runs;
    uint8_t *drow = T.pix + r0 * T.w - colbase;
    int r, tw = T.w;
    for (r = r0; r < r1; r++, vf += dvf, drow += tw) {
        int v = (vf >> 16) - 8192;
        const uint8_t *src;
        uint32_t kk, k1;
        if (v < iv0) v = iv0;
        if (v > iv1) v = iv1;
        v -= ty;
        src = pix + v * w;
        k1 = srow[v + 1];
        for (kk = first_run_after(srow[v], k1, sa); kk < k1; kk++) {
            int x0 = runs[2 * kk], x1;
            if (x0 >= sb) break;
            x1 = x0 + runs[2 * kk + 1];
            if (x0 < sa) x0 = sa;
            if (x1 > sb) x1 = sb;
            if (x1 > x0) copy_run(drow + x0, src + x0, x1 - x0);
        }
    }
}
/* (round 14) the rows of a dithered alpha blit by runs, as blit_image_q's row loop walks them: each opaque run of the
 * row's source row, clipped to [sa, sb), through the screen door - a row without dots skipped whole, the row's pattern
 * taken once, each run from its first dot, a row whose dots are a fixed step apart (1, 2 or 4 columns) walked by that
 * step; the same dots and values: MODE_ALPHA the source pixel (through lut), MODE_MASK_ALPHA (mc >= 0) mc.  Asriel's
 * afterimages: ~2600 rows and ~6400 runs a frame of ~2 dots each */
#define RRD_ROWS(DOT)                                                                                                  \
    for (r = r0; r < r1; r++, vf += dvf, d0 += tw) {                                                                   \
        const unsigned m4 = dd_mask[thr][r & 3];                                                                       \
        const uint8_t *const nd = dd_next[thr][r & 3];                                                                 \
        const int sp = st[r & 3];                                                                                      \
        const uint8_t *s0;                                                                                             \
        int v;                                                                                                         \
        uint32_t kk, k1;                                                                                               \
        if (!m4) continue;                                                                                             \
        v = (vf >> 16) - 8192;                                                                                         \
        if (v < iv0) v = iv0;                                                                                          \
        if (v > iv1) v = iv1;                                                                                          \
        v -= ty;                                                                                                       \
        s0 = pix + v * w + colbase;                                                                                    \
        (void)s0;                                                                                                      \
        k1 = srow[v + 1];                                                                                              \
        for (kk = first_run_after(srow[v], k1, sa); kk < k1; kk++) {                                                   \
            int t = runs[2 * kk], te;                                                                                  \
            if (t >= sb) break;                                                                                        \
            te = t + runs[2 * kk + 1];                                                                                 \
            if (t < sa) t = sa;                                                                                        \
            if (te > sb) te = sb;                                                                                      \
            t -= colbase;                                                                                              \
            te -= colbase;                                                                                             \
            if (!((m4 >> (t & 3)) & 1)) t += nd[t & 3];                                                                \
            if (sp == 2) for (; t < te; t += 2) DOT;                                                                   \
            else if (sp) for (; t < te; t += sp) DOT;                                                                  \
            else for (; t < te; t += nd[t & 3]) DOT;                                                                   \
        }                                                                                                              \
    }
static void __attribute__((noinline)) rows_runs_dith(const uint8_t *pix, int w, int ty, int r0, int r1,
                                                     int32_t vf, int32_t dvf, int iv0, int iv1, int sa, int sb,
                                                     int colbase, int thr, const uint8_t *lut, int mc) {
    const uint32_t *srow = g_srow;
    const uint16_t *runs = g_runs;
    uint8_t *d0 = T.pix + r0 * T.w;
    int r, tw = T.w, st[4];
    if (__builtin_expect(!dd_ok, 0)) dd_init();
    for (r = 0; r < 4; r++) {
        const unsigned m = dd_mask[thr][r];
        st[r] = m == 15 ? 1 : m == 5 || m == 10 ? 2 : m == 1 || m == 2 || m == 4 || m == 8 ? 4 : 0;
    }
    if (mc >= 0) RRD_ROWS(d0[t] = (uint8_t)mc)
    else if (lut) RRD_ROWS(d0[t] = lut[s0[t]])
    else RRD_ROWS(d0[t] = s0[t])
}
int g_blit_gid = -1;               /* image id of the pixels being blitted, set by callers (or -1) */

/* A repeated, unscaled sprite with short opaque runs (the rainbow afterimages). Sort its nonzero
 * pixels into the 16 cells of the Bayer pattern, storing (destination offset, palette index) pairs.
 * Translation permutes the cells, so a threshold of t needs only t lists. The tint can change on
 * every draw. Reuse build_spans' scratch space, never allocating or retaining the source image. */
static int __attribute__((noinline)) rows_dots(const uint8_t *pix, int w, int h, int r0, int colbase, int thr,
                                               const uint8_t *lut) {
    static int candidate = -1, seen, pitch;
    static uint16_t *ends[16];
    const int gid = g_blit_gid;
    const Gfx *g;
    int stride, i;
    uint8_t *dst;
    if ((unsigned)gid >= (unsigned)gfx_static || T.pix != g_screen.pix) return 0;
    g = &G.gfx[gid];
    if (g->pix != pix || g->w != w || g->h != h || !g_srow || g->srow != g_srow || g_srow[h] < 128 ||
        (unsigned)(h - 1) * T.w + w > 65536u) return 0;
    stride = ((w + 3) >> 2) * ((h + 3) >> 2);
    if ((unsigned)stride > span_tmpcap / 16) return 0;
    if (dot_gid != gid || pitch != T.w) {
        int y;
        if (candidate != gid) { candidate = gid; seen = 0; }
        if (++seen < 5) return 0;
        seen = 0;
        pitch = T.w;
        for (i = 0; i < 16; i++) ends[i] = span_tmp + 2 * stride * i;
        for (y = 0; y < h; y++) {
            const uint8_t *row = pix + y * w;
            uint16_t **rowend = ends + (y & 3) * 4;
            int x;
            for (x = 0; x < w; x++) if (row[x]) {
                uint16_t *p = rowend[x & 3];
                p[0] = (uint16_t)(y * pitch + x);
                p[1] = row[x];
                rowend[x & 3] = p + 2;
            }
        }
        dot_gid = gid;
    }
    dst = T.pix + r0 * T.w - colbase;
    for (i = 0; i < thr; i++) {
        const int phase = dd_order[i];
        const int cell = (((phase >> 2) - r0) & 3) * 4 + ((phase + colbase) & 3);
        const uint16_t *p = span_tmp + 2 * stride * cell, *end = ends[cell];
        #pragma GCC unroll 4
        for (; p < end; p += 2) dst[p[0]] = lut[p[1]];
    }
    return 1;
}

/* (round 15) rows_runs_dith when no run is clipped (sa <= 0 and sb >= w: every blit of Asriel's afterimages, 23 a frame,
 * ~6400 runs of ~1.4 dots): the same dots and values with less work a run - the runs taken whole, in the source's
 * columns (x: the target's x - colbase, the row pointers moved by colbase), each from its first dot by arithmetic where
 * its row's dots are 2 or 4 columns apart (x + ((f - x) & (step - 1)), f a dot's column mod the step; else the tables,
 * turned by colbase), the colour table at a fixed address; rows without dots stepped over (thr 1: three in 4, thr 2 .. 4:
 * one in 2), none at all (thr 0) not walked */
static uint8_t rru_lt[256];
#define RRU_RUNS(STEP, FIRST, DOT)                                                                                     \
    for (; q < qe; q += 2) {                                                                                           \
        int x = q[0];                                                                                                  \
        const int xe = x + q[1];                                                                                       \
        x += FIRST;                                                                                                    \
        for (; x < xe; x += STEP) DOT;                                                                                 \
    }
#define RRU_ROWS(DOT)                                                                                                  \
    for (; r < r1; r += rs, vf = (int32_t)((uint32_t)vf + dvs), d0 += dws) {                                           \
        const int p = r & 3, sp = st[p], f = fs[p];                                                                    \
        const uint16_t *q, *qe;                                                                                        \
        const uint8_t *s0;                                                                                             \
        int v;                                                                                                         \
        if (!sp) continue;                                                                                             \
        v = (vf >> 16) - 8192;                                                                                         \
        if (v < iv0) v = iv0;                                                                                          \
        if (v > iv1) v = iv1;                                                                                          \
        v -= ty;                                                                                                       \
        s0 = pix + v * w;                                                                                              \
        (void)s0;                                                                                                      \
        q = runs + 2 * srow[v];                                                                                        \
        qe = runs + 2 * srow[v + 1];                                                                                   \
        if (sp == 2) RRU_RUNS(2, (x ^ f) & 1, DOT)                                                                     \
        else if (sp == 4) RRU_RUNS(4, (f - x) & 3, DOT)                                                                \
        else if (sp == 1) RRU_RUNS(1, 0, DOT)                                                                          \
        else {                                                                                                         \
            const uint8_t *const ad = adj[p], *const nx = nxt[p];                                                      \
            RRU_RUNS(nx[x & 3], ad[x & 3], DOT)                                                                        \
        }                                                                                                              \
    }
static void __attribute__((noinline)) rows_runs_dith_u(const uint8_t *pix, int w, int ty, int r0, int r1,
                                                       int32_t vf, int32_t dvf, int iv0, int iv1, int colbase, int thr,
                                                       const uint8_t *lut, int mc) {
    const uint32_t *const srow = g_srow;
    const uint16_t *const runs = g_runs;
    uint8_t *d0;
    uint8_t adj[4][4], nxt[4][4];
    int r, p, c, rs, a = -1, n = 0, odd = 0, st[4], fs[4];
    uint32_t dvs;
    long dws;
    if (__builtin_expect(!dd_ok, 0)) dd_init();
    if (!thr) return;
    if (lut && dvf == 65536 && (vf >> 16) - 8192 == ty && iv0 <= ty && iv1 >= ty + (r1 - r0) - 1 &&
        rows_dots(pix, w, r1 - r0, r0, colbase, thr, lut)) return;
    for (p = 0; p < 4; p++) {
        const unsigned m = dd_mask[thr][p];
        /* (st: 0 no dots, 1, 2 or 4 their step, 3 another pattern) */
        st[p] = m == 0 ? 0 : m == 15 ? 1 : m == 5 || m == 10 ? 2 : m == 1 || m == 2 || m == 4 || m == 8 ? 4 : 3;
        fs[p] = ((m & 1 ? 0 : m & 2 ? 1 : m & 4 ? 2 : 3) + colbase) & 3;
        for (c = 0; c < 4; c++) {
            const int t = (c - colbase) & 3;             /* the target column of source column c, mod 4 */
            nxt[p][c] = dd_next[thr][p][t];
            adj[p][c] = (uint8_t)((m >> t) & 1 ? 0 : dd_next[thr][p][t]);
        }
        if (m) {
            if (a < 0) a = p;
            else if ((p - a) & 1) odd = 1;
            n++;
        }
    }
    if (!n) return;
    rs = n == 1 ? 4 : !odd ? 2 : 1;                      /* the rows with dots: a mod 4, a mod 2, or any */
    r = r0 + ((a - r0) & (rs - 1));
    if (r >= r1) return;
    vf = (int32_t)((uint32_t)vf + (uint32_t)(r - r0) * (uint32_t)dvf);
    dvs = (uint32_t)dvf * (uint32_t)rs;
    dws = (long)T.w * rs;
    d0 = T.pix + (long)r * T.w - colbase;
    if (mc >= 0) RRU_ROWS(d0[x] = (uint8_t)mc)
    else if (lut) {
        memcpy(rru_lt, lut, 256);
        RRU_ROWS(d0[x] = rru_lt[s0[x]])
    } else RRU_ROWS(d0[x] = s0[x])
}
/* the same when every row steps exactly one source row (unscaled, no clamped edge row): each row's
 * runs start where the previous row's ended, and the source pointer just advances */
static void __attribute__((noinline)) rows_runs_unit(const uint8_t *src, int w, const uint32_t *srow, int nrows,
                                                     int sa, int sb, uint8_t *drow, int tw) {
    const uint16_t *runs = g_runs;
    uint32_t k0 = srow[0];
    int r;
    for (r = 0; r < nrows; r++, src += w, drow += tw) {
        uint32_t k1 = srow[r + 1], kk = first_run_after(k0, k1, sa);
        for (; kk < k1; kk++) {
            int x0 = runs[2 * kk], x1;
            if (x0 >= sb) break;
            x1 = x0 + runs[2 * kk + 1];
            if (x0 < sa) x0 = sa;
            if (x1 > sb) x1 = sb;
            if (x1 > x0) copy_run(drow + x0, src + x0, x1 - x0);
        }
        k0 = k1;
    }
}
/* the same with a fixed colour (MODE_MASK: unscaled text, the dialogue's letters) */
static void __attribute__((noinline)) rows_runs_unit_fill(int w, const uint32_t *srow, int nrows, int sa, int sb,
                                                          uint8_t *drow, int tw, uint8_t ci) {
    const uint16_t *runs = g_runs;
    uint32_t k0 = srow[0];
    int r;
    (void)w;
    for (r = 0; r < nrows; r++, drow += tw) {
        uint32_t k1 = srow[r + 1], kk = first_run_after(k0, k1, sa);
        for (; kk < k1; kk++) {
            int x0 = runs[2 * kk], x1;
            if (x0 >= sb) break;
            x1 = x0 + runs[2 * kk + 1];
            if (x0 < sa) x0 = sa;
            if (x1 > sb) x1 = sb;
            if (x1 > x0) memset(drow + x0, ci, x1 - x0);
        }
        k0 = k1;
    }
}
static void __attribute__((noinline)) rows_opaque(const uint8_t *pix, int w, int ty, int r0, int r1,
                                                  int32_t vf, int32_t dvf, int iv0, int iv1, int scol, int c0, int n) {
    uint8_t *dst = T.pix + r0 * T.w + c0;
    int r, tw = T.w;
    for (r = r0; r < r1; r++, vf += dvf, dst += tw) {
        int v = (vf >> 16) - 8192;
        if (v < iv0) v = iv0;
        if (v > iv1) v = iv1;
        copy_run(dst, pix + (v - ty) * w + scol, n);
    }
}

/* ---- half-size blits.  On the 486/386 profile 640x480 rooms (battles, menus) are drawn into a
 * 320x240 screen, so every image is scaled by exactly 0.5.  The general scaled loop then samples
 * every second source column and row - which ones depends only on the parity of the first sampled
 * pixel.  For each parity pair the decimated image and its opaque runs are built once, and the blit
 * becomes an unscaled run copy.  Used only where the general loop would sample with no clamping at
 * the edges, so the pixels written are the same. */
unsigned long g_st_halfbuilds, g_st_halfbytes;
/* ---- the soul at half size.  The battle soul (spr_heart and its colours, 16x16) drawn at half size by the
 * sampling above takes every second pixel: depending on where the heart stands (which parity is sampled) its
 * notch, its two bumps or its tip come out lopsided, and the shape changes as it moves (user report 2026-12-03:
 * "kinda deformed").  These sprites' half copies are made instead from 2x2 blocks of the sprite (a pixel is ink
 * where at least two of its four are, in the colour most of them have), the same 8x8 heart whatever the parity.
 * Only the picture changes (the hit tests use the game's masks). */
static uint8_t *soul_gid;          /* [gid]: 1 = a frame of a soul sprite (made at the first half-size blit) */
static const char *const soul_names[] = {
    "spr_heart", "spr_confuseheart", "spr_heartyellow", "spr_heartpurple", "spr_heartpurple_center", "spr_heartgreen",
    "spr_heartblue", "spr_heartaqua", "spr_heartorange", "spr_torheart", "spr_heartbreak", "spr_torheartbreak",
    "spr_heartblue_r", "spr_heartblue_l", "spr_heartblue_u", "spr_heart_battle_pl", "spr_yellowheart_pl",
    "spr_heartyellow_center", "spr_heartyellow_flip", "spr_heartred_center", "spr_allsoul", "spr_ourheart",
    "spr_torheart_again", "spr_torheartbreak_again", "spr_another_heart_placeholder", "spr_mettheart",
    "spr_mettheart_centered", NULL };
int g_soul_half = 1;               /* -nosoulhalf (test): the souls sampled as every other image */
static int soul_is(int gid) {
    if (!g_soul_half || gid < 0 || gid >= gfx_static) return 0;
    if (!soul_gid) {
        int i, k, f;
        soul_gid = (uint8_t *)xcalloc((size_t)gfx_static, 1);
        for (i = 0; i < G.nspr; i++) {
            const Sprite *sp = &G.spr[i];
            if (!sp->name || !sp->frames) continue;
            /* (the size first: the names of the ~1100 sprites were each compared with the 27 souls' at the first battle
             * frame, ~1.7 M instructions of a 386's battle start) */
            if ((sp->w & 1) || (sp->h & 1) || sp->w > 32 || sp->h > 32) continue;
            for (k = 0; soul_names[k] && strcmp(soul_names[k], sp->name->s); k++) ;
            if (!soul_names[k]) continue;
            for (f = 0; f < sp->nframes; f++)
                if (sp->frames[f] >= 0 && sp->frames[f] < gfx_static) soul_gid[sp->frames[f]] = 1;
        }
    }
    return soul_gid[gid];
}
/* half copy column i of parity px shows sprite block ((2i + px + tx) >> 1), the gfx's columns 2 * that - tx and + 1 */
static void soul_half_fill(const Gfx *g, uint8_t *d, int w2, int h2, int px, int py) {
    int i, j, a, b, n, k;
    for (j = 0; j < h2; j++)
        for (i = 0; i < w2; i++) {
            int bx = ((2 * i + px + g->tx) >> 1) * 2 - g->tx, by = ((2 * j + py + g->ty) >> 1) * 2 - g->ty;
            uint8_t v[4];
            n = 0;
            for (b = 0; b < 2; b++)
                for (a = 0; a < 2; a++) {
                    int x = bx + a, y = by + b;
                    uint8_t c = (x >= 0 && y >= 0 && x < g->w && y < g->h) ? g->pix[(size_t)y * g->w + x] : 0;
                    if (c) v[n++] = c;
                }
            if (n < 2) { d[(size_t)j * w2 + i] = 0; continue; }
            /* the colour most of the inked pixels have (the first of them among equals) */
            {
                int best = 0, bc = 0;
                for (a = 0; a < n; a++) {
                    int c = 0;
                    for (k = 0; k < n; k++) c += v[k] == v[a];
                    if (c > bc) { bc = c; best = a; }
                }
                d[(size_t)j * w2 + i] = v[best];
            }
        }
}
static Half *half_get(int gid, int px, int py) {
    Gfx *g;
    Half *hv;
    int soul = soul_is(gid);
    /* a copy costs a quarter of the image: with a small graphics cache (8 MB PCs) it would push out images that are
     * needed, so there the copies are made only while they all stay within an eighth of the cache.  (On the 386 / 486
     * qualities every battle sprite is drawn at half size, and without a copy each one went through the per-pixel loop:
     * 12-25% of a 386DX-40's battle frame at 8 MB.  A battle's buttons, target bar and soul are a few dozen KB.) */
    if (gid < 0 || gid >= gfx_static) return NULL;
    g = &G.gfx[gid];
    if (!g->pix) return NULL;
    if (gfx_budget < 3u * 1024 * 1024 && !soul && !(halves && halves[gid] && halves[gid][py * 2 + px].pix)) {
        size_t est = (size_t)((g->w + 1) / 2) * ((g->h + 1) / 2);
        if (half_mem + est + est / 2 > gfx_budget / 8) return NULL;
    }
    if (!halves) halves = (Half **)xcalloc((size_t)gfx_static, sizeof(Half *));
    if (!halves[gid]) halves[gid] = (Half *)xcalloc(4, sizeof(Half));
    hv = &halves[gid][py * 2 + px];
    if (!hv->pix) {
        int w2 = (g->w - px + 1) / 2, h2 = (g->h - py + 1) / 2, i, j;
        Gfx tmp;
        size_t sz;
        if (w2 <= 0 || h2 <= 0) return NULL;
        sz = (size_t)w2 * h2;
        gfx_evict(sz);
        hv->pix = (uint8_t *)xmalloc(sz);
        if (soul && !(g->flags & 2)) soul_half_fill(g, hv->pix, w2, h2, px, py);
        else for (j = 0; j < h2; j++) {
            const uint8_t *s = g->pix + (size_t)(2 * j + py) * g->w + px;
            uint8_t *d = hv->pix + (size_t)j * w2;
            for (i = 0; i < w2; i++) d[i] = s[2 * i];
        }
        hv->w = w2;
        hv->h = h2;
        memset(&tmp, 0, sizeof tmp);
        tmp.pix = hv->pix;
        tmp.w = (uint16_t)w2;
        tmp.h = (uint16_t)h2;
        tmp.flags = g->flags & 2;            /* an opaque image stays opaque: no runs needed */
        hv->bytes = sz + build_spans(&tmp);
        hv->srow = tmp.srow;
        hv->runs = tmp.runs;
        if (hv->srow && w2 <= 16 && (hv->nm = (uint8_t *)malloc(sz)) != NULL) {
            size_t q;
            for (q = 0; q < sz; q++) hv->nm[q] = hv->pix[q] ? 0 : 0xFF;
            hv->bytes += sz;
        }
        gfx_mem += hv->bytes;
        half_mem += hv->bytes;
        g_st_halfbuilds++;
        g_st_halfbytes += hv->bytes;
    }
    return hv;
}
/* draw nrows x n pixels of half image hv from (i0, j0) to dst (stride ds) */
static void __attribute__((noinline)) blit_half(const Half *hv, int i0, int j0, int n, int nrows, uint8_t *dst, int ds,
                                                int mode, const uint8_t *lut, uint8_t fixed) {
    int r, ia = i0, ib = i0 + n;
    for (r = 0; r < nrows; r++, dst += ds) {
        int j = j0 + r;
        const uint8_t *src = hv->pix + (size_t)j * hv->w;
        uint8_t *drow = dst - i0;
        uint32_t kk, k1;
        if (hv->srow && n <= 16) {
            /* narrow: testing each pixel beats searching the runs (with the mask: four pixels a step, the same bytes) */
            const uint8_t *s = src + i0;
            int q = 0;
            if (mode == MODE_DIRECT && hv->nm) {
                const uint8_t *m = hv->nm + (size_t)j * hv->w + i0;
                for (; q + 4 <= n; q += 4) {
                    u32u *d4 = (u32u *)(dst + q);
                    *d4 = (*d4 & *(const u32u *)(m + q)) | *(const u32u *)(s + q);
                }
                for (; q < n; q++) if (s[q]) dst[q] = s[q];
            }
            else if (mode == MODE_DIRECT) { for (q = 0; q < n; q++) if (s[q]) dst[q] = s[q]; }
            else if (mode == MODE_LUT) { for (q = 0; q < n; q++) if (s[q]) dst[q] = lut[s[q]]; }
            else { for (q = 0; q < n; q++) if (s[q]) dst[q] = fixed; }
            continue;
        }
        if (!hv->srow) {
            /* opaque */
            if (mode == MODE_DIRECT) copy_run(dst, src + i0, n);
            else if (mode == MODE_LUT) { int q; for (q = 0; q < n; q++) dst[q] = lut[src[i0 + q]]; }
            else fill_run(dst, fixed, n);
            continue;
        }
        g_srow = hv->srow;
        g_runs = hv->runs;
        k1 = hv->srow[j + 1];
        for (kk = first_run_after(hv->srow[j], k1, ia); kk < k1; kk++) {
            int x0 = hv->runs[2 * kk], x1;
            if (x0 >= ib) break;
            x1 = x0 + hv->runs[2 * kk + 1];
            if (x0 < ia) x0 = ia;
            if (x1 > ib) x1 = ib;
            if (x1 <= x0) continue;
            if (mode == MODE_DIRECT) copy_run(drow + x0, src + x0, x1 - x0);
            else if (mode == MODE_LUT) { int q; for (q = x0; q < x1; q++) drow[q] = lut[src[q]]; }
            else fill_run(drow + x0, fixed, x1 - x0);
        }
    }
}

/* A squashed 320x200 battle (win200.c's map known before drawing, g_w200_glyph 2) shows about six of every seven frame
 * rows: an 8-row soul lost one or two of its rows, a different one wherever it stood.  Its rows are put on the rows
 * the screen shows instead (as text glyphs are): of the blit's frame rows [r0n, r1n), the k shown ones get k of its
 * rows, the rows most like their neighbour left out first (the heart's four full rows; never its first or last), in
 * order.  Rows not shown are not drawn.  [r0, r1): the rows to draw now (dr.c's restricted drawing); the choice is
 * made on the whole blit, so a part draws what the whole does there.  jn: the half copy's row at r0n. */
static void __attribute__((noinline)) soul_rows_moved(const Half *hv, int i0, int jn, int n, int r0n, int r1n, int r0,
                                                      int r1, int c0, int mode, const uint8_t *lut, uint8_t fixed) {
    int nr = r1n - r0n, k = 0, r, j, keep[32], nk, src[32];
    if (nr <= 0 || nr > 32 || jn < 0 || jn + nr > hv->h) {
        blit_half(hv, i0, jn + (r0 - r0n), n, r1 - r0, T.pix + r0 * T.w + c0, T.w, mode, lut, fixed);
        return;
    }
    for (r = r0n; r < r1n; r++) {
        int o = g_w200_inv[r];
        if (o < 200 && g_w200_map[o] == r) k++;
    }
    for (j = 0; j < nr; j++) keep[j] = 1;
    nk = nr;
    while (nk > k && nk > 1) {
        /* leave out the row most like a neighbour (fewest differing pixels), the middle one among equals */
        int best = -1, bd = 1 << 30, bm = 1 << 30;
        for (j = 1; j < nr - 1; j++) {
            int a, b, d1 = 0, d2 = 0, q, m;
            const uint8_t *row;
            if (!keep[j]) continue;
            for (a = j - 1; a >= 0 && !keep[a]; a--) ;
            for (b = j + 1; b < nr && !keep[b]; b++) ;
            row = hv->pix + (size_t)(jn + j) * hv->w;      /* (whole rows: a part of the blit chooses as the whole) */
            for (q = 0; q < hv->w; q++) {
                if (a >= 0) d1 += row[q] != hv->pix[(size_t)(jn + a) * hv->w + q];
                if (b < nr) d2 += row[q] != hv->pix[(size_t)(jn + b) * hv->w + q];
            }
            if (a < 0) d1 = 1 << 20;
            if (b >= nr) d2 = 1 << 20;
            if (d2 < d1) d1 = d2;
            m = 2 * j - (nr - 1);
            if (m < 0) m = -m;
            if (d1 < bd || (d1 == bd && m < bm)) { bd = d1; bm = m; best = j; }
        }
        if (best < 0) break;
        keep[best] = 0;
        nk--;
    }
    for (j = 0, nk = 0; j < nr; j++) if (keep[j]) src[nk++] = jn + j;
    for (r = r0n, j = 0; r < r1n && j < nk; r++) {
        int o = g_w200_inv[r];
        if (!(o < 200 && g_w200_map[o] == r)) continue;
        if (r >= r0 && r < r1) blit_half(hv, i0, src[j], n, 1, T.pix + r * T.w + c0, T.w, mode, lut, fixed);
        j++;
    }
}

/* The sprite chain (draw_sprite_ext -> draw_sprite_general -> draw_solid -> blit_image) hands its 12 doubles
 * down by address.  By value, the 387 program stored, passed and reloaded every one of them at each call level
 * (the x87 registers do not survive a call): fld/fstp at 25 + 45 clocks, a quarter of Waterfall's draw on a
 * 386 with a 387.  Same values, same arithmetic. */
typedef struct {
    double rl, rt, rw, rh, x, y, ox, oy, xs, ys, rot, alpha;
    uint32_t col;
    int mask_mode;
    int iw, irl, irt, irw, irh, iox, ioy;   /* iw: rl..oy are these whole numbers (sprites, glyphs: from ints) */
} BlitArgs;
/* Exact integer geometry of an axis-aligned blit in the common case: source rectangle,
 * position, origin and view offset multiples of 1/4096, scales and view scales powers of two
 * between 1/4 and 4.  It computes the same integers the double code in blit_image_q does:
 * with such values every one of its operations is exact (fixed.h), so doing them on fixed-point
 * integers gives identical results.  0 = not this case, use the double code. */
typedef struct {
    int empty;                  /* source rectangle empty */
    int iu0, iu1, iv0, iv1;     /* source columns / rows used */
    int c0, c1, r0, r1;         /* destination box, before clipping */
    int ax1, off;               /* ax == 1, and then ifloor(0.5 - bx) */
    int half;                   /* ax == ay == 0.5 */
    int axpos;                  /* ax > 0 */
    int kx, ky, nx, ny;         /* ax = (-1)^nx 2^kx, ay = (-1)^ny 2^ky */
    int64_t bx, by;
    int prec;                   /* 1: geo_frac_b's - bx32, by32 in 2^-32 (bx, by unused) */
    int64_t bx32, by32;
    int ex, ey;                 /* (prec) x, y multiples of 2^-12: bx32, by32 exact and the double code's samples too */
#if UT_FIXED_PATHS
    /* prec 2 (geo_scl_b, scales that are not powers of two): bx, by in 2^-40, 2^116 / the mantissas of |ax| and |ay|
     * halved (63 bits) with the samples' shifts, and the two steps */
    int64_t s40[2];
    uint64_t sr[2];
    int ssh[2];
    int32_t sst[2];
#endif
} Geo;
/* the view transform in exact form, converted again only when its bits change */
static uint64_t gt_bits[4] = {1, 1, 1, 1};
static int gt_ok, gt_kx, gt_ky;
static int64_t gt_xo, gt_yo;
static inline int gt_fixed(void) {
    uint64_t a = dbits(g_xs), b = dbits(g_ys), c = dbits(g_xo), d = dbits(g_yo);
    if (a != gt_bits[0] || b != gt_bits[1] || c != gt_bits[2] || d != gt_bits[3]) {
        int nx, ny;
        gt_bits[0] = a; gt_bits[1] = b; gt_bits[2] = c; gt_bits[3] = d;
        gt_ok = dpow2(g_xs, &gt_kx, &nx) && dpow2(g_ys, &gt_ky, &ny) && !nx && !ny && dfix(g_xo, &gt_xo) &&
                dfix(g_yo, &gt_yo);
    }
    return gt_ok;
}
static inline __attribute__((always_inline)) int geo_fixed_i(Geo *q, int tx, int ty, int w, int h, double rl, double rt,
        double rw, double rh, double x, double y, double ox, double oy, double xs, double ys) {
    int64_t frl, frt, frw, frh, fx, fy, fox, foy, gxo, gyo, u0, v0, u1, v1, X0, X1, Y0, Y1, t;
    int kxs, kys, nxs, nys, kgx, kgy;
    if (!gt_fixed() || !dpow2(xs, &kxs, &nxs) || !dpow2(ys, &kys, &nys)) return 0;
    kgx = gt_kx; kgy = gt_ky; gxo = gt_xo; gyo = gt_yo;
    /* the position first: it is the value that fails (moving things at arbitrary fractions: the dust) */
    if (!dfix(x, &fx) || !dfix(y, &fy) || !dfix(rl, &frl) || !dfix(rt, &frt) || !dfix(rw, &frw) || !dfix(rh, &frh) ||
        !dfix(ox, &fox) || !dfix(oy, &foy))
        return 0;
    /* u0 = rl > tx ? rl : tx; u1 = (rl + rw) < (tx + w) ? (rl + rw) : (tx + w) */
    u0 = frl > ((int64_t)tx << 24) ? frl : ((int64_t)tx << 24);
    v0 = frt > ((int64_t)ty << 24) ? frt : ((int64_t)ty << 24);
    u1 = frl + frw < ((int64_t)(tx + w) << 24) ? frl + frw : ((int64_t)(tx + w) << 24);
    v1 = frt + frh < ((int64_t)(ty + h) << 24) ? frt + frh : ((int64_t)(ty + h) << 24);
    q->empty = u1 <= u0 || v1 <= v0;
    if (q->empty) return 1;
    q->kx = kxs + kgx;
    q->nx = nxs;
    q->ky = kys + kgy;
    q->ny = nys;
    /* bx = (x - ox * xs) * g_xs + g_xo */
    t = fx_scale(fox, kxs);
    q->bx = fx_scale(fx - (nxs ? -t : t), kgx) + gxo;
    t = fx_scale(foy, kys);
    q->by = fx_scale(fy - (nys ? -t : t), kgy) + gyo;
    /* X0 = ax * u0 + bx ... */
    t = fx_scale(u0, q->kx); X0 = (q->nx ? -t : t) + q->bx;
    t = fx_scale(u1, q->kx); X1 = (q->nx ? -t : t) + q->bx;
    t = fx_scale(v0, q->ky); Y0 = (q->ny ? -t : t) + q->by;
    t = fx_scale(v1, q->ky); Y1 = (q->ny ? -t : t) + q->by;
    if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
    q->c0 = fx_ceil(X0 - FX_HALF);
    q->c1 = fx_ceil(X1 - FX_HALF);
    q->r0 = fx_ceil(Y0 - FX_HALF);
    q->r1 = fx_ceil(Y1 - FX_HALF);
    q->iu0 = fx_floor(u0);
    q->iu1 = fx_ceil(u1) - 1;
    q->iv0 = fx_floor(v0);
    q->iv1 = fx_ceil(v1) - 1;
    q->ax1 = !q->nx && q->kx == 0;
    q->off = q->ax1 ? fx_floor(FX_HALF - q->bx) : 0;
    q->half = !q->nx && !q->ny && q->kx == -1 && q->ky == -1;
    q->axpos = !q->nx;
    return 1;
}
/* the same from a blit's parameter block, its doubles read in place (no 387 load / store of a dozen of them, as passing
 * them by value cost the 387 program: ~800 clocks for each dust particle) */
static int geo_fixed_b(Geo *q, int tx, int ty, int w, int h, const BlitArgs *restrict b) {
    return geo_fixed_i(q, tx, ty, w, h, b->rl, b->rt, b->rw, b->rh, b->x, b->y, b->ox, b->oy, b->xs, b->ys);
}
/* *p a whole number with |v| < 2^21, or +-0 (which every operation below treats as 0): *out = v */
static inline __attribute__((always_inline)) int dwhole21(const double *p, int *out) {
    uint64_t b = dbits(*p);
    uint32_t hi = (uint32_t)(b >> 32), m;
    int e = (int)((hi >> 20) & 0x7FF) - 1023, iv;
    if ((uint32_t)b) return 0;
    if (e < 0) {
        if (hi << 1) return 0;
        *out = 0;
        return 1;
    }
    if (e > 20) return 0;
    m = (hi & 0xFFFFFu) | 0x100000u;
    if (m & ((1u << (20 - e)) - 1)) return 0;
    iv = (int)(m >> (20 - e));
    *out = (hi >> 31) ? -iv : iv;
    return 1;
}
/* The 387 program uses geo_whole only where its integer code is the cheaper set-up: main.c measures fmul against
 * add at startup (a 386 with a 387 or a 486: ~9 to 1, DOSBox ~1 to 1, as it charges a cycle an instruction).  Both
 * give the same integers.  The no-FPU program always uses it.  -geoint / -nogeoint force it. */
int g_geo_int;
/* the view transform is scale 1 with a whole-number offset below 2^21 (geo_whole), from the bits, again only when
 * the transform changed */
static unsigned gt_wseen;
static int gt_wok, gt_wxo, gt_wyo;
static inline int gt_whole(void) {
    if (gt_wseen != gt_gen) {
        gt_wseen = gt_gen;
        gt_wok = dbits(g_xs) == 0x3FF0000000000000ull && dbits(g_ys) == 0x3FF0000000000000ull &&
                 dwhole21(&g_xo, &gt_wxo) && dwhole21(&g_yo, &gt_wyo);
    }
    return gt_wok;
}
/* geo_fixed's commonest case in 32-bit arithmetic, from the blit's parameter block (no double is passed or
 * loaded): a sprite's or glyph's rectangle and origin (whole numbers, b->iw), the position whole numbers below 2^21,
 * the scales +-1, the view scale 1 and its offset a whole number.  blit_image_q's double operations are all exact
 * then; X0 = ax * u0 + bx is a whole number, so iceil(X0 - 0.5) = X0, ifloor(0.5 - bx) = -bx, iceil(u1) - 1 =
 * u1 - 1: the integers below are the ones the double code and geo_fixed compute.  Used in both programs (the 387
 * one skips its double set-up with it).  GEOM_CHECK builds compare it with the double code.  The callers test
 * b->iw and gt_whole() first (a 640x480 room at half scale declines there, for a few instructions). */
static int geo_whole(Geo *q, int tx, int ty, int w, int h, const BlitArgs *restrict b) {
    uint32_t sx[2], sy[2];
    int x, y, u0, v0, u1, v1, bx, by, X0, X1, Y0, Y1, t, nx, ny;
    memcpy(sx, &b->xs, 8);
    memcpy(sy, &b->ys, 8);
    if (sx[0] || sy[0] || (sx[1] & 0x7FFFFFFFu) != 0x3FF00000u || (sy[1] & 0x7FFFFFFFu) != 0x3FF00000u) return 0;
    /* a position with a fraction (moving things, dust) counts as floor(x + 0.5) when the fraction is not within 2^-20
     * of one half: with scales +-1 and whole numbers elsewhere, the double code's few roundings (each below 2^-31
     * here) cannot carry X0 - 0.5, 0.5 - bx, (c + 0.5 - bx) / ax ... across a whole number, so every integer it takes
     * from them is the one of that whole position (dbl_round_guard_any) */
    if (!(dwhole21(&b->x, &x) || dbl_round_guard_any(&b->x, &x)) || !(dwhole21(&b->y, &y) || dbl_round_guard_any(&b->y, &y)))
        return 0;
    nx = (int)(sx[1] >> 31);
    ny = (int)(sy[1] >> 31);
    u0 = b->irl > tx ? b->irl : tx;
    v0 = b->irt > ty ? b->irt : ty;
    u1 = b->irl + b->irw < tx + w ? b->irl + b->irw : tx + w;
    v1 = b->irt + b->irh < ty + h ? b->irt + b->irh : ty + h;
    q->empty = u1 <= u0 || v1 <= v0;
    if (q->empty) return 1;
    q->kx = 0; q->nx = nx; q->ky = 0; q->ny = ny;
    bx = x - (nx ? -b->iox : b->iox) + gt_wxo;          /* (x - ox * xs) * g_xs + g_xo */
    by = y - (ny ? -b->ioy : b->ioy) + gt_wyo;
    q->bx = (int64_t)bx * FX_ONE;
    q->by = (int64_t)by * FX_ONE;
    X0 = (nx ? -u0 : u0) + bx; X1 = (nx ? -u1 : u1) + bx;
    Y0 = (ny ? -v0 : v0) + by; Y1 = (ny ? -v1 : v1) + by;
    if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
    q->c0 = X0; q->c1 = X1; q->r0 = Y0; q->r1 = Y1;
    q->iu0 = u0; q->iu1 = u1 - 1; q->iv0 = v0; q->iv1 = v1 - 1;
    q->ax1 = !nx;
    q->off = q->ax1 ? -bx : 0;
    q->half = 0;
    q->axpos = !nx;
    return 1;
}
/* (int32_t)(((c + 0.5 - b) / a + 8192.0) * 65536.0) and (int32_t)(65536.0 / a), a = (-1)^n 2^k:
 * the value before truncation is an integer here, so truncation is exact as well */
static inline int32_t geo_f(int64_t b, int k, int n, int c) {
    int64_t v = fx_scale(((int64_t)c << 24) + FX_HALF - b, -k);
    if (n) v = -v;
    v += 8192ll << 24;
    return v >= 0 ? (int32_t)(v >> 8) : (int32_t)(v / 256);   /* truncation, as the (int32_t) cast */
}
static inline int32_t geo_step(int k, int n) { int32_t s = (int32_t)(1L << (16 - k)); return n ? -s : s; }
/* 1 if an unrotated blit with power-of-two scales certainly lands outside the target, decided
 * from the integer parts of its values alone (a 128 pixel margin covers what the fractions can
 * add).  Such a blit draws nothing either way; this spares the double arithmetic for, e.g.,
 * Snowdin's water ripples at random fractional positions far off screen. */
static int far_outside(int tx, int ty, int w, int h, double rl, double rt, double rw, double rh,
                       double x, double y, double ox, double oy, double xs, double ys) {
    int kxs, kys, nxs, nys, kgx, kgy, ngx, ngy, irl, irt, irw, irh, ix, iy, iox, ioy, igx, igy;
    int64_t a, b, lo, hi, u0, u1, v0, v1;
    if (!dpow2(xs, &kxs, &nxs) || !dpow2(ys, &kys, &nys) || !dpow2(g_xs, &kgx, &ngx) || !dpow2(g_ys, &kgy, &ngy))
        return 0;
    if (ngx || ngy) return 0;
    if (!dfloor_i(rl, &irl) || !dfloor_i(rt, &irt) || !dfloor_i(rw, &irw) || !dfloor_i(rh, &irh) || !dfloor_i(x, &ix) ||
        !dfloor_i(y, &iy) || !dfloor_i(ox, &iox) || !dfloor_i(oy, &ioy) || !dfloor_i(g_xo, &igx) || !dfloor_i(g_yo, &igy))
        return 0;
    /* everything times 16 (scales go down to 1/4 * 1/4) */
    u0 = irl > tx ? irl : tx;            u1 = irl + irw + 1 < tx + w ? irl + irw + 1 : tx + w;
    v0 = irt > ty ? irt : ty;            v1 = irt + irh + 1 < ty + h ? irt + irh + 1 : ty + h;
    a = (int64_t)16 << (kxs + 2) >> 2;   /* |xs| * 16 */
    b = ((int64_t)ix * 16 - (nxs ? -1 : 1) * (int64_t)iox * a) * ((int64_t)1 << (kgx + 2)) / 4 + (int64_t)igx * 16;
    a = a * ((int64_t)1 << (kgx + 2)) / 4;   /* |ax| * 16 */
    lo = (nxs ? -a : a) * u0 + b;
    hi = (nxs ? -a : a) * u1 + b;
    if (lo > hi) { int64_t t = lo; lo = hi; hi = t; }
    if (hi < -128 * 16 || lo > (int64_t)(T.w + 128) * 16) return 1;
    a = (int64_t)16 << (kys + 2) >> 2;
    b = ((int64_t)iy * 16 - (nys ? -1 : 1) * (int64_t)ioy * a) * ((int64_t)1 << (kgy + 2)) / 4 + (int64_t)igy * 16;
    a = a * ((int64_t)1 << (kgy + 2)) / 4;
    lo = (nys ? -a : a) * v0 + b;
    hi = (nys ? -a : a) * v1 + b;
    if (lo > hi) { int64_t t = lo; lo = hi; hi = t; }
    return hi < -128 * 16 || lo > (int64_t)(T.h + 128) * 16;
}

/*
 * Core image blit.  Source image: pix (w x h), its pixel (i,j) lives at image coords (tx+i, ty+j).
 * Image region [rl,rt]-[rl+rw,rt+rh] is drawn; image coord (u,v) maps to room coords
 *   P = (x,y) + Rot(rot) * ((u-ox)*xs, (v-oy)*ys).
 */
static __attribute__((noinline)) void blit_image_q(const uint8_t *pix, int w, int h, int tx, int ty, const BlitArgs *restrict ba);
/* spec 082 (revised): an axis-aligned blit's sampling captured instead of drawn - blit_image_q fills it and returns where
 * g_blit_cap is set: the box on the target (cut to it, not to dr.c's clip), the source column of a target column
 * (contig: colbase + c; else ((uf0 + (c - c0) duf) >> 16) - 8192 within [iu0, iu1]) and the source row of a target row
 * alike (vf0, dvf), all as the blit computes them, and the mode, tint table and alpha */
typedef struct {
    int ok;
    const uint8_t *pix;
    int w, tx, ty, c0, c1, r0, r1, contig, colbase, iu0, iu1, iv0, iv1, mode, a256, dith;
    int32_t uf0, duf, vf0, dvf;
    const uint8_t *lut;
} BlitCap;
static BlitCap *g_blit_cap;
void blit_image(const uint8_t *pix, int w, int h, int tx, int ty,
                double rl, double rt, double rw, double rh,
                double x, double y, double ox, double oy, double xs, double ys, double rot,
                uint32_t col, double alpha, int mask_mode) {
    BlitArgs ba;
    ba.rl = rl; ba.rt = rt; ba.rw = rw; ba.rh = rh; ba.x = x; ba.y = y; ba.ox = ox; ba.oy = oy;
    ba.xs = xs; ba.ys = ys; ba.rot = rot; ba.alpha = alpha; ba.col = col; ba.mask_mode = mask_mode;
    /* a whole-number rectangle and origin (tiles and backgrounds nearly always) as integers too, so that geo_whole
     * can take the blit (it was geo_fixed's 64-bit work: Hotland's ~150 tile blits a frame, 12% of a 386's frame) -
     * the same numbers, read from the bits; only where geo_whole is used (not in the 387 program where the 387 is
     * fast: DOSBox, Pentiums) */
    ba.iw = (UT_FIXED_PATHS || g_geo_int) &&
            dwhole21(&ba.rl, &ba.irl) && dwhole21(&ba.rt, &ba.irt) && dwhole21(&ba.rw, &ba.irw) && dwhole21(&ba.rh, &ba.irh) &&
            dwhole21(&ba.ox, &ba.iox) && dwhole21(&ba.oy, &ba.ioy);
    PROF_PUSH(P_BLIT);
    blit_image_q(pix, w, h, tx, ty, &ba);
    PROF_POP();
}
#if UT_FIXED_PATHS
/* [*ka, *kb) narrowed to the k with lo <= a[k] + off < hi, for a monotonic a[] (that set is an
 * interval: its ends by bisection) */
static void fx_range(const int64_t *a, int64_t off, int64_t lo, int64_t hi, int *ka, int *kb) {
    int i, j, n0 = *ka, n1 = *kb;
    if (n0 >= n1) return;
    if (a[n1 - 1] >= a[n0]) {
        for (i = n0, j = n1; i < j;) { int m = (i + j) >> 1; if (a[m] + off >= lo) j = m; else i = m + 1; }
        n0 = i;
        for (i = n0, j = n1; i < j;) { int m = (i + j) >> 1; if (a[m] + off >= hi) j = m; else i = m + 1; }
        n1 = i;
    } else {
        for (i = n0, j = n1; i < j;) { int m = (i + j) >> 1; if (a[m] + off < hi) j = m; else i = m + 1; }
        n0 = i;
        for (i = n0, j = n1; i < j;) { int m = (i + j) >> 1; if (a[m] + off < lo) j = m; else i = m + 1; }
        n1 = i;
    }
    *ka = n0;
    *kb = n1;
}
#else
/* one row of a rotated blit over [ca, cb), all of it inside the source rectangle (see the row
 * walk): UPU / UPV - u / v do not decrease from column to column (else they do not increase).
 * fu <= u < nu = fu + 1 with fu = floor(u) is kept: only a crossing needs a new floor. */
#define ROT_ROW(UPU, UPV) do {                                                                     \
    for (c = ca; c < cb; c++) {                                                                    \
        uint8_t p_;                                                                                \
        u = rcol_a[c - c0] + bu + ox;                                                              \
        v = rcol_c[c - c0] + bv + oy;                                                              \
        if ((UPU) ? u >= nu : u < fu) { ju = ifloor(u); fu = ju; nu = fu + 1; ju -= tx; }          \
        if ((UPV) ? v >= nv : v < fv) { jv = ifloor(v); fv = jv; nv = fv + 1; jv -= ty; srow = pix + jv * w; } \
        p_ = srow[ju];                                                                             \
        if (p_) {                                                                                  \
            if (opq) dst[c] = map[p_];                                                             \
            else dst[c] = blend_idx(mode == MODE_ALPHA ? (lut ? lut[p_] : p_) : fixed, dst[c], a256); \
        }                                                                                          \
    }                                                                                              \
} while (0)
#endif

/* ---- rotated blits by an integer walk (both programs) ------------------------------------------------
 * The double code in blit_image_q maps each target pixel centre back:
 *   u = (i00 * dx + i01 * dy) + ox, v = (i10 * dx + i11 * dy) + oy, dx = c + 0.5 - cxo, dy = r + 0.5 - cyo,
 * and draws source pixel (floor(u), floor(v)) when u0 <= u < u1 and v0 <= v < v1.  Its per-row and
 * per-column terms and bounds were most of a small rotated sprite's cost (no co-processor: ~230 library
 * calls for a 15x15 butterfly; x87: divisions and trims per row).  Here u and v are walked in 32.32 fixed
 * point, one addition per pixel, from the pixel (c0, r0), with steps i.. * 2^32 rounded.  Against the exact
 * value U = i00 (c + 0.5 - cxo) + i01 (r + 0.5 - cyo) + ox of the same doubles the walk is off by under 4
 * units of 2^-32 at the start plus half a unit per step (at most 2048 + 2048 steps); the double evaluation
 * is off by under 3 units (all terms below 2^21: five roundings).  So where the walk's fraction is more than
 * 2^14 units (2^-18) from a whole number, floor(u) is its integer part, and with whole-number source bounds
 * u0 <= u < u1 is u0 <= floor(u) < u1: the same decision.  Pixels nearer a whole number are evaluated with
 * the doubles exactly as in blit_image_q (about one in 2^17).
 * The matrix and its inverse come from a memo of the transform (the same operations on the same values).
 * The no-FPU program makes the box of target pixels from the corners in integers, widened by 2^-16: pixel
 * centres outside the double code's box lie 0.5 px outside the sprite's parallelogram, so they map outside
 * the source rectangle and are rejected as before. */
typedef struct {
    uint64_t k[5];                /* bits of rot, xs, ys, g_xs, g_ys */
    int used, ok, fx;             /* ok: |det| not below 1e-12; fx: the fixed-point entries hold */
    int dbl;                      /* m.. and i.. made (else only the fixed-point entries: rot_xf_int) */
    double m00, m01, m10, m11, i00, i01, i10, i11;
    int64_t d00, d01, d10, d11;   /* i.. * 2^32 rounded: the walk's steps */
    int32_t e00, e01, e10, e11;   /* i.. * 2^24 rounded: the 8.24 walk's steps */
#if UT_FIXED_PATHS
    int64_t f00, f01, f10, f11;   /* i.. * 2^56 */
    int64_t g00, g01, g10, g11;   /* m.. * 2^56 */
    int bk_ok, bk[4];             /* the sprite rectangle (u0, u1, v0, v1) and origin of the corner offsets */
    int64_t bk_ox, bk_oy, bmn[2], bmx[2];   /* least and greatest corner offsets from (cxo, cyo), 32.32 */
#endif
} RotXf;
#ifdef UT_COMPACT
#define NROTXF 32
#else
#define NROTXF 128                /* 64 sets of 2 (a swarm of 67 butterflies keeps its angles for 15 frames) */
#endif
extern Instance *g_draw_inst;     /* draw.c: the instance whose Draw event (or default draw) runs */
static RotXf rotxf[NROTXF];
unsigned long g_st_rotxf_miss;    /* (statistics) transforms computed */
int g_no_rotdda;                  /* test switch -norotdda: every rotated blit by the double code */
int g_no_rotjump;                 /* test switch -norotjump: big turned sprites walked pixel by pixel (no rot_walk24j) */
int g_no_rotaxis;                 /* test switch -norotaxis: quarter and half turns walked pixel by pixel too */
unsigned long g_st_rotslow;       /* pixels the walk left to the doubles */
/* v * 2^n rounded to nearest, for |v| < 2^(62 - n); 0 for larger values, inf and nan */
static int dfixn(double v, int n, int64_t *out) {
    uint64_t b = dbits(v), m;
    int e = (int)((b >> 52) & 0x7FF), sh;
    if (!e) { *out = 0; return 1; }                 /* zero or subnormal: far below a unit */
    if (e >= 1023 + 62 - n) return 0;
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);    /* v = m * 2^(e - 1075) */
    sh = e - 1075 + n;                              /* v * 2^n = m * 2^sh, sh <= 9 */
    if (sh >= 0) m <<= sh;
    else if (sh <= -60) m = 0;
    else m = (m + (1ull << (-sh - 1))) >> -sh;
    *out = (b >> 63) ? -(int64_t)m : (int64_t)m;
    return 1;
}
/* Fractional positions (6.31): x and y at any value - bullets moved by sines, the dust's drift - and the rest as
 * geo_fixed's (b->iw: whole rectangle and origin; scales and view scales powers of two from 1/16 to 16; the view's
 * offset fixed).  bx = (x - ox xs) g_xs + g_xo is kept in 2^-32 (x rounded to it: under 2^-33 off after the view's
 * scale, the other terms exact); the double code's own value is within 2^-38 of the exact one (a few roundings,
 * |values| < 2^14).  A result is taken where the 2^-32 value lies farther from the integer the double code rounds or
 * truncates at than both errors together: 2^-20 for the box (else this returns 0: the double code), 16 units of 2^-32
 * of a source pixel for a 16.16 sample (geo_f32; else the double code's own expression, geo_fq).  GEOM_CHECK builds
 * compare both with the doubles. */
#define GF_MB (1ll << 12)
#define GF_MS 16
static int geo_cnear(int64_t v, int *out) {        /* ceil(v / 2^32), 0 when v is near a whole number */
    uint32_t f = (uint32_t)(uint64_t)v;
    if (f < GF_MB || f > 0xFFFFFFFFu - GF_MB) return 0;
    *out = (int)((v >> 32) + 1);
    return 1;
}
/* the same where v is exact (round 12: the axis's x or y a multiple of 2^-12 - see geo_f32x - makes the double code's
 * box exact too: ay v0 + by below 2^23 in multiples of 2^-14; whole y at a view scale of 1/2 put its rows' edges on
 * whole numbers, and every such blit went to the double set-up) */
static inline int geo_cex(int64_t v, int exact, int *out) {
    if (exact) { *out = (int)((v + 0xFFFFFFFFll) >> 32); return 1; }
    return geo_cnear(v, out);
}
static inline int64_t gf_scale(int64_t v, int k) { return k >= 0 ? (int64_t)((uint64_t)v << k) : v >> -k; }
static int geo_frac_b(Geo *q, int tx, int ty, int w, int h, const BlitArgs *restrict b) {
    int64_t X, Y, t, X0, X1, Y0, Y1;
    int kxs, kys, nxs, nys, u0, u1, v0, v1;
    if (!gt_fixed() || !dpow2(b->xs, &kxs, &nxs) || !dpow2(b->ys, &kys, &nys)) return 0;
    if (kxs < -4 || kxs > 4 || kys < -4 || kys > 4 || gt_kx < -4 || gt_kx > 4 || gt_ky < -4 || gt_ky > 4) return 0;
    if (!dfixn(b->x, 32, &X) || !dfixn(b->y, 32, &Y)) return 0;
    if (X <= -(1ll << 50) || X >= (1ll << 50) || Y <= -(1ll << 50) || Y >= (1ll << 50)) return 0;     /* |x| < 2^18 */
    if (b->iox <= -(1 << 16) || b->iox >= (1 << 16) || b->ioy <= -(1 << 16) || b->ioy >= (1 << 16) ||
        b->irl <= -(1 << 16) || b->irl >= (1 << 16) || b->irt <= -(1 << 16) || b->irt >= (1 << 16) ||
        b->irw < 0 || b->irw >= (1 << 16) || b->irh < 0 || b->irh >= (1 << 16))
        return 0;
    if (gt_xo <= -(1ll << 42) || gt_xo >= (1ll << 42) || gt_yo <= -(1ll << 42) || gt_yo >= (1ll << 42)) return 0;
    u0 = b->irl > tx ? b->irl : tx;
    v0 = b->irt > ty ? b->irt : ty;
    u1 = b->irl + b->irw < tx + w ? b->irl + b->irw : tx + w;
    v1 = b->irt + b->irh < ty + h ? b->irt + b->irh : ty + h;
    q->prec = 1;
    q->bx = q->by = 0;
    q->empty = u1 <= u0 || v1 <= v0;
    if (q->empty) return 1;
    q->kx = kxs + gt_kx; q->nx = nxs;
    q->ky = kys + gt_ky; q->ny = nys;
    /* bx = (x - ox xs) g_xs + g_xo, by alike */
    t = gf_scale((int64_t)b->iox * (1ll << 32), kxs);
    q->bx32 = gf_scale(X - (nxs ? -t : t), gt_kx) + (int64_t)((uint64_t)gt_xo << 8);
    t = gf_scale((int64_t)b->ioy * (1ll << 32), kys);
    q->by32 = gf_scale(Y - (nys ? -t : t), gt_ky) + (int64_t)((uint64_t)gt_yo << 8);
    {   /* (x a multiple of 2^-12 makes X one of 2^20: dfix asked only then - Memoryhead's rows, 0.5 ms without a 387) */
        int64_t t2;
        q->ex = !((uint32_t)X & 0xFFFFFu) && dfix(b->x, &t2);
        q->ey = !((uint32_t)Y & 0xFFFFFu) && dfix(b->y, &t2);
    }
    /* the box: X0 = ax u0 + bx ..., c0 = ceil(X0 - 1/2) ... */
    t = gf_scale((int64_t)u0 * (1ll << 32), q->kx); X0 = (q->nx ? -t : t) + q->bx32;
    t = gf_scale((int64_t)u1 * (1ll << 32), q->kx); X1 = (q->nx ? -t : t) + q->bx32;
    t = gf_scale((int64_t)v0 * (1ll << 32), q->ky); Y0 = (q->ny ? -t : t) + q->by32;
    t = gf_scale((int64_t)v1 * (1ll << 32), q->ky); Y1 = (q->ny ? -t : t) + q->by32;
    if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
    if (!geo_cex(X0 - (1ll << 31), q->ex, &q->c0) || !geo_cex(X1 - (1ll << 31), q->ex, &q->c1) ||
        !geo_cex(Y0 - (1ll << 31), q->ey, &q->r0) || !geo_cex(Y1 - (1ll << 31), q->ey, &q->r1))
        return 0;
    q->iu0 = u0; q->iu1 = u1 - 1; q->iv0 = v0; q->iv1 = v1 - 1;
    q->ax1 = !q->nx && q->kx == 0;
    q->off = 0;
    if (q->ax1) {
        /* off = floor(0.5 - bx) */
        int cc;
        if (q->ex) q->off = (int)(((1ll << 31) - q->bx32) >> 32);
        else {
            if (!geo_cnear((1ll << 31) - q->bx32, &cc)) return 0;
            q->off = cc - 1;                             /* (not near a whole number: floor = ceil - 1) */
        }
    }
    q->half = !q->nx && !q->ny && q->kx == -1 && q->ky == -1;
    q->axpos = !q->nx;
    return 1;
}
/* geo_frac_b's geometry where the part's height is not a whole number (Memoryhead's slices: draw_sprite_part rows of
 * height 1 + a sine - ~147 a frame, each the double set-up without a 387): the rectangle's other values whole (below
 * 2^16), rh below 2^16 in size.  v1 = fl(rt + rh) is taken in 2^-32 (rh rounded to it: under 2^-33 off, the double
 * sum's own rounding under 2^-37) and every decision made from it - v1 against ty + h and v0, iceil(v1), and r1 =
 * ceil(Y1 - 1/2) with Y1 = ay v1 + by (ay a power of two) - only where the value lies 2^-20 or more from where the
 * decision turns; else 0 (the double code).  The rest as geo_frac_b. */
static int geo_frac_h(Geo *q, int tx, int ty, int w, int h, const BlitArgs *restrict b) {
    int64_t X, Y, t, X0, X1, Y0, Y1, RH, V1, lim;
    int kxs, kys, nxs, nys, u0, u1, v0, irl, irt, irw, iox, ioy, cv;
    if (!gt_fixed() || !dpow2(b->xs, &kxs, &nxs) || !dpow2(b->ys, &kys, &nys)) return 0;
    if (kxs < -4 || kxs > 4 || kys < -4 || kys > 4 || gt_kx < -4 || gt_kx > 4 || gt_ky < -4 || gt_ky > 4) return 0;
    if (!dwhole21(&b->rl, &irl) || !dwhole21(&b->rt, &irt) || !dwhole21(&b->rw, &irw) || !dwhole21(&b->ox, &iox) ||
        !dwhole21(&b->oy, &ioy) || !dfixn(b->rh, 32, &RH))
        return 0;
    if (!dfixn(b->x, 32, &X) || !dfixn(b->y, 32, &Y)) return 0;
    if (X <= -(1ll << 50) || X >= (1ll << 50) || Y <= -(1ll << 50) || Y >= (1ll << 50)) return 0;     /* |x| < 2^18 */
    if (iox <= -(1 << 16) || iox >= (1 << 16) || ioy <= -(1 << 16) || ioy >= (1 << 16) || irl <= -(1 << 16) ||
        irl >= (1 << 16) || irt <= -(1 << 16) || irt >= (1 << 16) || irw < 0 || irw >= (1 << 16) ||
        RH <= -(1ll << 48) || RH >= (1ll << 48))
        return 0;
    if (gt_xo <= -(1ll << 42) || gt_xo >= (1ll << 42) || gt_yo <= -(1ll << 42) || gt_yo >= (1ll << 42)) return 0;
    u0 = irl > tx ? irl : tx;
    v0 = irt > ty ? irt : ty;
    u1 = irl + irw < tx + w ? irl + irw : tx + w;
    /* v1 = rt + rh, or ty + h where that is less */
    V1 = ((int64_t)irt << 32) + RH;
    lim = (int64_t)(ty + h) << 32;
    if (V1 > lim + GF_MB) V1 = lim;
    else if (V1 >= lim - GF_MB) return 0;
    q->prec = 1;
    q->bx = q->by = 0;
    if (u1 <= u0) { q->empty = 1; return 1; }
    if (V1 < ((int64_t)v0 << 32) - GF_MB) { q->empty = 1; return 1; }
    if (V1 <= ((int64_t)v0 << 32) + GF_MB) return 0;
    q->empty = 0;
    q->kx = kxs + gt_kx; q->nx = nxs;
    q->ky = kys + gt_ky; q->ny = nys;
    t = gf_scale((int64_t)iox << 32, kxs);
    q->bx32 = gf_scale(X - (nxs ? -t : t), gt_kx) + (int64_t)((uint64_t)gt_xo << 8);
    t = gf_scale((int64_t)ioy << 32, kys);
    q->by32 = gf_scale(Y - (nys ? -t : t), gt_ky) + (int64_t)((uint64_t)gt_yo << 8);
    {   /* (x a multiple of 2^-12 makes X one of 2^20: dfix asked only then - Memoryhead's rows, 0.5 ms without a 387) */
        int64_t t2;
        q->ex = !((uint32_t)X & 0xFFFFFu) && dfix(b->x, &t2);
        q->ey = !((uint32_t)Y & 0xFFFFFu) && dfix(b->y, &t2);
    }
    t = gf_scale((int64_t)u0 << 32, q->kx); X0 = (q->nx ? -t : t) + q->bx32;
    t = gf_scale((int64_t)u1 << 32, q->kx); X1 = (q->nx ? -t : t) + q->bx32;
    t = gf_scale((int64_t)v0 << 32, q->ky); Y0 = (q->ny ? -t : t) + q->by32;
    t = gf_scale(V1, q->ky); Y1 = (q->ny ? -t : t) + q->by32;
    if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
    /* (Y1 from v1, which rh makes inexact: with its margin) */
    if (!geo_cex(X0 - (1ll << 31), q->ex, &q->c0) || !geo_cex(X1 - (1ll << 31), q->ex, &q->c1) ||
        !geo_cex(Y0 - (1ll << 31), q->ey && !q->ny, &q->r0) || !geo_cnear(Y1 - (1ll << 31), &q->r1))
        return 0;
    /* iv1 = iceil(v1) - 1: v1 whole (the clamp) or not near a whole number */
    if (!(V1 & 0xFFFFFFFFll)) cv = (int)(V1 >> 32);
    else if (!geo_cnear(V1, &cv)) return 0;
    q->iu0 = u0; q->iu1 = u1 - 1; q->iv0 = v0; q->iv1 = cv - 1;
    q->ax1 = !q->nx && q->kx == 0;
    q->off = 0;
    if (q->ax1) {
        int cc;
        if (q->ex) q->off = (int)(((1ll << 31) - q->bx32) >> 32);
        else {
            if (!geo_cnear((1ll << 31) - q->bx32, &cc)) return 0;
            q->off = cc - 1;
        }
    }
    q->half = !q->nx && !q->ny && q->kx == -1 && q->ky == -1;
    q->axpos = !q->nx;
    return 1;
}
#if UT_FIXED_PATHS
/* Scales that are not powers of two (round 14): geo_frac_b's geometry for any scale with 2^-4 <= |xs|, |ys| < 2^4, view
 * scales 1/2 to 2 - Asgore's embers, ~90 a frame, each at its own size: the double set-up was ~40 double operations a
 * blit, ~29 ms of that window without a 387.  The double code's values against the exact ones, each operation off by
 * at most 2^-53 of its result (|x|, |y| < 2^12, |ox|, |oy| < 2^10, |rl|, |rt|, rw, rh, |tx|, |ty|, w, h < 2^12, the
 * view's offset below 2^12): bx = (x - ox xs) g_xs + g_xo within 2^-36 of (x - ox xs) g_xs + g_xo, which is kept in
 * 2^-40 (x and ox xs rounded to it, a halving floored: within 2^-38.4); X0 = ax u0 + bx within 2^-33.5 (|X0| < 2^18.2),
 * ax u0 here from ax in 2^-40 (within 2^-28): each ceil(X0 - 1/2) taken only 2^-20 or more from a whole number.  A
 * sample's quotient (c + 1/2 - bx) / ax: the double code's within (2^-34.1) / |ax| + 2^-39.5 of the exact one at
 * |c| < 2^18.3, |ax| >= 2^-5 - under 2^-13.1 of its 16.16 unit, ~7.5 units of 2^-16 of it; the exact one is formed
 * from 1 / |ax| in 64 bits (its mantissa's reciprocal, two 32-bit divisions) within 1.1 such units: a sample is taken
 * 16 units or more from a truncation (GF_MS, as geo_f32x), else the double code's expression gives it.  The steps
 * (int32_t)((1.0 / ax) * 65536.0): the double code's within 2^-32 of 65536 / |ax|, the exact one within 2 units of
 * 2^-16; near a whole number the blit takes the double set-up.  ax == 1 (the contiguous walk) and ax == ay == 1/2 (the
 * half-size one) take it too.  GEOM_CHECK builds compare it all with the doubles. */
static int64_t mul_shr(int64_t a, int64_t b, int sh);
#define GS_MB (1ll << 20)                          /* the box's margin in 2^-40: 2^-20 */
/* n / d and the remainder for a 64-bit n whose high word is below d (pmath.c's div64_32) */
static inline uint32_t gs_div64_32(uint64_t n, uint32_t d, uint32_t *rem) {
#if defined(__i386__) && defined(__GNUC__)
    uint32_t q, r;
    __asm__("divl %4" : "=a"(q), "=d"(r) : "0"((uint32_t)n), "1"((uint32_t)(n >> 32)), "rm"(d) : "cc");
    *rem = r;
    return q;
#else
    *rem = (uint32_t)(n % d);
    return (uint32_t)(n / d);
#endif
}
/* floor((2^127 - 1) / d) for 2^63 <= d < 2^64: pmath.c's div128 with that numerator (its two 32-bit digit steps) */
static uint64_t gs_rcp(uint64_t d) {
    const uint32_t d1 = (uint32_t)(d >> 32), d0 = (uint32_t)d, n1 = 0xFFFFFFFFu, n0 = 0xFFFFFFFFu;
    uint64_t nh = 0x7FFFFFFFFFFFFFFFull, q1, q0, r;
    uint32_t r32;
    q1 = gs_div64_32(nh, d1, &r32);                  /* (the high word 2^31 - 1 is below d1) */
    r = r32;
    while ((q1 >> 32) || q1 * d0 > ((r << 32) | n1)) {
        q1--;
        r += d1;
        if (r >> 32) break;
    }
    nh = ((nh << 32) | n1) - q1 * d;
    if ((uint32_t)(nh >> 32) < d1) { q0 = gs_div64_32(nh, d1, &r32); r = r32; }
    else { q0 = nh / d1; r = nh % d1; }
    while ((q0 >> 32) || q0 * d0 > ((r << 32) | n0)) {
        q0--;
        r += d1;
        if (r >> 32) break;
    }
    return (q1 << 32) | q0;
}
/* ceil(v / 2^40); 0 when v lies within 2^-20 of a whole number */
static inline int gs_ceil(int64_t v, int *out) {
    const uint64_t f = (uint64_t)v & ((1ull << 40) - 1);
    if (f < (uint64_t)GS_MB || f > (1ull << 40) - (uint64_t)GS_MB) return 0;
    *out = (int)((v >> 40) + 1);
    return 1;
}
static int geo_scl_b(Geo *q, int tx, int ty, int w, int h, const BlitArgs *restrict b) {
    int i, lo[2], hi[2], cc[2][2];
    uint64_t sb[2];
    if (!gt_fixed() || gt_kx < -1 || gt_kx > 1 || gt_ky < -1 || gt_ky > 1 || gt_xo <= -(1ll << 36) || gt_xo >= (1ll << 36) ||
        gt_yo <= -(1ll << 36) || gt_yo >= (1ll << 36))
        return 0;
    sb[0] = dbits(b->xs);
    sb[1] = dbits(b->ys);
    for (i = 0; i < 2; i++) {
        const unsigned e = (unsigned)(sb[i] >> 52) & 0x7FF;
        if (e < 1019 || e > 1026) return 0;           /* 2^-4 <= |scale| < 2^4 */
    }
    /* ax == 1 and ax == ay == 1/2: the double set-up (their walks take other values from it) */
    if (sb[0] == ((uint64_t)(1023 - gt_kx) << 52) ||
        (sb[0] == ((uint64_t)(1022 - gt_kx) << 52) && sb[1] == ((uint64_t)(1022 - gt_ky) << 52)))
        return 0;
    if (b->iox <= -(1 << 10) || b->iox >= (1 << 10) || b->ioy <= -(1 << 10) || b->ioy >= (1 << 10) || b->irl <= -(1 << 12) ||
        b->irl >= (1 << 12) || b->irt <= -(1 << 12) || b->irt >= (1 << 12) || b->irw < 0 || b->irw >= (1 << 12) || b->irh < 0 ||
        b->irh >= (1 << 12) || tx <= -(1 << 12) || tx >= (1 << 12) || ty <= -(1 << 12) || ty >= (1 << 12) || w < 0 ||
        w >= (1 << 12) || h < 0 || h >= (1 << 12))
        return 0;
    lo[0] = b->irl > tx ? b->irl : tx;
    lo[1] = b->irt > ty ? b->irt : ty;
    hi[0] = b->irl + b->irw < tx + w ? b->irl + b->irw : tx + w;
    hi[1] = b->irt + b->irh < ty + h ? b->irt + b->irh : ty + h;
    q->empty = hi[0] <= lo[0] || hi[1] <= lo[1];
    if (q->empty) { q->prec = 2; return 1; }
    for (i = 0; i < 2; i++) {
        const uint64_t m = (sb[i] & 0xFFFFFFFFFFFFFull) | (1ull << 52);
        const int e = (int)((sb[i] >> 52) & 0x7FF), neg = (int)(sb[i] >> 63), kg = i ? gt_ky : gt_kx;
        const int o = i ? b->ioy : b->iox, sp = 1035 - e;        /* ox xs in 2^-40: |ox| m >> sp, sp 9 .. 16 */
        const int sa = 1035 - e - kg, ea = e + kg - 1075;      /* |ax| in 2^-40: m >> sa (8 .. 17); |ax| = m 2^ea */
        int64_t X, P, B, A, X0, X1, t;
        uint64_t r, dv;
        if (!dfixn(i ? b->y : b->x, 40, &X) || X <= -(1ll << 52) || X >= (1ll << 52)) return 0;       /* |x| < 2^12 */
        r = (uint64_t)(o < 0 ? -o : o) * m;
        P = (int64_t)((r + (1ull << (sp - 1))) >> sp);
        if ((o < 0) != neg) P = -P;
        B = X - P;
        B = kg > 0 ? B * 2 : kg < 0 ? B >> 1 : B;                /* (the halving floored) */
        B += (int64_t)((uint64_t)(i ? gt_yo : gt_xo) << 16);
        A = (int64_t)((m + (1ull << (sa - 1))) >> sa);
        t = A * lo[i]; X0 = (neg ? -t : t) + B;
        t = A * hi[i]; X1 = (neg ? -t : t) + B;
        if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
        if (!gs_ceil(X0 - (1ll << 39), &cc[i][0]) || !gs_ceil(X1 - (1ll << 39), &cc[i][1])) return 0;
        /* 1 / |ax| = R 2^(-116 - ea), R = (2^127 - 1) / (m 2^11) */
        r = gs_rcp(m << 11);
        dv = r >> (84 + ea);                                     /* 65536 / |ax| in 2^-16 */
        if (((uint32_t)dv & 0xFFFFu) < GF_MS || ((uint32_t)dv & 0xFFFFu) > 0x10000u - GF_MS) return 0;
        q->sst[i] = neg ? -(int32_t)(dv >> 16) : (int32_t)(dv >> 16);
        q->s40[i] = B;
        q->sr[i] = r >> 1;
        q->ssh[i] = 123 + ea;
        if (i) q->ny = neg; else q->nx = neg;
    }
    q->prec = 2;
    q->kx = q->ky = 0;
    q->bx = q->by = 0;
    q->c0 = cc[0][0]; q->c1 = cc[0][1]; q->r0 = cc[1][0]; q->r1 = cc[1][1];
    q->iu0 = lo[0]; q->iu1 = hi[0] - 1; q->iv0 = lo[1]; q->iv1 = hi[1] - 1;
    q->ax1 = 0;
    q->off = 0;
    q->half = 0;
    q->axpos = !q->nx;
    return 1;
}
#else
static inline int geo_scl_b(Geo *q, int tx, int ty, int w, int h, const BlitArgs *restrict b) {
    (void)q; (void)tx; (void)ty; (void)w; (void)h; (void)b;
    return 0;
}
#endif
/* (int32_t)(((c + 0.5 - b) / a + 8192.0) * 65536.0) from b in 2^-32, a = (-1)^n 2^k; *ok 0 near a truncation, unless
 * exact.  (Round 12: exact - the axis's x or y a multiple of 2^-12 (dfix): then every value of the double code's
 * expression is too, scaled by powers of two from 2^-8 to 2^8 - x - ox xs below 2^21, bb below 2^26 in multiples of
 * 2^-16, c + 0.5 - bb below 2^27, the quotient below 2^35 in multiples of 2^-24 at worst, none of them more than 44
 * significant bits - so each of its operations is exact and it truncates the exact value; b32 is that bb exactly (x in
 * 2^-32, shifts of at most 4 bits of multiples of 2^20, the view's offset in 2^-24), v here the exact value in 2^-32
 * (a multiple of 2^16 shifted by at most 8 bits): its truncation is the same.  Memoryhead's rows, whole y at a fraction
 * of x, sat exactly on a truncation every row: 53 double samples a frame, ~1000 instructions each without a 387.) */
static int32_t geo_f32x(int64_t b32, int k, int n, int c, int exact, int *ok) {
    int64_t v = ((int64_t)c << 32) + (1ll << 31) - b32;
    uint32_t lo;
    v = k >= 0 ? v >> k : (int64_t)((uint64_t)v << -k);
    if (n) v = -v;
    v += 8192ll << 32;
    lo = (uint32_t)v & 0xFFFFu;
    if (v < 0 || v >= (1ll << 47) || (!exact && (lo < GF_MS || lo > 0x10000u - GF_MS))) { *ok = 0; return 0; }
    *ok = 1;
    return (int32_t)(v >> 16);
}
unsigned long g_st_geo_near;      /* (statistics) samples of geo_frac_b's blits left to the doubles */
/* a 16.16 sample of column (axis 0) or row (1) c: geo_f's, or for geo_frac_b's geometry geo_f32's, near a truncation
 * the double code's expression itself */
static int32_t geo_fq(const Geo *q, int axis, int c, const BlitArgs *restrict b) {
    int ok;
    int32_t r;
    if (!q->prec) return axis ? geo_f(q->by, q->ky, q->ny, c) : geo_f(q->bx, q->kx, q->nx, c);
#if UT_FIXED_PATHS
    if (q->prec == 2) {
        /* geo_scl_b's: (c + 1/2 - bx) / ax in 2^-32 from the reciprocal, 8192 added */
        int64_t v = mul_shr(((int64_t)c << 40) + (1ll << 39) - q->s40[axis], (int64_t)q->sr[axis], q->ssh[axis]);
        uint32_t lo;
        if (axis ? q->ny : q->nx) v = -v;
        v += 8192ll << 32;
        lo = (uint32_t)v & 0xFFFFu;
        ok = v >= 0 && v < (1ll << 47) && lo >= GF_MS && lo <= 0x10000u - GF_MS;
        r = ok ? (int32_t)(v >> 16) : 0;
    } else
#endif
    r = axis ? geo_f32x(q->by32, q->ky, q->ny, c, q->ey, &ok) : geo_f32x(q->bx32, q->kx, q->nx, c, q->ex, &ok);
#ifdef UT_SELFCHECK
    if (ok) {
        const double a = axis ? b->ys * g_ys : b->xs * g_xs;
        const double bb = axis ? (b->y - b->oy * b->ys) * g_ys + g_yo : (b->x - b->ox * b->xs) * g_xs + g_xo;
        SELFCHECK(r == (int32_t)(((c + 0.5 - bb) / a + 8192.0) * 65536.0), "fractional geometry's sample");
    }
#endif
    if (ok) return r;
    g_st_geo_near++;
    if (!axis) {
        double a = b->xs * g_xs, bb = (b->x - b->ox * b->xs) * g_xs + g_xo;
        return (int32_t)(((c + 0.5 - bb) / a + 8192.0) * 65536.0);
    } else {
        double a = b->ys * g_ys, bb = (b->y - b->oy * b->ys) * g_ys + g_yo;
        return (int32_t)(((c + 0.5 - bb) / a + 8192.0) * 65536.0);
    }
}
/* a fast geometry's step of the 16.16 samples: (int32_t)((1.0 / ax) * 65536.0), (int32_t)(65536.0 / ay) */
static inline int32_t geo_dstep(const Geo *q, int axis) {
#if UT_FIXED_PATHS
    if (q->prec == 2) return q->sst[axis];
#endif
    return axis ? geo_step(q->ky, q->ny) : geo_step(q->kx, q->nx);
}
#if UT_FIXED_PATHS
/* (a * b) / 2^sh toward zero, 64 <= sh < 128, for |a|, |b| < 2^63 and a quotient below 2^63: the 128-bit
 * product of the magnitudes from four 32 x 32 -> 64 multiplications */
static int64_t mul_shr(int64_t a, int64_t b, int sh) {
    int neg = (a < 0) != (b < 0);
    uint64_t x = a < 0 ? (uint64_t)-a : (uint64_t)a, y = b < 0 ? (uint64_t)-b : (uint64_t)b;
    uint32_t xl = (uint32_t)x, xh = (uint32_t)(x >> 32), yl = (uint32_t)y, yh = (uint32_t)(y >> 32);
    uint64_t ll = (uint64_t)xl * yl, lh = (uint64_t)xl * yh, hl = (uint64_t)xh * yl, hh = (uint64_t)xh * yh;
    uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    uint64_t hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);      /* bits 64..127 of the product */
    int64_t r = (int64_t)(hi >> (sh - 64));
    return neg ? -r : r;
}
/* mul_shr(a, k << 50, 74) where k << 50 fits in 64 bits: (a k) / 2^24 toward zero, for |a k| < 2^87 - two 32 x 32 -> 64
 * multiplications (the product is hi 2^32 + its low word) */
static inline int64_t mul_k24(int64_t a, int32_t k) {
    const int neg = (a < 0) != (k < 0);
    const uint64_t x = a < 0 ? (uint64_t)-a : (uint64_t)a;
    const uint32_t y = k < 0 ? (uint32_t)-(int64_t)k : (uint32_t)k;
    const uint64_t lo = (uint64_t)(uint32_t)x * y, hi = (uint64_t)(uint32_t)(x >> 32) * y + (lo >> 32);
    const int64_t r = (int64_t)((hi << 8) | ((uint32_t)lo >> 24));
    return neg ? -r : r;
}
#endif
/* a transform's doubles: blit_image_q's arithmetic, operation for operation (the sine and cosine from bi_core.c's memo
 * and one shared reduction - the library's bits) */
static void rot_xf_dbl(RotXf *e, double rot, double xs, double ys, double gxs, double gys) {
    double rad = rot * M_PI / 180.0, ca, sa;
    void gm_sincos(double x, double *sn, double *cs);
    gm_sincos(rad, &sa, &ca);
    double m00 = ca * xs * gxs, m01 = sa * ys * gxs;
    double m10 = -sa * xs * gys, m11 = ca * ys * gys;
    double det = m00 * m11 - m01 * m10;
    e->m00 = m00; e->m01 = m01; e->m10 = m10; e->m11 = m11;
    e->ok = !(fabs(det) < 1e-12);
    e->dbl = 1;
    if (!e->ok) return;
    e->i00 = m11 / det; e->i01 = -m01 / det; e->i10 = -m10 / det; e->i11 = m00 / det;
}
#if UT_FIXED_PATHS
/* ---- the fixed-point entries without doubles (the no-FPU program: a turned sprite whose angle changes every frame -
 * Napstablook's tears, Asgore's spear - made its transform anew each time, ~2500 instructions of soft float).
 * The walk needs its steps and start within a small part of its margin of the double code's own values (above: the
 * start within a few units of 2^-32, the steps within half a unit and a little): entries within 2^-40 of the double
 * code's leave the walk's decisions as they were, and the pixels near a whole number are the double code's itself,
 * its doubles made only then (rot_px).  sin and cos of the angle in degrees: the angle to 2^-40 of a degree, reduced
 * modulo 360 exactly, Taylor series on [0, 45] degrees to x^15 / 15! and x^16 / 16! in 2^-62 - within 2^-46.8 of the
 * true values (tested against the C library over 4 million angles); the entries ca / (xs g_xs) etc. from the
 * reciprocals of the scales (one double division each, kept for the last few scales): within 2^-40.5 of the double
 * code's for scales from 1/16 to 16 and view scales from 1/4 to 4. */
/* (isc_sincos_deg and its products: fixed.h; its kept values here) */
IscKeep isc_keep[ISC_KN];
/* 1 / v by its bits, kept for the last few v (a swarm's tears share their scales) */
static double rot_rcp(double v) {
    static uint64_t kb[4];
    static double kr[4];
    static unsigned kn;
    const uint64_t b = dbits(v);
    unsigned i;
    for (i = 0; i < 4; i++) if (kb[i] == b && kb[i]) return kr[i];
    i = kn++ & 3;
    kb[i] = b;
    kr[i] = 1.0 / v;
    return kr[i];
}
static int rot_xf_int(RotXf *e, double rot, double xs, double ys) {
    int kx, ky, nx, ny;
    int64_t s62, c62, X1, X2, Y1, Y2, A1, A2, B1, B2;
    const uint32_t ex = (uint32_t)(dbits(xs) >> 52) & 0x7FF, ey = (uint32_t)(dbits(ys) >> 52) & 0x7FF;
    if (!dpow2(g_xs, &kx, &nx) || !dpow2(g_ys, &ky, &ny) || nx || ny) return 0;
    if (ex < 1023 - 4 || ex >= 1023 + 4 || ey < 1023 - 4 || ey >= 1023 + 4) return 0;    /* |xs|, |ys| in [1/16, 16) */
    if (!isc_sincos_whole(rot, &s62, &c62) && !isc_sincos_deg(rot, &s62, &c62)) return 0;
    {
        const double rx = rot_rcp(xs), ry = rot_rcp(ys);
        /* xs g_xs, xs g_ys, ys g_xs, ys g_ys and their reciprocals in 2^-56 (each below 64) */
        if (!dfixn(xs, 56 + kx, &X1) || !dfixn(xs, 56 + ky, &X2) || !dfixn(ys, 56 + kx, &Y1) || !dfixn(ys, 56 + ky, &Y2) ||
            !dfixn(rx, 56 - kx, &A1) || !dfixn(rx, 56 - ky, &A2) || !dfixn(ry, 56 - kx, &B1) || !dfixn(ry, 56 - ky, &B2))
            return 0;
    }
    /* m00 = ca xs g_xs, m01 = sa ys g_xs, m10 = -sa xs g_ys, m11 = ca ys g_ys; the inverse (its determinant is
     * xs ys g_xs g_ys): i00 = ca / (xs g_xs), i01 = -sa / (xs g_ys), i10 = sa / (ys g_xs), i11 = ca / (ys g_ys) */
    e->g00 = isc_smul62(c62, X1); e->g01 = isc_smul62(s62, Y1); e->g10 = -isc_smul62(s62, X2); e->g11 = isc_smul62(c62, Y2);
    e->f00 = isc_smul62(c62, A1); e->f01 = -isc_smul62(s62, A2); e->f10 = isc_smul62(s62, B1); e->f11 = isc_smul62(c62, B2);
    e->d00 = (e->f00 + (1 << 23)) >> 24; e->d01 = (e->f01 + (1 << 23)) >> 24;
    e->d10 = (e->f10 + (1 << 23)) >> 24; e->d11 = (e->f11 + (1 << 23)) >> 24;
    e->e00 = (int32_t)((e->d00 + 128) >> 8); e->e01 = (int32_t)((e->d01 + 128) >> 8);
    e->e10 = (int32_t)((e->d10 + 128) >> 8); e->e11 = (int32_t)((e->d11 + 128) >> 8);
    e->ok = 1;
    e->fx = 1;
    e->dbl = 0;
    e->bk_ok = 0;
    return 1;
}
#endif
/* the doubles of a transform made by rot_xf_int, from its key (the values it was made from) */
static void rot_xf_need_dbl(RotXf *e) {
    double r, xs, ys, gx, gy;
    if (e->dbl) return;
    memcpy(&r, &e->k[0], 8); memcpy(&xs, &e->k[1], 8); memcpy(&ys, &e->k[2], 8);
    memcpy(&gx, &e->k[3], 8); memcpy(&gy, &e->k[4], 8);
    rot_xf_dbl(e, r, xs, ys, gx, gy);
}
/* (round 13) The transforms by their numbers too: a second table of NROTXF2 entries (2 ways a set, by the five values'
 * bits; made at the first use), looked at where the instance's set misses, its entry copied whole into the instance's
 * way.  An entry is a function of the five values alone (rot_xf_int and rot_xf_dbl compute from them; the box's
 * corner offsets carry their own key), so the copy is the entry the instance would make.  Glyde's shots: ~60 turned
 * blits a frame by ~10 numbers - a group made on one frame shares the angles, scales and alphas of its age. */
#ifdef UT_COMPACT
#define NROTXF2 16
#else
#define NROTXF2 64
#endif
static RotXf *rotxf2;
static uint8_t rotxf2_lru[NROTXF2 / 2];
static void rot_xf_make(RotXf *e, double rot, double xs, double ys);
static RotXf *rot_xf(double rot, double xs, double ys) {
    uint64_t k0 = dbits(rot), k1 = dbits(xs), k2 = dbits(ys), k3 = dbits(g_xs), k4 = dbits(g_ys);
    uint32_t hh = ((uint32_t)k0 ^ (uint32_t)(k0 >> 32)) * 0x9E3779B1u ^ ((uint32_t)(k1 >> 32) ^ (uint32_t)(k2 >> 20)) * 0x85EBCA77u;
    static uint8_t lru[NROTXF / 2];          /* per set: the way used last */
    /* the set by the instance being drawn (a swarm's members are consecutive instances: no collisions),
     * else by the transform's bits */
    unsigned set = (g_draw_inst ? (unsigned)g_draw_inst->id : hh >> 20) & (NROTXF / 2 - 1), s2 = (hh >> 24) & (NROTXF2 / 2 - 1);
    RotXf *e = &rotxf[2 * set], *f;
    if (e->used && e->k[0] == k0 && e->k[1] == k1 && e->k[2] == k2 && e->k[3] == k3 && e->k[4] == k4) { lru[set] = 0; return e; }
    e++;
    if (e->used && e->k[0] == k0 && e->k[1] == k1 && e->k[2] == k2 && e->k[3] == k3 && e->k[4] == k4) { lru[set] = 1; return e; }
    lru[set] ^= 1;                           /* the other way is replaced */
    e = &rotxf[2 * set + lru[set]];
    if (!rotxf2) rotxf2 = (RotXf *)calloc(NROTXF2, sizeof *rotxf2);
    if (rotxf2) {
        f = &rotxf2[2 * s2];
        if (!(f->used && f->k[0] == k0 && f->k[1] == k1 && f->k[2] == k2 && f->k[3] == k3 && f->k[4] == k4)) f++;
        if (f->used && f->k[0] == k0 && f->k[1] == k1 && f->k[2] == k2 && f->k[3] == k3 && f->k[4] == k4) {
            rotxf2_lru[s2] = (uint8_t)(f - &rotxf2[2 * s2]);
            *e = *f;
            return e;
        }
    }
    g_st_rotxf_miss++;
    e->used = 1;
    e->k[0] = k0; e->k[1] = k1; e->k[2] = k2; e->k[3] = k3; e->k[4] = k4;
    rot_xf_make(e, rot, xs, ys);
    if (rotxf2) {
        rotxf2_lru[s2] ^= 1;
        rotxf2[2 * s2 + rotxf2_lru[s2]] = *e;
    }
    return e;
}
/* a transform's entries (its key set) */
static void rot_xf_make(RotXf *e, double rot, double xs, double ys) {
#if UT_FIXED_PATHS
    if (rot_xf_int(e, rot, xs, ys)) return;
#endif
    {
        /* (a turned and scaled tear makes its transform anew every frame, and without a 387 each of the sine and cosine
         * was ~500 instructions of soft float: rot_xf_int above) */
        rot_xf_dbl(e, rot, xs, ys, g_xs, g_ys);
        e->fx = 0;
        if (!e->ok) return;
        /* |entries| < 2^6 (scales down to about 1/64) */
        e->fx = dfixn(e->i00, 32, &e->d00) && dfixn(e->i01, 32, &e->d01) && dfixn(e->i10, 32, &e->d10) &&
                dfixn(e->i11, 32, &e->d11)
#if UT_FIXED_PATHS
                && dfixn(e->i00, 56, &e->f00) && dfixn(e->i01, 56, &e->f01) && dfixn(e->i10, 56, &e->f10) &&
                dfixn(e->i11, 56, &e->f11) && dfixn(e->m00, 56, &e->g00) && dfixn(e->m01, 56, &e->g01) &&
                dfixn(e->m10, 56, &e->g10) && dfixn(e->m11, 56, &e->g11)
#else
                && fabs(e->i00) < 64 && fabs(e->i01) < 64 && fabs(e->i10) < 64 && fabs(e->i11) < 64
#endif
                ;
        if (e->fx) {
            /* from the 32.32 steps, rounded again: off by under half a unit of 2^-24 and 2^-9 of one */
            e->e00 = (int32_t)((e->d00 + 128) >> 8); e->e01 = (int32_t)((e->d01 + 128) >> 8);
            e->e10 = (int32_t)((e->d10 + 128) >> 8); e->e11 = (int32_t)((e->d11 + 128) >> 8);
        }
#if UT_FIXED_PATHS
        e->bk_ok = 0;
#endif
    }
}
/* one pixel by blit_image_q's double code: 1 and the source pixel if it is inside */
static int rot_px(RotXf *q, double cxo, double cyo, double ox, double oy, double u0, double v0, double u1,
                  double v1, int c, int r, int *iu, int *iv) {
    double dx, dy;
    if (__builtin_expect(!q->dbl, 0)) rot_xf_need_dbl(q);
    dx = c + 0.5 - cxo; dy = r + 0.5 - cyo;
    {
    double u = q->i00 * dx + q->i01 * dy + ox, v = q->i10 * dx + q->i11 * dy + oy;
    if (u < u0 || u >= u1 || v < v0 || v >= v1) return 0;
    *iu = ifloor(u);
    *iv = ifloor(v);
    return 1;
    }
}

#if UT_FIXED_PATHS
/* ---- a turned sprite's pixel next to a whole number, when the transform is a quarter turn or a half turn.  At an angle
 * that is a multiple of 90 degrees the library's sine and cosine are 1 and 6.1e-17 or so: one of the pixel's two source
 * coordinates is a whole number plus a tiny amount at every pixel - the double code's floor depends on how its sums
 * round - and the walk leaves every pixel to the double code (Sans's Gaster Blasters: ~12000 pixels a frame, ~10
 * library calls each without a 387).  That coordinate is fl(fl(P + T) + o) for P a whole number (a product with +-1),
 * T tiny and o whole (the origin): its floor from the bits, as round-to-nearest-even gives it (nw_floor); the other
 * coordinate is the walk's, which is not next to a whole number.  Anything else: rot_px. */
/* the gap from the whole number n (|n| >= 1) down to the next double below it: 2^result */
static inline int nw_gap(int64_t n) {
    const uint64_t a = n < 0 ? (uint64_t)-n : (uint64_t)n;
    int e = 63 - __builtin_clzll(a);
    return (n > 0 && !(a & (a - 1))) ? e - 53 : e - 52;
}
/* floor(fl(fl(p1 + p2) + o)) for one of p1, p2 a whole number below 2^30 (or a zero) and the other below 2^-30 in size,
 * o whole: 1 and *out; 0 when the values are not so */
static int nw_floor(double p1, double p2, double o, int *out) {
    int w, oo;
    int64_t W, V, k;
    double t;
    uint64_t tb, m;
    unsigned et;
    int eg1, eg2, sh, e;
    if (!(dbits(p1) << 1)) w = 0, t = p2;
    else if (!(dbits(p2) << 1)) w = 0, t = p1;
    else if (dbl_get_int(&p1, &w)) t = p2;
    else if (dbl_get_int(&p2, &w)) t = p1;
    else return 0;
    if (!(dbits(o) << 1)) oo = 0;
    else if (!dbl_get_int(&o, &oo)) return 0;
    tb = dbits(t);
    et = (unsigned)(tb >> 52) & 0x7FF;
    if (et > 1023u - 31u) return 0;                      /* |t| >= 2^-30, inf, NaN */
    W = w;
    V = W + oo;
    /* (a whole number given as the other one and t a zero: then the sum is that number, as below) */
    if (!(tb << 1) || !(tb >> 63)) { *out = (int)V; return 1; }   /* t >= 0: fl(..) >= W, the result >= V */
    m = (tb & 0xFFFFFFFFFFFFFull) | (et ? 1ull << 52 : 0);         /* |t| = m 2^(e' - 1075), e' = max(et, 1) */
    if (!et) et = 1;
    if (W == 0) {
        /* fl(0 + t) = t: d = |t|; then fl(V - d) */
        if (V == 0) { *out = -1; return 1; }
        eg2 = nw_gap(V);
        e = eg2 - 1 - ((int)et - 1075);                   /* |t| > 2^(eg2 - 1) <=> m > 2^e */
        *out = (int)(e < 0 || (e < 64 && m > (1ull << e)) ? V - 1 : V);
        return 1;
    }
    /* fl(W + t), t < 0: W - k g1, k = |t| / g1 rounded to even (g1 = 2^eg1: the gap below W) */
    eg1 = nw_gap(W);
    sh = eg1 - ((int)et - 1075);
    if (sh <= 0) return 0;
    if (sh >= 54) k = 0;                                 /* (m < 2^53: below half a gap) */
    else {
        const uint64_t rem = m & ((1ull << sh) - 1), half = 1ull << (sh - 1);
        k = (int64_t)(m >> sh);
        if (rem > half || (rem == half && (k & 1))) k++;
    }
    if (!k) { *out = (int)V; return 1; }
    /* fl(V - d), d = k 2^eg1: below V when d is more than half the gap below V (a tie keeps V: its mantissa is even) */
    if (V == 0) { *out = -1; return 1; }
    eg2 = nw_gap(V);
    e = eg2 - 1 - eg1;
    *out = (int)(e < 0 || (e < 63 && (uint64_t)k > (1ull << e)) ? V - 1 : V);
    return 1;
}
#endif
#if UT_FIXED_PATHS
/* rot_px for a pixel of the 8.24 walk (uu, vv its values, mask its "next to a whole number" bits): a coordinate next to a
 * whole number is nw_floor's - fl(fl(i10 dx + i11 dy) + oy) or u's alike - from the row's products and the column's
 * (each kept for the blit; dx a whole number and the coefficient +-1: without a product); one that is not, the walk's.
 * Where nw_floor cannot (neither product a whole number), rot_px.  (Both coordinates next to a whole number: a Gaster
 * Blaster at 90 degrees and scale 1.5, every third column of every third row) */
static struct { int kx_ok, kx, cx_set, ky_ok, ky, cy_set; } nwc;
/* (round 14: the tables made at the first blit that needs them, as many columns and rows as the target has - 320 x 240
 * on the screen: 11 KB, not the 80 KB of 2048 each in the program's image, which an 8 MB PC's game start missed) */
static uint32_t nwc_blit = 1, *nwc_cst, *nwc_rst;
static double *nwc_cu, *nwc_cv, *nwc_ru, *nwc_rv;
static int nwc_wc, nwc_hc;                       /* the columns and rows they hold (blit_rot_dda's T.w, T.h <= 2048) */
static int nwc_grow(int w, int h) {
    uint8_t *pc = NULL, *pr = NULL;
    if (w < nwc_wc) w = nwc_wc;
    if (h < nwc_hc) h = nwc_hc;
    if (w > nwc_wc && !(pc = (uint8_t *)calloc((size_t)w, 2 * sizeof(double) + sizeof(uint32_t)))) return 0;
    if (h > nwc_hc && !(pr = (uint8_t *)calloc((size_t)h, 2 * sizeof(double) + sizeof(uint32_t)))) { free(pc); return 0; }
    if (pc) {
        free(nwc_cu);
        nwc_cu = (double *)pc; nwc_cv = nwc_cu + w; nwc_cst = (uint32_t *)(nwc_cv + w);
        nwc_wc = w;
    }
    if (pr) {
        free(nwc_ru);
        nwc_ru = (double *)pr; nwc_rv = nwc_ru + h; nwc_rst = (uint32_t *)(nwc_rv + h);
        nwc_hc = h;
    }
    return 1;
}
/* a new blit: nothing kept (its transform's slot may hold another transform now); 0 when the tables cannot be made
 * for the target (the double code draws the blit) */
static inline int nwc_reset(void) {
    nwc.cx_set = 0; nwc.cy_set = 0; nwc_blit++;
    return (T.w <= nwc_wc && T.h <= nwc_hc) || nwc_grow(T.w, T.h);
}
static inline double rot_cmul(double a, double d) {
    const uint64_t ab = dbits(a);
    return ab == 0x3FF0000000000000ull ? d : ab == 0xBFF0000000000000ull ? -d : a * d;
}
static void nwc_col(const RotXf *q, double cxo, int c) {
    double dx;
    if (!nwc.cx_set) {
        /* (cxo - 0.5 whole: dx = c + 0.5 - cxo is c - that exactly) */
        const double k = cxo - 0.5;
        nwc.cx_set = 1;
        nwc.kx_ok = dbl_get_int(&k, &nwc.kx) && nwc.kx > -(1 << 20) && nwc.kx < (1 << 20);
    }
    dx = nwc.kx_ok ? int_dbl(c - nwc.kx) : c + 0.5 - cxo;
    nwc_cu[c] = rot_cmul(q->i00, dx);
    nwc_cv[c] = rot_cmul(q->i10, dx);
    nwc_cst[c] = nwc_blit;
}
static void nwc_row(const RotXf *q, double cyo, int r) {
    double dy;
    if (!nwc.cy_set) {
        const double k = cyo - 0.5;
        nwc.cy_set = 1;
        nwc.ky_ok = dbl_get_int(&k, &nwc.ky) && nwc.ky > -(1 << 20) && nwc.ky < (1 << 20);
    }
    dy = nwc.ky_ok ? int_dbl(r - nwc.ky) : r + 0.5 - cyo;
    nwc_ru[r] = rot_cmul(q->i01, dy);
    nwc_rv[r] = rot_cmul(q->i11, dy);
    nwc_rst[r] = nwc_blit;
}
/* the double code's floor of u (k = 0) or v (k = 1) at (c, r) by nw_floor: 1 and *f, 0 if it cannot */
static int nwc_ev(const RotXf *q, double cxo, double cyo, double o, int k, int c, int r, int *f) {
    if (nwc_cst[c] != nwc_blit) nwc_col(q, cxo, c);
    if (nwc_rst[r] != nwc_blit) nwc_row(q, cyo, r);
    return k ? nw_floor(nwc_cv[c], nwc_rv[r], o, f) : nw_floor(nwc_cu[c], nwc_ru[r], o, f);
}
static int rot_px_w(RotXf *q, double cxo, double cyo, double ox, double oy, double u0, double v0, double u1, double v1,
                    int c, int r, uint32_t uu, uint32_t vv, uint32_t mask, unsigned F, unsigned nu, unsigned nv, int iu0,
                    int iv0, int *iu, int *iv) {
    const int un = !(uu & mask), vn = !(vv & mask);
    int f, g;
    if (__builtin_expect(!q->dbl, 0)) rot_xf_need_dbl(q);
    if (un) {
        if (!nwc_ev(q, cxo, cyo, ox, 0, c, r, &f)) return rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c, r, iu, iv);
        if (f < iu0 || (unsigned)(f - iu0) >= nu) return 0;
    } else {
        const unsigned a = uu >> F;
        if (a >= nu) return 0;
        f = iu0 + (int)a;
    }
    if (vn) {
        if (!nwc_ev(q, cxo, cyo, oy, 1, c, r, &g)) return rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c, r, iu, iv);
        if (g < iv0 || (unsigned)(g - iv0) >= nv) return 0;
    } else {
        const unsigned b = vv >> F;
        if (b >= nv) return 0;
        g = iv0 + (int)b;
    }
    *iu = f;
    *iv = g;
#ifdef UT_SELFCHECK
    {
        int a2, b2, ok = rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c, r, &a2, &b2);
        SELFCHECK(ok && a2 == *iu && b2 == *iv, "turned pixel next to a whole number");
    }
#endif
    return 1;
}
#define ROT_PXW(c_, r_, uu_, vv_, a_, b_) rot_px_w(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c_, r_, (uint32_t)(uu_), (uint32_t)(vv_), \
                                                   mask24, F, nu, nv, iu0, iv0, a_, b_)
#else
#define ROT_PXW(c_, r_, uu_, vv_, a_, b_) rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c_, r_, a_, b_)
#endif
/* ---- a quarter or half turn's walk by lines (blit_rot_dda's 8.24 walk where one coordinate's step along the row is 0
 * and the other's down the rows is 0: u by row and v by column, or the other way).  Each coordinate is then the double
 * code's value of one line of pixels plus a tiny term of the other (the sine or cosine ~6e-17): along a line of pixels
 * across that term, monotonic (each rounding is) and moving by under 2^-10 - one floor up to a pixel, the next one (or
 * the same) from there.  Where the walk's value is not next to a whole number its integer part is that floor for the
 * whole line; where it is, the pixel where the floor steps is found by halving over the blit's box with the program's
 * own value of the coordinate (rot_fl: rot_px's expression; the no-FPU program and Linux by nw_floor, rot_fl where it
 * cannot).  A row's coordinate once a row, a column's once a column for the blit; then each pixel looks its two floors
 * up (Sans's Gaster Blasters: every pixel next to a whole number in one coordinate or both - ~6000 a frame, each a
 * call to the double code or nw_floor) */
static int rot_fl(const RotXf *q, double cxo, double cyo, double o, int k, int c, int r) {
    double dx = c + 0.5 - cxo, dy = r + 0.5 - cyo;
    double u = k ? q->i10 * dx + q->i11 * dy + o : q->i00 * dx + q->i01 * dy + o;
    return ifloor(u);
}
static int ax_ev(RotXf *q, double cxo, double cyo, double o, int k, int c, int r) {
#if UT_FIXED_PATHS
    int f;
    if (nwc_ev(q, cxo, cyo, o, k, c, r, &f)) return f;
#endif
    return rot_fl(q, cxo, cyo, o, k, c, r);
}
/* coordinate k's floor along row fix (byrow: c from lo to hi) or column fix (r from lo to hi): *va before index *t, *vb
 * from there (*t past hi: one floor); 0 if it is not so.  hint: the index where the line before stepped - if the floor
 * steps there (from hint - 1), that is the step: the floors before are the one at hint - 1 and after the one at hint
 * (monotonic, and they differ by 1 at most) */
static int ax_find(RotXf *q, double cxo, double cyo, double o, int k, int byrow, int fix, int lo, int hi, int hint, int *va,
                   int *vb, int *t) {
    int a, b, m, fm;
#define AXE(i) (byrow ? ax_ev(q, cxo, cyo, o, k, (i), fix) : ax_ev(q, cxo, cyo, o, k, fix, (i)))
    if (hint > lo && hint <= hi) {
        a = AXE(hint - 1);
        b = AXE(hint);
        if (a + 1 == b || a - 1 == b) { *va = a; *vb = b; *t = hint; return 1; }
        if (a != b) return 0;
    }
    a = AXE(lo);
    b = AXE(hi);
    if (a != b && a + 1 != b && a - 1 != b) return 0;
    while (hi - lo > 1 && a != b) {
        m = lo + (hi - lo) / 2;
        fm = AXE(m);
        if (fm == a) lo = m;
        else if (fm == b) hi = m;
        else return 0;
    }
#undef AXE
    *va = a;
    *vb = b;
    *t = a == b ? 1 << 30 : hi;
    return 1;
}
typedef struct { int va, vb, t; } AxCol;
static AxCol axc[640];                    /* a column's floor of its coordinate (relative to the rectangle): va above row t */
static int ax_rowo[2048];                 /* iv * w for every row of the source rectangle */
/* at the current row, by column: u by row - the source row's start (ax_zero where v is outside); v by row - u (-1
 * outside).  ax_head[r - r0]: the columns whose floor steps at row r (linked by ax_next) */
static const uint8_t *axp[640];
static int axi[640], ax_next[640], ax_head[2048];
static const uint8_t ax_zero[2048];
static inline void ax_set(int k, int cf, int byu, const uint8_t *src, unsigned nu, unsigned nv) {
    if (byu) axp[k] = (unsigned)cf < nv ? src + ax_rowo[cf] : ax_zero;
    else axi[k] = (unsigned)cf < nu ? cf : -1;
}
#define RMRG (1u << 14)
/* (round 13) A row's columns by arithmetic.  For one coordinate - a + c s at column c (a the row's value at column 0
 * and s the step, both below 2^31 in size for every row of the box) - the columns where 0 <= a + c s < lim are, for
 * s > 0, ceil(-a / s) to floor((lim - 1 - a) / s), and for s < 0, ceil((a - lim + 1) / -s) to floor(a / -s); for s 0
 * all or none.  With q, r the floor quotient and remainder of N = -a (s > 0) or N = a (s < 0) by d = |s| and lim - 1
 * = k d + kr: s > 0 lo = q + (r > 0), hi = q + k + (r + kr >= d); s < 0 hi = q, lo = q - k + (r > kr).  N grows by
 * dn = -sa or sa a row (a grows by sa): q and r carried with dn's quotient and remainder, every value in 32 bits (q
 * is below 2^31 in size; hi and lo are formed only where they cannot overflow: q < n, q >= 0).  The same columns as
 * the search it replaces, which stepped each row's two ends column by column from the row before's, in a few
 * instructions a row and coordinate (Glyde's shots: ~1600 rows a frame in ~70 small turned blits). */
typedef struct { int32_t q, dq, k, a, sa, lim; uint32_t r, dr, d, kr; int pos, zero; } RowCols;
static void rcols_init(RowCols *b, int32_t a, int32_t s, int32_t sa, int32_t lim) {
    int32_t n_, dn, q, dq;
    uint32_t d;
    b->zero = s == 0; b->a = a; b->sa = sa; b->lim = lim;
    if (b->zero) return;
    b->pos = s > 0;
    d = b->pos ? (uint32_t)s : (uint32_t)-(int64_t)s;
    n_ = b->pos ? -a : a;
    dn = b->pos ? -sa : sa;
    q = n_ / (int32_t)d;                                 /* (C's quotient toward zero, made the floor's) */
    if (q * (int32_t)d > n_) q--;
    dq = dn / (int32_t)d;
    if (dq * (int32_t)d > dn) dq--;
    b->d = d; b->q = q; b->r = (uint32_t)(n_ - q * (int32_t)d); b->dq = dq; b->dr = (uint32_t)(dn - dq * (int32_t)d);
    b->k = (lim - 1) / (int32_t)d; b->kr = (uint32_t)(lim - 1 - b->k * (int32_t)d);
}
static inline __attribute__((always_inline)) void rcols_next(RowCols *b) {
    if (b->zero) { b->a += b->sa; return; }
    b->q += b->dq;
    b->r += b->dr;
    if (b->r >= b->d) { b->r -= b->d; b->q++; }
}
/* this row's columns for the coordinate, narrowed into [*lo, *hi]; 0: none */
static inline __attribute__((always_inline)) int rcols_get(const RowCols *b, int n, int *lo, int *hi) {
    int l, h;
    if (b->zero) return (uint32_t)b->a < (uint32_t)b->lim;
    if (b->pos) {
        if (b->q >= n) return 0;
        l = b->q + (b->r != 0);
        h = b->q + b->k + (b->r + b->kr >= b->d);
    } else {
        if (b->q < 0) return 0;
        h = b->q;
        l = b->q - b->k + (b->r > b->kr);
    }
    if (l > *lo) *lo = l;
    if (h < *hi) *hi = h;
    return 1;
}
#ifdef ROT_CHECK
/* test build: the walk's decision for a pixel (in: inside the source rectangle, iu/iv relative to u0/v0)
 * against the double code's */
static unsigned long rc_checked, rc_bad;
static int rc_box[4] = {-1 << 30, 1 << 30, -1 << 30, 1 << 30};   /* the double code's box of this blit */
static void rot_check(RotXf *q, double cxo, double cyo, double ox, double oy, double u0, double v0, double u1,
                      double v1, int c, int r, int in, int iu, int iv, int iu0, int iv0) {
    int a = 0, b = 0, ok = rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c, r, &a, &b);
    rc_checked++;
    if (in && (c < rc_box[0] || c >= rc_box[1] || r < rc_box[2] || r >= rc_box[3])) ok = -1;
    if (ok != in || (ok && (a - iu0 != iu || b - iv0 != iv))) {
        if (++rc_bad <= 20) fprintf(stderr, "ROT MISMATCH c %d r %d double %d (%d,%d) walk %d (%d,%d)\n", c, r, ok, a - iu0, b - iv0, in, iu, iv);
    }
    if ((rc_checked & 0xFFFFFF) == 0) fprintf(stderr, "ROT checked %lu, mismatches %lu\n", rc_checked, rc_bad);
}
static void __attribute__((destructor)) rot_check_report(void) {
    fprintf(stderr, "ROT checked %lu, mismatches %lu\n", rc_checked, rc_bad);
}
#define ROTCHK(c, r, in, iu, iv) rot_check(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c, r, in, (int)(iu), (int)(iv), iu0, iv0)
#else
#define ROTCHK(c, r, in, iu, iv) ((void)0)
#endif
/* The 2^-F walk of blit_rot_dda's opaque modes over one row's pixels [dp, de) from the values (*pu, *pv): each pixel
 * src[rowp[vv >> F] + (uu >> F)] through map where it is not 0, the walk's values moved on by (su, sv) a pixel; it stops
 * at a pixel near a whole number (mask) - the caller's double code - or at de.  A function of its own with its constants
 * in one block: inside blit_rot_dda the 386's few registers held none of them (~30 instructions a pixel; Asgore's spear,
 * ~11000 pixels a frame) */
typedef struct { int32_t su, sv; uint32_t mask; unsigned F; const uint8_t *map; const uint8_t *jt; } RotWalk;
static const uint8_t *rw_rowp[2048];          /* src + iv * w for the rows the walk can reach (a fixed address: no register) */
/* (round 13: the loops twice, for F 24 - nearly every blit - with the shifts' count a constant: a register more for the
 * 386, ~2 instructions a pixel; the same pixels) */
#define RW24_LOOP(FF, STORE)                                                                                \
    for (; dp < de; dp++, uu += (uint32_t)k->su, vv += (uint32_t)k->sv) {                                   \
        uint8_t p;                                                                                          \
        if (!(uu & mask) || !(vv & mask)) break;                                                            \
        p = rw_rowp[vv >> (FF)][uu >> (FF)];                                                                \
        if (p) STORE;                                                                                       \
    }
static UT_HOT __attribute__((noinline)) uint8_t *rot_walk24(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalk *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv;
    const uint32_t mask = k->mask;
    const unsigned F = k->F;
    const uint8_t *const map = k->map;
    /* (round 12: the identity - an unblended blit in its own colours - without the map's two reads a pixel) */
    if (!map) { if (F == 24) RW24_LOOP(24, *dp = p) else RW24_LOOP(F, *dp = p) }
    else if (F == 24) RW24_LOOP(24, *dp = map[p])
    else RW24_LOOP(F, *dp = map[p])
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
/* A big turned sprite with much empty space (Asgore's spear, 230 x 47 at -25 degrees: ~12000 pixels walked a frame, three
 * in four of them transparent): rot_walk24 that jumps over pixels that certainly draw nothing.  rw_crow holds the image's
 * pixels with their distance field: pixel | d << 8, d = min(63, max(|du|, |dv|) to the nearest pixel that is not 0).  A
 * pixel j steps on reads (the walk's floor, or the double code's next to a whole number: that or the one before) within
 * ceil(j S) + 1 of this one's, S the larger step per pixel; so where the distance is d >= 3, the next jt[d] pixels
 * (j - 1 <= (d - 3) / S) read only zeros - they draw nothing, whatever their test near a whole number would say - and
 * are passed (tsu, tsv: j steps).  Every other pixel as rot_walk24 does it.  (At the row's end the walk's values are not
 * used again: a jump past it ends the row.) */
#define RJ_MAX 31
/* the blended modes' walk (alpha, and the fixed colour at alpha: lt all that colour): as rot_walk24, each pixel that is
 * not 0 blended as ROT_PX24 does it - bl_s of lt[p] plus bl_d of the target, through inv565.  (Glyde's shots at alpha:
 * ~30000 pixels a frame, ~30 instructions each inside blit_rot_dda on a 386) */
typedef struct { int32_t su, sv; uint32_t mask; unsigned F; const uint8_t *lt; const uint32_t *bs, *bd; AMap *am; int jt; } RotWalkA;
static UT_HOT __attribute__((noinline)) uint8_t *rot_walk24a(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalkA *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv;
    const uint32_t mask = k->mask;
    const unsigned F = k->F;
    const uint8_t *const lt = k->lt, *const inv = G.inv565;
    const uint32_t *const bs = k->bs, *const bd = k->bd;
#define RW24A_STORE {                                                                                       \
        const uint32_t v_ = bs[lt[p]] + bd[*dp];                                                            \
        *dp = inv[blend_565(v_)];                                                                          \
    }
    if (F == 24) RW24_LOOP(24, RW24A_STORE)
    else RW24_LOOP(F, RW24A_STORE)
#undef RW24A_STORE
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
/* the same through the alpha's map (alpha maps above: a blended pixel from one table read once its source colour's row
 * is made; a row made when 64 pixels of that colour went the long way): the same values */
static __attribute__((noinline)) uint8_t *rot_walk24am(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalkA *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv;
    const uint32_t mask = k->mask;
    const unsigned F = k->F;
    const uint8_t *const lt = k->lt, *const inv = G.inv565, *const m = k->am->m;
    const uint32_t *const bs = k->bs, *const bd = k->bd;
    AMap *const am = k->am;
#define RW24AM_STORE {                                                                                      \
        const unsigned s2 = lt[p];                                                                          \
        if (am->ok[s2]) *dp = m[(s2 << 8) | *dp];                                                           \
        else {                                                                                              \
            const uint32_t v_ = bs[s2] + bd[*dp];                                                           \
            *dp = inv[blend_565(v_)];                                                                      \
            if (++am->miss[s2] >= 64) am_row(am, (int)s2);                                                  \
        }                                                                                                   \
    }
    if (F == 24) RW24_LOOP(24, RW24AM_STORE)
    else RW24_LOOP(F, RW24AM_STORE)
#undef RW24AM_STORE
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
/* (round 13) A magnified turned blit - three target pixels or more a source pixel along its rows (Glyde's big shot: a 12 x
 * 12 image at 10 and 13.5 times its size, ~10000 pixels a frame) - walked by spans.  From a pixel whose values are not
 * near a whole number, the next pixels keep both integer parts and stay out of that band while each fraction, moved by
 * its step, neither passes the next whole number (a positive step) nor reaches the band from above (a negative one):
 * floor((2^F - 1 - f) / s) more pixels, or floor((f - band) / -s).  They read the same source pixel, so the span is
 * drawn (or passed, a pixel 0) at once.  The same pixels with the same values as rot_walk24 (rot_walk24a, rot_walk24am,
 * the counts of the alpha map's misses with them); it stops where they stop, at a pixel near a whole number or at de. */
#define RW_SPAN() do {                                                                                         \
        n = (uint32_t)(de - dp) - 1;                                                                            \
        if (su > 0) { t = (fm - (uu & fm)) / (uint32_t)su; if (t < n) n = t; }                                 \
        else if (su < 0) { t = ((uu & fm) - band) / (0u - (uint32_t)su); if (t < n) n = t; }                   \
        if (sv > 0) { t = (fm - (vv & fm)) / (uint32_t)sv; if (t < n) n = t; }                                 \
        else if (sv < 0) { t = ((vv & fm) - band) / (0u - (uint32_t)sv); if (t < n) n = t; }                   \
        n++;                                                                                                    \
    } while (0)
static UT_HOT __attribute__((noinline)) uint8_t *rot_walk24s(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalk *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv, n, t;
    const uint32_t mask = k->mask, fm = (1u << k->F) - 1, band = mask & (0u - mask);
    const unsigned F = k->F;
    const int32_t su = k->su, sv = k->sv;
    const uint8_t *const map = k->map;
    while (dp < de) {
        uint8_t p;
        if (!(uu & mask) || !(vv & mask)) break;
        RW_SPAN();
        p = rw_rowp[vv >> F][uu >> F];
        if (p) {
            const uint8_t c = map ? map[p] : p;
            uint8_t *q = dp, *const qe = dp + n;
            do *q++ = c; while (q < qe);
        }
        dp += n;
        uu += n * (uint32_t)su;
        vv += n * (uint32_t)sv;
    }
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
static UT_HOT __attribute__((noinline)) uint8_t *rot_walk24as(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalkA *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv, n, t;
    const uint32_t mask = k->mask, fm = (1u << k->F) - 1, band = mask & (0u - mask);
    const unsigned F = k->F;
    const int32_t su = k->su, sv = k->sv;
    const uint8_t *const lt = k->lt, *const inv = G.inv565;
    const uint32_t *const bs = k->bs, *const bd = k->bd;
    AMap *const am = k->am;
    while (dp < de) {
        uint8_t p;
        if (!(uu & mask) || !(vv & mask)) break;
        RW_SPAN();
        p = rw_rowp[vv >> F][uu >> F];
        if (p) {
            const unsigned s2 = lt[p];
            const uint32_t b2 = bs[s2];
            uint8_t *q = dp, *const qe = dp + n;
            if (am) {
                /* (as rot_walk24am: the long way, counted, until the colour's row is made) */
                for (; q < qe && !am->ok[s2]; q++) {
                    const uint32_t v_ = b2 + bd[*q];
                    *q = inv[blend_565(v_)];
                    if (++am->miss[s2] >= 64) am_row(am, (int)s2);
                }
                if (q < qe) {
                    const uint8_t *const mr = am->m + (s2 << 8);
                    do { *q = mr[*q]; q++; } while (q < qe);
                }
            } else
                for (; q < qe; q++) {
                    const uint32_t v_ = b2 + bd[*q];
                    *q = inv[blend_565(v_)];
                }
        }
        dp += n;
        uu += n * (uint32_t)su;
        vv += n * (uint32_t)sv;
    }
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
#undef RW_SPAN
int g_no_rotspan;                             /* test switch -norotspan: magnified turned blits pixel by pixel */
static const uint16_t *rw_crow[2048];         /* the rows of the image's pixels with their distances (rot_walk24j) */
static uint8_t rj_jt[64], rj_map[256];        /* this blit's jumps by distance, its colour map (fixed addresses) */
static uint32_t rj_tsu[RJ_MAX + 1], rj_tsv[RJ_MAX + 1];     /* j steps; [1]: one */
static __attribute__((noinline)) uint8_t *rot_walk24j(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalk *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv;
    const uint32_t mask = k->mask;
    const unsigned F = k->F;
    while (dp < de) {
        unsigned w;
        if (!(uu & mask) || !(vv & mask)) break;
        w = rw_crow[vv >> F][uu >> F];
        if (w >= 3u << 8) {
            const unsigned j = rj_jt[w >> 8];
            if (j >= (unsigned)(de - dp)) { dp = de; break; }
            dp += j;
            uu += rj_tsu[j];
            vv += rj_tsv[j];
            continue;
        }
        if (w & 0xFF) *dp = rj_map[w];          /* (a pixel that is not 0 is at distance 0: w is the pixel) */
        dp++;
        uu += rj_tsu[1];
        vv += rj_tsv[1];
    }
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
/* the blended modes' walk with the jumps of rot_walk24j (the same pixels: a jump passes only pixels whose source
 * pixels are 0), each pixel that is not 0 blended as rot_walk24a / rot_walk24am do it (rj_map: lt).  (Mettaton NEO's
 * wings: two turned blits a frame of a 100 x 80 image at twice its size, alpha ~0.5, 32000 pixels in each box) */
static __attribute__((noinline)) uint8_t *rot_walk24ja(uint8_t *dp, uint8_t *de, int32_t *pu, int32_t *pv, const RotWalkA *k) {
    uint32_t uu = (uint32_t)*pu, vv = (uint32_t)*pv;
    const uint32_t mask = k->mask;
    const unsigned F = k->F;
    const uint8_t *const inv = G.inv565;
    const uint32_t *const bs = k->bs, *const bd = k->bd;
    AMap *const am = k->am;
    while (dp < de) {
        unsigned w;
        if (!(uu & mask) || !(vv & mask)) break;
        w = rw_crow[vv >> F][uu >> F];
        if (w >= 3u << 8) {
            const unsigned j = rj_jt[w >> 8];
            if (j >= (unsigned)(de - dp)) { dp = de; break; }
            dp += j;
            uu += rj_tsu[j];
            vv += rj_tsv[j];
            continue;
        }
        if (w & 0xFF) {
            const unsigned s2 = rj_map[w];
            if (am && am->ok[s2]) *dp = am->m[(s2 << 8) | *dp];
            else {
                const uint32_t v_ = bs[s2] + bd[*dp];
                *dp = inv[blend_565(v_)];
                if (am && ++am->miss[s2] >= 64) am_row(am, (int)s2);
            }
        }
        dp++;
        uu += rj_tsu[1];
        vv += rj_tsv[1];
    }
    *pu = (int32_t)uu;
    *pv = (int32_t)vv;
    return dp;
}
/* the fields of the last few static images walked so (gid, its pixels' address: a reloaded image is made anew): w x h
 * entries, pixel | min(63, the chessboard distance to the nearest pixel that is not 0) << 8 - two passes */
#define RDF_N 4
static struct { int gid; const uint8_t *pix; int w, h; uint16_t *d; unsigned use; int deep; } rdf[RDF_N];
static int rdf_deep;                   /* the last field's pixels at distance 3 or more (rot_dist_field) */
static unsigned rdf_clock;
static const uint16_t *rot_dist_field(int gid, const uint8_t *pix, int w, int h) {
    int i, x, y, best = 0;
    uint8_t *d;
    uint16_t *c;
    for (i = 0; i < RDF_N; i++)
        if (rdf[i].d && rdf[i].gid == gid && rdf[i].pix == pix && rdf[i].w == w && rdf[i].h == h) {
            rdf[i].use = ++rdf_clock;
            rdf_deep = rdf[i].deep;
            return rdf[i].d;
        }
    for (i = 1; i < RDF_N; i++) if (rdf[i].use < rdf[best].use) best = i;
    free(rdf[best].d);
    rdf[best].d = NULL;
    rdf[best].gid = -1;
    d = (uint8_t *)malloc((size_t)w * h);
    c = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)w * h);
    if (!d || !c) { free(d); free(c); return NULL; }
    for (i = 0; i < w * h; i++) d[i] = pix[i] ? 0 : 63;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            uint8_t *q = d + y * w + x;
            int m = *q;
            if (!m) continue;
            if (x > 0 && q[-1] + 1 < m) m = q[-1] + 1;
            if (y > 0) {
                const uint8_t *u = q - w;
                if (u[0] + 1 < m) m = u[0] + 1;
                if (x > 0 && u[-1] + 1 < m) m = u[-1] + 1;
                if (x + 1 < w && u[1] + 1 < m) m = u[1] + 1;
            }
            *q = (uint8_t)m;
        }
    for (y = h - 1; y >= 0; y--)
        for (x = w - 1; x >= 0; x--) {
            uint8_t *q = d + y * w + x;
            int m = *q;
            if (!m) continue;
            if (x + 1 < w && q[1] + 1 < m) m = q[1] + 1;
            if (y + 1 < h) {
                const uint8_t *u = q + w;
                if (u[0] + 1 < m) m = u[0] + 1;
                if (x > 0 && u[-1] + 1 < m) m = u[-1] + 1;
                if (x + 1 < w && u[1] + 1 < m) m = u[1] + 1;
            }
            *q = (uint8_t)m;
        }
    rdf_deep = 0;
    for (i = 0; i < w * h; i++) { c[i] = (uint16_t)(pix[i] | d[i] << 8); rdf_deep += d[i] >= 3; }
    free(d);
    rdf[best].d = c;
    rdf[best].deep = rdf_deep;
    rdf[best].gid = gid; rdf[best].pix = pix; rdf[best].w = w; rdf[best].h = h; rdf[best].use = ++rdf_clock;
    return c;
}
/* (round 12: a kept turned picture is recorded by the walk itself, into a canvas of its box: rk_rec asks for it, the
 * walk makes rk_canvas - rk_cw x rk_ch bytes at (rk_c0, rk_r0) of the target, cleared to 0 - and draws there instead of
 * the target; rk_fail: the canvas could not be made, nothing drawn) */
static int rk_rec, rk_fail, rk_clipped, rk_c0, rk_r0, rk_cw, rk_ch;
static uint8_t *rk_canvas;
/* 1 if the rotated blit was done here (or draws nothing), 0 to leave it to the double code.  (Not inlined:
 * inside blit_image_q it changed the compiler's choices for the unrotated paths.) */
/* The source rectangle uv[4] = u0, v0, u1, v1 and the blit's parameters by address: passed by value, the 387
 * program stored and reloaded 11 doubles at every call (fld / fstp m64: 70 clocks each on a 387). */
#define u0 (uv[0])
#define v0 (uv[1])
#define u1 (uv[2])
#define v1 (uv[3])
#define x (ba->x)
#define y (ba->y)
#define ox (ba->ox)
#define oy (ba->oy)
#define xs (ba->xs)
#define ys (ba->ys)
#define rot (ba->rot)
static UT_HOT __attribute__((noinline)) int blit_rot_walk(const uint8_t *pix, int w, int h, int tx, int ty, const double *uv,
                        const BlitArgs *restrict ba, int mode, const uint8_t *lut, uint8_t fixed, int a256) {
    RotXf *q;
    int iu0, iu1, iv0, iv1, iox, ioy, c0, c1, r0, r1, r, c, nrow, have_c = 0, ax = 0, ax_hr = -1;
    double cxo = 0, cyo = 0;
    int64_t U, V, OX, OY;
    const int64_t lim = (int64_t)1 << 61;          /* 2^11 in 2^-50 units */
    static uint8_t idmap[256], maskmap[256];
    const uint8_t *map = idmap;
    int opq = mode == MODE_DIRECT || mode == MODE_LUT || mode == MODE_MASK;
    if (g_no_rotdda || T.w > 2048 || T.h > 2048) return 0;
    if (!dint(u0, &iu0) || !dint(u1, &iu1) || !dint(v0, &iv0) || !dint(v1, &iv1)) return 0;
    if (iu0 <= -2048 || iu1 >= 2048 || iv0 <= -2048 || iv1 >= 2048) return 0;
    q = rot_xf(rot, xs, ys);
    if (!q->ok) return 1;                           /* the double code returns: nothing is drawn */
    if (!q->fx) return 0;
#if UT_FIXED_PATHS
    if (!nwc_reset()) return 0;
#endif
    /* (v << 50 of a negative v through unsigned: the same bits, without C's undefined shift - UBSan, room sweep) */
    if (dint(ox, &iox) && iox > -2048 && iox < 2048) OX = (int64_t)((uint64_t)(int64_t)iox << 50);
    else if (!dfixn(ox, 50, &OX) || OX <= -lim || OX >= lim) return 0;
    if (dint(oy, &ioy) && ioy > -2048 && ioy < 2048) OY = (int64_t)((uint64_t)(int64_t)ioy << 50);
    else if (!dfixn(oy, 50, &OY) || OY <= -lim || OY >= lim) return 0;
#if UT_FIXED_PATHS
    {
        /* (cxo, cyo) = (x * g_xs + g_xo, y * g_ys + g_yo) in 2^-50: exact products (g_xs a power of two) and
         * a sum that the double code rounds by under 2^-41; the doubles themselves only for slow pixels */
        int64_t CX, CY, X, Y, GX, GY, mnx, mxx, mny, mxy;
        int kx, ky, nx, ny;
        /* (every value below 2^61 in magnitude before the sum: no overflow) */
        if (dpow2(g_xs, &kx, &nx) && dpow2(g_ys, &ky, &ny) && dfixn(x, 50, &X) && dfixn(y, 50, &Y) &&
            dfixn(g_xo, 50, &GX) && dfixn(g_yo, 50, &GY) && GX > -lim && GX < lim && GY > -lim && GY < lim &&
            X > -(lim >> (kx > 0 ? kx : 0)) && X < (lim >> (kx > 0 ? kx : 0)) &&
            Y > -(lim >> (ky > 0 ? ky : 0)) && Y < (lim >> (ky > 0 ? ky : 0))) {
            X = fx_scale(X, kx); Y = fx_scale(Y, ky);
            CX = (nx ? -X : X) + GX;
            CY = (ny ? -Y : Y) + GY;
        } else {
            cxo = x * g_xs + g_xo;
            cyo = y * g_ys + g_yo;
            have_c = 1;
            if (!dfixn(cxo, 50, &CX) || !dfixn(cyo, 50, &CY)) return 0;
        }
        if (CX <= -lim || CX >= lim || CY <= -lim || CY >= lim) return 0;
        /* the corners in 32.32: (cxo, cyo) + M (u - ox, v - oy), their offsets kept with the transform for the
         * sprite rectangle; then the box widened by 2^-16 */
        if (!q->bk_ok || q->bk[0] != iu0 || q->bk[1] != iu1 || q->bk[2] != iv0 || q->bk[3] != iv1 || q->bk_ox != OX || q->bk_oy != OY) {
            int64_t ax[2], bx[2], ay[2], by[2];
            int i, j;
            if (!(OX & ((1ll << 50) - 1)) && !(OY & ((1ll << 50) - 1))) {
                /* (round 14: a whole origin - every sprite's - makes u - ox and v - oy whole numbers k: mul_shr(g, k << 50,
                 * 74) is g k / 2^24 toward zero, from 64 x 32 bits - the same values; a turned shot's transform is new
                 * every frame, so these eight were made at nearly every blit: ~800 instructions of 64-bit products
                 * without a 387, where they are the double code's eight products) */
                const int32_t ku0 = iu0 - (int32_t)(OX >> 50), ku1 = iu1 - (int32_t)(OX >> 50);
                const int32_t kv0 = iv0 - (int32_t)(OY >> 50), kv1 = iv1 - (int32_t)(OY >> 50);
                ax[0] = mul_k24(q->g00, ku0); ax[1] = mul_k24(q->g00, ku1);
                bx[0] = mul_k24(q->g01, kv0); bx[1] = mul_k24(q->g01, kv1);
                ay[0] = mul_k24(q->g10, ku0); ay[1] = mul_k24(q->g10, ku1);
                by[0] = mul_k24(q->g11, kv0); by[1] = mul_k24(q->g11, kv1);
#ifdef UT_SELFCHECK
                SELFCHECK(ax[0] == mul_shr(q->g00, ((int64_t)iu0 << 50) - OX, 74) && ax[1] == mul_shr(q->g00, ((int64_t)iu1 << 50) - OX, 74) &&
                          bx[0] == mul_shr(q->g01, ((int64_t)iv0 << 50) - OY, 74) && bx[1] == mul_shr(q->g01, ((int64_t)iv1 << 50) - OY, 74) &&
                          ay[0] == mul_shr(q->g10, ((int64_t)iu0 << 50) - OX, 74) && ay[1] == mul_shr(q->g10, ((int64_t)iu1 << 50) - OX, 74) &&
                          by[0] == mul_shr(q->g11, ((int64_t)iv0 << 50) - OY, 74) && by[1] == mul_shr(q->g11, ((int64_t)iv1 << 50) - OY, 74),
                          "turned box corners");
#endif
            } else {
                const int64_t du0 = ((int64_t)iu0 << 50) - OX, du1 = ((int64_t)iu1 << 50) - OX;
                const int64_t dv0 = ((int64_t)iv0 << 50) - OY, dv1 = ((int64_t)iv1 << 50) - OY;
                ax[0] = mul_shr(q->g00, du0, 74); ax[1] = mul_shr(q->g00, du1, 74);
                bx[0] = mul_shr(q->g01, dv0, 74); bx[1] = mul_shr(q->g01, dv1, 74);
                ay[0] = mul_shr(q->g10, du0, 74); ay[1] = mul_shr(q->g10, du1, 74);
                by[0] = mul_shr(q->g11, dv0, 74); by[1] = mul_shr(q->g11, dv1, 74);
            }
            for (i = 0; i < 2; i++)
                for (j = 0; j < 2; j++) {
                    int64_t px = ax[i] + bx[j], py = ay[i] + by[j];
                    if ((!i && !j) || px < q->bmn[0]) q->bmn[0] = px;
                    if ((!i && !j) || px > q->bmx[0]) q->bmx[0] = px;
                    if ((!i && !j) || py < q->bmn[1]) q->bmn[1] = py;
                    if ((!i && !j) || py > q->bmx[1]) q->bmx[1] = py;
                }
            q->bk[0] = iu0; q->bk[1] = iu1; q->bk[2] = iv0; q->bk[3] = iv1; q->bk_ox = OX; q->bk_oy = OY;
            q->bk_ok = 1;
        }
        mnx = (CX >> 18) + q->bmn[0]; mxx = (CX >> 18) + q->bmx[0];
        mny = (CY >> 18) + q->bmn[1]; mxy = (CY >> 18) + q->bmx[1];
        c0 = (int)((mnx - 65536) >> 32);
        c1 = -(int)((-(mxx + 65536)) >> 32);
        r0 = (int)((mny - 65536) >> 32);
        r1 = -(int)((-(mxy + 65536)) >> 32);
#ifdef ROT_CHECK
        if (!have_c) { cxo = x * g_xs + g_xo; cyo = y * g_ys + g_yo; have_c = 1; }
        rot_xf_need_dbl(q);
        {
            /* test build: the box must hold the double code's box */
            double cu[4], cv[4], minx = 1e30, maxx = -1e30, miny = 1e30, maxy = -1e30;
            int k;
            cu[0] = u0; cv[0] = v0; cu[1] = u1; cv[1] = v0; cu[2] = u0; cv[2] = v1; cu[3] = u1; cv[3] = v1;
            for (k = 0; k < 4; k++) {
                double px = cxo + q->m00 * (cu[k] - ox) + q->m01 * (cv[k] - oy);
                double py = cyo + q->m10 * (cu[k] - ox) + q->m11 * (cv[k] - oy);
                if (px < minx) minx = px;
                if (px > maxx) maxx = px;
                if (py < miny) miny = py;
                if (py > maxy) maxy = py;
            }
            rc_box[0] = ifloor(minx); rc_box[1] = iceil(maxx); rc_box[2] = ifloor(miny); rc_box[3] = iceil(maxy);
            if (c0 > ifloor(minx) || c1 < iceil(maxx) || r0 > ifloor(miny) || r1 < iceil(maxy))
                fprintf(stderr, "ROT MISMATCH box %d %d %d %d double %d %d %d %d\n", c0, c1, r0, r1, ifloor(minx), iceil(maxx), ifloor(miny), iceil(maxy));
        }
#endif
        if (rk_rec) rk_clipped = c0 < 0 || r0 < 0 || c1 > T.w || r1 > T.h;
        if (c0 < 0) c0 = 0;
        if (r0 < 0) r0 = 0;
        if (c1 > T.w) c1 = T.w;
        if (r1 > T.h) r1 = T.h;
        if (c1 - c0 > (int)(sizeof rcol_a / sizeof rcol_a[0])) return 0;   /* the double code would cut the row */
        if (c0 >= c1 || r0 >= r1) return 1;
        {
            /* u and v at the centre of pixel (c0, r0): i.. (2^-56) times dx, dy (2^-50) */
            int64_t dx = ((int64_t)(2 * c0 + 1) << 49) - CX, dy = ((int64_t)(2 * r0 + 1) << 49) - CY;
            U = mul_shr(q->f00, dx, 74) + mul_shr(q->f01, dy, 74) + (OX >> 18);
            V = mul_shr(q->f10, dx, 74) + mul_shr(q->f11, dy, 74) + (OY >> 18);
        }
    }
#else
    cxo = x * g_xs + g_xo;
    cyo = y * g_ys + g_yo;
    have_c = 1;
    if (!(fabs(cxo) < 2048) || !(fabs(cyo) < 2048)) return 0;
    {
        /* a box that holds the double code's: the corners are cxo + m00 du + m01 dv (du = u0 - ox or u1 - ox, dv
         * alike), so the least x is cxo + min(m00 du) + min(m01 dv), the same real value as the double code's
         * least corner up to roundings far below a pixel; widened by a pixel, the box holds the double code's
         * [floor(minx), ceil(maxx)) box (half the terms of its four corners).  Pixel centres outside that box lie
         * half a pixel or more outside the sprite's parallelogram: the walk rejects them, as the fixed-point
         * box below does (ROT_CHECK builds check both). */
        const double du0 = u0 - ox, du1 = u1 - ox, dv0 = v0 - oy, dv1 = v1 - oy;
        double a0 = q->m00 * du0, a1 = q->m00 * du1, b0 = q->m01 * dv0, b1 = q->m01 * dv1, t;
        double minx, maxx, miny, maxy;
        if (a0 > a1) { t = a0; a0 = a1; a1 = t; }
        if (b0 > b1) { t = b0; b0 = b1; b1 = t; }
        minx = cxo + a0 + b0; maxx = cxo + a1 + b1;
        a0 = q->m10 * du0; a1 = q->m10 * du1; b0 = q->m11 * dv0; b1 = q->m11 * dv1;
        if (a0 > a1) { t = a0; a0 = a1; a1 = t; }
        if (b0 > b1) { t = b0; b0 = b1; b1 = t; }
        miny = cyo + a0 + b0; maxy = cyo + a1 + b1;
        c0 = ifloor(minx) - 1; c1 = iceil(maxx) + 1; r0 = ifloor(miny) - 1; r1 = iceil(maxy) + 1;
#ifdef ROT_CHECK
        {
            /* test build: the double code's box, which this one must hold */
            double cu[4], cv[4], mnx = 1e30, mxx = -1e30, mny = 1e30, mxy = -1e30;
            int k;
            cu[0] = u0; cv[0] = v0; cu[1] = u1; cv[1] = v0; cu[2] = u0; cv[2] = v1; cu[3] = u1; cv[3] = v1;
            for (k = 0; k < 4; k++) {
                double px = cxo + q->m00 * (cu[k] - ox) + q->m01 * (cv[k] - oy);
                double py = cyo + q->m10 * (cu[k] - ox) + q->m11 * (cv[k] - oy);
                if (px < mnx) mnx = px;
                if (px > mxx) mxx = px;
                if (py < mny) mny = py;
                if (py > mxy) mxy = py;
            }
            rc_box[0] = ifloor(mnx); rc_box[1] = iceil(mxx); rc_box[2] = ifloor(mny); rc_box[3] = iceil(mxy);
            if (c0 > rc_box[0] || c1 < rc_box[1] || r0 > rc_box[2] || r1 < rc_box[3])
                fprintf(stderr, "ROT MISMATCH box %d %d %d %d double %d %d %d %d\n", c0, c1, r0, r1, rc_box[0], rc_box[1], rc_box[2], rc_box[3]);
        }
#endif
    }
    if (rk_rec) rk_clipped = c0 < 0 || r0 < 0 || c1 > T.w || r1 > T.h;
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 > T.w) c1 = T.w;
    if (r1 > T.h) r1 = T.h;
    if (c1 - c0 > (int)(sizeof rcol_a / sizeof rcol_a[0])) return 0;   /* the double code would cut the row */
    if (c0 >= c1 || r0 >= r1) return 1;
    {
        /* the double code's u and v of pixel (c0, r0) */
        double dx = c0 + 0.5 - cxo, dy = r0 + 0.5 - cyo;
        if (!dfixn(q->i00 * dx + q->i01 * dy + ox, 32, &U) || !dfixn(q->i10 * dx + q->i11 * dy + oy, 32, &V)) return 0;
    }
#endif
    if (__builtin_expect(rk_rec, 0)) {
        rk_c0 = c0; rk_r0 = r0; rk_cw = c1 - c0; rk_ch = r1 - r0;
        if (!(rk_canvas = (uint8_t *)calloc((size_t)rk_cw * rk_ch, 1))) { rk_fail = 1; return 1; }
    }
    g_st_rot += (unsigned long)(c1 - c0) * (r1 - r0);
    if (!idmap[255]) for (c = 0; c < 256; c++) idmap[c] = (uint8_t)c;
    if (mode == MODE_LUT) map = lut;
    else if (mode == MODE_MASK) { memset(maskmap, fixed, sizeof maskmap); map = maskmap; }
    nrow = r1 - r0;
    {
        /* source pixel (u0 + iu, v0 + iv) is src[iv * w + iu]; u0 >= tx and u1 <= tx + w (v alike), so
         * 0 <= iu < u1 - u0 stays inside the image */
        const unsigned nu = (unsigned)(iu1 - iu0), nv = (unsigned)(iv1 - iv0);
        const uint8_t *src = pix + (iv0 - ty) * w + (iu0 - tx);
        const int n = c1 - c0;
        /* u and v relative to (u0, v0) at the box's corners (affine: the extremes over the box) */
        const int64_t ru = U - ((int64_t)iu0 << 32), rv = V - ((int64_t)iv0 << 32);
        const int64_t ruc = ru + (int64_t)(n - 1) * q->d00, rvc = rv + (int64_t)(n - 1) * q->d10;
        const int64_t rur = (int64_t)(nrow - 1) * q->d01, rvr = (int64_t)(nrow - 1) * q->d11;
        int F = 24;                                    /* the walk's fraction bits (below) */
#define INL24(a, l) ((a) > -(l) && (a) < (l))
#define INB(l) (INL24(ru, l) && INL24(rv, l) && INL24(ruc, l) && INL24(rvc, l) && INL24(ru + rur, l) && INL24(rv + rvr, l) && \
                INL24(ruc + rur, l) && INL24(rvc + rvr, l))
        /* (6.30: a bigger sprite - Asgore's spear, 230 x 47 - in 9.23 .. 12.20 the same way: the margin below grows with
         * the rows and columns only, far below a unit at 2^-20; the 32.32 walk only past +-2046 units.  The usual 8.24
         * test first, with its constant) */
        int fits = INB((int64_t)126 << 32);
        while (!fits && F > 20) {
            F--;
            fits = INB(((int64_t)((1 << (31 - F)) - 2)) << 32);
        }
#undef INB
#undef INL24
        if (fits) {
            /* the whole box in 8.24 (32-bit): within +-126 of (u0, v0).  Steps rounded to 2^-24 (from the 32.32
             * steps: a second rounding) drift by under 0.502 units each, the start is off by under 1.04 units, so
             * a margin m24 >= rows + columns + 12 keeps a factor of 1.99 or more.  The walk is kept m24 above
             * the value: then floor is its integer part, and "within m24 of a whole number" is (uu & mask24) == 0. */
            uint32_t m24 = 64, mask24;
            int32_t ur, vr, U1, V1, ua, va;
            RowCols rcu, rcv;
            /* (the steps rounded to 2^-F from the 32.32 ones: for F = 24 the e.. of the memo, the same numbers) */
            const int32_t su = F == 24 ? q->e00 : (int32_t)((q->d00 + ((int64_t)1 << (31 - F))) >> (32 - F));
            const int32_t sv = F == 24 ? q->e10 : (int32_t)((q->d10 + ((int64_t)1 << (31 - F))) >> (32 - F));
            const int32_t sur = F == 24 ? q->e01 : (int32_t)((q->d01 + ((int64_t)1 << (31 - F))) >> (32 - F));
            const int32_t svr = F == 24 ? q->e11 : (int32_t)((q->d11 + ((int64_t)1 << (31 - F))) >> (32 - F));
            const uint32_t cap = (1u << (31 - F)) - 1;       /* 127 for 8.24 */
            /* Each row visits only its columns [ca, ce] where the walk's values lie in [0, U1) x [0, V1), U1 = the
             * source width in 2^-24 plus the 2 m24 band above a whole number (the walk's "near a whole number"
             * test; above 126 units no value reaches it).  Every column the old loop drew is in there: a pixel
             * with uu < 0 floors below the source, or (in that band) is near -1 or below, which the doubles
             * reject as well; uu >= U1 likewise lies at or above nu + 1 - 2^-18.  Inside, a pixel that is not
             * near a whole number has 0 <= uu >> 24 < nu (above nu << 24 it would be in the band), so no bounds
             * test is needed.  The values are linear in the column (the walk adds exactly su), so the set is
             * one interval, found from the last row's ends; the same pixels with the same values as before. */
            int ca = 0, ce = 0, k, span = 0;
            const uint8_t *lt = lut ? lut : idmap;
            const uint32_t *bs = bl_s, *bd = bl_d;
            const uint8_t *inv = G.inv565;
            static int *rowo;                                /* iv * w for the rows the walk can reach (made once) */
            RotWalk W;
            RotWalkA WA;
            while (m24 < (uint32_t)(n + nrow) + 12) m24 <<= 1;
            mask24 = ((1u << F) - 1) & ~(2 * m24 - 1);
            U1 = nu < cap ? (int32_t)(nu << F) + 2 * (int32_t)m24 : (int32_t)(cap << F);
            V1 = nv < cap ? (int32_t)(nv << F) + 2 * (int32_t)m24 : (int32_t)(cap << F);
            if (!rowo && !(rowo = (int *)malloc(2048 * sizeof *rowo))) return 0;   /* (the double code's) */
            {
                /* (round 12: the two row tables kept while the image's width and address stay - Asriel's twenty stars
                 * a frame are one image) */
                static int rowo_w = -1, rowo_n, rowp_w = -1, rowp_n;
                static const uint8_t *rowp_src;
                const int nr = (int)(nv < cap ? nv : cap);
                if (rowo_w != w || rowo_n < nr) {
                    for (k = 0, c = 0; k < nr; k++, c += w) rowo[k] = c;
                    rowo_w = w; rowo_n = nr;
                }
                if (rowp_src != src || rowp_w != w || rowp_n < nr) {
                    for (k = 0; k < nr; k++) rw_rowp[k] = src + rowo[k];
                    rowp_src = src; rowp_w = w; rowp_n = nr;
                }
            }
            W.su = su; W.sv = sv; W.mask = mask24; W.F = (unsigned)F; W.map = mode == MODE_DIRECT ? NULL : map; W.jt = NULL;
            WA.su = su; WA.sv = sv; WA.mask = mask24; WA.F = (unsigned)F; WA.bs = bs; WA.bd = bd; WA.lt = lt;
            /* (the alpha's map - the fixed colour's too: m[fixed << 8 | d] - for a blit with ~512 pixels or more of each
             * colour its image holds: a row costs 256 blends after 64 pixels went the long way, and turned sprites at
             * alpha mostly fade, a new alpha each frame - Glyde's glow, a 12 x 12 image at ~10 times its size, made
             * rows for ~150 pixels each) */
            WA.am = NULL;
            if (!opq && (long)n * nrow >= AM_MIN_AREA) {
                const uint32_t *um = gfx_used(g_blit_gid, pix, w, h);
                int nc = 0, q2;
                for (q2 = 0; q2 < 8; q2++) nc += __builtin_popcount(um[q2]);
                if ((long)n * nrow >= 512L * nc) WA.am = am_get(a256, (long)n * nrow);
            }
            WA.jt = 0;
            if (!opq && mode != MODE_ALPHA) { memset(maskmap, fixed, sizeof maskmap); WA.lt = maskmap; }
#ifndef ROT_CHECK
            {
                /* (round 13: three target pixels or more a source pixel along the rows - a magnified blit - by spans) */
                const uint32_t au_ = su < 0 ? 0u - (uint32_t)su : (uint32_t)su, av_ = sv < 0 ? 0u - (uint32_t)sv : (uint32_t)sv;
                span = !g_no_rotspan && (uint64_t)3 * (au_ > av_ ? au_ : av_) <= ((uint64_t)1 << F);
            }
#endif
#ifndef ROT_CHECK
            if (g_blit_gid >= 0 && g_blit_gid < gfx_static && n * nrow >= 4096 && !g_no_rotjump && !span) {
                /* (rot_walk24j: the image's distance field, the jumps' table for these steps) */
                const uint16_t *df = rot_dist_field(g_blit_gid, pix, w, h);
                if (df) {
                    uint8_t *const jt = rj_jt;
                    const uint32_t au = su < 0 ? (uint32_t)-(int64_t)su : (uint32_t)su, av = sv < 0 ? (uint32_t)-(int64_t)sv : (uint32_t)sv;
                    const uint64_t smax = au > av ? au : av;
                    uint64_t lim = 0;
                    const uint16_t *dsrc = df + (iv0 - ty) * w + (iu0 - tx);
                    unsigned j = 1;
                    int dd;
                    for (dd = 0; dd < 3; dd++) jt[dd] = 0;
                    for (dd = 3; dd < 64; dd++, lim += (uint64_t)1 << F) {
                        while (j < RJ_MAX && (uint64_t)j * smax <= lim) j++;      /* j - 1 <= (dd - 3) / S */
                        jt[dd] = (uint8_t)j;
                    }
                    for (j = 0; j <= RJ_MAX; j++) { rj_tsu[j] = (uint32_t)su * j; rj_tsv[j] = (uint32_t)sv * j; }
                    for (k = 0; k < (int)(nv < cap ? nv : cap); k++) rw_crow[k] = dsrc + rowo[k];
                    if (opq) { memcpy(rj_map, map, sizeof rj_map); W.jt = jt; }
                    else if (rdf_deep * 4 >= w * h) { memcpy(rj_map, WA.lt, sizeof rj_map); WA.jt = 1; }
                    /* (rot_walk24ja: for an image a quarter of whose pixels or more are 3 or more from one that is not 0 -
                     * Mettaton NEO's wings; a dense one, Glyde's glow, gains nothing by it) */
                }
            }
#endif
            ur = (int32_t)(ru >> (32 - F)) + (int32_t)m24;
            vr = (int32_t)(rv >> (32 - F)) + (int32_t)m24;
            rcols_init(&rcu, ur, su, sur, U1);
            rcols_init(&rcv, vr, sv, svr, V1);
#ifndef ROT_CHECK
            /* (a quarter or half turn: lines; ax 1: u by row, v by column; 2: v by row, u by column) */
            ax = 0;
            if (((su == 0 && svr == 0 && sv != 0 && sur != 0) || (sv == 0 && sur == 0 && su != 0 && svr != 0)) && nv <= 2048 && nu <= 2048 &&
                !g_no_rotaxis) {
                const int byu = su == 0;                         /* u by row */
                const int kc = byu ? 1 : 0;                      /* the columns' coordinate */
                const int32_t cs = byu ? sv : su;
                int32_t cv = byu ? vr : ur;                      /* (the same at every row: its step down the rows is 0) */
                /* only where a column or a row is next to a whole number: else the walk never stops (a small sprite's
                 * tables cost more than they spare - Glyde's shots) */
                {
                    int32_t t = cv, rr = byu ? ur : vr;
                    const int32_t rs = byu ? sur : svr;
                    for (k = 0; k < n && !ax; k++, t += cs) if (!((uint32_t)t & mask24)) ax = 1;
                    for (k = 0; k < nrow && !ax; k++, rr += rs) if (!((uint32_t)rr & mask24)) ax = 1;
                }
                if (ax) ax = byu ? 1 : 2;
                if (ax && !have_c) { cxo = x * g_xs + g_xo; cyo = y * g_ys + g_yo; have_c = 1; }
                if (ax && __builtin_expect(!q->dbl, 0)) rot_xf_need_dbl(q);
                ax_hr = -1;
                for (k = 0, c = -1; k < n && ax; k++, cv += cs) {
                    if ((uint32_t)cv & mask24) { axc[k].va = axc[k].vb = (int)((uint32_t)cv >> F); axc[k].t = 1 << 30; }
                    else if (ax_find(q, cxo, cyo, kc ? oy : ox, kc, 0, c0 + k, r0, r1 - 1, c, &axc[k].va, &axc[k].vb, &axc[k].t)) {
                        axc[k].va -= kc ? iv0 : iu0;
                        axc[k].vb -= kc ? iv0 : iu0;
                        if (axc[k].t < r1) c = axc[k].t;         /* (the next near column's hint) */
                    } else ax = 0;
                }
                if (ax) {
                    for (k = 0, c = 0; k < (int)nv; k++, c += w) ax_rowo[k] = c;
                    for (k = 0; k < nrow; k++) ax_head[k] = -1;
                    for (k = 0; k < n; k++) {
                        ax_set(k, axc[k].t > r0 ? axc[k].va : axc[k].vb, byu, src, nu, nv);
                        if (axc[k].t > r0 && axc[k].t < r1) { ax_next[k] = ax_head[axc[k].t - r0]; ax_head[axc[k].t - r0] = k; }
                    }
                }
            }
#endif
#define RIN(a, b) ((uint32_t)(a) < (uint32_t)U1 && (uint32_t)(b) < (uint32_t)V1)
            /* (ua, va): the walk's values at column ca of this row, (ue, ve) at column ce; the columns [ca, ce] where
             * both lie in [0, U1) x [0, V1) (rcols_get: the values are linear in the column, so the set is one interval) */
            uint8_t *dstr = rk_canvas ? rk_canvas : T.pix + r0 * T.w + c0;
            const int dsts = rk_canvas ? rk_cw : T.w;
            for (r = r0; r < r1; r++, ur += sur, vr += svr, dstr += dsts, rcols_next(&rcu), rcols_next(&rcv)) {
                uint8_t *const dst = dstr, *dp, *de;
                int32_t uu, vv;
#ifndef ROT_CHECK
                if (ax) for (k = ax_head[r - r0]; k >= 0; k = ax_next[k]) ax_set(k, axc[k].vb, ax == 1, src, nu, nv);
#endif
                ca = 0; ce = n - 1;
                if (!rcols_get(&rcu, n, &ca, &ce) || !rcols_get(&rcv, n, &ca, &ce) || ca > ce) {
#ifdef ROT_CHECK
                    for (c = 0; c < n; c++) ROTCHK(c0 + c, r, 0, 0, 0);   /* nothing of this row inside */
#endif
                    continue;
                }
                ua = ur + ca * su; va = vr + ca * sv;
#ifdef ROT_CHECK
                {
                    const int32_t ue = ur + ce * su, ve = vr + ce * sv;
                    for (c = 0; c < n; c++) if (c < ca || c > ce) ROTCHK(c0 + c, r, 0, 0, 0);   /* the doubles reject them */
                    if (!RIN(ua, va) || !RIN(ue, ve) || (ca > 0 && RIN(ua - su, va - sv)) || (ce + 1 < n && RIN(ue + su, ve + sv)))
                        fprintf(stderr, "ROT MISMATCH edge values\n");
                }
#endif
                uu = ua;
                vv = va;
                dp = dst + ca;
                de = dst + ce + 1;
#ifndef ROT_CHECK
                if (ax) {
                    /* the row's coordinate: one floor, or two split at a column (rt, of the box) */
                    const uint32_t rv_ = (uint32_t)(ax == 1 ? uu : vv);
                    int ra, rb, rt, sg;
                    if (rv_ & mask24) { ra = rb = (int)(rv_ >> F); rt = n; }
                    else if (ax_find(q, cxo, cyo, ax == 1 ? ox : oy, ax == 1 ? 0 : 1, 1, r, c0, c1 - 1, ax_hr, &ra, &rb, &rt)) {
                        ra -= ax == 1 ? iu0 : iv0;
                        rb -= ax == 1 ? iu0 : iv0;
                        if (rt < c1) ax_hr = rt;                     /* (the next near row's hint) */
                        rt -= c0;
                    } else goto ax_walk;
                    for (sg = 0; sg < 2; sg++) {
                        const int rf = sg ? rb : ra;
                        const int k0 = sg ? (rt > ca ? rt : ca) : ca, k1 = sg ? ce + 1 : (rt < ce + 1 ? rt : ce + 1);
                        int kk;
                        if (k0 >= k1) continue;
#ifdef UT_SELFCHECK
                        for (kk = k0; kk < k1; kk++) {
                            const int cf = r < axc[kk].t ? axc[kk].va : axc[kk].vb;
                            const int fu = ax == 1 ? rf : cf, fv = ax == 1 ? cf : rf;
                            int a2, b2, ok = rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c0 + kk, r, &a2, &b2);
                            SELFCHECK(ok == ((unsigned)fu < nu && (unsigned)fv < nv) && (!ok || (a2 - iu0 == fu && b2 - iv0 == fv)),
                                      "quarter-turn walk by lines");
                            SELFCHECK(ax == 1 ? axp[kk] == ((unsigned)cf < nv ? src + ax_rowo[cf] : ax_zero)
                                              : axi[kk] == ((unsigned)cf < nu ? cf : -1), "quarter-turn walk's columns");
                        }
#endif
                        if ((unsigned)rf >= (ax == 1 ? nu : nv)) continue;
#define AX_LOOP(STORE)                                                                                     \
                        if (ax == 1) {                                                                     \
                            const uint8_t *const *cp = axp;                                                \
                            for (kk = k0; kk < k1; kk++) {                                                 \
                                const uint8_t p = cp[kk][rf];                                              \
                                if (p) { uint8_t *const dp_ = dst + kk; STORE; }                           \
                            }                                                                              \
                        } else {                                                                           \
                            const uint8_t *srow = src + ax_rowo[rf];                                       \
                            const int *ci = axi;                                                           \
                            for (kk = k0; kk < k1; kk++) {                                                 \
                                const int cf = ci[kk];                                                     \
                                uint8_t p;                                                                 \
                                if (cf < 0) continue;                                                      \
                                p = srow[cf];                                                              \
                                if (p) { uint8_t *const dp_ = dst + kk; STORE; }                           \
                            }                                                                              \
                        }
                        if (opq) { AX_LOOP(*dp_ = map[p]) }
                        else if (mode == MODE_ALPHA) {
                            AX_LOOP({ uint32_t v_ = bs[lt[p]] + bd[*dp_];
                                      *dp_ = inv[blend_565(v_)]; })
                        } else {
                            const uint32_t fs = bs[fixed];
                            AX_LOOP({ uint32_t v_ = fs + bd[*dp_];
                                      *dp_ = inv[blend_565(v_)]; })
                        }
#undef AX_LOOP
                    }
                    continue;
                }
            ax_walk:
#endif
#define ROT_PX24(STORE)                                                                                    \
                for (; dp < de; dp++, uu += su, vv += sv) {                                                \
                    unsigned iu, iv;                                                                       \
                    uint8_t p;                                                                             \
                    if (!((uint32_t)uu & mask24) || !((uint32_t)vv & mask24)) {                            \
                        int a_, b_;                                                                        \
                        g_st_rotslow++;                                                                    \
                        if (!have_c) { cxo = x * g_xs + g_xo; cyo = y * g_ys + g_yo; have_c = 1; }         \
                        if (!ROT_PXW(c0 + (int)(dp - dst), r, uu, vv, &a_, &b_)) continue;              \
                        iu = (unsigned)(a_ - iu0);                                                         \
                        iv = (unsigned)(b_ - iv0);                                                         \
                        p = src[iv * w + iu];                                                              \
                    } else {                                                                               \
                        iu = (unsigned)uu >> F;                                                            \
                        iv = (unsigned)vv >> F;                                                            \
                        ROTCHK(c0 + (int)(dp - dst), r, iu < nu && iv < nv, iu, iv);                       \
                        p = src[rowo[iv] + iu];                                                            \
                    }                                                                                      \
                    if (p) STORE;                                                                          \
                }
                if (opq) {
                    /* (the walk in rot_walk24; a pixel near a whole number here, as ROT_PX24 does it) */
                    for (;;) {
                        unsigned iu, iv;
                        int a_, b_;
                        uint8_t p;
                        dp = span ? rot_walk24s(dp, de, &uu, &vv, &W) : W.jt ? rot_walk24j(dp, de, &uu, &vv, &W)
                                                                         : rot_walk24(dp, de, &uu, &vv, &W);
                        if (dp >= de) break;
                        g_st_rotslow++;
                        if (!have_c) { cxo = x * g_xs + g_xo; cyo = y * g_ys + g_yo; have_c = 1; }
                        if (ROT_PXW(c0 + (int)(dp - dst), r, uu, vv, &a_, &b_)) {
                            iu = (unsigned)(a_ - iu0);
                            iv = (unsigned)(b_ - iv0);
                            p = src[iv * w + iu];
                            if (p) *dp = map[p];
                        }
                        dp++;
                        uu += su;
                        vv += sv;
                    }
                }
#ifndef ROT_CHECK
                else {
                    /* (the walk in rot_walk24a; a pixel near a whole number here, as ROT_PX24 does it) */
                    const uint8_t *const blt = WA.lt;
                    for (;;) {
                        unsigned iu, iv;
                        int a_, b_;
                        uint8_t p;
                        dp = span ? rot_walk24as(dp, de, &uu, &vv, &WA) : WA.jt ? rot_walk24ja(dp, de, &uu, &vv, &WA)
                           : WA.am ? rot_walk24am(dp, de, &uu, &vv, &WA) : rot_walk24a(dp, de, &uu, &vv, &WA);
                        if (dp >= de) break;
                        g_st_rotslow++;
                        if (!have_c) { cxo = x * g_xs + g_xo; cyo = y * g_ys + g_yo; have_c = 1; }
                        if (ROT_PXW(c0 + (int)(dp - dst), r, uu, vv, &a_, &b_)) {
                            iu = (unsigned)(a_ - iu0);
                            iv = (unsigned)(b_ - iv0);
                            p = src[iv * w + iu];
                            if (p) {
                                const uint32_t v_ = bs[blt[p]] + bd[*dp];
                                *dp = inv[blend_565(v_)];
                            }
                        }
                        dp++;
                        uu += su;
                        vv += sv;
                    }
                }
#else
                else if (mode == MODE_ALPHA) {
                    ROT_PX24({ uint32_t v_ = bs[lt[p]] + bd[*dp];
                               *dp = inv[blend_565(v_)]; })
                } else {
                    const uint32_t fs = bs[fixed];
                    ROT_PX24({ uint32_t v_ = fs + bd[*dp];
                               *dp = inv[blend_565(v_)]; })
                }
#endif
#undef ROT_PX24
            }
#undef RIN
            return 1;
        }
        /* the 32.32 walk.  Each row visits only its columns [ca, ce] where the walk's values lie within RMRG of the
         * source rectangle (u in [iu0 - 2^-18, iu1 + 2^-18), v alike): every pixel the walk drew is in there - a pixel
         * outside has its integer part out of range and is not near a whole number, or is near one outside the
         * rectangle, which the doubles reject as well (the walk is within 2^-21 of the exact value).  The values are
         * linear in the column, so the set is one interval, found from the last row's ends as in the 8.24 walk; inside
         * it, every pixel as before.  (A long turned sprite - Asgore's spear, 230 x 47 - fills a small part of its
         * box: the walk tested ~6 of every 7 pixels for nothing) */
        {
            const int64_t su = q->d00, sv = q->d10, sur = q->d01, svr = q->d11;
            const int64_t ULO = (int64_t)((uint64_t)(int64_t)iu0 << 32) - RMRG, UHI = (int64_t)((uint64_t)(int64_t)iu1 << 32) + RMRG;
            const int64_t VLO = (int64_t)((uint64_t)(int64_t)iv0 << 32) - RMRG, VHI = (int64_t)((uint64_t)(int64_t)iv1 << 32) + RMRG;
            int64_t ua = U, va = V, ue = U, ve = V;
            int ca = 0, ce = 0;
            static int *rowo32;                              /* iv * w (no multiplication a pixel: imul is 9-38 clocks) */
            const int haverow = nv <= 2048 && (rowo32 || (rowo32 = (int *)malloc(2048 * sizeof *rowo32)));
            int *const ro32 = rowo32;                        /* (in a local: the loop below kept loading it) */
            if (haverow) for (c = 0; c < (int)nv; c++) ro32[c] = c * w;
#define RIN64(a, b) ((a) >= ULO && (a) < UHI && (b) >= VLO && (b) < VHI)
            for (r = r0; r < r1; r++, ua += sur, va += svr, ue += sur, ve += svr) {
                uint8_t *dst = rk_canvas ? rk_canvas + (r - r0) * rk_cw : T.pix + r * T.w + c0;
                int64_t uu, vv;
                int found = 0, dir = 0;
                for (;;) {
                    int du = 0, dv = 0, d;
                    if (ua < ULO) du = su > 0 ? 1 : su < 0 ? -1 : 2;
                    else if (ua >= UHI) du = su > 0 ? -1 : su < 0 ? 1 : 2;
                    if (va < VLO) dv = sv > 0 ? 1 : sv < 0 ? -1 : 2;
                    else if (va >= VHI) dv = sv > 0 ? -1 : sv < 0 ? 1 : 2;
                    if (!du && !dv) { found = 1; break; }
                    if (du == 2 || dv == 2 || (du && dv && du != dv)) break;
                    d = du ? du : dv;
                    if (dir && d != dir) break;
                    dir = d;
                    if (d > 0) { if (ca + 1 >= n) break; ca++; ua += su; va += sv; }
                    else { if (ca == 0) break; ca--; ua -= su; va -= sv; }
                }
                if (!found) {
#ifdef ROT_CHECK
                    for (c = 0; c < n; c++) ROTCHK(c0 + c, r, 0, 0, 0);
#endif
                    continue;
                }
                while (ca > 0 && RIN64(ua - su, va - sv)) { ca--; ua -= su; va -= sv; }
                if (ce < ca) { ce = ca; ue = ua; ve = va; }
                if (RIN64(ue, ve)) { while (ce + 1 < n && RIN64(ue + su, ve + sv)) { ce++; ue += su; ve += sv; } }
                else { do { ce--; ue -= su; ve -= sv; } while (!RIN64(ue, ve)); }
#ifdef ROT_CHECK
                for (c = 0; c < n; c++) if (c < ca || c > ce) ROTCHK(c0 + c, r, 0, 0, 0);
#endif
                uu = ua;
                vv = va;
                for (c = ca; c <= ce; c++, uu += su, vv += sv) {
                    unsigned iu, iv;
                    uint8_t p;
                    if ((uint32_t)((uint32_t)uu + RMRG) < 2 * RMRG || (uint32_t)((uint32_t)vv + RMRG) < 2 * RMRG) {
                        int a_, b_;
                        g_st_rotslow++;
                        if (!have_c) { cxo = x * g_xs + g_xo; cyo = y * g_ys + g_yo; have_c = 1; }
                        if (!rot_px(q, cxo, cyo, ox, oy, u0, v0, u1, v1, c0 + c, r, &a_, &b_)) continue;
                        iu = (unsigned)(a_ - iu0);
                        iv = (unsigned)(b_ - iv0);
                        p = src[iv * w + iu];
                    } else {
                        iu = (unsigned)((int32_t)(uu >> 32) - iu0);
                        iv = (unsigned)((int32_t)(vv >> 32) - iv0);
                        ROTCHK(c0 + c, r, iu < nu && iv < nv, iu, iv);
                        if (iu >= nu || iv >= nv) continue;
                        p = haverow ? src[ro32[iv] + iu] : src[iv * w + iu];
                    }
                    if (!p) continue;
                    if (opq) dst[c] = map[p];
                    else dst[c] = blend_sum(bl_s[mode == MODE_ALPHA ? (lut ? lut[p] : p) : fixed] + bl_d[dst[c]]);
                }
            }
#undef RIN64
        }
    }
    return 1;
}
#undef u0
#undef v0
#undef u1
#undef v1
#undef x
#undef y
#undef ox
#undef oy
#undef xs
#undef ys
#undef rot
/* ---- Round 12: turned pictures kept, exactly.  Which target pixels a turned blit draws, and which source pixel each one
 * shows, is a function of the blit's numbers alone: the image (a static one: its gid and the address of its pixels - a
 * gid's pixels never change, a reloaded image is the same pixels, at the same address or not), its place in the source
 * (w, h, tx, ty) and the source rectangle, x, y, ox, oy, xs, ys, rot, the view's g_xs, g_ys, g_xo, g_yo and the target's
 * size.  blit_rot_walk draws exactly the double code's pixels (blit_image_q), whose every decision is made from those
 * values; the mode, the colour table, the fixed colour and the alpha change only what a drawn pixel becomes - the walk's
 * store, which reads the source pixel and the target pixel there.  So for the same bits of all of those numbers a picture
 * kept as runs of target pixels with their source pixels - the walk's own output, recorded with the identity map on a
 * canvas cleared to 0 (a source pixel 0 is never drawn) - draws the same pixels when each is stored as the walk stores
 * it (rk_draw: map, blend or fixed colour, each target pixel once).
 * Moved by whole pixels: the double code's pixel (c, r) depends on x, y and the view's offset only through dx = c + 0.5 -
 * cxo and dy = r + 0.5 - cyo, cxo = x g_xs + g_xo, cyo alike.  Where x, y, g_xo, g_yo are multiples of 2^-20 below 2^20
 * and g_xs, g_ys powers of two from 1/4 to 4 (rk_trans), cxo and cyo are exact multiples of 2^-24 below 2^25 and every
 * dx, dy exact too (below 2^26: 50 bits): a blit whose cxo, cyo differ from another's by whole numbers (kx, ky) - the same
 * fractions, every other number the same - computes for pixel (c + kx, r + ky) the same dx, dy, so the same source pixel
 * or none, as the other for (c, r).  Its picture is the other's moved by (kx, ky) - where the other's was drawn whole
 * (its box inside the target: rk_clipped 0), clipped to the target as the double code's box is.
 * Kept when the same numbers come again (asked for once before), at most RK_N pictures and RK_BYTES bytes, the oldest
 * given back first.  (Sans's Gaster Blasters hold their place and turn while they charge and fly off along their beam by
 * whole pixels: two thirds of their turned blits were the frame before's - each skull ~2400 pixels walked at ~18
 * instructions, and at a quarter turn the floors of the pixels next to a whole number found again from the double code's
 * values, ~400 instructions each without a 387.) */
#define RK_N 8
#define RK_K 20
#define RK_BYTES (48 * 1024)
typedef struct {
    uint64_t key[RK_K];
    uint32_t h;                         /* rk_qhash of the numbers (0: an empty entry) */
    int nrun, npx;
    int kx, ky, shift;                  /* cxo, cyo's whole parts when kept (rk_trans); shift: drawn whole, may be moved */
    unsigned lru;
    int16_t *run;                       /* per run: target row, column, length */
    uint8_t *px;                        /* the runs' source pixels (none 0) */
} RotKeep;
static RotKeep *rkeep;                  /* [RK_N], made at the first use */
static long rk_bytes;
static unsigned rk_clock, rk_seen_n;
static uint32_t rk_seen_h[16];          /* the last blits not kept (rk_qhash) */
static uint32_t rk_big_h[8];            /* the last numbers whose picture was too big to keep: walked at once */
static unsigned rk_big_n;
static int rk_big;                      /* (rk_store: the picture was too big) */
int g_no_rotkeep;                       /* test switch -norotkeep */
int g_no_rotshift;                      /* test switch -norotshift: kept pictures not moved (the exact numbers only) */
unsigned long g_st_rk_hit, g_st_rk_rec, g_st_rk_big; /* (statistics) blits drawn from a kept picture, pictures kept, too big */
static void rk_drop(RotKeep *e) {
    rk_bytes -= (long)e->nrun * 6 + e->npx;
    free(e->run);
    e->run = NULL; e->px = NULL; e->h = 0; e->nrun = e->npx = 0;
}
static size_t rk_release(size_t bytes) {
    size_t done = 0;
    int i;
    for (i = 0; rkeep && i < RK_N && done < bytes; i++)
        if (rkeep[i].h) { done += (size_t)rkeep[i].nrun * 6 + rkeep[i].npx; rk_drop(&rkeep[i]); }
    return done;
}
/* v 2^24 (*out), if v is a multiple of 2^-20 below 2^20 in size (or a zero) */
static int dfix24x(double v, int64_t *out) {
    const uint64_t b = dbits(v);
    const int e = (int)((b >> 52) & 0x7FF), sh = 1051 - e;   /* v 2^24 = m 2^-sh, sh > 8 below 2^20 */
    uint64_t m;
    if (!(b << 1)) { *out = 0; return 1; }
    if (e < 1023 - 30 || e >= 1023 + 20) return 0;
    m = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);
    if (m & ((1ull << (sh + 4)) - 1)) return 0;              /* v 2^20 = m 2^-(sh + 4) whole (sh + 4 <= 62) */
    *out = (int64_t)(m >> sh);
    if (b >> 63) *out = -*out;
    return 1;
}
/* cxo, cyo exact (above): their whole parts and fractions (2^-24) */
static int rk_trans(const BlitArgs *restrict ba, int *kx, int *ky, uint32_t *fx, uint32_t *fy) {
    int64_t X, Y, GX, GY;
    int kgx, kgy, nx, ny;
    if (!dpow2(g_xs, &kgx, &nx) || !dpow2(g_ys, &kgy, &ny) || nx || ny || !dfix24x(ba->x, &X) || !dfix24x(ba->y, &Y) ||
        !dfix24x(g_xo, &GX) || !dfix24x(g_yo, &GY))
        return 0;
    /* (X, Y multiples of 16: scaled by 2^-2 .. 2^2 exactly) */
    X = (kgx >= 0 ? (int64_t)((uint64_t)X << kgx) : X >> -kgx) + GX;
    Y = (kgy >= 0 ? (int64_t)((uint64_t)Y << kgy) : Y >> -kgy) + GY;
    *kx = (int)(X >> 24); *fx = (uint32_t)X & 0xFFFFFFu;
    *ky = (int)(Y >> 24); *fy = (uint32_t)Y & 0xFFFFFFu;
    return 1;
}
/* a hash of the numbers that change from blit to blit (the image's address, the source rectangle's corner, x and y or
 * cxo and cyo's fractions, rot, xs, ys): the whole key is made and compared only where it matches (a swarm of turning
 * sprites - Asriel's stars - never comes again) */
static uint32_t rk_qhash(const uint8_t *pix, const double *uv, const BlitArgs *restrict ba, int tr, uint32_t fx, uint32_t fy) {
    uint32_t h = (uint32_t)(uintptr_t)pix * 0x9E3779B1u;
    h = (h ^ DBL_HI(&uv[0]) ^ DBL_HI(&uv[1]) * 0x85EBCA77u) * 0x9E3779B1u;
    if (tr) h = (h ^ fx ^ fy * 0x85EBCA77u) * 0x9E3779B1u;
    else {
        h = (h ^ DBL_LO(&ba->x) ^ DBL_HI(&ba->x) * 0x85EBCA77u) * 0x9E3779B1u;
        h = (h ^ DBL_LO(&ba->y) ^ DBL_HI(&ba->y) * 0x85EBCA77u) * 0x9E3779B1u;
    }
    h = (h ^ DBL_LO(&ba->rot) ^ DBL_HI(&ba->rot) * 0x85EBCA77u) * 0x9E3779B1u;
    h = (h ^ DBL_LO(&ba->xs) ^ DBL_HI(&ba->ys) * 0x85EBCA77u) * 0x9E3779B1u;
    return h | 1;
}
/* the whole key: every number the picture depends on (with rk_trans: cxo and cyo's fractions instead of x, y, g_xo, g_yo) */
static void rk_key(uint64_t *k, const uint8_t *pix, int w, int h, int tx, int ty, const double *uv, const BlitArgs *restrict ba,
                   int tr, uint32_t fx, uint32_t fy) {
    k[0] = (uint64_t)(uintptr_t)pix;
    k[1] = (uint64_t)(uint32_t)g_blit_gid | (uint64_t)(uint32_t)w << 32;
    k[2] = (uint64_t)(uint32_t)h | (uint64_t)(uint32_t)tx << 32;
    k[3] = (uint64_t)(uint32_t)ty | (uint64_t)(uint32_t)T.w << 32 | (uint64_t)(uint32_t)T.h << 44;
    k[4] = dbits(uv[0]); k[5] = dbits(uv[1]); k[6] = dbits(uv[2]); k[7] = dbits(uv[3]);
    k[8] = tr ? fx | (uint64_t)fy << 32 : dbits(ba->x);
    k[9] = tr ? 0 : dbits(ba->y);
    k[10] = dbits(ba->ox); k[11] = dbits(ba->oy);
    k[12] = dbits(ba->xs); k[13] = dbits(ba->ys); k[14] = dbits(ba->rot);
    k[15] = dbits(g_xs); k[16] = dbits(g_ys);
    k[17] = tr ? 0 : dbits(g_xo);
    k[18] = tr ? 0 : dbits(g_yo);
    k[19] = (uint64_t)tr;
}
/* 1 if these numbers were asked for before, by their hash (then they are kept now); else they are remembered */
static int rk_seen(uint32_t h) {
    int i;
    for (i = 0; i < 16; i++) if (rk_seen_h[i] == h) { rk_seen_h[i] = 0; return 1; }
    rk_seen_h[rk_seen_n++ & 15] = h;
    return 0;
}
/* the canvas's drawn pixels as runs (rk_canvas NULL: nothing drawn), kept: the entry, or NULL (too big, no memory) */
static RotKeep *rk_store(const uint64_t *k, uint32_t h) {
    int nrun = 0, npx = 0, i, j, c;
    long need;
    RotKeep *e = NULL;
    uint8_t *buf = NULL;
    if (rk_canvas)
        for (j = 0; j < rk_ch; j++) {
            const uint8_t *row = rk_canvas + j * rk_cw;
            for (c = 0; c < rk_cw; ) {
                if (!row[c]) { c++; continue; }
                nrun++;
                while (c < rk_cw && row[c]) { c++; npx++; }
            }
        }
    need = (long)nrun * 6 + npx;
    if (need > RK_BYTES / 2) { rk_big = 1; return NULL; }
    for (;;) {
        RotKeep *o = NULL;
        for (i = 0; i < RK_N; i++) {
            if (!rkeep[i].h) { if (!e) e = &rkeep[i]; continue; }
            if (!o || rkeep[i].lru < o->lru) o = &rkeep[i];
        }
        if (e && rk_bytes + need <= RK_BYTES) break;
        if (!o) return NULL;
        rk_drop(o);
        e = NULL;
    }
    if (need && !(buf = (uint8_t *)malloc((size_t)need))) return NULL;
    e->run = (int16_t *)buf;
    e->px = buf ? buf + (size_t)nrun * 6 : NULL;
    nrun = npx = 0;
    if (rk_canvas)
        for (j = 0; j < rk_ch; j++) {
            const uint8_t *row = rk_canvas + j * rk_cw;
            for (c = 0; c < rk_cw; ) {
                if (!row[c]) { c++; continue; }
                e->run[3 * nrun] = (int16_t)(rk_r0 + j);
                e->run[3 * nrun + 1] = (int16_t)(rk_c0 + c);
                i = c;
                while (c < rk_cw && row[c]) e->px[npx++] = row[c++];
                e->run[3 * nrun + 2] = (int16_t)(c - i);
                nrun++;
            }
        }
    e->nrun = nrun; e->npx = npx;
    memcpy(e->key, k, sizeof e->key);
    e->h = h;
    e->lru = ++rk_clock;
    rk_bytes += need;
    return e;
}
/* a kept picture drawn, moved by (dx, dy) and clipped to the target: each pixel as blit_rot_walk's store makes it (opaque
 * modes: map[p] - the pixel, the colour table's, the fixed colour; alpha: bl_s of lt[p] - lut's or the pixel - plus bl_d
 * of the target, through inv565; the fixed colour at alpha: bl_s[fixed] plus bl_d of the target) */
static void rk_draw(const RotKeep *e, int dx, int dy, int mode, const uint8_t *lut, uint8_t fixed) {
    const uint8_t *sp = e->px, *const inv = G.inv565;
    const uint32_t *const bs = bl_s, *const bd = bl_d;
    int i, k;
    for (i = 0; i < e->nrun; i++) {
        const int r = e->run[3 * i] + dy, len = e->run[3 * i + 2];
        int c = e->run[3 * i + 1] + dx, n = len;
        const uint8_t *s2 = sp;
        uint8_t *d;
        sp += len;
        if ((unsigned)r >= (unsigned)T.h) continue;
        if (c < 0) { n += c; s2 -= c; c = 0; }
        if (c + n > T.w) n = T.w - c;
        if (n <= 0) continue;
        d = T.pix + r * T.w + c;
        switch (mode) {
        case MODE_DIRECT: memcpy(d, s2, (size_t)n); break;
        case MODE_LUT: for (k = 0; k < n; k++) d[k] = lut[s2[k]]; break;
        case MODE_MASK: memset(d, fixed, (size_t)n); break;
        case MODE_ALPHA:
            for (k = 0; k < n; k++) {
                const uint32_t v_ = bs[lut ? lut[s2[k]] : s2[k]] + bd[d[k]];
                d[k] = inv[blend_565(v_)];
            }
            break;
        default: {
            const uint32_t fs = bs[fixed];
            for (k = 0; k < n; k++) {
                const uint32_t v_ = fs + bd[d[k]];
                d[k] = inv[blend_565(v_)];
            }
        }
        }
    }
}
#ifdef UT_SELFCHECK
/* (self-check) the walk's picture for these numbers, recorded again, against the kept one moved by (dx, dy) */
static void rk_check(const RotKeep *e, int dx, int dy, const uint8_t *pix, int w, int h, int tx, int ty, const double *uv,
                     const BlitArgs *restrict ba) {
    int same = 1, i, c, j, n2 = 0, cnt = 0, r;
    rk_rec = 1; rk_fail = 0; rk_canvas = NULL;
    r = blit_rot_walk(pix, w, h, tx, ty, uv, ba, MODE_DIRECT, NULL, 0, 256);
    rk_rec = 0;
    if (r && !rk_fail) {
        for (i = 0; i < e->nrun && same; i++) {
            const int rr = e->run[3 * i] + dy;
            for (c = 0; c < e->run[3 * i + 2]; c++) {
                const int cc = e->run[3 * i + 1] + dx + c;
                if ((unsigned)rr >= (unsigned)T.h || (unsigned)cc >= (unsigned)T.w) continue;
                cnt++;
                same &= rk_canvas && rr - rk_r0 >= 0 && rr - rk_r0 < rk_ch && cc - rk_c0 >= 0 && cc - rk_c0 < rk_cw &&
                        rk_canvas[(rr - rk_r0) * rk_cw + cc - rk_c0] == e->px[n2 + c];
            }
            n2 += e->run[3 * i + 2];
        }
        if (rk_canvas) for (j = 0; j < rk_cw * rk_ch; j++) cnt -= rk_canvas[j] != 0;
        SELFCHECK(same && cnt == 0, "kept turned picture");
    }
    free(rk_canvas);
    rk_canvas = NULL;
}
#endif
/* blit_rot_walk, or the picture it drew for the same numbers before: the same pixels */
static int blit_rot_dda(const uint8_t *pix, int w, int h, int tx, int ty, const double *uv, const BlitArgs *restrict ba,
                        int mode, const uint8_t *lut, uint8_t fixed, int a256) {
    uint64_t k[RK_K];
    uint32_t hh, fx = 0, fy = 0;
    RotKeep *e = NULL;
    int r, i, tr, kx = 0, ky = 0;
    /* (not for an image below 1024 pixels: Asriel's stars, twenty 39 x 21 a frame that never come again, paid ~450
     * instructions each for the asking - a kept small picture spares little) */
    if (g_blit_gid < 0 || g_blit_gid >= gfx_static || T.pix != g_screen.pix || g_no_rotkeep || w * h < 1024 || T.w > 2048 ||
        T.h > 2048)
        return blit_rot_walk(pix, w, h, tx, ty, uv, ba, mode, lut, fixed, a256);
    if (!rkeep && !(rkeep = (RotKeep *)calloc(RK_N, sizeof *rkeep))) { g_no_rotkeep = 1; return blit_rot_walk(pix, w, h, tx, ty, uv, ba, mode, lut, fixed, a256); }
    tr = !g_no_rotshift && rk_trans(ba, &kx, &ky, &fx, &fy);
    hh = rk_qhash(pix, uv, ba, tr, fx, fy);
    for (i = 0; i < RK_N; i++)
        if (rkeep[i].h == hh) {
            if (!e) rk_key(k, pix, w, h, tx, ty, uv, ba, tr, fx, fy);
            e = &rkeep[i];
            if (!memcmp(e->key, k, sizeof k) && (!tr || e->shift || (e->kx == kx && e->ky == ky))) break;
        }
    if (i < RK_N) {
        const int dx = tr ? kx - e->kx : 0, dy = tr ? ky - e->ky : 0;
        e->lru = ++rk_clock;
#ifdef UT_SELFCHECK
        rk_check(e, dx, dy, pix, w, h, tx, ty, uv, ba);
#endif
        g_st_rk_hit++;
        rk_draw(e, dx, dy, mode, lut, fixed);
        return 1;
    }
    /* (numbers whose picture was too big to keep are walked at once: recorded again, it would be walked twice every
     * other time they come) */
    for (i = 0; i < 8; i++) if (rk_big_h[i] == hh) return blit_rot_walk(pix, w, h, tx, ty, uv, ba, mode, lut, fixed, a256);
    if (!rk_seen(hh)) return blit_rot_walk(pix, w, h, tx, ty, uv, ba, mode, lut, fixed, a256);
    if (!e) rk_key(k, pix, w, h, tx, ty, uv, ba, tr, fx, fy);
    rk_rec = 1; rk_fail = 0; rk_clipped = 0; rk_canvas = NULL;
    r = blit_rot_walk(pix, w, h, tx, ty, uv, ba, MODE_DIRECT, NULL, 0, 256);
    rk_rec = 0;
    rk_big = 0;
    e = r && !rk_fail ? rk_store(k, hh) : NULL;
    if (rk_big) { rk_big_h[rk_big_n++ & 7] = hh; g_st_rk_big++; }
    free(rk_canvas);
    rk_canvas = NULL;
    if (!r) return 0;                   /* (declined: the double code, as without the picture) */
    if (e) {
        /* (moved only where it was drawn whole, and narrow enough that the double code's box - at most one column
         * wider at each end where its corners' roundings differ - is never cut at 640 columns) */
        e->kx = kx; e->ky = ky; e->shift = tr && !rk_clipped && rk_cw <= 638;
        g_st_rk_rec++;
        rk_draw(e, 0, 0, mode, lut, fixed);
        return 1;
    }
    return blit_rot_walk(pix, w, h, tx, ty, uv, ba, mode, lut, fixed, a256);
}
/* ---- Scenery: Reduced (g_lite): a turned sprite of a decorating object drawn from a kept picture.  Asgore's held spear
 * (obj_asgorespear: a Create and a Draw event only, nothing collides with it) is five turned blits a frame whose angle
 * sways by a few thousandths of a degree every frame - the walk drew ~12000 pixels of it anew each time (~20 ms of a 386's
 * frame, with or without a 387).  With -lite its blits are drawn at the angle rounded to 1/4 degree and with their
 * centre on a whole target pixel (at most half a pixel at the spear's tip, half a pixel in place): the same angle then
 * holds for several frames, and the picture drawn at it is kept (the walk's pixels on a canvas cleared to 0 - and once
 * more cleared to 255 where the colour map can give 0 - as runs) and put at the centre's place: the walk's pixels move
 * whole with a whole shift of the centre.  The game is the same; only the spear's picture is the rounded one.  A picture
 * is kept only when the same blit was asked for in the frame before (a turning hand or a swinging spear draws at once,
 * rounded; with the two frames before asked for instead, the held spear lost a kept frame in eight: +1.5 ms). */
static uint8_t *g_lite_turnkeep;           /* by object: its turned blits rounded and kept (NULL: not with -lite) */
typedef struct {
    int used;
    uint64_t key[12];                      /* pix, w h tx ty, u0 v0 u1 v1, ox oy, xs ys, rot (rounded), g_xs g_ys, mode col */
    int x0, y0, bw, bh;                    /* the canvas's corner relative to the centre's pixel, its size */
    int nrun, npx;
    int16_t *run;                          /* per run: row, column, length (relative to the canvas) */
    uint8_t *px;                           /* the runs' pixels */
    unsigned lru;
} TurnKeep;
#define TK_N 6
static TurnKeep tkeep[TK_N];
static unsigned tk_clock;
/* Round 10: the everyday bodies' larger turns (the Royal Guards' falchions at about 30 degrees, Pyrope's feet swinging
 * up to 40: small sprites whose angle moves a degree or more a frame, and comes back every few seconds) at whole
 * degrees, kept at the first drawing in a table of their own (turnkeep_wants 2): a few dozen pictures of a few hundred
 * bytes, at most TK2_BYTES in all (the oldest dropped first; a picture larger than that is drawn at once) */
#define TK2_N 64
#define TK2_BYTES (96 * 1024)
static TurnKeep *tk2;                      /* [TK2_N], made at the first use (9 KB that 8 MB PCs keep for the game) */
static long tk2_bytes;
static long tk_bytes(const TurnKeep *e) { return e->used ? (long)e->nrun * 6 + e->npx : 0; }
static size_t tk2_release(size_t bytes) {
    size_t done = 0;
    int i;
    for (i = 0; tk2 && i < TK2_N && done < bytes; i++)
        if (tk2[i].used) {
            done += (size_t)tk_bytes(&tk2[i]);
            tk2_bytes -= tk_bytes(&tk2[i]);
            free(tk2[i].run); free(tk2[i].px); tk2[i].run = NULL; tk2[i].px = NULL; tk2[i].used = 0;
        }
    return done;
}
#define TK_SEEN 8
static uint64_t tk_seen[TK_SEEN][12];       /* keys asked for lately and not kept (a spear's five blits a frame) */
static uint32_t tk_seen_f[TK_SEEN];         /* the frame each was asked in (+1: 0 an empty entry) */
static uint8_t tk_seen_run[TK_SEEN];        /* in how many frames in a row */
static unsigned tk_seen_n;
extern int g_lite;
static int turnkeep_wants(int obj) {
    if (!g_lite_turnkeep) {
        int o;
        g_lite_turnkeep = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
        if ((o = find_object("obj_asgorespear")) >= 0) g_lite_turnkeep[o] = 1;
        /* (spec 089 c: Undyne the Undying's body - pictures only, decoration: its hair, torso and trousers turn by a few
         * degrees that hold for frames at a quarter degree.  Muffet's and Mettaton EX's bodies were slower so: their
         * angles move on every frame) */
        if ((o = find_object("obj_undynex_body")) >= 0) g_lite_turnkeep[o] = 1;
        /* (round 10: the Royal Guards' and Pyrope's bodies - whole degrees, tk2) */
        if ((o = find_object("obj_barabody")) >= 0) g_lite_turnkeep[o] = 2;
        if ((o = find_object("obj_pyropebody")) >= 0) g_lite_turnkeep[o] = 2;
    }
    return (unsigned)obj < (unsigned)G.nobj ? g_lite_turnkeep[obj] : 0;
}
/* 1: drawn (the rounded blit, kept or at once); 0: the blit as usual */
static int turnkeep_draw(const uint8_t *pix, int w, int h, int tx, int ty, const double *uv, const BlitArgs *restrict ba,
                         int mode, const uint8_t *lut, uint8_t fixed, int a256, int tw) {
    TurnKeep *tab;
    const int tn = tw == 2 ? TK2_N : TK_N;
    BlitArgs b2;
    double rq, cx, cy;
    int ix, iy, k, i, kgx, kgy, ngx, ngy;
    uint64_t key[12];
    TurnKeep *e = NULL;
    if (a256 != 256 || !(mode == MODE_DIRECT || mode == MODE_LUT || mode == MODE_MASK) || g_null_render || dr_dry ||
        flowey_row_step() != 1 || !dpow2(g_xs, &kgx, &ngx) || !dpow2(g_ys, &kgy, &ngy) || ngx || ngy)
        return 0;
    if (!(ba->rot > -1e6 && ba->rot < 1e6) || !(ba->x > -1e5 && ba->x < 1e5) || !(ba->y > -1e5 && ba->y < 1e5)) return 0;
    if (tw == 2 && !tk2 && !(tk2 = (TurnKeep *)calloc(TK2_N, sizeof(TurnKeep)))) return 0;   /* (the blit as usual) */
    tab = tw == 2 ? tk2 : tkeep;
    rq = tw == 2 ? floor(ba->rot + 0.5) : floor(ba->rot * 4 + 0.5) / 4;
    cx = ba->x * g_xs + g_xo;
    cy = ba->y * g_ys + g_yo;
    ix = (int)floor(cx + 0.5);
    iy = (int)floor(cy + 0.5);
    b2 = *ba;
    b2.rot = rq;
    key[0] = (uint64_t)(uintptr_t)pix; key[1] = (uint64_t)(uint32_t)w << 32 | (uint32_t)h;
    key[2] = (uint64_t)(uint32_t)tx << 32 | (uint32_t)ty;
    key[3] = dbits(uv[0]) ^ dbits(uv[1]) * 3; key[4] = dbits(uv[2]) ^ dbits(uv[3]) * 3;
    key[5] = dbits(ba->ox) ^ dbits(ba->oy) * 3; key[6] = dbits(ba->xs); key[7] = dbits(ba->ys); key[8] = dbits(rq);
    key[9] = dbits(g_xs) ^ dbits(g_ys) * 3; key[10] = (uint64_t)(uint32_t)mode << 32 | ba->col; key[11] = fixed;
    for (i = 0; i < tn; i++)
        if (tab[i].used && tab[i].key[8] == key[8] && !memcmp(tab[i].key, key, sizeof key)) { e = &tab[i]; break; }
    if (!e) {
        extern uint32_t g_frame;
        int twice = tw == 2;
        for (i = 0; i < TK_SEEN && tw != 2; i++)
            if (tk_seen_f[i] && !memcmp(tk_seen[i], key, sizeof key)) {
                /* asked for in the frame before too (a held spear, not a turning hand): kept from now on */
                if (tk_seen_f[i] == g_frame) { if (tk_seen_run[i] < 255) tk_seen_run[i]++; }   /* (frame + 1 - 1) */
                else if (tk_seen_f[i] != g_frame + 1) tk_seen_run[i] = 1;
                tk_seen_f[i] = g_frame + 1;
                twice = tk_seen_run[i] >= 2;
                break;
            }
        if (i == TK_SEEN && tw != 2) {
            i = tk_seen_n++ % TK_SEEN;
            memcpy(tk_seen[i], key, sizeof key);
            tk_seen_f[i] = g_frame + 1;
            tk_seen_run[i] = 1;
        }
        if (twice) {
            /* the corners' reach from the centre, at the rounded angle (its doubles: -lite, once a picture) */
            const double rad = rq * M_PI / 180.0, ca = cos(rad), sa = sin(rad);
            const double m00 = ca * ba->xs * g_xs, m01 = sa * ba->ys * g_xs, m10 = -sa * ba->xs * g_ys, m11 = ca * ba->ys * g_ys;
            double mnx = 0, mxx = 0, mny = 0, mxy = 0;
            int c, x0, y0, bw, bh, j, nrun = 0, npx = 0, one;
            uint8_t *ca_, *cb_;
            Target st = T;
            const double sxo = g_xo, syo = g_yo;
            const int sgc = gc_on;
            for (c = 0; c < 4; c++) {
                const double du = (c & 1 ? uv[2] : uv[0]) - ba->ox, dv = (c & 2 ? uv[3] : uv[1]) - ba->oy;
                const double px = m00 * du + m01 * dv, py = m10 * du + m11 * dv;
                if (!c || px < mnx) mnx = px;
                if (!c || px > mxx) mxx = px;
                if (!c || py < mny) mny = py;
                if (!c || py > mxy) mxy = py;
            }
            if (!(mnx > -2000 && mxx < 2000 && mny > -2000 && mxy < 2000)) return 0;
            x0 = (int)floor(mnx) - 3; y0 = (int)floor(mny) - 3;
            bw = (int)ceil(mxx) + 4 - x0; bh = (int)ceil(mxy) + 4 - y0;
            if (bw <= 0 || bh <= 0 || bw > 2048 || bh > 2048 || (long)bw * bh > 160000) return 0;
            {
                /* one canvas when no drawn pixel can be 0 (the map gives none: then 0 is "not drawn") */
                int z = mode == MODE_MASK ? fixed == 0 : 0;
                if (mode == MODE_LUT) {
                    /* (the indices the image holds: a tint table is made only there, the rest may be 0 - tint_fill) */
                    const uint32_t *um = gfx_used(g_blit_gid, pix, w, h);
                    for (j = 1; j < 256 && !z; j++) if ((um[j >> 5] >> (j & 31)) & 1) z = lut[j] == 0;
                }
                one = !z;
            }
            ca_ = (uint8_t *)malloc((size_t)bw * bh * (one ? 1 : 2));
            if (!ca_) return 0;
            cb_ = one ? NULL : ca_ + (size_t)bw * bh;
            memset(ca_, 0, (size_t)bw * bh);
            if (cb_) memset(cb_, 0xFF, (size_t)bw * bh);
            /* the blit at centre (-x0, -y0) of the canvas: x 0, the view's offset that whole number */
            b2.x = 0; b2.y = 0;
            gc_on = 0;
            T.w = bw; T.h = bh;
            g_xo = -x0; g_yo = -y0;
            T.pix = ca_;
            k = blit_rot_dda(pix, w, h, tx, ty, uv, &b2, mode, lut, fixed, a256);
            if (k && cb_) { T.pix = cb_; k = blit_rot_dda(pix, w, h, tx, ty, uv, &b2, mode, lut, fixed, a256); }
            T = st;
            g_xo = sxo; g_yo = syo;
            gc_on = sgc;
            if (!k) { free(ca_); return 0; }
            /* the runs of the drawn pixels (the same in both canvases) */
#define TK_DRAWN(q) (cb_ ? ca_[q] == cb_[q] : ca_[q] != 0)
            /* (one canvas: the empty space passed four pixels at a time - most of a turned spear's box) */
#define TK_SKIP(row) do { if (!cb_) while (c + 4 <= bw && !*(const u32u *)((row) + c)) c += 4; } while (0)
            for (j = 0; j < bh; j++)
                for (c = 0; c < bw; ) {
                    TK_SKIP(ca_ + j * bw);
                    if (c >= bw) break;
                    if (!TK_DRAWN(j * bw + c)) { c++; continue; }
                    i = c;
                    while (c < bw && TK_DRAWN(j * bw + c)) c++;
                    nrun++;
                    npx += c - i;
                }
            {
                TurnKeep *v = &tab[0];
                int16_t *rr;
                uint8_t *pp;
                const long need = (long)nrun * 6 + npx;
                if (tw == 2) {
                    /* (the oldest dropped until it fits; too large a picture is not kept) */
                    if (need > TK2_BYTES) { free(ca_); goto at_once; }
                    while (tk2_bytes + need > TK2_BYTES) {
                        TurnKeep *o = NULL;
                        for (i = 0; i < TK2_N; i++) if (tk2[i].used && (!o || tk2[i].lru < o->lru)) o = &tk2[i];
                        if (!o) break;
                        tk2_bytes -= tk_bytes(o);
                        free(o->run); free(o->px); o->run = NULL; o->px = NULL; o->used = 0;
                    }
                }
                rr = (int16_t *)malloc(sizeof(int16_t) * 3 * (size_t)(nrun ? nrun : 1));
                pp = (uint8_t *)malloc((size_t)(npx ? npx : 1));
                if (!rr || !pp) { free(rr); free(pp); free(ca_); return 0; }
                for (i = 1; i < tn; i++) if (!tab[i].used || (tab[v - tab].used && tab[i].lru < v->lru)) v = &tab[i];
                if (tw == 2) tk2_bytes -= tk_bytes(v);
                free(v->run); free(v->px);
                v->run = rr; v->px = pp; v->nrun = nrun; v->npx = npx;
                nrun = npx = 0;
                for (j = 0; j < bh; j++)
                    for (c = 0; c < bw; ) {
                        TK_SKIP(ca_ + j * bw);
                        if (c >= bw) break;
                        if (!TK_DRAWN(j * bw + c)) { c++; continue; }
                        i = c;
                        while (c < bw && TK_DRAWN(j * bw + c)) pp[npx++] = ca_[j * bw + c++];
                        rr[3 * nrun] = (int16_t)j; rr[3 * nrun + 1] = (int16_t)i; rr[3 * nrun + 2] = (int16_t)(c - i);
                        nrun++;
                    }
                v->x0 = x0; v->y0 = y0; v->bw = bw; v->bh = bh;
                memcpy(v->key, key, sizeof key);
                v->used = 1;
                if (tw == 2) tk2_bytes += tk_bytes(v);
                e = v;
            }
#undef TK_DRAWN
#undef TK_SKIP
            free(ca_);
        }
    }
    if (!e) {
      at_once:
        /* at once, rounded: the centre on its whole pixel (x such that x g_xs + g_xo is ix: exact, a power of two scale
         * and the battle's whole view offset), the angle to 1/4 degree (tk2's: a whole degree) */
        b2.x = (ix - g_xo) / g_xs;
        b2.y = (iy - g_yo) / g_ys;
        return blit_rot_dda(pix, w, h, tx, ty, uv, &b2, mode, lut, fixed, a256);
    }
    e->lru = ++tk_clock;
    {
        const int ox0 = ix + e->x0, oy0 = iy + e->y0;
        int cl = 0, cr = T.w, rt = 0, rb = T.h, n, pos = 0;
        if (gc_on) {
            if (gc_x0 > cl) cl = gc_x0;
            if (gc_x1 < cr) cr = gc_x1;
            if (gc_y0 > rt) rt = gc_y0;
            if (gc_y1 < rb) rb = gc_y1;
        }
        g_st_rot += (unsigned long)e->bw * e->bh;
        for (n = 0; n < e->nrun; n++) {
            const int r = oy0 + e->run[3 * n], c0 = ox0 + e->run[3 * n + 1], len = e->run[3 * n + 2];
            int a = c0, b = c0 + len;
            if (r >= rt && r < rb) {
                if (a < cl) a = cl;
                if (b > cr) b = cr;
                if (a < b) memcpy(T.pix + r * T.w + a, e->px + pos + (a - c0), (size_t)(b - a));
            }
            pos += len;
        }
    }
    return 1;
}
#if UT_INT_DBLOPS
/* (round 14) blit_image_q's alpha in 1/256 without a 387: (int)(alpha * 256 + 0.5) on the bits for 1/64 < alpha < 1 -
 * alpha * 256 is a multiple of 2^-50 below 2^8 there, the sum (one half added) rounded to 53 bits as the double
 * addition rounds it (to nearest, ties to even), then its whole part.  1: *a256 that; 0: alpha <= 1/64 (nothing is
 * drawn); -1: any other alpha, for the double code (from 1 up, and NaN) */
static inline int alpha256_i(double alpha, int *a256) {
    const uint64_t b = dbits(alpha);
    uint64_t v, r, h;
    int sh;
    if (b >> 63) return (b << 1) > (0x7FF0000000000000ull << 1) ? -1 : 0;    /* negative (or -0): <= 1/64; NaN */
    if (b <= 0x3F90000000000000ull) return 0;                                   /* 0 .. 1/64 */
    if (b >= 0x3FF0000000000000ull) return -1;
    v = ((b & 0xFFFFFFFFFFFFFull) | (1ull << 52)) << ((int)(b >> 52) - 1017);   /* alpha * 256 in 2^-50 */
    v += 1ull << 49;
    sh = 63 - __builtin_clzll(v) - 52;                                           /* 0 .. 6: the rounding's unit */
    if (sh > 0) {
        r = v & ((1ull << sh) - 1);
        h = 1ull << (sh - 1);
        v -= r;
        if (r > h || (r == h && ((v >> sh) & 1))) v += 1ull << sh;
    }
    *a256 = (int)(v >> 50);
    return 1;
}
#endif
/* fmod(rot, 360.0) == 0: rot a multiple of 360 (without a 387: a whole number below 2^24 on its bits, anything else
 * below 2^24 is none) */
static inline int turn_whole360(double rot) {
#if UT_INT_DBLOPS
    int d;
    if (dint(rot, &d)) { SELFCHECK((d % 360 == 0) == (fmod(rot, 360.0) == 0), "whole turn"); return d % 360 == 0; }
    if (((dbits(rot) >> 52) & 0x7FF) < 1023 + 24) { SELFCHECK(fmod(rot, 360.0) != 0, "whole turn"); return 0; }
#endif
    return fmod(rot, 360.0) == 0;
}
/* geo's fields are read only when geo_fixed filled them (fast set, rectangle not empty); GCC
 * cannot see that through the branches */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
static UT_HOT void blit_image_q(const uint8_t *pix, int w, int h, int tx, int ty, const BlitArgs *restrict ba) {
    /* the parameters are read where they are used: local copies made the 387 program store and load all twelve
     * doubles at the start of every blit */
#define rl (ba->rl)
#define rt (ba->rt)
#define rw (ba->rw)
#define rh (ba->rh)
#define x (ba->x)
#define y (ba->y)
#define ox (ba->ox)
#define oy (ba->oy)
#define xs (ba->xs)
#define ys (ba->ys)
#define rot (ba->rot)
#define alpha (ba->alpha)
    uint32_t col = ba->col;
    const int mask_mode = ba->mask_mode;
    double u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    int a256, mode, fast;
    const uint8_t *lut = NULL;
    uint8_t fixed = 0;
    Geo geo;
    int wrect = 0, wu0 = 0, wv0 = 0, wu1 = 0, wv1 = 0;     /* (the rectangle from whole numbers, below) */
    if (g_null_render || !pix || dzero(xs) || dzero(ys)) return;
    if (__builtin_expect(!g_blit_cap, 1)) gfx_flush();
    if (done(alpha)) a256 = 256;      /* (int)(1.0 * 256 + 0.5); its bits, read from memory */
    else {
#if UT_INT_DBLOPS
        const int ka = alpha256_i(alpha, &a256);
        SELFCHECK(ka < 0 || (ka == !(alpha <= 1.0 / 64) && (!ka || a256 == (int)(alpha * 256 + 0.5))), "blit alpha");
        if (!ka) return;
        if (ka < 0)
#endif
        {
            if (alpha <= 1.0 / 64) return;
            a256 = (int)(alpha * 256 + 0.5);
        }
    }
    /* (the 387 program on a 386 / 486, g_geo_int: geo_fixed too - its integers are the double code's, GEOM_CHECK.  Not
     * far_outside: its 64-bit products cost a 386 more than the double set-up it spares where most blits that get that
     * far are on screen - rig, the Core battle: 6% of the frame) */
    geo.prec = 0;
    fast = dzero(rot) && (((UT_FIXED_PATHS || g_geo_int) && ba->iw && gt_whole() && geo_whole(&geo, tx, ty, w, h, ba)) ||
                              ((UT_FIXED_PATHS || g_geo_int) && geo_fixed_b(&geo, tx, ty, w, h, ba)) ||
                              ((UT_FIXED_PATHS || g_geo_int) && ba->iw && geo_frac_b(&geo, tx, ty, w, h, ba)) ||
                              (UT_FIXED_PATHS && !ba->iw && geo_frac_h(&geo, tx, ty, w, h, ba)) ||
                              (UT_FIXED_PATHS && ba->iw && geo_scl_b(&geo, tx, ty, w, h, ba)));
    if (UT_FIXED_PATHS && !fast && dzero(rot) && far_outside(tx, ty, w, h, rl, rt, rw, rh, x, y, ox, oy, xs, ys)) {
#ifdef GEOM_CHECK
        /* test build: the double code must agree that nothing lands on the target */
        double U0 = rl > tx ? rl : tx, V0 = rt > ty ? rt : ty;
        double U1 = (rl + rw) < (tx + w) ? (rl + rw) : (tx + w), V1 = (rt + rh) < (ty + h) ? (rt + rh) : (ty + h);
        if (!(U1 <= U0 || V1 <= V0)) {
            double ax = xs * g_xs, bx = (x - ox * xs) * g_xs + g_xo, ay = ys * g_ys, by = (y - oy * ys) * g_ys + g_yo;
            double X0 = ax * U0 + bx, X1 = ax * U1 + bx, Y0 = ay * V0 + by, Y1 = ay * V1 + by, t;
            int c0, c1, r0, r1;
            if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
            if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
            c0 = iceil(X0 - 0.5); c1 = iceil(X1 - 0.5); r0 = iceil(Y0 - 0.5); r1 = iceil(Y1 - 0.5);
            if (c0 < 0) c0 = 0;
            if (r0 < 0) r0 = 0;
            if (c1 > T.w) c1 = T.w;
            if (r1 > T.h) r1 = T.h;
            if (c0 < c1 && r0 < r1)
                fprintf(stderr, "GEOM MISMATCH far_outside skipped a visible blit x %.17g y %.17g\n", x, y);
        }
#endif
        g_st_geo[2]++;
        return;
    }
    g_st_geo[fast]++;
#ifdef GEOM_CHECK
    if (fast) {
        /* test build: the double code's integers, compared with the fixed-point ones */
        static unsigned long checked, bad;
        double U0 = rl > tx ? rl : tx, V0 = rt > ty ? rt : ty;
        double U1 = (rl + rw) < (tx + w) ? (rl + rw) : (tx + w), V1 = (rt + rh) < (ty + h) ? (rt + rh) : (ty + h);
        int emp = U1 <= U0 || V1 <= V0, err = emp != geo.empty;
        if (!emp && !geo.empty) {
            double ax = xs * g_xs, bx = (x - ox * xs) * g_xs + g_xo, ay = ys * g_ys, by = (y - oy * ys) * g_ys + g_yo;
            double X0 = ax * U0 + bx, X1 = ax * U1 + bx, Y0 = ay * V0 + by, Y1 = ay * V1 + by, t;
            int c;
            if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
            if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
            err |= iceil(X0 - 0.5) != geo.c0 || iceil(X1 - 0.5) != geo.c1 || iceil(Y0 - 0.5) != geo.r0 || iceil(Y1 - 0.5) != geo.r1;
            err |= ifloor(U0) != geo.iu0 || iceil(U1) - 1 != geo.iu1 || ifloor(V0) != geo.iv0 || iceil(V1) - 1 != geo.iv1;
            err |= (ax == 1.0) != geo.ax1 || (geo.ax1 && ifloor(0.5 - bx) != geo.off) || (ax > 0) != geo.axpos;
            err |= (ax == 0.5 && ay == 0.5) != geo.half;
            /* (with a scale of +-1 the walk steps by exactly +-65536: only its whole part, >> 16, is ever read, and a
             * position counted as floor(x + 0.5) gives that part, not the fraction below it) */
            for (c = geo.c0 - 2; c <= geo.c0 + 2; c++) {
                int32_t du = (int32_t)(((c + 0.5 - bx) / ax + 8192.0) * 65536.0), fu = geo_fq(&geo, 0, c, ba);
                int32_t dv = (int32_t)(((c + 0.5 - by) / ay + 8192.0) * 65536.0), fv = geo_fq(&geo, 1, c, ba);
                err |= (fabs(ax) == 1.0 ? (du >> 16) != (fu >> 16) : du != fu) || (fabs(ay) == 1.0 ? (dv >> 16) != (fv >> 16) : dv != fv);
            }
            err |= (int32_t)((1.0 / ax) * 65536.0) != geo_dstep(&geo, 0) || (int32_t)(65536.0 / ay) != geo_dstep(&geo, 1);
        }
        checked++;
        if (err && ++bad <= 20)
            fprintf(stderr, "GEOM MISMATCH rl %.17g rt %.17g rw %.17g rh %.17g x %.17g y %.17g ox %.17g oy %.17g xs %g ys %g g %g %g %.17g %.17g\n",
                    rl, rt, rw, rh, x, y, ox, oy, xs, ys, g_xs, g_ys, g_xo, g_yo);
        if ((checked & 0xFFFFF) == 0) fprintf(stderr, "GEOM checked %lu, mismatches %lu\n", checked, bad);
    }
#endif
    if (fast) {
        if (geo.empty) return;
    } else if (UT_INT_DBLOPS && ba->iw && ba->irl > -SMALL_INT_MAX / 2 && ba->irl < SMALL_INT_MAX / 2 &&
               ba->irt > -SMALL_INT_MAX / 2 && ba->irt < SMALL_INT_MAX / 2 && (unsigned)ba->irw < SMALL_INT_MAX / 2 &&
               (unsigned)ba->irh < SMALL_INT_MAX / 2 && tx > -SMALL_INT_MAX / 2 && tx < SMALL_INT_MAX / 2 &&
               ty > -SMALL_INT_MAX / 2 && ty < SMALL_INT_MAX / 2 && (unsigned)w < SMALL_INT_MAX / 2 &&
               (unsigned)h < SMALL_INT_MAX / 2) {
        /* the same rectangle from the whole numbers rl..rh are (b->iw): every value below is a small whole number, so
         * the double code's maxima, minima, sums and roundings give exactly these (and iu0 .. iv1 are them) */
        int a = ba->irl > tx ? ba->irl : tx, b = ba->irt > ty ? ba->irt : ty;
        int c = ba->irl + ba->irw < tx + w ? ba->irl + ba->irw : tx + w, d = ba->irt + ba->irh < ty + h ? ba->irt + ba->irh : ty + h;
        if (c <= a || d <= b) return;
        u0 = int_dbl(a); v0 = int_dbl(b); u1 = int_dbl(c); v1 = int_dbl(d);
        wrect = 1; wu0 = a; wv0 = b; wu1 = c - 1; wv1 = d - 1;
    } else {
        /* source rectangle in image coords, clipped to stored pixels */
        u0 = rl > tx ? rl : tx;
        v0 = rt > ty ? rt : ty;
        u1 = (rl + rw) < (tx + w) ? (rl + rw) : (tx + w);
        v1 = (rt + rh) < (ty + h) ? (rt + rh) : (ty + h);
        if (u1 <= u0 || v1 <= v0) return;
    }
    if (a256 >= 252 || !g_alphablend) a256 = 256;
    col &= 0xFFFFFF;
    if (a256 < 256) blend_later(a256);       /* (made where a blend reads them: blend_need) */
    if (mask_mode) {
        fixed = col_index(col);
        if (!fixed) fixed = 1;
        mode = a256 < 256 ? MODE_MASK_ALPHA : MODE_MASK;
    } else {
        if (col != 0xFFFFFF) lut = tint_lut_m(col, gfx_used(g_blit_gid, pix, w, h));
        mode = a256 < 256 ? MODE_ALPHA : (lut ? MODE_LUT : MODE_DIRECT);
    }
    if (fast || dzero(rot) || turn_whole360(rot)) {
        /* axis aligned */
        double ax = 0, bx = 0, ay = 0, by = 0;
        int c0, c1, r0, r1, c, r, n, k, contiguous = 0, colbase = 0, c0n, r0n, r1n;
        int iu0, iu1, iv0, iv1, is_ax1, is_half, axpos, off = 0;
        int32_t vf, dvf;
        int opaque = (mode == MODE_DIRECT) && g_blit_opaque;
        int use_fc = 0, fc_u0 = 0, fc_u1 = 0, mir = 0, cm0 = 0;
        AMap *am = NULL;
        if (fast) {
            c0 = geo.c0; c1 = geo.c1; r0 = geo.r0; r1 = geo.r1;
            iu0 = geo.iu0; iu1 = geo.iu1; iv0 = geo.iv0; iv1 = geo.iv1;
            is_ax1 = geo.ax1; off = geo.off; is_half = geo.half; axpos = geo.axpos;
        } else {
            double X0, X1, Y0, Y1, t;
            ax = xs * g_xs; bx = (x - ox * xs) * g_xs + g_xo;
            ay = ys * g_ys; by = (y - oy * ys) * g_ys + g_yo;
            X0 = ax * u0 + bx; X1 = ax * u1 + bx; Y0 = ay * v0 + by; Y1 = ay * v1 + by;
            if (wrect) { iu0 = wu0; iu1 = wu1; iv0 = wv0; iv1 = wv1; }
            else { iu0 = ifloor(u0); iu1 = iceil(u1) - 1; iv0 = ifloor(v0); iv1 = iceil(v1) - 1; }
            if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
            if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
            c0 = iceil_x(X0 - 0.5);
            c1 = iceil_x(X1 - 0.5);
            r0 = iceil_x(Y0 - 0.5);
            r1 = iceil_x(Y1 - 0.5);
#if UT_FIXED_PATHS
            /* (the same tests on the bits: ax == 1, ax == ay == 0.5 - its reciprocals then exactly 2 - and ax > 0) */
            is_ax1 = done(ax);
            if (is_ax1) off = ifloor_x(0.5 - bx);
            is_half = dbits(ax) == 0x3FE0000000000000ull && dbits(ay) == 0x3FE0000000000000ull;
            axpos = (int64_t)dbits(ax) > 0 && dbits(ax) <= 0x7FF0000000000000ull;
#else
            is_ax1 = ax == 1.0;
            if (is_ax1) off = ifloor(0.5 - bx);
            is_half = ax == 0.5 && ay == 0.5 && (int32_t)((1.0 / ax) * 65536.0) == 131072 && (int32_t)(65536.0 / ay) == 131072;
            axpos = ax > 0;
#endif
        }
        if (is_ax1) {
            if (c0 < iu0 - off) c0 = iu0 - off;
            if (c1 > iu1 - off + 1) c1 = iu1 - off + 1;
            colbase = off - tx;
            contiguous = 1;
        }
        if (c0 < 0) c0 = 0;
        if (r0 < 0) r0 = 0;
        if (c1 > T.w) c1 = T.w;
        if (r1 > T.h) r1 = T.h;
        /* (dr.c draws a blit within a rectangle: its columns and rows are walked from the whole blit's first ones, c0n
         * and r0n, as the whole blit walks them - every pixel gets the source pixel it gets there, at any scale) */
        c0n = c0; r0n = r0; r1n = r1;
        if (__builtin_expect(g_blit_cap != NULL, 0)) {
            BlitCap *k = g_blit_cap;
            k->pix = pix; k->w = w; k->tx = tx; k->ty = ty;
            k->c0 = c0; k->c1 = c1; k->r0 = r0; k->r1 = r1;
            k->contig = contiguous; k->colbase = colbase;
            k->iu0 = iu0; k->iu1 = iu1; k->iv0 = iv0; k->iv1 = iv1;
            k->mode = mode; k->a256 = a256; k->lut = lut; k->dith = mode == MODE_ALPHA && DITHER_ALPHA;
            if (!contiguous) {
                /* (the expressions of the loops below) */
                if (fast) { k->uf0 = geo_fq(&geo, 0, c0n, ba); k->duf = geo_dstep(&geo, 0); }
                else {
                    double uu = (c0n + 0.5 - bx) / ax, du = 1.0 / ax;
                    k->uf0 = (int32_t)((uu + 8192.0) * 65536.0);
                    k->duf = (int32_t)(du * 65536.0);
                }
            }
            if (fast) { k->vf0 = geo_fq(&geo, 1, r0n, ba); k->dvf = geo_dstep(&geo, 1); }
            else {
                k->vf0 = (int32_t)(((r0n + 0.5 - by) / ay + 8192.0) * 65536.0);
                k->dvf = (int32_t)(65536.0 / ay);
            }
            k->ok = 1;
            return;
        }
        if (gc_on) {
            if (c0 < gc_x0) c0 = gc_x0;
            if (r0 < gc_y0) r0 = gc_y0;
            if (c1 > gc_x1) c1 = gc_x1;
            if (r1 > gc_y1) r1 = gc_y1;
        }
        if (c0 >= c1 || r0 >= r1) return;
        if (c1 - c0 > 2048) c1 = c0 + 2048;
        n = c1 - c0;
        if (!contiguous && is_half && g_blit_gid >= 0 &&
            (mode == MODE_DIRECT || mode == MODE_LUT || mode == MODE_MASK)) {
            /* the general loop's first sampled column and row; both then step by exactly 2 */
            int32_t uf1 = fast ? geo_fq(&geo, 0, c0n, ba) : (int32_t)(((c0n + 0.5 - bx) / ax + 8192.0) * 65536.0);
            int32_t vf1 = fast ? geo_fq(&geo, 1, r0n, ba) : (int32_t)(((r0n + 0.5 - by) / ay + 8192.0) * 65536.0);
            int uf, ul, vfst, vl;
            uf1 = (int32_t)((uint32_t)uf1 + (uint32_t)(c0 - c0n) * 131072u);
            vf1 = (int32_t)((uint32_t)vf1 + (uint32_t)(r0 - r0n) * 131072u);
            uf = (uf1 >> 16) - 8192; ul = uf + 2 * (n - 1);
            vfst = (vf1 >> 16) - 8192; vl = vfst + 2 * (r1 - r0 - 1);
            if (uf >= iu0 && ul <= iu1 && vfst >= iv0 && vl <= iv1) {
                int sx = uf - tx, sy = vfst - ty;     /* >= 0: iu0 >= tx and iv0 >= ty */
                Half *hv = half_get(g_blit_gid, sx & 1, sy & 1);
                if (hv) {
                    g_st_blits++;
                    g_st_pix[mode] += (unsigned long)n * (r1 - r0);
                    g_st_pix[5] += (unsigned long)n * (r1 - r0);
                    if (g_w200_glyph == 2 && T.pix == g_screen.pix && T.h == 240 && soul_is(g_blit_gid)) {
                        soul_rows_moved(hv, sx >> 1, (sy >> 1) - (r0 - r0n), n, r0n, r1n, r0, r1, c0, mode, lut, fixed);
                        return;
                    }
                    blit_half(hv, sx >> 1, sy >> 1, n, r1 - r0, T.pix + r0 * T.w + c0, T.w, mode, lut, fixed);
                    return;
                }
            }
        }
        g_st_blits++;
        g_st_pix[mode + (contiguous ? 0 : 0)] += (unsigned long)n * (r1 - r0);
        if (!contiguous) g_st_pix[5] += (unsigned long)n * (r1 - r0);
        if (!contiguous) {
            int32_t uf, duf;
            if (fast) {
                uf = geo_fq(&geo, 0, c0n, ba);
                duf = geo_dstep(&geo, 0);
            } else {
                double uu = (c0n + 0.5 - bx) / ax, du = 1.0 / ax;
                uf = (int32_t)((uu + 8192.0) * 65536.0);
                duf = (int32_t)(du * 65536.0);
            }
            if (c0 != c0n) uf = (int32_t)((uint32_t)uf + (uint32_t)(c0 - c0n) * (uint32_t)duf);
            for (c = 0; c < n; c++) {
                int u = (uf >> 16) - 8192;
                if (u < iu0) u = iu0;
                if (u > iu1) u = iu1;
                colmap[c] = u - tx;
                uf += duf;
            }
        }
        use_fc = 0;
        /* run walking costs a search plus a call per run on every row: for narrow blits (text glyphs at
         * half size are ~6 px wide) testing each pixel is cheaper.  Both paths write the same pixels. */
        if (!contiguous && g_runs && axpos && n > fc_min_n && (mode == MODE_DIRECT || mode == MODE_LUT || mode == MODE_MASK)) {
            /* firstcol[u - fc_u0] = first destination column whose source column >= u (colmap is monotonic) */
            int q = 0, uu;
            fc_u0 = colmap[0];
            fc_u1 = colmap[n - 1] + 1;
            if (fc_u1 - fc_u0 <= 4096) {
                for (uu = fc_u0; uu <= fc_u1; uu++) {
                    while (q < n && colmap[q] < uu) q++;
                    firstcol[uu - fc_u0] = q;
                }
                use_fc = 1;
            }
        }
        /* a mirrored blit at scale -1 (Mettaton EX's arms and legs, a monster facing the other way): destination column k
         * shows source column colmap[0] - k when no column was clamped - then each row's opaque runs are copied
         * backwards (the rows below), the pixels of the per-pixel loop without its transparent ones */
        if (!contiguous && g_runs && !axpos && n > 1 && colmap[n - 1] == colmap[0] - (n - 1) &&
            (mode == MODE_DIRECT || mode == MODE_LUT || mode == MODE_MASK)) {
            mir = 1;
            cm0 = colmap[0];
        }
        if (fast) {
            vf = geo_fq(&geo, 1, r0n, ba);
            dvf = geo_dstep(&geo, 1);
        } else {
            vf = (int32_t)(((r0n + 0.5 - by) / ay + 8192.0) * 65536.0);
            dvf = (int32_t)(65536.0 / ay);
        }
        if (r0 != r0n) vf = (int32_t)((uint32_t)vf + (uint32_t)(r0 - r0n) * (uint32_t)dvf);
        if (!contiguous && axpos && n >= 32 && (colmap[n - 1] - colmap[0] + 1) * 8 <= n && mode != MODE_MASK_ALPHA) {
            /* big pixels: every source column covers 8+ destination columns (a 20x20 fader stretched
             * over the room is one source pixel on screen).  colmap is monotonic, so each row is a few
             * constant stretches: fill each one (fill / dither_span / one blend source per stretch).
             * The same pixels and values as the per-pixel loop below. */
            static int bstart[2048 / 8 + 2];
            int nb = 0, j, q, thr = a256 >> 4;
            if (g_w200_xcov) w200_cover(c0, c1, r0, r1);   /* (a fader: a 320x200 mode, after rotated text: win200.c) */
            bstart[nb++] = 0;
            for (c = 1; c < n; c++) if (colmap[c] != colmap[c - 1]) bstart[nb++] = c;
            bstart[nb] = n;
            for (r = r0; r < r1; r++, vf += dvf) {
                int v = (vf >> 16) - 8192;
                const uint8_t *src;
                uint8_t *drow = T.pix + r * T.w + c0;
                if (v < iv0) v = iv0;
                if (v > iv1) v = iv1;
                src = pix + (v - ty) * w;
                for (j = 0; j < nb; j++) {
                    int ka = bstart[j], kb = bstart[j + 1];
                    uint8_t p = src[colmap[ka]];
                    if (!p) continue;
                    switch (mode) {
                    case MODE_DIRECT: fill_run(drow + ka, p, kb - ka); break;
                    case MODE_LUT: fill_run(drow + ka, lut[p], kb - ka); break;
                    case MODE_MASK: fill_run(drow + ka, fixed, kb - ka); break;
                    case MODE_ALPHA:
                        if (DITHER_ALPHA) dither_span(drow - c0, c0 + ka, c0 + kb, r, lut ? lut[p] : p, thr);
                        else {
                            uint32_t sp;
                            blend_need();
                            sp = bl_s[lut ? lut[p] : p];
                            for (q = ka; q < kb; q++) drow[q] = blend_sum(sp + bl_d[drow[q]]);
                        }
                        break;
                    }
                }
            }
            return;
        }
        if (!contiguous && !mir && !use_fc && (mode == MODE_MASK || mode == MODE_DIRECT || mode == MODE_LUT)) {
            /* a scaled blit's rows by the column map, as the general loop below takes them for these modes, without its
             * tests on every row (the Flowey fight's book: ~40 glyphs a frame at 1.5 to 3.6 times their size) */
            uint8_t *drow = T.pix + (size_t)r0 * T.w + c0;
            const int tw = T.w;
            const int *cm = colmap;
            /* stretched taller than it is (|dvf| below a row): a row that shows the same source row as the one above
             * gets the same pixels in the same places - copied from it under the row's mask of drawn columns (rm_m:
             * 0xFF where the source pixel is not 0), four at a time (Asriel's walls, 7700 rows a frame at 10 columns) */
            static uint8_t rm_m[2048 + 4];
            const int reuse = (dvf < 65536 && dvf > -65536) && n >= 4;
            const int reuse2 = dvf <= 32768 && dvf >= -32768;
            int lastv = iv0 - 1;
            for (r = r0; r < r1; r++, vf += dvf, drow += tw) {
                int v = (vf >> 16) - 8192;
                const uint8_t *src;
                if (v < iv0) v = iv0;
                if (v > iv1) v = iv1;
                if (reuse && v == lastv) {
                    const uint8_t *up = drow - tw;
                    for (k = 0; k + 4 <= n; k += 4) {
                        const uint32_t m = *(const u32u *)(rm_m + k);
                        *(u32u *)(drow + k) = (*(const u32u *)(drow + k) & ~m) | (*(const u32u *)(up + k) & m);
                    }
                    for (; k < n; k++) if (rm_m[k]) drow[k] = up[k];
                    continue;
                }
                src = pix + (v - ty) * w;
                if (mode == MODE_MASK) {
                    for (k = 0; k < n; k++) if (src[cm[k]]) drow[k] = fixed;
                } else if (mode == MODE_DIRECT) {
                    for (k = 0; k < n; k++) { uint8_t p = src[cm[k]]; if (p) drow[k] = p; }
                } else
                    for (k = 0; k < n; k++) { uint8_t p = src[cm[k]]; if (p) drow[k] = lut[p]; }
                if (reuse && r + 1 < r1 && n <= 2048) {
                    /* (at a stretch of 2 or more the next row shows this source row too; below 2 the mask only when
                     * it does: most rows do not, and the mask was dearer than the row it spared - Glyde at 1.5) */
                    int vn = v;
                    if (!reuse2) {
                        vn = ((int32_t)(vf + dvf) >> 16) - 8192;
                        if (vn < iv0) vn = iv0;
                        if (vn > iv1) vn = iv1;
                    }
                    if (vn == v) {
                        for (k = 0; k < n; k++) rm_m[k] = src[cm[k]] ? 0xFF : 0;
                        lastv = v;
                    }
                }
            }
            return;
        }
        if (contiguous && mode == MODE_MASK && g_runs) {
            /* as the run walk of the rows below (MODE_MASK: memset of each run part), when every row steps
             * exactly one source row */
            int vfirst = (vf >> 16) - 8192;
            if (dvf == 65536 && vfirst >= iv0 && vfirst + (r1 - r0 - 1) <= iv1) {
                g_st_rowsw += r1 - r0;
                rows_runs_unit_fill(w, g_srow + (vfirst - ty), r1 - r0, colbase + c0, colbase + c1, T.pix + r0 * T.w - colbase,
                                    T.w, fixed);
                return;
            }
        }
        if (contiguous && mode == MODE_DIRECT) {
            if (g_runs && !opaque) {
                int vfirst = (vf >> 16) - 8192;
                g_st_rowsw += r1 - r0;
                if (dvf == 65536 && vfirst >= iv0 && vfirst + (r1 - r0 - 1) <= iv1) {
                    /* (vf + k*65536) >> 16 is exactly vfirst + k: no row is clamped */
                    rows_runs_unit(pix + (vfirst - ty) * w, w, g_srow + (vfirst - ty), r1 - r0,
                                   colbase + c0, colbase + c1, T.pix + r0 * T.w - colbase, T.w);
                    return;
                }
                rows_runs_direct(pix, w, ty, r0, r1, vf, dvf, iv0, iv1, colbase + c0, colbase + c1, colbase);
                return;
            }
            if (opaque) {
                g_st_opx += (unsigned long)n * (r1 - r0);
                rows_opaque(pix, w, ty, r0, r1, vf, dvf, iv0, iv1, colbase + c0, c0, n);
                return;
            }
        }
        /* A dithered scaled blit or a dithered run never consults an alpha
         * map. Leave the two 64 KB maps for pixels that really blend.
         * Contiguous rows without a run list still blend at every quality. */
        if (mode == MODE_ALPHA && (!DITHER_ALPHA || (contiguous && !(g_runs && !opaque))))
            am = am_get(a256, (long)n * (r1 - r0));
        if (contiguous && mode == MODE_ALPHA && am && am->nok == 256 && !lut && !(g_runs && !opaque)) {
            /* an alpha blit through a complete map (Hotland's lava: ~1700 rows of 20 pixels a frame): the rows of the
             * loop below without its tests and multiplications on each - the same calls on the same pixels */
            const uint8_t *m = am->m, *base = pix + colbase + c0 - (long)ty * w;
            uint8_t *dst = T.pix + r0 * T.w + c0;
            int op = g_blit_opaque;
            for (r = r0; r < r1; r++, vf += dvf, dst += T.w) {
                int v = (vf >> 16) - 8192;
                if (v < iv0) v = iv0;
                if (v > iv1) v = iv1;
                if (op) am_run_full_op(m, dst, base + (long)v * w, n);
                else am_run_full(m, dst, base + (long)v * w, n);
            }
        } else if (contiguous && g_runs && !opaque && (mode == MODE_ALPHA || mode == MODE_MASK_ALPHA) && DITHER_ALPHA) {
            g_st_rowsw += r1 - r0;
            if (colbase + c0 <= 0 && colbase + c1 >= w)
                rows_runs_dith_u(pix, w, ty, r0, r1, vf, dvf, iv0, iv1, colbase, a256 >> 4,
                                 mode == MODE_MASK_ALPHA ? NULL : lut, mode == MODE_MASK_ALPHA ? fixed : -1);
            else if (mode == MODE_MASK_ALPHA)
                rows_runs_dith(pix, w, ty, r0, r1, vf, dvf, iv0, iv1, colbase + c0, colbase + c1, colbase, a256 >> 4, NULL, fixed);
            else rows_runs_dith(pix, w, ty, r0, r1, vf, dvf, iv0, iv1, colbase + c0, colbase + c1, colbase, a256 >> 4, lut, -1);
        } else
        for (r = r0; r < r1; r++, vf += dvf) {
            int v = (vf >> 16) - 8192;
            const uint8_t *src;
            uint8_t *dst = T.pix + r * T.w + c0;
            if (v < iv0) v = iv0;
            if (v > iv1) v = iv1;
            src = pix + (v - ty) * w;
            if (contiguous && g_runs && !opaque) {
                /* walk opaque runs only */
                int srcrow = v - ty, sa = colbase + c0, sb = colbase + c1;
                uint32_t k0 = g_srow[srcrow], k1 = g_srow[srcrow + 1], kk;
                g_st_rowsw++;
                k0 = first_run_after(k0, k1, sa);
                uint8_t *drow = T.pix + r * T.w - colbase;
                const int thr = a256 >> 4;
                if (__builtin_expect(!dd_ok, 0)) dd_init();
                if (mode == MODE_DIRECT) {
                    /* the common case on its own: runs after k0 all end right of sa, so only the
                     * clamped length decides whether anything is copied */
                    for (kk = k0; kk < k1; kk++) {
                        int x0 = g_runs[2 * kk], x1;
                        if (x0 >= sb) break;
                        x1 = x0 + g_runs[2 * kk + 1];
                        if (x0 < sa) x0 = sa;
                        if (x1 > sb) x1 = sb;
                        if (x1 > x0) copy_run(drow + x0, src + x0, x1 - x0);
                    }
                    continue;
                }
                for (kk = k0; kk < k1; kk++) {
                    int x0 = g_runs[2 * kk], x1 = x0 + g_runs[2 * kk + 1], m, q;
                    const uint8_t *s2;
                    uint8_t *d2;
                    if (x1 <= sa) continue;
                    if (x0 >= sb) break;
                    if (x0 < sa) x0 = sa;
                    if (x1 > sb) x1 = sb;
                    s2 = src + x0;
                    d2 = drow + x0;
                    m = x1 - x0;
                    g_st_runs++;
                    g_st_runpx += m;
                    switch (mode) {
                    case MODE_DIRECT: memcpy(d2, s2, m); break;
                    case MODE_LUT: for (q = 0; q < m; q++) d2[q] = lut[s2[q]]; break;
                    case MODE_MASK: memset(d2, fixed, m); break;
                    case MODE_ALPHA:
                        if (DITHER_ALPHA) {
                            /* (the dots only, dd_next: target column t = x - colbase) */
                            const unsigned m4 = dd_mask[thr][r & 3];
                            if (m4) {
                                const uint8_t *const nd = dd_next[thr][r & 3];
                                int t = x0 - colbase;
                                const int te = t + m;
                                if (!((m4 >> (t & 3)) & 1)) t += nd[t & 3];
                                s2 -= x0 - colbase;
                                d2 -= x0 - colbase;
                                if (lut) for (; t < te; t += nd[t & 3]) d2[t] = lut[s2[t]];
                                else for (; t < te; t += nd[t & 3]) d2[t] = s2[t];
                            }
                        } else if (am) am_run_opaque(am, d2, s2, m, lut);
                        else {
                            const uint32_t *bs, *bd;
                            blend_need();
                            bs = bl_s; bd = bl_d;
                            const uint8_t *inv = G.inv565;
                            for (q = 0; q < m; q++) {
                                uint32_t vv = bs[lut ? lut[s2[q]] : s2[q]] + bd[d2[q]];
                                d2[q] = inv[blend_565(vv)];
                            }
                        }
                        break;
                    case MODE_MASK_ALPHA:
                        if (DITHER_ALPHA) {
                            const unsigned m4 = dd_mask[thr][r & 3];
                            if (m4) {
                                const uint8_t *const nd = dd_next[thr][r & 3];
                                int t = x0 - colbase;
                                const int te = t + m;
                                if (!((m4 >> (t & 3)) & 1)) t += nd[t & 3];
                                d2 -= x0 - colbase;
                                for (; t < te; t += nd[t & 3]) d2[t] = fixed;
                            }
                        } else {
                            uint32_t fs;
                            blend_need();
                            fs = bl_s[fixed];
                            for (q = 0; q < m; q++) d2[q] = blend_sum(fs + bl_d[d2[q]]);
                        }
                        break;
                    }
                }
                continue;
            }
            if (contiguous) {
                const uint8_t *sp = src + colbase + c0;
                switch (mode) {
                case MODE_DIRECT:
                    if (opaque) { copy_run(dst, sp, n); g_st_opx += n; }
                    else { for (k = 0; k < n; k++) { uint8_t p = sp[k]; if (p) dst[k] = p; } g_st_ppx += n; }
                    break;
                case MODE_LUT:
                    for (k = 0; k < n; k++) { uint8_t p = sp[k]; if (p) dst[k] = lut[p]; }
                    break;
                case MODE_ALPHA: {
                    const uint32_t *bs, *bd;
                    const uint8_t *inv = G.inv565;
                    blend_need();
                    bs = bl_s; bd = bl_d;
                    if (am) {
                        /* (a graphic without transparent pixels: the same pixels without the tests) */
                        if (g_blit_opaque && !lut && am->nok == 256) am_run_full_op(am->m, dst, sp, n);
                        else am_run(am, dst, sp, n, lut);
                        break;
                    }
                    if (lut) {
                        for (k = 0; k < n; k++) {
                            uint8_t p = sp[k];
                            if (p) {
                                uint32_t v = bs[lut[p]] + bd[dst[k]];
                                dst[k] = inv[blend_565(v)];
                            }
                        }
                    } else {
                        for (k = 0; k < n; k++) {
                            uint8_t p = sp[k];
                            if (p) {
                                uint32_t v = bs[p] + bd[dst[k]];
                                dst[k] = inv[blend_565(v)];
                            }
                        }
                    }
                    break;
                }
                case MODE_MASK:
                    for (k = 0; k < n; k++) if (sp[k]) dst[k] = fixed;
                    break;
                case MODE_MASK_ALPHA:
                    for (k = 0; k < n; k++) if (sp[k]) dst[k] = blend_idx(fixed, dst[k], a256);
                    break;
                }
                continue;
            }
            if (mir) {
                int srcrow = v - ty, lo = cm0 - n + 1;
                uint32_t kk, k1 = g_srow[srcrow + 1];
                for (kk = first_run_after(g_srow[srcrow], k1, lo); kk < k1; kk++) {
                    int x0 = g_runs[2 * kk], x1 = x0 + g_runs[2 * kk + 1], q;
                    uint8_t *d;
                    const uint8_t *s2;
                    if (x0 > cm0) break;
                    if (x0 < lo) x0 = lo;
                    if (x1 > cm0 + 1) x1 = cm0 + 1;
                    d = dst + (cm0 - x0);
                    s2 = src + x0;
                    if (mode == MODE_DIRECT) for (q = x0; q < x1; q++) *d-- = *s2++;
                    else if (mode == MODE_LUT) for (q = x0; q < x1; q++) *d-- = lut[*s2++];
                    else for (q = x0; q < x1; q++) *d-- = fixed;
                }
                continue;
            }
            if (use_fc) {
                /* scaled blit: visit only destination columns covered by opaque source runs */
                int srcrow = v - ty;
                uint32_t kk, k0 = g_srow[srcrow], k1 = g_srow[srcrow + 1];
                k0 = first_run_after(k0, k1, fc_u0);
                for (kk = k0; kk < k1; kk++) {
                    int x0 = g_runs[2 * kk], x1 = x0 + g_runs[2 * kk + 1], q, ca, cb;
                    if (x1 <= fc_u0) continue;
                    if (x0 >= fc_u1) break;
                    if (x0 < fc_u0) x0 = fc_u0;
                    if (x1 > fc_u1) x1 = fc_u1;
                    ca = firstcol[x0 - fc_u0];
                    cb = firstcol[x1 - fc_u0];
                    switch (mode) {
                    case MODE_DIRECT: for (q = ca; q < cb; q++) dst[q] = src[colmap[q]]; break;
                    case MODE_LUT: for (q = ca; q < cb; q++) dst[q] = lut[src[colmap[q]]]; break;
                    default: if (cb > ca) memset(dst + ca, fixed, cb - ca); break;
                    }
                }
                continue;
            }
            switch (mode) {
            case MODE_DIRECT:
                for (k = 0; k < n; k++) { uint8_t p = src[colmap[k]]; if (p) dst[k] = p; }
                break;
            case MODE_LUT:
                for (k = 0; k < n; k++) { uint8_t p = src[colmap[k]]; if (p) dst[k] = lut[p]; }
                break;
            case MODE_ALPHA: {
                const uint32_t *bs, *bd;
                const uint8_t *inv = G.inv565;
                const int *cm = colmap;
                if (DITHER_ALPHA) {
                    /* (the dots only, dd_next: target column c0 + k) */
                    const int thr = a256 >> 4;
                    unsigned m4;
                    if (__builtin_expect(!dd_ok, 0)) dd_init();
                    m4 = dd_mask[thr][r & 3];
                    if (m4) {
                        const uint8_t *const nd = dd_next[thr][r & 3];
                        k = (m4 >> (c0 & 3)) & 1 ? 0 : nd[c0 & 3];
                        for (; k < n; k += nd[(c0 + k) & 3]) {
                            uint8_t p = src[cm[k]];
                            if (p) dst[k] = lut ? lut[p] : p;
                        }
                    }
                    break;
                }
                blend_need();
                bs = bl_s; bd = bl_d;
                if (am) {
                    const uint8_t *m = am->m;
                    if (am->nok == 256) {
                        if (lut) {
                            #pragma GCC unroll 4
                            for (k = 0; k < n; k++) {
                                const unsigned p = src[cm[k]];
                                if (p) dst[k] = m[((unsigned)lut[p] << 8) | dst[k]];
                            }
                        } else {
                            #pragma GCC unroll 4
                            for (k = 0; k < n; k++) {
                                const unsigned p = src[cm[k]];
                                if (p) dst[k] = m[(p << 8) | dst[k]];
                            }
                        }
                        break;
                    }
                    for (k = 0; k < n; k++) {
                        unsigned p = src[cm[k]];
                        if (!p) continue;
                        if (lut) p = lut[p];
                        if (am->ok[p]) dst[k] = m[(p << 8) | dst[k]];
                        else {
                            dst[k] = blend_sum(bs[p] + bd[dst[k]]);
                            if (++am->miss[p] >= 64) am_row(am, p);
                        }
                    }
                    break;
                }
                for (k = 0; k < n; k++) {
                    uint8_t p = src[cm[k]];
                    if (p) {
                        uint32_t v = bs[lut ? lut[p] : p] + bd[dst[k]];
                        dst[k] = inv[blend_565(v)];
                    }
                }
                break;
            }
            case MODE_MASK:
                for (k = 0; k < n; k++) if (src[colmap[k]]) dst[k] = fixed;
                break;
            case MODE_MASK_ALPHA:
                for (k = 0; k < n; k++) if (src[colmap[k]]) dst[k] = blend_idx(fixed, dst[k], a256);
                break;
            }
        }
    } else {
        /* rotated: inverse map each destination pixel */
        {
            const double uvq[4] = {u0, v0, u1, v1};   /* blit_rot_dda reads them in place */
            blend_need();                             /* (the turned blits blend, dithered quality or not) */
            if (__builtin_expect(g_lite != 0, 0) && g_draw_inst) {
                const int tw = turnkeep_wants(g_draw_inst->obj);
                if (tw && turnkeep_draw(pix, w, h, tx, ty, uvq, ba, mode, lut, fixed, a256, tw)) return;
            }
            if (blit_rot_dda(pix, w, h, tx, ty, uvq, ba, mode, lut, fixed, a256)) return;
        }
        double rad = rot * M_PI / 180.0, ca = cos(rad), sa = sin(rad);
        /* forward: room = (x,y) + [ca sa; -sa ca] * ((u-ox)*xs, (v-oy)*ys) ; fb = room*g + o */
        double m00 = ca * xs * g_xs, m01 = sa * ys * g_xs;
        double m10 = -sa * xs * g_ys, m11 = ca * ys * g_ys;
        double cxo = x * g_xs + g_xo, cyo = y * g_ys + g_yo;
        double det = m00 * m11 - m01 * m10;
        double i00, i01, i10, i11;
        double cu[4], cv[4], minx = 1e30, maxx = -1e30, miny = 1e30, maxy = -1e30;
        int k, r, c, r0, r1, c0, c1;
        if (fabs(det) < 1e-12) return;
        i00 = m11 / det; i01 = -m01 / det; i10 = -m10 / det; i11 = m00 / det;
        cu[0] = u0; cv[0] = v0; cu[1] = u1; cv[1] = v0; cu[2] = u0; cv[2] = v1; cu[3] = u1; cv[3] = v1;
        for (k = 0; k < 4; k++) {
            double px = cxo + m00 * (cu[k] - ox) + m01 * (cv[k] - oy);
            double py = cyo + m10 * (cu[k] - ox) + m11 * (cv[k] - oy);
            if (px < minx) minx = px;
            if (px > maxx) maxx = px;
            if (py < miny) miny = py;
            if (py > maxy) maxy = py;
        }
        c0 = ifloor(minx); c1 = iceil(maxx);
        g_st_rot += (unsigned long)(c1 - c0) * (iceil(maxy) - ifloor(miny));
        r0 = ifloor(miny); r1 = iceil(maxy);
        if (c0 < 0) c0 = 0;
        if (r0 < 0) r0 = 0;
        if (c1 > T.w) c1 = T.w;
        if (r1 > T.h) r1 = T.h;
        if (c1 - c0 > (int)(sizeof rcol_a / sizeof rcol_a[0])) c1 = c0 + (int)(sizeof rcol_a / sizeof rcol_a[0]);
        /* the per-pixel expression is ((i00 * dx) + (i01 * dy)) + ox: its first product depends only
         * on the column and its second only on the row, so both are made once (the same doubles),
         * and the sums below are the same operations in the same order as before */
        for (c = c0; c < c1; c++) {
            double dx = c + 0.5 - cxo;
            rcol_a[c - c0] = i00 * dx;
            rcol_c[c - c0] = i10 * dx;
        }
#if !UT_FIXED_PATHS
        /* row walk (below): finite coefficients keep u and v monotonic along a row; the opaque
         * modes write map[p] (identity, tint or fixed colour) */
        int rot_mono = fabs(i00) < 1e300 && fabs(i10) < 1e300;
        int opq = mode == MODE_DIRECT || mode == MODE_LUT || mode == MODE_MASK;
        static uint8_t idmap[256], maskmap[256];
        const uint8_t *map = idmap;
        if (!idmap[255]) for (k = 0; k < 256; k++) idmap[k] = (uint8_t)k;
        if (mode == MODE_LUT) map = lut;
        else if (mode == MODE_MASK) { memset(maskmap, fixed, sizeof maskmap); map = maskmap; }
#endif
#if UT_FIXED_PATHS
        /* Integer evaluation (no co-processor: ~10 double operations a pixel are library calls).
         * u = (A + bu) + ox is evaluated as the exact sum U of its terms in 2^-40 fixed point; the
         * double result differs from U by under 600 units (two roundings below 2^21, three
         * conversions), so every test U decides with a margin of 1024 units is the one the double
         * code makes.  A pixel any test cannot decide is evaluated with the doubles. */
        int64_t fU0, fU1, fV0, fV1, fOX, fOY;
        int fxr = dfix40(u0, &fU0) && dfix40(u1, &fU1) && dfix40(v0, &fV0) && dfix40(v1, &fV1) &&
                  dfix40(ox, &fOX) && dfix40(oy, &fOY);
        for (c = c0; c < c1 && fxr; c++)
            fxr = dfix40(rcol_a[c - c0], &rcol_af[c - c0]) && dfix40(rcol_c[c - c0], &rcol_cf[c - c0]);
#endif
        for (r = r0; r < r1; r++) {
            uint8_t *dst = T.pix + r * T.w;
            double dy = r + 0.5 - cyo;
            double bu = i01 * dy, bv = i11 * dy;
            int ca = c0, cb = c1;
#if UT_FIXED_PATHS
            int64_t fBU = 0, fBV = 0;
            int fxrow = fxr && dfix40(bu, &fBU) && dfix40(bv, &fBV);
#define FXM ((int64_t)1024)
            if (fxrow) {
                /* the columns the integer test below does not reject outright: U and V are
                 * monotonic in the column, so that is one interval, its ends found by bisection
                 * (the division-based bounds below cost a small rotated sprite most of its time
                 * without a co-processor) */
                int ka = 0, kb = c1 - c0;
                fx_range(rcol_af, fBU + fOX, fU0 - FXM, fU1 + FXM, &ka, &kb);
                fx_range(rcol_cf, fBV + fOY, fV0 - FXM, fV1 + FXM, &ka, &kb);
                if (ka >= kb) continue;
                ca = c0 + ka;
                cb = c0 + kb;
            } else
#endif
            /* columns whose (u, v) can be inside the source rectangle: u and v are affine in the
             * column, so the inside part of the row is an interval; with two columns of margin it
             * holds every column the exact per-pixel test below accepts */
            {
                double lo = -1e30, hi = 1e30, a, b;
                if (i00 > 1e-9 || i00 < -1e-9) {
                    a = (u0 - bu - ox) / i00 + cxo - 0.5;
                    b = (u1 - bu - ox) / i00 + cxo - 0.5;
                    if (a > b) { double t = a; a = b; b = t; }
                    if (a > lo) lo = a;
                    if (b < hi) hi = b;
                }
                if (i10 > 1e-9 || i10 < -1e-9) {
                    a = (v0 - bv - oy) / i10 + cxo - 0.5;
                    b = (v1 - bv - oy) / i10 + cxo - 0.5;
                    if (a > b) { double t = a; a = b; b = t; }
                    if (a > lo) lo = a;
                    if (b < hi) hi = b;
                }
                if (lo > hi || lo > c1 + 1 || hi < c0 - 2) continue;   /* nothing of the row inside */
                if (lo > c0 + 2) ca = (int)lo - 2;
                if (hi < c1 - 3) cb = (int)hi + 3;
                if (ca < c0) ca = c0;
                if (cb > c1) cb = c1;
            }
#if !UT_FIXED_PATHS
            if (rot_mono) {
                /* u and v are monotonic in the column (rounded affine functions of it), so the
                 * columns the test accepts are one interval: trim [ca, cb) to it with the test
                 * itself, then walk it keeping floor(u) and floor(v) current by comparing with the
                 * whole numbers around them (exact: they are held as doubles), instead of four
                 * range tests and two floors a pixel.  The same pixels as the loop below. */
                double u = 0, v = 0, fu, nu, fv, nv;
                int ju, jv;
                const uint8_t *srow;
                for (; ca < cb; ca++) {
                    u = rcol_a[ca - c0] + bu + ox;
                    v = rcol_c[ca - c0] + bv + oy;
                    if (!(u < u0 || u >= u1 || v < v0 || v >= v1)) break;
                }
                for (; cb > ca + 1; cb--) {
                    double uu = rcol_a[cb - 1 - c0] + bu + ox, vv = rcol_c[cb - 1 - c0] + bv + oy;
                    if (!(uu < u0 || uu >= u1 || vv < v0 || vv >= v1)) break;
                }
                if (ca >= cb) continue;
                /* u0 >= tx and u1 <= tx + w: every accepted u floors into [tx, tx + w) (v alike) */
                ju = ifloor(u); fu = ju; nu = fu + 1; ju -= tx;
                jv = ifloor(v); fv = jv; nv = fv + 1; jv -= ty;
                srow = pix + jv * w;
                if (i00 >= 0) {
                    if (i10 >= 0) ROT_ROW(1, 1);
                    else ROT_ROW(1, 0);
                } else {
                    if (i10 >= 0) ROT_ROW(0, 1);
                    else ROT_ROW(0, 0);
                }
                continue;
            }
#endif
            for (c = ca; c < cb; c++) {
                double u, v;
                int iu, iv;
                uint8_t p;
#if UT_FIXED_PATHS
                if (fxrow) {
                    int64_t U = rcol_af[c - c0] + fBU + fOX, V = rcol_cf[c - c0] + fBV + fOY, d;
                    int64_t fu = U & ((1ll << 40) - 1), fv = V & ((1ll << 40) - 1);
#ifdef GEOM_CHECK
                    {
                        /* a pixel the integers reject must be rejected by the doubles too */
                        double uu = rcol_a[c - c0] + bu + ox, vv = rcol_c[c - c0] + bv + oy;
                        int rej = (U - fU0 < -FXM) || (U - fU1 >= FXM) || (V - fV0 < -FXM) || (V - fV1 >= FXM);
                        if (rej && !(uu < u0 || uu >= u1 || vv < v0 || vv >= v1))
                            fprintf(stderr, "GEOM MISMATCH rotated reject u %.17g v %.17g\n", uu, vv);
                    }
#endif
                    d = U - fU0; if (d < -FXM) continue; if (d < FXM) goto slow;     /* u < u0 */
                    d = U - fU1; if (d >= FXM) continue; if (d > -FXM) goto slow;    /* u >= u1 */
                    d = V - fV0; if (d < -FXM) continue; if (d < FXM) goto slow;
                    d = V - fV1; if (d >= FXM) continue; if (d > -FXM) goto slow;
                    if (fu < FXM || fu > (1ll << 40) - FXM || fv < FXM || fv > (1ll << 40) - FXM) goto slow;
                    iu = (int)(U >> 40) - tx;                                         /* floor */
                    iv = (int)(V >> 40) - ty;
#ifdef GEOM_CHECK
                    {
                        double uu = rcol_a[c - c0] + bu + ox, vv = rcol_c[c - c0] + bv + oy;
                        if (uu < u0 || uu >= u1 || vv < v0 || vv >= v1 || ifloor(uu) - tx != iu || ifloor(vv) - ty != iv)
                            fprintf(stderr, "GEOM MISMATCH rotated pixel u %.17g v %.17g\n", uu, vv);
                    }
#endif
                    goto have;
                }
            slow:
#endif
                u = rcol_a[c - c0] + bu + ox;
                v = rcol_c[c - c0] + bv + oy;
                if (u < u0 || u >= u1 || v < v0 || v >= v1) continue;
                iu = ifloor(u) - tx;
                iv = ifloor(v) - ty;
#if UT_FIXED_PATHS
            have:
#endif
                if (iu < 0 || iv < 0 || iu >= w || iv >= h) continue;
                p = pix[iv * w + iu];
                if (!p) continue;
                switch (mode) {
                case MODE_DIRECT: dst[c] = p; break;
                case MODE_LUT: dst[c] = lut[p]; break;
                case MODE_ALPHA: dst[c] = blend_idx(lut ? lut[p] : p, dst[c], a256); break;
                case MODE_MASK: dst[c] = fixed; break;
                case MODE_MASK_ALPHA: dst[c] = blend_idx(fixed, dst[c], a256); break;
                }
            }
        }
    }
#undef rl
#undef rt
#undef rw
#undef rh
#undef x
#undef y
#undef ox
#undef oy
#undef xs
#undef ys
#undef rot
#undef alpha
}

#pragma GCC diagnostic pop

/* sprite helpers */
static int frame_of(Sprite *s, double sub) {
    int f;
    if (s->nframes <= 0) return -1;
    if (!UT_FIXED_PATHS || !dfloor_i(sub, &f)) f = ifloor(sub);    /* the same floor, without double arithmetic */
    f %= s->nframes;
    if (f < 0) f += s->nframes;
    return f;
}

static inline __attribute__((always_inline)) void draw_sprite_general_q(int spr, double sub, const BlitArgs *restrict b);
/* (draw_sprite_general_q for spec 082's walls: its own copy, so that draw_sprite_general keeps the body inline - with
 * four callers it had become a call of its own for every sprite drawn, ~0.4 - 0.7 ms of a 386's frame) */
static __attribute__((noinline)) void draw_sprite_general_qw(int spr, double sub, const BlitArgs *restrict b);
static int asriel_wall(int spr, double sub, BlitArgs *b);
static int aw_spr = -2;                    /* spr_asrielbg's index (-1: none), -2 before asriel_wall's first call */
void draw_sprite_general(int spr, double sub, double rl, double rt, double rw, double rh,
                         double x, double y, double ox, double oy, double xs, double ys, double rot,
                         uint32_t col, double alpha) {
    BlitArgs b;
    if (dr_rec && T.pix == g_screen.pix) {
        if (!g_null_render && spr >= 0 && spr < G.nspr) {
            /* (the doubles copied as bits: integer moves) */
            DrSpr a;
            a.spr = spr;
            memcpy(&a.sub, &sub, 8); memcpy(&a.rl, &rl, 8); memcpy(&a.rt, &rt, 8); memcpy(&a.rw, &rw, 8); memcpy(&a.rh, &rh, 8);
            memcpy(&a.x, &x, 8); memcpy(&a.y, &y, 8); memcpy(&a.ox, &ox, 8); memcpy(&a.oy, &oy, 8); memcpy(&a.xs, &xs, 8);
            memcpy(&a.ys, &ys, 8); memcpy(&a.rot, &rot, 8); memcpy(&a.alpha, &alpha, 8);
            a.col = col;
            dr_op_spr(&a);
        }
        return;
    }
    b.rl = rl; b.rt = rt; b.rw = rw; b.rh = rh; b.x = x; b.y = y; b.ox = ox; b.oy = oy;
    b.xs = xs; b.ys = ys; b.rot = rot; b.alpha = alpha; b.col = col; b.mask_mode = 0;
    /* whole numbers as integers too, for geo_whole / solid_half (blit_image: the same) */
    b.iw = (UT_FIXED_PATHS || g_geo_int) &&
           dwhole21(&b.rl, &b.irl) && dwhole21(&b.rt, &b.irt) && dwhole21(&b.rw, &b.irw) && dwhole21(&b.rh, &b.irh) &&
           dwhole21(&b.ox, &b.iox) && dwhole21(&b.oy, &b.ioy);
    if (__builtin_expect(g_lite != 0 || g_dither_alpha != 0, 0) && (spr == aw_spr || aw_spr == -2) && g_draw_inst) {
        /* (a copy: b's address does not leave this function on the usual way, so its fields can stay in registers) */
        BlitArgs bw = b;
        if (asriel_wall(spr, sub, &bw)) return;
    }
    PROF_PUSH(P_SPRSETUP);
    draw_sprite_general_q(spr, sub, &b);
    PROF_POP();
}

/* draw_solid's box for a view at half scale (a 640x480 room drawn at 320x240: battles, where monsters turn to dust)
 * with the sprite at scale 1, whole rectangle and origin (b->iw), a whole view offset, and a position whose fractions
 * are not within 2^-20 of a whole number (dbl_floor_guard_any; the dust's are random).  The double code below gives
 * c0 = ceil(X0 - 0.5) for X0 = (u0 - ox + x) / 2 + g_xo; with x = n + f, 0 < f < 1, and m = u0 - ox + n - 1 that is
 * g_xo + ceil((m + f) / 2) = g_xo + floor(m / 2) + 1 (m even: m / 2 + f / 2; odd: (m - 1) / 2 + (1 + f) / 2).  Its
 * value lies f / 2 or (1 - f) / 2 >= 2^-21 from a whole number, its four roundings stay below 2^-30: the same integer.
 * Likewise c1 (u1), r0, r1.  GEOM_CHECK builds compare with the doubles. */
static int solid_half(const Gfx *g, const BlitArgs *restrict b, Geo *q) {
    int gx, gy, nx, ny, u0, u1, v0, v1;
    if (dbits(g_xs) != 0x3FE0000000000000ull || dbits(g_ys) != 0x3FE0000000000000ull || !dwhole21(&g_xo, &gx) ||
        !dwhole21(&g_yo, &gy) || dbits(b->xs) != 0x3FF0000000000000ull || dbits(b->ys) != 0x3FF0000000000000ull ||
        !dbl_floor_guard_any(&b->x, &nx) || !dbl_floor_guard_any(&b->y, &ny))
        return 0;
    u0 = b->irl > g->tx ? b->irl : g->tx;
    v0 = b->irt > g->ty ? b->irt : g->ty;
    u1 = b->irl + b->irw < g->tx + g->w ? b->irl + b->irw : g->tx + g->w;
    v1 = b->irt + b->irh < g->ty + g->h ? b->irt + b->irh : g->ty + g->h;
    q->empty = u1 <= u0 || v1 <= v0;
    if (q->empty) return 1;
    q->c0 = gx + ((u0 - b->iox + nx - 1) >> 1) + 1;
    q->c1 = gx + ((u1 - b->iox + nx - 1) >> 1) + 1;
    q->r0 = gy + ((v0 - b->ioy + ny - 1) >> 1) + 1;
    q->r1 = gy + ((v1 - b->ioy + ny - 1) >> 1) + 1;
#ifdef GEOM_CHECK
    {
        double ax = b->xs * g_xs, bx = (b->x - b->ox * b->xs) * g_xs + g_xo, ay = b->ys * g_ys, by = (b->y - b->oy * b->ys) * g_ys + g_yo;
        double X0 = ax * u0 + bx, X1 = ax * u1 + bx, Y0 = ay * v0 + by, Y1 = ay * v1 + by;
        if (iceil(X0 - 0.5) != q->c0 || iceil(X1 - 0.5) != q->c1 || iceil(Y0 - 0.5) != q->r0 || iceil(Y1 - 0.5) != q->r1)
            fprintf(stderr, "GEOM MISMATCH solid_half x %.17g y %.17g\n", b->x, b->y);
    }
#endif
    return 1;
}
/* a frame of one colour (a stretched pixel for fades, bars, dust) is a rectangle fill; 1 if drawn
 * so (px: its pixels, loaded) */
static int rect_alpha(const double *alpha, int *a);
static int draw_solid(const Gfx *g, const uint8_t *px, const BlitArgs *restrict b) {
    const uint32_t col = b->col;
    Geo q;
    if (!(g->flags & 4) || g_no_fastfill || !px) return 0;
    /* the box from exact integer geometry (alpha 1: a256 256): whole positions (geo_whole, with its fraction guard),
     * a half-scale view (solid_half), few binary places (geo_fixed); the same fill as the doubles below */
    if ((UT_FIXED_PATHS || g_geo_int) && dzero(b->rot) && done(b->alpha) &&
        ((b->iw && gt_whole() && geo_whole(&q, g->tx, g->ty, g->w, g->h, b)) || (b->iw && solid_half(g, b, &q)) ||
         geo_fixed_b(&q, g->tx, g->ty, g->w, g->h, b))) {
        uint8_t ci = g->solid;
        if ((col & 0xFFFFFF) != 0xFFFFFF) ci = tint_lut(col & 0xFFFFFF)[ci];
        if (!q.empty) {
            PROF_PUSH(P_FILL);
            fill_fb_box(q.c0, q.c1, q.r0, q.r1, ci, 256);
            PROF_POP();
        }
        return 1;
    }
#if UT_FIXED_PATHS
    {
        /* whole scales, position and origin (a battle box's borders: a 5 x 5 pixel stretched by 114, -27 ..): the double
         * code's box values below are then exact - sums and products of whole numbers, the view's power of two and
         * offset - so the same box from the integers */
        int ixs, iys, ix, iy, a256;
        if (b->iw && dzero(b->rot) && gt_fixed() && dbl_get_int(&b->xs, &ixs) && dbl_get_int(&b->ys, &iys) && ixs && iys &&
            ixs > -4096 && ixs < 4096 && iys > -4096 && iys < 4096 && dbl_get_int(&b->x, &ix) && dbl_get_int(&b->y, &iy) &&
            b->iox > -(1 << 16) && b->iox < (1 << 16) && b->ioy > -(1 << 16) && b->ioy < (1 << 16) &&
            (done(b->alpha) || (rect_alpha(&b->alpha, &a256) && a256 >= 0))) {
            const int u0 = b->irl > g->tx ? b->irl : g->tx, v0 = b->irt > g->ty ? b->irt : g->ty;
            const int u1 = b->irl + b->irw < g->tx + g->w ? b->irl + b->irw : g->tx + g->w;
            const int v1 = b->irt + b->irh < g->ty + g->h ? b->irt + b->irh : g->ty + g->h;
            uint8_t ci = g->solid;
            if (done(b->alpha)) a256 = 256;
            if ((col & 0xFFFFFF) != 0xFFFFFF) ci = tint_lut(col & 0xFFFFFF)[ci];
            if (u1 > u0 && v1 > v0 && u0 > -(1 << 16) && u1 < (1 << 16) && v0 > -(1 << 16) && v1 < (1 << 16)) {
                /* X = (xs u + x - ox xs) g_xs + g_xo, the box [ceil(X0 - 1/2), ceil(X1 - 1/2)) as fill_fb_rect makes it */
                int64_t X0 = fx_scale((int64_t)((int64_t)ixs * u0 + ix - (int64_t)b->iox * ixs) * FX_ONE, gt_kx) + gt_xo;
                int64_t X1 = fx_scale((int64_t)((int64_t)ixs * u1 + ix - (int64_t)b->iox * ixs) * FX_ONE, gt_kx) + gt_xo;
                int64_t Y0 = fx_scale((int64_t)((int64_t)iys * v0 + iy - (int64_t)b->ioy * iys) * FX_ONE, gt_ky) + gt_yo;
                int64_t Y1 = fx_scale((int64_t)((int64_t)iys * v1 + iy - (int64_t)b->ioy * iys) * FX_ONE, gt_ky) + gt_yo, t;
                if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
                if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
#ifdef UT_SELFCHECK
                {
                    double ax = b->xs * g_xs, bx = (b->x - b->ox * b->xs) * g_xs + g_xo, ay = b->ys * g_ys, by = (b->y - b->oy * b->ys) * g_ys + g_yo;
                    double P0 = ax * u0 + bx, P1 = ax * u1 + bx, Q0 = ay * v0 + by, Q1 = ay * v1 + by, w;
                    if (P0 > P1) { w = P0; P0 = P1; P1 = w; }
                    if (Q0 > Q1) { w = Q0; Q0 = Q1; Q1 = w; }
                    SELFCHECK(fx_ceil(X0 - FX_HALF) == iceil(P0 - 0.5) && fx_ceil(X1 - FX_HALF) == iceil(P1 - 0.5) &&
                              fx_ceil(Y0 - FX_HALF) == iceil(Q0 - 0.5) && fx_ceil(Y1 - FX_HALF) == iceil(Q1 - 0.5), "solid whole box");
                }
#endif
                if (a256 < 256 && !DITHER_ALPHA) blend_setup(a256);
                PROF_PUSH(P_FILL);
                fill_fb_box(fx_ceil(X0 - FX_HALF), fx_ceil(X1 - FX_HALF), fx_ceil(Y0 - FX_HALF), fx_ceil(Y1 - FX_HALF), ci, a256);
                PROF_POP();
            }
            return 1;
        }
    }
#endif
    {
        const double rl = b->rl, rt = b->rt, rw = b->rw, rh = b->rh, x = b->x, y = b->y, ox = b->ox, oy = b->oy;
        const double xs = b->xs, ys = b->ys, rot = b->rot, alpha = b->alpha;
        if ((rot == 0 || fmod(rot, 360.0) == 0) && alpha > 1.0 / 64) {
            /* single-colour sprite (e.g. a stretched black pixel used for fades): it's a rectangle fill */
            double u0 = rl > g->tx ? rl : g->tx, v0 = rt > g->ty ? rt : g->ty;
            double u1 = (rl + rw) < (g->tx + g->w) ? (rl + rw) : (g->tx + g->w);
            double v1 = (rt + rh) < (g->ty + g->h) ? (rt + rh) : (g->ty + g->h);
            uint8_t ci = g->solid;
            int a256 = (int)(alpha * 256 + 0.5);
            if (a256 >= 252 || !g_alphablend) a256 = 256;
            if ((col & 0xFFFFFF) != 0xFFFFFF) ci = tint_lut(col & 0xFFFFFF)[ci];
            if (u1 > u0 && v1 > v0 && xs != 0 && ys != 0) {
                double ax = xs * g_xs, bx = (x - ox * xs) * g_xs + g_xo;
                double ay = ys * g_ys, by = (y - oy * ys) * g_ys + g_yo;
                /* (a dithered fill reads no blend table: Core's glow, its alpha new every frame, made one each) */
                if (a256 < 256 && !DITHER_ALPHA) blend_setup(a256);
                fill_fb_rect(ax * u0 + bx, ay * v0 + by, ax * u1 + bx, ay * v1 + by, ci, a256);
            }
            return 1;
        }
    }
    return 0;
}
/* Sprite rows used by dr.c and Waterfall at view scale 1: pieces k0 .. k1 - 1 of sprite spr's frame graphic gid, sprite
 * pixel (0, 0) of piece k on target pixel (cx + k * step, cy), alpha a256 (dr.c's key: 256 opaque, else the blend), no
 * tint - the pixels blit_image_q draws for each piece at those whole-pixel places (its contiguous rows: copies of the
 * opaque runs, or the complete alpha map's blend of an opaque graphic), set up once for the row.  0 when this case is
 * not one of those (nothing drawn: the caller draws the pieces one by one). */
int blit_srow(int spr, int gid, int cx, int step, int k0, int k1, int cy, int a256) {
    const Sprite *sp;
    if (g_lcell_on && T.pix == g_screen.pix) lcell_full();
    Gfx *g;
    const uint8_t *px;
    AMap *am = NULL;
    int opaque, k, r0, r1, u0, u1, v0, v1, cl0, cl1;
    if (g_null_render) return 1;
    if (spr < 0 || spr >= G.nspr || gid < 0 || g_ffast_active || a256 < 0 || a256 > 256) return 0;
    sp = &G.spr[spr];
    g = &G.gfx[gid];
    if (g->flags & 4) {
        /* one colour, opaque: draw_solid's fill of each piece's box at these whole-pixel places */
        if (a256 != 256 || g_no_fastfill || !gfx_pixels(gid)) return 0;
        u0 = g->tx > 0 ? g->tx : 0; u1 = g->tx + g->w < sp->w ? g->tx + g->w : sp->w;
        v0 = g->ty > 0 ? g->ty : 0; v1 = g->ty + g->h < sp->h ? g->ty + g->h : sp->h;
        if (u1 <= u0 || v1 <= v0) return 1;
        for (k = k0; k < k1; k++) {
            int X = cx + k * step;
            fill_fb_box(X + u0, X + u1, cy + v0, cy + v1, g->solid, 256);
        }
        return 1;
    }
    opaque = (g->flags & 2) != 0;
    if (!opaque && !g->runs) return 0;
    px = gfx_pixels(gid);
    if (!px) return 0;
    if (a256 < 256 && !opaque) return 0;
    /* the graphic's part within the sprite (blit_image_q's u0..u1, v0..v1): columns [u0, u1), rows [v0, v1) */
    u0 = g->tx > 0 ? g->tx : 0; u1 = g->tx + g->w < sp->w ? g->tx + g->w : sp->w;
    v0 = g->ty > 0 ? g->ty : 0; v1 = g->ty + g->h < sp->h ? g->ty + g->h : sp->h;
    if (u1 <= u0 || v1 <= v0) return 1;
    gfx_flush();
    if (a256 < 256) {
        blend_setup(a256);
        am = am_get(a256, (long)(k1 - k0) * (u1 - u0) * (v1 - v0));
        if (!am || am->nok != 256) return 0;
    }
    r0 = cy + v0; r1 = cy + v1;
    if (r0 < 0) r0 = 0;
    if (r1 > T.h) r1 = T.h;
    cl0 = 0; cl1 = T.w;
    if (gc_on) {
        if (r0 < gc_y0) r0 = gc_y0;
        if (r1 > gc_y1) r1 = gc_y1;
        if (cl0 < gc_x0) cl0 = gc_x0;
        if (cl1 > gc_x1) cl1 = gc_x1;
    }
    if (r0 >= r1) return 1;
    g_srow = g->srow;
    g_runs = g->runs;
    for (k = k0; k < k1; k++) {
        int X = cx + k * step, c0 = X + u0, c1 = X + u1, colbase = -X - g->tx, r;
        if (c0 < cl0) c0 = cl0;
        if (c1 > cl1) c1 = cl1;
        if (c0 >= c1) continue;
        /* (target column c shows graphic column c + colbase, target row r graphic row r - cy - ty) */
        if (am) {
            const uint8_t *src = px + (long)(r0 - cy - g->ty) * g->w + colbase + c0;
            uint8_t *dst = T.pix + r0 * T.w + c0;
            for (r = r0; r < r1; r++, src += g->w, dst += T.w) am_run_full_op(am->m, dst, src, c1 - c0);
        } else if (opaque) {
            const uint8_t *src = px + (long)(r0 - cy - g->ty) * g->w + colbase + c0;
            uint8_t *dst = T.pix + r0 * T.w + c0;
            for (r = r0; r < r1; r++, src += g->w, dst += T.w) copy_run(dst, src, c1 - c0);
        } else
            rows_runs_unit(px + (long)(r0 - cy - g->ty) * g->w, g->w, g->srow + (r0 - cy - g->ty), r1 - r0,
                           colbase + c0, colbase + c1, T.pix + r0 * T.w - colbase, T.w);
    }
    g_srow = NULL;
    g_runs = NULL;
    return 1;
}
static void draw_sprite_frame(int spr, int f, const BlitArgs *restrict b);
static inline __attribute__((always_inline)) void draw_sprite_general_q(int spr, double sub, const BlitArgs *restrict b) {
    int f;
    if (g_null_render || spr < 0 || spr >= G.nspr) return;
    f = frame_of(&G.spr[spr], sub);
    if (f < 0) return;
    draw_sprite_frame(spr, f, b);
}
/* frame f (frame_of) of sprite spr */
static void draw_sprite_frame(int spr, int f, const BlitArgs *restrict b) {
    int gid;
    Gfx *g;
    const Sprite *s = &G.spr[spr];
    extern int g_lite_nuke_explosion;
    /* Keep the two small ignition frames, then reuse every fourth frame
     * of the large blast. Select before loading so even the fallback
     * blitter uses only these frames. Animation and masks stay as before. */
    if (spr == g_lite_nuke_explosion && g_ffast_active && f >= 2 && T.pix == g_screen.pix &&
        b->iw && b->irl == 0 && b->irt == 0 && b->irw == s->w && b->irh == s->h) {
        int sample = 2 + ((f - 2) & ~3);
        if (s->frames[sample] >= 0) f = sample;
    }
    gid = s->frames[f];
    if (gid < 0) return;
    g = &G.gfx[gid];
    if (g_lcell_on && T.pix == g_screen.pix) { extern const char *g_lc_what; g_lc_what = G.spr[spr].name->s; }
    if (g_ffast_active && ffast_sprite(spr, f, gid, b->rl, b->rt, b->rw, b->rh, b->x, b->y, b->ox, b->oy, b->xs, b->ys, b->rot,
                                       b->col, b->alpha)) return;
    /* (Lite's cells: the box the exact blitter draws in - ffast's copies mark their own) */
    if (g_lcell_on && T.pix == g_screen.pix) lcell_sprite(spr, b->rl, b->rt, b->rw, b->rh, b->x, b->y, b->ox, b->oy, b->xs, b->ys, b->rot);
    {
        const uint8_t *px = gfx_pixels(gid);
        if (__builtin_expect(!g_blit_cap, 1) && draw_solid(g, px, b)) return;
        g_blit_opaque = (g->flags & 2) != 0;
        g_srow = g->srow;
        g_runs = g->runs;
        g_blit_gid = gid;
        PROF_PUSH(P_BLIT);    /* as blit_image() */
        blit_image_q(px, g->w, g->h, g->tx, g->ty, b);   /* b->mask_mode is 0 */
        PROF_POP();
        g_blit_gid = -1;
        g_blit_opaque = 0;
        g_srow = NULL;
        g_runs = NULL;
    }
}

int dr_far_turned(int spr, const double *x, const double *y, const double *xs, const double *ys);     /* dr.c */
/* *d = *s with integer moves (GCC copies a double through the 387: fld + fstp, ~45 clocks on a 386 + 387) */
static inline void dcopy(double *d, const double *s) {
    ((DBits *)d)->w[0] = ((const DBits *)s)->w[0];
    ((DBits *)d)->w[1] = ((const DBits *)s)->w[1];
}
/* draw_sprite_ext's sprite part, b's position, scales, angle, colour and alpha set */
static void draw_sprite_b(int spr, double sub, BlitArgs *restrict b) {
    /* the size and origin as doubles (int_dbl: without a co-processor a conversion is a library call, with a 387 a
     * fild and a store each), kept for the last values: a frame draws the same sprite many times in a row (dust) */
    static int lw = -1, lh, lox, loy;
    static double dw, dh, dox, doy;
    Sprite *s = &G.spr[spr];
    int f, gid;
    /* a turned sprite far off the target draws nothing (dr.c dr_far_turned): its transform is not made.  (Asked only
     * at 2048 or more from the room's origin: the test is not made for the turned bullets on the screen) */
    if (!dzero(b->rot) && ((DBL_HI(&b->x) & 0x7FF00000u) >= 0x40A00000u || (DBL_HI(&b->y) & 0x7FF00000u) >= 0x40A00000u) &&
        !g_lcell_on && !g_ffast_active && dr_far_turned(spr, &b->x, &b->y, &b->xs, &b->ys))
        return;
    if (s->w != lw || s->h != lh || s->ox != lox || s->oy != loy) {
        lw = s->w; lh = s->h; lox = s->ox; loy = s->oy;
        dw = int_dbl(lw); dh = int_dbl(lh); dox = int_dbl(lox); doy = int_dbl(loy);
    }
    b->rl = 0; b->rt = 0;
    dcopy(&b->rw, &dw);
    dcopy(&b->rh, &dh);
    dcopy(&b->ox, &dox);
    dcopy(&b->oy, &doy);
    b->mask_mode = 0;
    b->iw = 1; b->irl = 0; b->irt = 0; b->irw = s->w; b->irh = s->h; b->iox = s->ox; b->ioy = s->oy;
    /* a loaded one-colour frame (hundreds of dust particles, bars, fades) straight to its fill:
     * what draw_sprite_general does for it, without the general set-up */
    if ((f = frame_of(s, sub)) < 0) return;
    if ((gid = s->frames[f]) >= 0) {
        Gfx *g = &G.gfx[gid];
        if ((g->flags & 4) && g->pix) {
            g->lru = gfx_clock;     /* as gfx_pixels() */
            if (draw_solid(g, g->pix, b)) return;
        }
    }
    PROF_PUSH(P_SPRSETUP);    /* as draw_sprite_general(), the frame computed once */
    draw_sprite_frame(spr, f, b);
    PROF_POP();
}
static double __attribute__((noinline)) lite_alpha_override(double alpha) {
    extern uint8_t *g_lite_alpha;
    extern Instance *g_draw_inst;
    int o = g_draw_inst ? g_draw_inst->obj : -1;
    if ((unsigned)o < (unsigned)G.nobj && g_lite_alpha[o])
        return g_lite_alpha[o] == 255 ? 1.0 : int_dbl(g_lite_alpha[o]) * (1.0 / 255);
    return alpha;
}
/* ---- Scenery: Reduced (g_lite), spec 083: Asriel's afterimages in his first fight (obj_afterimage_asriel: a copy of
 * the body at twice its size made each frame, drawn ~22 times as its alpha falls from 0.48 to ~0.06 - up to 23 at once).
 * With -lite its draw_sprite_ext is done only while the alpha passed is 0.25 or more, and of those afterimages only one
 * in two: the afterimages are counted at their first Draw (kept by id, 64 slots: ~23 live) and the odd ones are not
 * drawn.  Their events run as before (alpha, hue, colour, the destroy); only these pixels change. */
static int ai_obj = -2;                          /* obj_afterimage_asriel's index (-1: none), -2 before the first look */
static struct { int32_t id; uint8_t draw; } ai_tab[64];
static unsigned ai_count;
static int afterimage_skip(double alpha) {
    const uint64_t ab = dbits(alpha);
    int slot;
    if (ai_obj == -2) ai_obj = find_object("obj_afterimage_asriel");
    if (g_draw_inst->obj != ai_obj || ai_obj < 0) return 0;
    if ((ab >> 63) || ab < 0x3FD0000000000000ull) return 1;          /* below 0.25 (or not a number above it) */
    slot = (int)((unsigned)g_draw_inst->id & 63);
    if (ai_tab[slot].id != g_draw_inst->id || !ai_tab[slot].draw) {        /* its first Draw: counted */
        ai_tab[slot].id = g_draw_inst->id;
        ai_tab[slot].draw = (uint8_t)(1 + (ai_count++ & 1));              /* 1: drawn, 2: not */
    }
    return ai_tab[slot].draw != 1;
}
/* Scenery: Reduced, spec 089 b: Mettaton NEO's wings (obj_mneo_body's two blits of spr_mneo_burst, tilted at most 2
 * degrees, alpha 0.4 .. 0.9) are decoration: drawn unturned - the axis-aligned blit, with the screen door in the 386
 * quality - instead of two turned blended walks of 32000 pixels a frame.  (Decided where the call is made, so a frame
 * dr.c records keeps it too.) */
/* Scenery: Reduced, round 9 (specs 094-096): the bodies of the everyday battles - the Royal Guards' (obj_barabody),
 * Mettaton's box form (obj_mettatonb_body), Pyrope's (obj_pyropebody) - are decoration (no parent, nothing collides
 * with them).  Their sprites turned by at most LITE_SMALL_TURN degrees either way (a box wobbling 2 degrees, a fist and
 * a head 4) are drawn unturned: the axis-aligned blit instead of the turned walk, which was most of these battles'
 * drawing on a 386 (all turns dropped: Mettaton's quiz -16 ms a frame, Pyrope -17, the guards -8).  Larger turns (a
 * falchion at 30 degrees, Pyrope's swinging feet, Mettaton sliding) are drawn as before.  The guards' legs and shoes,
 * stretched by 2 +- 0.05 .. 0.1 as they breathe, are drawn at 2 (the stretch's own blit path: -2.5 ms a frame). */
#define LITE_SMALL_TURN 5
static int st_obj[3] = {-2, -2, -2};
static int __attribute__((noinline)) lite_small_turn(int obj, double rot) {
    if (st_obj[0] == -2) {
        st_obj[0] = find_object("obj_barabody"); st_obj[1] = find_object("obj_mettatonb_body");
        st_obj[2] = find_object("obj_pyropebody");
    }
    if (obj < 0 || (obj != st_obj[0] && obj != st_obj[1] && obj != st_obj[2])) return 0;
    return rot >= -LITE_SMALL_TURN && rot <= LITE_SMALL_TURN;
}
/* the guards' scales near 2 (obj_barabody: 2 +- 0.1 at most) made 2 */
static void __attribute__((noinline)) lite_bara_scale(int obj, double *xs, double *ys) {
    if (st_obj[0] == -2) lite_small_turn(-1, 0);
    if (obj != st_obj[0] || obj < 0) return;
    if (*xs > 1.89 && *xs < 2.11) *xs = 2;
    if (*ys > 1.89 && *ys < 2.11) *ys = 2;
}
static int lw_obj = -2, lw_spr = -2;
static int __attribute__((noinline)) lite_unturn(int spr) {
    if (lw_obj == -2) {
        int n;
        lw_obj = find_object("obj_mneo_body");
        lw_spr = -1;
        for (n = 0; n < G.nspr; n++)
            if (G.spr[n].name && !strcmp(G.spr[n].name->s, "spr_mneo_burst")) { lw_spr = n; break; }
    }
    return spr == lw_spr && lw_spr >= 0 && g_draw_inst->obj == lw_obj;
}
void draw_sprite_ext(int spr, double sub, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha) {
    BlitArgs b;
    extern uint8_t *g_lite_alpha;
    if (g_null_render || spr < 0 || spr >= G.nspr) return;
    if (__builtin_expect(g_lite_alpha != NULL, 0)) alpha = lite_alpha_override(alpha);
    if (__builtin_expect(g_lite != 0, 0) && g_draw_inst) {
        if (lite_unturn(spr) || (dbits(rot) << 1 && lite_small_turn(g_draw_inst->obj, rot))) rot = 0;
        lite_bara_scale(g_draw_inst->obj, &xs, &ys);
    }
    if (dr_rec && T.pix == g_screen.pix) {
        DrSprX a;
        a.spr = spr;
        memcpy(&a.sub, &sub, 8); memcpy(&a.x, &x, 8); memcpy(&a.y, &y, 8); memcpy(&a.xs, &xs, 8); memcpy(&a.ys, &ys, 8);
        memcpy(&a.rot, &rot, 8); memcpy(&a.alpha, &alpha, 8);
        a.col = col;
        dr_op_sprx(&a);
        return;
    }
    if (__builtin_expect(g_lite != 0, 0) && g_draw_inst && afterimage_skip(alpha)) return;
    b.x = x; b.y = y; b.xs = xs; b.ys = ys; b.rot = rot; b.alpha = alpha; b.col = col;
    draw_sprite_b(spr, sub, &b);
}
/* -lite: a sprite stretched over the whole screen at an alpha between 0 and 1 is a fade (a door's obj_unfader).
 *  - A one-colour sprite that covers the whole target and is the last thing the frame draws is not drawn at all:
 *    the card's palette is blended towards its colour instead (dr.c pf_decide, gfx_pfade_present below).
 *  - Otherwise it is drawn in two steps: not at all below a third, at a half up to two thirds, solid from there. */
int dr_pfade_note(uint32_t rgb, int a256, int has_op);
int plat_palfade_ok(void);
void plat_set_palette(const uint8_t *pal768);
static int lite_fade(const Instance *in, int spr, double *al) {
    uint32_t hi = DBL_HI(&in->image_alpha);
    const Sprite *sp;
    int xs, ys, k;
    *al = in->image_alpha;
    if (DBL_HI(&in->image_xscale) - 0x40200000u >= 0x3FD00000u || DBL_HI(&in->image_yscale) - 0x40200000u >= 0x3FD00000u) return 1;
    if ((hi & 0x7FFFFFFFu) >= 0x7FF00000u) return 1;
    if (!dbl_get_int(&in->image_xscale, &xs) || !dbl_get_int(&in->image_yscale, &ys) || xs < 8 || ys < 8) return 1;
    sp = &G.spr[spr];
    if (xs > 30000 / (sp->w > 0 ? sp->w : 1) || ys > 30000 / (sp->h > 0 ? sp->h : 1)) return 1;
    if (xs * sp->w < T.w || ys * sp->h < T.h) return 1;
    if ((int32_t)hi < 0 || !(hi | DBL_LO(&in->image_alpha))) return 0;
    if (hi >= 0x3FF00000u) k = 1;
    else if (hi < 0x3FD55555u) k = 0;
    else { k = 1; *al = hi < 0x3FE55555u ? 0.5 : 1.0; }
    if (dr_rec == 1 && T.pix == g_screen.pix && plat_palfade_ok() && (in->image_blend & 0xFFFFFF) == 0xFFFFFF &&
        !((DBL_HI(&in->image_angle) & 0x7FFFFFFFu) | DBL_LO(&in->image_angle)) && sp->nframes > 0) {
        int x, y, gx, gy, sc2 = 0, gid, f;
        if (DBL_HI(&g_xs) == 0x3FF00000u && !DBL_LO(&g_xs) && DBL_HI(&g_ys) == 0x3FF00000u && !DBL_LO(&g_ys)) sc2 = 2;
        else if (DBL_HI(&g_xs) == 0x3FE00000u && !DBL_LO(&g_xs) && DBL_HI(&g_ys) == 0x3FE00000u && !DBL_LO(&g_ys)) sc2 = 1;
        if (sc2 && dbl_floor_int(&in->image_index, &f) && f > -100000 && f < 100000 &&
            dbl_get_int(&in->x, &x) && dbl_get_int(&in->y, &y) && dbl_get_int(&g_xo, &gx) && dbl_get_int(&g_yo, &gy) &&
            x > -30000 && x < 30000 && y > -30000 && y < 30000 && gx > -30000 && gx < 30000 && gy > -30000 && gy < 30000) {
            long X0 = (long)(x - sp->ox * xs) * sc2 + 2L * gx, X1 = X0 + (long)sp->w * xs * sc2;
            long Y0 = (long)(y - sp->oy * ys) * sc2 + 2L * gy, Y1 = Y0 + (long)sp->h * ys * sc2;
            if (X0 <= 0 && Y0 <= 0 && X1 >= 2L * T.w && Y1 >= 2L * T.h) {
                Gfx *g;
                f %= sp->nframes;
                if (f < 0) f += sp->nframes;
                gid = sp->frames[f];
                g = &G.gfx[gid];
                if (gfx_pixels(gid) && (g->flags & 4) && g->tx == 0 && g->ty == 0 && g->w == sp->w && g->h == sp->h) {
                    int a256 = hi >= 0x3FF00000u ? 256 : hi <= 0x3F900000u ? 0 : (int)(in->image_alpha * 256 + 0.5);
                    const uint8_t *c = &G.pal[(int)g->solid * 3];
                    if (a256 >= 252) a256 = 256;
                    if (!a256) return 0;
                    dr_pfade_note(((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | c[2], a256, k);
                }
            }
        }
    }
    return k;
}
static uint8_t pf_pal[768];
static uint32_t pf_rgb[8], pf_rgb_ap[8];
static int pf_a[8], pf_a_ap[8], pf_cnt, pf_cnt_ap;
int gfx_pfade_active(void) { return pf_cnt != 0 || pf_cnt_ap != 0; }
void gfx_pfade_set(int n, const uint32_t *rgb, const int *a256) {
    int k;
    pf_cnt = n > 8 ? 8 : n;
    for (k = 0; k < pf_cnt; k++) { pf_rgb[k] = rgb[k]; pf_a[k] = a256[k]; }
}
const uint8_t *gfx_pal_now(void) { return pf_cnt_ap ? pf_pal : G.pal; }
void gfx_pfade_present(void) {
    int i, k, same = pf_cnt == pf_cnt_ap;
    for (k = 0; same && k < pf_cnt; k++) same = pf_rgb[k] == pf_rgb_ap[k] && pf_a[k] == pf_a_ap[k];
    if (same) return;
    for (k = 0; k < pf_cnt; k++) { pf_rgb_ap[k] = pf_rgb[k]; pf_a_ap[k] = pf_a[k]; }
    pf_cnt_ap = pf_cnt;
    if (!pf_cnt) { plat_set_palette(G.pal); return; }
    memcpy(pf_pal, G.pal, 768);
    for (k = 0; k < pf_cnt; k++) {
        uint16_t a = (uint16_t)pf_a[k], na = (uint16_t)(256 - a);
        uint16_t cr = (uint16_t)((pf_rgb[k] >> 16) & 255) * a + 128, cg = (uint16_t)((pf_rgb[k] >> 8) & 255) * a + 128;
        uint16_t cb = (uint16_t)(pf_rgb[k] & 255) * a + 128;
        uint8_t *p = pf_pal;
        for (i = 0; i < 256; i++, p += 3) {
            p[0] = (uint8_t)((uint16_t)(p[0] * na + cr) >> 8);
            p[1] = (uint8_t)((uint16_t)(p[1] * na + cg) >> 8);
            p[2] = (uint8_t)((uint16_t)(p[2] * na + cb) >> 8);
        }
    }
    plat_set_palette(pf_pal);
}
void gfx_pfade_reset(void) {
    pf_cnt = 0;
    if (pf_cnt_ap) { pf_cnt_ap = 0; plat_set_palette(G.pal); }
}
/* an instance without a Draw event (draw.c): draw_sprite_ext(in->sprite_index, in->image_index, in->x, in->y,
 * in->image_xscale, in->image_yscale, in->image_angle, in->image_blend, in->image_alpha) with the values copied from the
 * instance as they are - no double passed by value and copied again (each through the 387: the dust's ~960
 * particles a frame, ~14 of them each) */
static void __attribute__((noinline)) draw_sprite_inst_lite(const Instance *in) {
    BlitArgs b;
    int spr = in->sprite_index;
    double al, sub = in->image_index;
    extern uint8_t *g_lite_plain;
    if (DBL_HI(&in->image_xscale) - 0x40200000u >= 0x3FD00000u || DBL_HI(&in->image_yscale) - 0x40200000u >= 0x3FD00000u)
        al = in->image_alpha;
    else if (!lite_fade(in, spr, &al)) return;
    if (g_lite_plain && (unsigned)in->obj < (unsigned)G.nobj) {
        uint8_t lp = g_lite_plain[in->obj];
        if (lp & 8) sub = 0;
        if (lp & 6) {
            if ((lp & 2) || (uint32_t)in->id % 3u) return;
        } else if (lp & 1) {
            static const double zero = 0, one = 1.0;
            if (DBL_HI(&in->image_alpha) < 0x3FE00000u || (int32_t)DBL_HI(&in->image_alpha) < 0) return;
            if (dr_rec && T.pix == g_screen.pix) {
                DrSprX a;
                a.spr = spr;
                memcpy(&a.sub, &in->image_index, 8); memcpy(&a.x, &in->x, 8); memcpy(&a.y, &in->y, 8);
                memcpy(&a.xs, &in->image_xscale, 8); memcpy(&a.ys, &in->image_yscale, 8); memcpy(&a.rot, &zero, 8);
                memcpy(&a.alpha, &one, 8);
                a.col = (uint32_t)in->image_blend;
                dr_op_sprx(&a);
                return;
            }
            b.x = in->x; b.y = in->y; b.xs = in->image_xscale; b.ys = in->image_yscale; b.rot = 0; b.alpha = 1; b.col = (uint32_t)in->image_blend;
            draw_sprite_b(spr, in->image_index, &b);
            return;
        }
    }
    if (dr_rec && T.pix == g_screen.pix) {
        DrSprX a;
        a.spr = spr;
        memcpy(&a.sub, &sub, 8); memcpy(&a.x, &in->x, 8); memcpy(&a.y, &in->y, 8);
        memcpy(&a.xs, &in->image_xscale, 8); memcpy(&a.ys, &in->image_yscale, 8); memcpy(&a.rot, &in->image_angle, 8);
        memcpy(&a.alpha, &al, 8);
        a.col = (uint32_t)in->image_blend;
        dr_op_sprx(&a);
        return;
    }
    dcopy(&b.x, &in->x);
    dcopy(&b.y, &in->y);
    dcopy(&b.xs, &in->image_xscale);
    dcopy(&b.ys, &in->image_yscale);
    dcopy(&b.rot, &in->image_angle);
    dcopy(&b.alpha, &al);
    b.col = (uint32_t)in->image_blend;
    draw_sprite_b(spr, sub, &b);
}
void draw_sprite_inst(const Instance *in) {
    BlitArgs b;
    int spr = in->sprite_index;
    extern int g_lite;
    if (g_null_render || spr < 0 || spr >= G.nspr) return;
    if (__builtin_expect(g_lite != 0, 0)) { draw_sprite_inst_lite(in); return; }
    if (dr_rec && T.pix == g_screen.pix) {
        DrSprX a;
        a.spr = spr;
        memcpy(&a.sub, &in->image_index, 8); memcpy(&a.x, &in->x, 8); memcpy(&a.y, &in->y, 8);
        memcpy(&a.xs, &in->image_xscale, 8); memcpy(&a.ys, &in->image_yscale, 8); memcpy(&a.rot, &in->image_angle, 8);
        memcpy(&a.alpha, &in->image_alpha, 8);
        a.col = (uint32_t)in->image_blend;
        dr_op_sprx(&a);
        return;
    }
    dcopy(&b.x, &in->x);
    dcopy(&b.y, &in->y);
    dcopy(&b.xs, &in->image_xscale);
    dcopy(&b.ys, &in->image_yscale);
    dcopy(&b.rot, &in->image_angle);
    dcopy(&b.alpha, &in->image_alpha);
    b.col = (uint32_t)in->image_blend;
    draw_sprite_b(spr, in->image_index, &b);
}

/* ---- a sprite drawn at once at scale 1, unturned, at alpha 1, in a view at half scale with a whole offset (a battle), its
 * position's fractions not within 2^-20 of a whole number (dbl_floor_guard_any: moving things, the dust), its frame
 * loaded.  The double code's box is then solid_half's (above), and its sample of column c, floor(2 (c + 0.5 - bx)) for
 * bx = (x - ox) / 2 + g_xo, is 2 (c - g_xo) - nx + ox (with x = nx + f, 0 < f < 1: the value's fraction is 1 - f, the
 * double code's roundings below 2^-30); rows alike.  So a one-colour frame is draw_solid's fill of that box (the dust),
 * another one blit_image_q's half-size copy where blit_image_q takes it (the same first column and row, then every
 * second one: Asgore's fire), without the set-up of either.  0: drawn the usual way (nothing done that it would not do).
 * For an instance without a Draw event, from draw.c's draw loop (gfx_quick_inst), and from dr.c's replay of such an
 * instance's recorded draw (gfx_quick_sprx: Toriel's fire, in the frames dr.c records). */
static unsigned qh_seen = ~0u;
static int qh_ok, qh_gx, qh_gy;
unsigned long g_st_quick[2];      /* (statistics) sprites drawn so: fills, half-size copies */
static int quick_spr(int spr, const double *sub, const double *x, const double *y, uint32_t col) {
    const Sprite *s;
    Gfx *g;
    int f, gid, nx, ny, u0, v0, u1, v1, c0, c1, r0, r1;
    if (g_lcell_on || g_ffast_active || g_no_fastfill || g_null_render || (unsigned)spr >= (unsigned)G.nspr) return 0;
    if (qh_seen != gt_gen) {
        qh_seen = gt_gen;
        qh_ok = dbits(g_xs) == 0x3FE0000000000000ull && dbits(g_ys) == 0x3FE0000000000000ull && dwhole21(&g_xo, &qh_gx) &&
                dwhole21(&g_yo, &qh_gy);
    }
    if (!qh_ok || !dbl_floor_guard_any(x, &nx) || !dbl_floor_guard_any(y, &ny)) return 0;     /* (whole positions: not here) */
    s = &G.spr[spr];
    if ((f = frame_of((Sprite *)s, *sub)) < 0 || (gid = s->frames[f]) < 0) return 0;
    g = &G.gfx[gid];
    if (!g->pix) return 0;
    col &= 0xFFFFFF;
    u0 = g->tx > 0 ? g->tx : 0;
    v0 = g->ty > 0 ? g->ty : 0;
    u1 = s->w < g->tx + g->w ? s->w : g->tx + g->w;
    v1 = s->h < g->ty + g->h ? s->h : g->ty + g->h;
    g->lru = gfx_clock;                                   /* (as gfx_pixels) */
    if (u1 <= u0 || v1 <= v0) return 1;                   /* (nothing drawn: an empty rectangle) */
    c0 = qh_gx + ((u0 - s->ox + nx - 1) >> 1) + 1;
    c1 = qh_gx + ((u1 - s->ox + nx - 1) >> 1) + 1;
    r0 = qh_gy + ((v0 - s->oy + ny - 1) >> 1) + 1;
    r1 = qh_gy + ((v1 - s->oy + ny - 1) >> 1) + 1;
    if (g->flags & 4) {
        /* draw_solid: the box's fill (fill_fb_box cuts it to dr.c's rectangle) */
        uint8_t ci = g->solid;
        if (col != 0xFFFFFF) ci = tint_lut(col)[ci];
        if (!gc_on && !dr_dry && c0 >= 0 && r0 >= 0 && c1 <= T.w && r1 <= T.h && c1 - c0 <= 4 && r1 - r0 <= 4 &&
            T.w > 4 && T.h > 4 && flowey_row_step() == 1) {
            /* a few pixels inside the target, no clip (a monster's dust: ~1000 particles a frame, each a pixel or
             * four): fill_fb_box's rows at once - the same pixels */
            if (c0 < c1 && r0 < r1) {
                uint8_t *d = T.pix + r0 * T.w + c0;
                const int n = c1 - c0;
                int r;
                gfx_flush();
                g_st_fill += (unsigned long)n * (r1 - r0);
                for (r = r0; r < r1; r++, d += T.w) {
                    d[0] = ci;
                    if (n > 1) { d[1] = ci; if (n > 2) { d[2] = ci; if (n > 3) d[3] = ci; } }
                }
            }
            g_st_quick[0]++;
            return 1;
        }
        PROF_PUSH(P_FILL);
        fill_fb_box(c0, c1, r0, r1, ci, 256);
        PROF_POP();
        g_st_quick[0]++;
        return 1;
    }
    gfx_flush();                                          /* (blit_image_q's first step) */
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 > T.w) c1 = T.w;
    if (r1 > T.h) r1 = T.h;
    if (gc_on) {
        if (c0 < gc_x0) c0 = gc_x0;
        if (r0 < gc_y0) r0 = gc_y0;
        if (c1 > gc_x1) c1 = gc_x1;
        if (r1 > gc_y1) r1 = gc_y1;
    }
    if (c0 >= c1 || r0 >= r1) return 1;
    {
        /* (blit_image_q samples the first column of the target's box and steps by 2 to its clipped first one: the
         * sample of that one) */
        const int uf = 2 * (c0 - qh_gx) - nx + s->ox, vf = 2 * (r0 - qh_gy) - ny + s->oy, n = c1 - c0;
        const uint8_t *lut = col != 0xFFFFFF ? tint_lut(col) : NULL;
        Half *hv;
        if (uf < u0 || uf + 2 * (n - 1) > u1 - 1 || vf < v0 || vf + 2 * (r1 - r0 - 1) > v1 - 1) return 0;
        {
            /* (the copies asked for last, one by parity - Asgore's ~250 fire balls are one image at two parities or four:
             * half_get's answer while that copy is there, without its tests, and whether the image is a soul's) */
            static Half *qh_hv[4];
            static int qh_gid[4] = {-1, -1, -1, -1};
            static uint8_t qh_soul[4];
            const int par = ((vf - g->ty) & 1) << 1 | ((uf - g->tx) & 1);
            int soul;
            if (gid == qh_gid[par] && qh_hv[par]->pix) { hv = qh_hv[par]; soul = qh_soul[par]; }
            else { hv = NULL; soul = -1; }
            if (g_w200_glyph == 2 && T.pix == g_screen.pix && T.h == 240 && (soul < 0 ? soul_is(gid) : soul)) return 0;
            if (!hv) {
                if (!(hv = half_get(gid, par & 1, par >> 1))) return 0;
                qh_hv[par] = hv; qh_gid[par] = gid; qh_soul[par] = (uint8_t)soul_is(gid);
            }
        }
        g_st_blits++;
        PROF_PUSH(P_BLIT);
        if (!lut && hv->nm && n >= 4 && n <= 8) {
            /* (a narrow copy with its mask - the fire balls, 8 x 8: blit_half's four-pixel steps, a row as two of them,
             * the second over its last four - a pixel done twice comes out the same, (d & m) | s again) */
            const int w2 = hv->w, o2 = n - 4, nr = r1 - r0;
            const size_t k0 = (size_t)((vf - g->ty) >> 1) * w2 + ((uf - g->tx) >> 1);
            const uint8_t *sp = hv->pix + k0, *mp = hv->nm + k0;
            uint8_t *dp = T.pix + r0 * T.w + c0;
            int r;
            for (r = 0; r < nr; r++, sp += w2, mp += w2, dp += T.w) {
                u32u *d0 = (u32u *)dp, *d1 = (u32u *)(dp + o2);
                *d0 = (*d0 & *(const u32u *)mp) | *(const u32u *)sp;
                *d1 = (*d1 & *(const u32u *)(mp + o2)) | *(const u32u *)(sp + o2);
            }
        } else
            blit_half(hv, (uf - g->tx) >> 1, (vf - g->ty) >> 1, n, r1 - r0, T.pix + r0 * T.w + c0, T.w,
                      lut ? MODE_LUT : MODE_DIRECT, lut, 0);
        PROF_POP();
        g_srow = NULL;
        g_runs = NULL;
        g_st_quick[1]++;
    }
    return 1;
}
/* exactly scale 1 both ways, an angle of +-0, alpha exactly 1 */
static inline int quick_args(const double *xs, const double *ys, const double *rot, const double *alpha) {
    return dbits(*xs) == 0x3FF0000000000000ull && dbits(*ys) == 0x3FF0000000000000ull && dzero(*rot) && done(*alpha);
}
int gfx_quick_inst(const Instance *in) {
    if (dr_rec || !quick_args(&in->image_xscale, &in->image_yscale, &in->image_angle, &in->image_alpha)) return 0;
    return quick_spr(in->sprite_index, &in->image_index, &in->x, &in->y, (uint32_t)in->image_blend);
}
/* gfx_quick_inst for draw.c's quick_inst, which has asked dr_rec and quick_args' questions itself (~250 fire balls a
 * frame) */
int gfx_quick_inst_asked(const Instance *in) {
    return quick_spr(in->sprite_index, &in->image_index, &in->x, &in->y, (uint32_t)in->image_blend);
}
/* dr.c: an instance's recorded draw (DR_SPRX) drawn again from its record - draw_sprite_ext's (whose -lite alpha is the
 * recorded one while no instance is being drawn) */
int gfx_quick_sprx(int spr, const double *sub, const double *x, const double *y, const double *xs, const double *ys,
                   const double *rot, uint32_t col, const double *alpha) {
    extern uint8_t *g_lite_alpha;
    if (dr_rec || (g_lite_alpha && g_draw_inst) || !quick_args(xs, ys, rot, alpha)) return 0;
    return quick_spr(spr, sub, x, y, col);
}


/* ---- for ffast.c (the reduced picture of the Flowey fight): the tint tables, the memory account */
const uint8_t *gfx_ffast_tint(uint32_t col) { return tint_lut(col); }
void gfx_ffast_charge(long bytes) { gfx_mem += bytes; }

/* background bg (it exists and has graphics) with the parameter block ba: the blit_image() of draw_background_general */
static void bg_blit(int bg, const BlitArgs *restrict ba) {
    int gid = G.bg[bg].gfx;
    if (g_lcell_on && T.pix == g_screen.pix) lcell_full();
    Gfx *g = &G.gfx[gid];
    const uint8_t *px = gfx_pixels(gid);
    g_blit_opaque = (g->flags & 2) != 0;
    g_srow = g->srow;
    g_runs = g->runs;
    g_blit_gid = gid;
    PROF_PUSH(P_BLIT);
    blit_image_q(px, g->w, g->h, g->tx, g->ty, ba);
    PROF_POP();
    g_blit_gid = -1;
    g_blit_opaque = 0;
    g_srow = NULL;
    g_runs = NULL;
}
void draw_background_general(int bg, double rl, double rt, double rw, double rh, double x, double y,
                             double xs, double ys, uint32_t col, double alpha) {
    BlitArgs ba;
    if (g_null_render || bg < 0 || bg >= G.nbg || G.bg[bg].gfx < 0) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_bg(bg, rl, rt, rw, rh, x, y, xs, ys, col, alpha); return; }
    ba.rl = rl; ba.rt = rt; ba.rw = rw; ba.rh = rh; ba.x = x; ba.y = y; ba.ox = rl; ba.oy = rt;
    ba.xs = xs; ba.ys = ys; ba.rot = 0; ba.alpha = alpha; ba.col = col; ba.mask_mode = 0;
    /* whole numbers as integers too, for geo_whole (blit_image: the same) */
    ba.iw = (UT_FIXED_PATHS || g_geo_int) &&
            dwhole21(&ba.rl, &ba.irl) && dwhole21(&ba.rt, &ba.irt) && dwhole21(&ba.rw, &ba.irw) && dwhole21(&ba.rh, &ba.irh);
    if (ba.iw) {
        ba.iox = ba.irl;
        ba.ioy = ba.irt;
    }
    bg_blit(bg, &ba);
}
static int bg_tile_unit(const RTile *t, int bg) {
    int gid = G.bg[bg].gfx, x, y, u0, v0, u1, v1, bx, by, c0, c1, r0, r1, n, nr, scol, vfirst;
    int opaque;
    Gfx *g;
    const uint8_t *px;
    if (dbits(t->scx) != 0x3FF0000000000000ull || dbits(t->scy) != 0x3FF0000000000000ull ||
        !done(t->alpha) || (t->color & 0xFFFFFF) != 0xFFFFFF || !dwhole21(&t->x, &x) || !dwhole21(&t->y, &y) || !gt_whole())
        return 0;
    g = &G.gfx[gid];
    opaque = (g->flags & 2) != 0;
    if (!opaque && !g->runs) return 0;
    px = gfx_pixels(gid);
    if (!px) return 0;
    gfx_flush();
    u0 = t->sx > g->tx ? t->sx : g->tx;
    v0 = t->sy > g->ty ? t->sy : g->ty;
    u1 = t->sx + t->w < g->tx + g->w ? t->sx + t->w : g->tx + g->w;
    v1 = t->sy + t->h < g->ty + g->h ? t->sy + t->h : g->ty + g->h;
    g_st_geo[1]++;
    if (u1 <= u0 || v1 <= v0) return 1;
    bx = x - t->sx + gt_wxo;
    by = y - t->sy + gt_wyo;
    c0 = u0 + bx; c1 = u1 + bx; r0 = v0 + by; r1 = v1 + by;
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 > T.w) c1 = T.w;
    if (r1 > T.h) r1 = T.h;
    if (gc_on) {
        if (c0 < gc_x0) c0 = gc_x0;
        if (r0 < gc_y0) r0 = gc_y0;
        if (c1 > gc_x1) c1 = gc_x1;
        if (r1 > gc_y1) r1 = gc_y1;
    }
    if (c0 >= c1 || r0 >= r1) return 1;
    n = c1 - c0; nr = r1 - r0;
    scol = c0 - bx - g->tx;
    vfirst = r0 - by;
    g_st_blits++;
    g_st_pix[MODE_DIRECT] += (unsigned long)n * nr;
    g_blit_opaque = opaque;
    g_srow = g->srow;
    g_runs = g->runs;
    g_blit_gid = gid;
    if (opaque) {
        int32_t vf = (int32_t)((uint32_t)(vfirst + 8192) << 16);
        g_st_opx += (unsigned long)n * nr;
        rows_opaque(px, g->w, g->ty, r0, r1, vf, 65536, v0, v1 - 1, scol, c0, n);
    } else {
        g_st_rowsw += nr;
        rows_runs_unit(px + (long)(vfirst - g->ty) * g->w, g->w, g->srow + (vfirst - g->ty), nr,
                       scol, scol + n, T.pix + (long)r0 * T.w + c0 - scol, T.w);
    }
    g_blit_gid = -1;
    g_blit_opaque = 0;
    g_srow = NULL;
    g_runs = NULL;
    return 1;
}

/* a room tile (draw.c): draw_background_general(t->bg, t->sx, t->sy, t->w, t->h, t->x, t->y, t->scx, t->scy, t->color,
 * t->alpha), the parameter block filled from the tile itself - no double passed by value through two calls (each
 * pushed and copied through the 387: Hotland's ~150 tiles a frame cost 6% of a 386's frame in that), and the tile's
 * box (small whole numbers) is the block's integer copy as it is */
void draw_background_tile(const RTile *t) {
    BlitArgs ba;
    int bg = t->bg;
    if (dr_rec && T.pix == g_screen.pix) {
        if (!g_null_render && bg >= 0 && bg < G.nbg && G.bg[bg].gfx >= 0) dr_op_tile(t);
        return;
    }
    if ((unsigned)(t->sx + SMALL_INT_MAX) > 2u * SMALL_INT_MAX || (unsigned)(t->sy + SMALL_INT_MAX) > 2u * SMALL_INT_MAX ||
        (unsigned)(t->w + SMALL_INT_MAX) > 2u * SMALL_INT_MAX || (unsigned)(t->h + SMALL_INT_MAX) > 2u * SMALL_INT_MAX) {
        draw_background_general(bg, t->sx, t->sy, t->w, t->h, t->x, t->y, t->scx, t->scy, t->color, t->alpha);
        return;
    }
    if (g_null_render || bg < 0 || bg >= G.nbg || G.bg[bg].gfx < 0) return;
    if (bg_tile_unit(t, bg)) return;
    ba.rl = int_dbl(t->sx); ba.rt = int_dbl(t->sy); ba.rw = int_dbl(t->w); ba.rh = int_dbl(t->h);
    dcopy(&ba.ox, &ba.rl);
    dcopy(&ba.oy, &ba.rt);
    dcopy(&ba.x, &t->x);
    dcopy(&ba.y, &t->y);
    dcopy(&ba.xs, &t->scx);
    dcopy(&ba.ys, &t->scy);
    dcopy(&ba.alpha, &t->alpha);
    ((DBits *)&ba.rot)->w[0] = 0;
    ((DBits *)&ba.rot)->w[1] = 0;
    ba.col = t->color;
    ba.mask_mode = 0;
    ba.iw = 1;
    ba.irl = ba.iox = t->sx;
    ba.irt = ba.ioy = t->sy;
    ba.irw = t->w;
    ba.irh = t->h;
    bg_blit(bg, &ba);
}

/* ----------------------------------------------- deferred full-screen blends
 * Undertale fades by stacking several full-screen translucent black layers.  Consecutive
 * full-target constant-colour blends are composed into one 256-entry remap and applied once. */
/* a fill of the whole target with one colour, held back (pf_*) until something draws or reads there: when a dithered
 * layer over the whole target follows it (Core's white ground and its glow, new every frame), both go down in one
 * pass - each row the fill's colour with the layer's in its dither places, four pixels a word */
/* (the four "something is held" flags - pf_on, pend_on, pd_on, pc_on below - are bytes of one word: gfx_flush, called
 * before every blit and span, tests them all at once) */
static union { uint32_t any; struct { uint8_t pf, pend, pd, pc; } f; } pq;
#define pf_on pq.f.pf
#define pend_on pq.f.pend
#define pd_on pq.f.pd
#define pc_on pq.f.pc
static int pf_w, pf_h;
static uint8_t *pf_pix, pf_ci;
static uint8_t pend_map[256];
static uint8_t *pend_pix;
static int pend_n;
/* the same for screen-door (dithered) layers: applying thresholds t1 then t2 of one colour marks
 * exactly the pixels below max(t1, t2), so a stack of fade layers costs one pass, not one each */
static int pd_thr, pd_w, pd_h;
static uint8_t pd_ci, *pd_pix;
/* full-width bands of the same colour merge too, row by row (pd_rows: pd_row[y] is row y's threshold): Hotland's
 * obj_hotlandrock_bg lays a translucent black rectangle over the whole room and then black bands of rising alpha
 * over it, two passes over every pixel (~30 ms of a 386DX-40's frame); now one */
static int pd_rows;
static uint8_t pd_row[480];
/* a copy onto the whole target, held back like the fill (pc_*): fn overwrites every pixel of the target that was
 * current when it was held (gfx_hold_copy).  It goes down where a held fill would - when something draws or reads
 * there - and not at all when a fill or clear of the whole target comes first (pend_drop): the pixels are the same as
 * when it is made at once.  (The Flowey fight's kept body under the soul segments' darkness: ffast.c) */
static Target pc_t;
static void (*pc_fn)(void);
static void pend_drop(void);
void gfx_hold_copy(void (*fn)(void)) {
    pend_drop();                /* (whatever is held for this target is overwritten whole) */
    pc_on = 1;
    pc_t = T;
    pc_fn = fn;
}
static void __attribute__((noinline)) pc_down(void) {
    Target sv = T;
    pc_on = 0;
    T = pc_t;
    pc_fn();
    T = sv;
}
static __attribute__((noinline)) void draw_sprite_general_qw(int spr, double sub, const BlitArgs *restrict b) { draw_sprite_general_q(spr, sub, b); }
static struct { int init, spr, edge, fin; } aw;
/* ---- Asriel's rainbow tunnel walls (spec 082).  obj_roundedge (the first fight) draws 78 stretched strips of
 * spr_asrielbg a frame at alpha 0.5, each over the ones before - up to 13 layers, ~1.8 M pixels a frame at 640x480
 * (~800 ms of a 386's frame); obj_afinal_body (the final form) three strips a side with one destination.
 * - The default game with dithered alpha (the 386 profiles), exactly: each wall pixel is written once, as the strip's
 *   own blit writes it there - only on the screen door's dots - by the topmost strip whose texel there is not
 *   transparent: in strip i's band of columns - the right strip on room columns [x, x + wp), the left one on
 *   [x - wp, x), wp = the part's width / |xscale|, where no later strip of its side reaches - strip i, else i - 1, and
 *   so on down (the strips that cover the pixel, in the original's order reversed); the final form's third strip, else
 *   the second, else the first.  That is the original's picture: each dot gets the last strip drawn with a texel there,
 *   off the dots the black stays.  Each strip's texel is the one its own blit samples there (blit_image_q's sampling
 *   captured: BlitCap).  Strips at blended alpha (the other profiles), or that do not fit the pattern (|xscale| =
 *   |yscale| a whole number below 64, the part from row 0 and at least the sprite's height, wp > 0, unturned, alpha
 *   above 0, one alpha, mode and tint), are drawn as before.
 * - Scenery: Reduced (g_lite): spec 082's opaque walls - each strip opaque on its band, the final form's third strip
 *   opaque (asriel_edge_lite, asriel_final_wall_lite) - a step coarser, as the spec allows: each even target row's
 *   texels on the odd row below as well (wall_lite2). */
static int asriel_final_wall(int spr, double sub, BlitArgs *b);
static int asriel_final_wall_lite(int spr, double sub, BlitArgs *b);
static int wall_lite2(int spr, double sub, const BlitArgs *b, int c0, int c1, int *box);
/* blit b of spr captured (1), or 0 (it lands nowhere, or not by the axis-aligned path) */
static int wall_cap(int spr, double sub, const BlitArgs *b, BlitCap *k) {
    k->ok = 0;
    g_blit_cap = k;
    draw_sprite_general_qw(spr, sub, b);
    g_blit_cap = NULL;
    return k->ok;
}
/* the source offset of target column c (u - tx), and the source row of target row r */
static inline int cap_cu(const BlitCap *k, int c) {
    int u;
    if (k->contig) return k->colbase + c;
    u = (int)((int32_t)((uint32_t)k->uf0 + (uint32_t)(c - k->c0) * (uint32_t)k->duf) >> 16) - 8192;
    if (u < k->iu0) u = k->iu0;
    if (u > k->iu1) u = k->iu1;
    return u - k->tx;
}
static inline const uint8_t *cap_row(const BlitCap *k, int r) {
    int v = (int)((int32_t)((uint32_t)k->vf0 + (uint32_t)(r - k->r0) * (uint32_t)k->dvf) >> 16) - 8192;
    if (v < k->iv0) v = k->iv0;
    if (v > k->iv1) v = k->iv1;
    return k->pix + (v - k->ty) * k->w;
}
/* the target pixels [c0, c1) x [r0, r1), each from the first of ks[0..nk) (the topmost first) whose blit covers it, has
 * a texel there that is not 0 and writes it there (a dot of the screen door when dithered), as that blit writes it.
 * The strips are alpha blits of one alpha or opaque ones (wall_ok) */
/* (the composition's tables sized for a target up to WALL_W wide - battles are 320 or 640 - and static: a fixed address
 * in the innermost loops; made at the first use, through a pointer, they cost asr255d 7.7 ms, the default game's) */
#define WALL_W 640
static int16_t wc_cu[3][WALL_W];
/* The final wall with dithered alpha: three copies of one source row, spaced 60 texels apart.
 * Check the captured columns, including clamping, before replacing the separate hole pass.
 * The 1/2 screen door visits every second column, advancing by twice the column step. */
static int __attribute__((noinline)) wall_three(BlitCap *const *ks, int c0, int c1, int r0, int r1) {
    const BlitCap *k = ks[0];
    const uint8_t *lut = k->lut;
    int j, r, c, u0 = wc_cu[0][0], step;
    if (c1 - c0 < 2 || !lut || r0 < k->r0 || r1 > k->r1) return 0;
    for (j = 1; j < 3; j++) {
        const BlitCap *b = ks[j];
        if (b->pix != k->pix || b->w != k->w || b->ty != k->ty || b->iv0 != k->iv0 || b->iv1 != k->iv1 ||
            b->r0 != k->r0 || b->r1 < r1 || b->vf0 != k->vf0 || b->dvf != k->dvf) return 0;
    }
    step = wc_cu[0][1] - u0;
    if (step < -2 || step > 2 || !step) return 0;
    for (c = 0; c < c1 - c0; c++) {
        const int u = u0 + c * step;
        if (u < 120 || wc_cu[0][c] != u || wc_cu[1][c] != u - 60 || wc_cu[2][c] != u - 120) return 0;
    }
    for (r = r0; r < r1; r++) {
        const uint8_t *const row = cap_row(k, r);
        uint8_t *const d = T.pix + r * T.w;
        int skip = (c0 ^ r) & 1;
        int u = u0 + skip * step;
        #pragma GCC unroll 4
        for (c = c0 + skip; c < c1; c += 2, u += step * 2) {
            uint8_t p = row[u];
            if (p || (p = row[u - 60]) || (p = row[u - 120])) d[c] = lut[p];
        }
    }
    return 1;
}
static void wall_comp(BlitCap *const *ks, int nk, int c0, int c1, int r0, int r1) {
    const BlitCap *k0 = ks[0];
    const int dith = k0->dith, thr = dith ? k0->a256 >> 4 : 16;
    const uint32_t *bs = NULL, *bd = NULL;
    const uint8_t *inv = G.inv565, *lut = k0->lut;
    int r, c, j, d1;
    uint8_t nd[4][4];
    if (nk > 3) nk = 3;
    if (c1 - c0 > WALL_W) c1 = c0 + WALL_W;
    if (c0 >= c1 || r0 >= r1) return;
    if (k0->mode == MODE_ALPHA && !dith) { blend_later(k0->a256); blend_need(); bs = bl_s; bd = bl_d; }
    for (j = 0; j < nk; j++)
        for (c = c0; c < c1; c++) wc_cu[j][c - c0] = (int16_t)(c >= ks[j]->c0 && c < ks[j]->c1 ? cap_cu(ks[j], c) : -1);
    if (nk == 3 && dith && thr == 8 && wall_three(ks, c0, c1, r0, r1)) return;
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++) {
            for (d1 = 1; d1 <= 4 && !(bayer4[r][(c + d1) & 3] < thr); d1++) {}
            nd[r][c] = (uint8_t)(d1 > 4 ? 4 : d1);
        }
    for (r = r0; r < r1; r++) {
        uint8_t *d = T.pix + r * T.w;
        const uint8_t *brow = bayer4[r & 3], *n4 = nd[r & 3];
        const uint8_t *rp[3] = {NULL, NULL, NULL};
        int cs = c0;
        if (!(brow[0] < thr || brow[1] < thr || brow[2] < thr || brow[3] < thr)) continue;
        for (j = 0; j < nk; j++) if (r >= ks[j]->r0 && r < ks[j]->r1) rp[j] = cap_row(ks[j], r);
        if (!(brow[cs & 3] < thr)) cs += n4[cs & 3];
        {
            /* the top strip's texels first (most dots: a loop with few values live - the 386's registers), the holes after */
            static int16_t holes[WALL_W];
            const int16_t *cu = wc_cu[0] - c0;
            const uint8_t *const s0 = rp[0];
            int nh = 0;
            if (!s0) for (c = cs; c < c1; c += n4[c & 3]) holes[nh++] = (int16_t)c;
            else if (!bs && lut)
                for (c = cs; c < c1; c += n4[c & 3]) {
                    const int u = cu[c];
                    uint8_t p;
                    if (u < 0 || !(p = s0[u])) holes[nh++] = (int16_t)c;
                    else d[c] = lut[p];
                }
            else
                for (c = cs; c < c1; c += n4[c & 3]) {
                    const int u = cu[c];
                    uint8_t p;
                    if (u < 0 || !(p = s0[u])) { holes[nh++] = (int16_t)c; continue; }
                    if (lut) p = lut[p];
                    if (bs) {
                        const uint32_t v = bs[p] + bd[d[c]];
                        d[c] = inv[blend_565(v)];
                    } else d[c] = p;
                }
            while (nh > 0) {
                const int k = (c = holes[--nh]) - c0;
                int u;
                uint8_t p = 0;
                if (nk > 1 && rp[1] && (u = wc_cu[1][k]) >= 0) p = rp[1][u];
                if (!p && nk > 2 && rp[2] && (u = wc_cu[2][k]) >= 0) p = rp[2][u];
                if (!p) continue;
                if (lut) p = lut[p];
                if (bs) {
                    const uint32_t v = bs[p] + bd[d[c]];
                    d[c] = inv[blend_565(v)];
                } else d[c] = p;
            }
        }
    }
}
/* the strips can be put together so - exactly: each opaque, or each a dithered alpha blit of the first's alpha (blended
 * alpha is not put together: it is drawn as before) */
static int wall_ok(BlitCap *const *ks, int nk) {
    int j;
    for (j = 0; j < nk; j++) {
        const BlitCap *k = ks[j];
        if (k->lut != ks[0]->lut) return 0;
        if (k->mode == MODE_ALPHA ? !(k->dith && k->a256 == ks[0]->a256 && ks[0]->mode == MODE_ALPHA)
                                  : !((k->mode == MODE_LUT || k->mode == MODE_DIRECT) && ks[0]->mode != MODE_ALPHA))
            return 0;
    }
    return 1;
}
/* Scenery: Reduced, spec 082's cheaper variant ("at a coarser step"): strip b (opaque now) on target columns [c0, c1)
 * of its band from its blit's sampling captured (wall_cap), each even target row's texels written on the odd row below
 * it as well - one texel read and one tint for two pixels, and the odd rows without a blit's row set-up (78 narrow
 * blits a frame in the first fight).  The even rows are the opaque copy's pixels; an odd row shows the row above it
 * (where a strip's texels are two or more rows tall, a texel's edge at most a row off); a texel 0 leaves both as they
 * were.  1: drawn; 0: not by this path (drawn as before) */
static int16_t *wl_cu;                                  /* [2048], made at the first use */
static int wall_lite2(int spr, double sub, const BlitArgs *b, int c0, int c1, int *box) {
    static BlitCap k;
    int r0, r1, r, c;
    const uint8_t *lut;
    if (!wl_cu && !(wl_cu = (int16_t *)malloc(2048 * sizeof *wl_cu))) return 0;      /* (the opaque copy, as before) */
    if (!wall_cap(spr, sub, b, &k) || (k.mode != MODE_LUT && k.mode != MODE_DIRECT)) return 0;
    lut = k.mode == MODE_LUT ? k.lut : NULL;
    if (c0 < k.c0) c0 = k.c0;
    if (c1 > k.c1) c1 = k.c1;
    r0 = k.r0; r1 = k.r1;
    if (gc_on) {
        if (c0 < gc_x0) c0 = gc_x0;
        if (c1 > gc_x1) c1 = gc_x1;
        if (r0 < gc_y0) r0 = gc_y0;
        if (r1 > gc_y1) r1 = gc_y1;
    }
    if (c1 > 2048) c1 = 2048;
    if (box) { box[0] = c0; box[1] = c1; box[2] = r0; box[3] = r1; }
    if (c0 >= c1 || r0 >= r1) return 1;
    for (c = c0; c < c1; c++) wl_cu[c] = (int16_t)cap_cu(&k, c);
    gfx_flush();
    PROF_PUSH(P_BLIT);
    /* The common unclipped 320-wide battle band covers ten columns. */
    if (lut && !((r0 | r1) & 1) && c1 - c0 == 10) {
        const int16_t *const u = wl_cu + c0;
        const int pitch = T.w;
        for (r = r0; r < r1; r += 2) {
            const uint8_t *rp = cap_row(&k, r);
            uint8_t *d = T.pix + r * pitch + c0;
            #pragma GCC unroll 10
            for (c = 0; c < 10; c++) {
                const uint8_t p = rp[u[c]];
                if (p) d[c] = d[pitch + c] = lut[p];
            }
        }
        PROF_POP();
        return 1;
    }
    for (r = r0; r < r1; ) {
        const uint8_t *rp = cap_row(&k, r);
        uint8_t *d = T.pix + r * T.w;
        if (!(r & 1) && r + 1 < r1) {
            uint8_t *d2 = d + T.w;
            if (lut) { for (c = c0; c < c1; c++) { uint8_t p = rp[wl_cu[c]]; if (p) d[c] = d2[c] = lut[p]; } }
            else for (c = c0; c < c1; c++) { uint8_t p = rp[wl_cu[c]]; if (p) d[c] = d2[c] = p; }
            r += 2;
        } else {
            if (lut) { for (c = c0; c < c1; c++) { uint8_t p = rp[wl_cu[c]]; if (p) d[c] = lut[p]; } }
            else for (c = c0; c < c1; c++) { uint8_t p = rp[wl_cu[c]]; if (p) d[c] = p; }
            r++;
        }
    }
    PROF_POP();
    return 1;
}
/* Scenery: Reduced, spec 082's other cheaper variant ("drawn every other frame"), round 8: of two drawn frames, the
 * first draws obj_roundedge's walls and keeps the frame as it stands after them (wk_pic: draw.c calls gfx_walls_done
 * after the object's Draw); the second puts that picture back at its walls' first call, and its 80 calls draw nothing.
 * The walls are behind everything in the battle (depth 1000): what they cover is the cleared frame.  Nothing kept when
 * the object drew anything but its strips (the flash's white rectangle), when its frame was not drawn into the screen,
 * across rooms, or after more than four frames.  The walls then move on and change colour every other drawn frame. */
static uint8_t *wk_pic;            /* the frame after the walls, T.w x T.h (made at the first use) */
static int wk_w, wk_h, wk_valid, wk_skip, wk_last_skip, wk_dirty;
static uint32_t wk_frame1, wk_cur1, wk_room;
extern uint32_t g_room_serial;
static int wk_frame_start(void) {          /* at a call of obj_roundedge's Draw: 1 if this frame's walls were put back */
    extern uint32_t g_frame;
    if (wk_cur1 != g_frame + 1) {
        wk_cur1 = g_frame + 1;
        wk_dirty = 0;
        wk_skip = 0;
        if (g_null_render || T.pix != g_screen.pix || gc_on || wk_room != g_room_serial) { wk_valid = 0; wk_last_skip = 0; }
        else if (wk_valid && !wk_last_skip && wk_pic && wk_w == T.w && wk_h == T.h && g_frame + 1 - wk_frame1 <= 4) {
            gfx_flush();
            memcpy(T.pix, wk_pic, (size_t)T.w * T.h);
            wk_skip = 1;
        }
        wk_last_skip = wk_skip;
    }
    return wk_skip;
}
int gfx_walls_obj(void) { return aw.init ? aw.edge : -2; }   /* (draw.c: whose Draw ends the walls) */
/* natives.c (spec 090): obj_roundedge's handler asks once, before its strips of sprite spr, what its first strip would
 * have decided here: 1 if this drawn frame's walls are the kept ones put back (Scenery: Reduced) - every strip would
 * draw nothing, so it makes none.  The question is the first strip's, asked where that strip would ask it (a frame not
 * drawn forgets the kept walls; a recorded frame records its strips and never asks: draw_sprite_general) */
int gfx_walls_kept(int spr) {
    if (!g_lite || (dr_rec && T.pix == g_screen.pix) || !aw.init || aw.edge < 0 || spr != aw.spr || spr < 0 ||
        !g_draw_inst || g_draw_inst->obj != aw.edge)
        return 0;
    return wk_frame_start();
}
/* draw.c: after obj_roundedge's Draw (Scenery: Reduced) */
void gfx_walls_done(void) {
    extern uint32_t g_frame;
    if (!g_lite || wk_cur1 != g_frame + 1 || wk_skip) return;
    wk_valid = 0;
    if (wk_dirty || g_null_render || T.pix != g_screen.pix || gc_on) return;
    if (!wk_pic || wk_w != T.w || wk_h != T.h) {
        free(wk_pic);
        wk_pic = (uint8_t *)malloc((size_t)T.w * T.h);
        if (!wk_pic) return;                   /* (the walls drawn every frame, as before) */
        wk_w = T.w; wk_h = T.h;
    }
    gfx_flush();
    memcpy(wk_pic, T.pix, (size_t)T.w * T.h);
    wk_valid = 1;
    wk_frame1 = g_frame + 1;
    wk_room = g_room_serial;
}
/* Scenery: Reduced (spec 082 as written): obj_roundedge's strip opaque (still tinted) and only on its band of columns
 * (the blit clipped to them: dr.c's clip, the whole blit's sampling) - one opaque copy, cheaper on a 386 than the
 * composition below (6621042) */
static int asriel_edge_lite(int spr, double sub, BlitArgs *b) {
    double ax, wp, lo, hi;
    int c0, c1, sg, sx0, sy0, sx1, sy1;
    if (wk_frame_start()) return 1;            /* (the kept walls put back: this call draws nothing) */
    if (!(b->alpha > 0) || !dzero(b->rot) || !(b->rt == 0) || !(b->rh >= G.spr[spr].h) || !(b->rw > 0)) return 0;
    ax = fabs(b->xs);
    if (!(ax > 0) || !(ax == fabs(b->ys)) || !(g_xs > 0)) return 0;
    wp = b->rw / ax;
    if (!(wp > 0)) return 0;
    if (b->xs > 0) { lo = b->x; hi = b->x + wp; } else { lo = b->x - wp; hi = b->x; }
    /* the band's target columns, as the blit rounds its own box: ceil(X - 0.5) */
    {
        const double X0 = lo * g_xs + g_xo - 0.5, X1 = hi * g_xs + g_xo - 0.5;
        if (!(X0 > -30000 && X1 < 30000)) return 0;
        c0 = iceil(X0);
        c1 = iceil(X1);
    }
    b->alpha = 1;
    if (wall_lite2(spr, sub, b, c0, c1, NULL)) return 1;
    sg = gc_on; sx0 = gc_x0; sy0 = gc_y0; sx1 = gc_x1; sy1 = gc_y1;
    if (!gc_on) { gc_x0 = 0; gc_y0 = 0; gc_x1 = T.w; gc_y1 = T.h; }
    if (c0 > gc_x0) gc_x0 = c0;
    if (c1 < gc_x1) gc_x1 = c1;
    gc_on = 1;
    if (gc_x0 < gc_x1 && gc_y0 < gc_y1) {
        PROF_PUSH(P_SPRSETUP);
        draw_sprite_general_qw(spr, sub, b);
        PROF_POP();
    }
    gc_on = sg; gc_x0 = sx0; gc_y0 = sy0; gc_x1 = sx1; gc_y1 = sy1;
    return 1;
}
/* obj_roundedge's strips of this frame by side and index (stamp: the frame they were captured in) */
typedef struct { uint32_t stamp; BlitCap k; } WallStrip;
static WallStrip (*ws)[64];                             /* [2][64] (wall_mem) */
/* The bands of a frame are held (the held copy's place: pc_on, wall_down) and put together at once, row by row over
 * each side - a band is ~10 columns at 320x240, and row by row each pays its rows' set-up once a side's row instead of
 * once a band's row.  Each column's band and the source columns of its top strip and the one under it are tabled, each
 * band's source rows stepped as the blits step theirs; deeper strips (under two transparent texels) by the captures. */
#define WH_MAX 128
#define WH_LV 6                                  /* strips tabled for a band: its own and the five under it */
static struct { int n; uint32_t stamp; uint8_t side[WH_MAX], idx[WH_MAX]; int16_t c0[WH_MAX], c1[WH_MAX], r0[WH_MAX], r1[WH_MAX]; } wh;
static int16_t wh_cu[WH_LV][WALL_W];             /* by column: the source offset of its band's strip at each level, -1: none */
/* the strips' captures, made at the first use (0: none - the strips drawn as before, the same pixels) */
static int wall_mem(void) {
    static int failed;
    char *m;
    if (ws) return 1;
    if (failed) return 0;
    m = (char *)calloc(2 * 64, sizeof(WallStrip));
    if (!m) { failed = 1; return 0; }
    ws = (WallStrip (*)[64])m;
    return 1;
}
static uint8_t wh_nd[4][4];                      /* by row and column mod 4: the columns to the next dot of the screen door */
static uint8_t wall_lt[256];                    /* this side's strips' colour table (the identity without one), at a fixed address */
/* a band: the strips that may show in it (k: its own first, then those under it), its rows and columns; lo: the
 * deeper strips from lo down, by their captures */
typedef struct WB {
    const BlitCap *k[WH_LV];
    int nl, r0, r1, c0, c1, lo;
    int f[4];                                    /* the first dot at or after c0, by row mod 4 */
    int ra, rn;                                  /* the rows [ra, ra + rn) where its own strip has a row */
    int vl[WH_LV];                               /* by level: the source row (unclamped) of rq; -2^30: none yet */
    const uint8_t *rq[WH_LV];                    /* by level: that source row's pixels */
    uint8_t cov[WH_LV];                          /* by level: its strip on the band's columns: 0 none, 1 some, 2 all */
    uint8_t l1ok;                                /* (round 15) level 1 on all the band's columns and all the side's rows */
} WBand;
static int16_t wh_holes[WALL_W];
/* cap_row(q->k[l], r), the pointer kept with the source row it was made for (the unclamped row: the same pointer) */
static inline const uint8_t *wb_row(WBand *q, int l, int r) {
    const BlitCap *const k = q->k[l];
    const int v = (int)((int32_t)((uint32_t)k->vf0 + (uint32_t)(r - k->r0) * (uint32_t)k->dvf) >> 16) - 8192;
    if (v != q->vl[l]) {
        q->vl[l] = v;
        q->rq[l] = k->pix + ((v < k->iv0 ? k->iv0 : v > k->iv1 ? k->iv1 : v) - k->ty) * k->w;
    }
    return q->rq[l];
}
/* the holes wh_holes[0, nh) of band q's row r (target row d): a level at a time from level 1, each level's row once,
 * the holes it does not fill kept for the next; then (all six levels tabled) the deeper strips by their captures.
 * Each filled hole gets the first texel from the top that is not 0, through wall_lt (a dithered strip's write).  (A
 * level's pass is written out for each level: its column table at a fixed address, a register more on a 386) */
#if WH_LV != 6
#error "wall_holes passes levels 1 .. 5"
#endif
#define WH_LEVEL(L)                                                                                                    \
    if ((L) >= l0 && (L) < q->nl && nh > 0 && q->cov[L] && r >= q->k[L]->r0 && r < q->k[L]->r1) {                   \
        const uint8_t *const rpl = wb_row(q, (L), r);                                                                  \
        int i, m = 0;                                                                                                  \
        if (q->cov[L] == 2)                                                                                            \
            for (i = 0; i < nh; i++) {                                                                                 \
                const int cc = holes[i];                                                                               \
                const uint8_t p = rpl[wh_cu[L][cc]];                                                                   \
                if (p) d[cc] = wall_lt[p];                                                                             \
                else holes[m++] = (int16_t)cc;                                                                         \
            }                                                                                                          \
        else                                                                                                           \
            for (i = 0; i < nh; i++) {                                                                                 \
                const int cc = holes[i], u = wh_cu[L][cc];                                                             \
                uint8_t p;                                                                                             \
                if (u >= 0 && (p = rpl[u]) != 0) d[cc] = wall_lt[p];                                                   \
                else holes[m++] = (int16_t)cc;                                                                         \
            }                                                                                                          \
        nh = m;                                                                                                        \
    }
static inline __attribute__((always_inline)) void wall_holes(WBand *q, int s, int r, uint8_t *d, int nh, int l0) {
    int16_t *const holes = wh_holes;
    int c;
    WH_LEVEL(1)
    WH_LEVEL(2)
    WH_LEVEL(3)
    WH_LEVEL(4)
    WH_LEVEL(5)
    if (q->nl == WH_LV)
        while (nh > 0) {
            uint8_t p = 0;
            int j;
            c = holes[--nh];
            for (j = q->lo; j >= 1 && !p; j--) {
                const BlitCap *k = &ws[s][j].k;
                if (ws[s][j].stamp == wh.stamp && c >= k->c0 && c < k->c1 && r >= k->r0 && r < k->r1)
                    p = cap_row(k, r)[cap_cu(k, c)];
            }
            if (p) d[c] = wall_lt[p];
        }
}
/* (round 15) row r (target row d, screen door phase ph, step sp) of the bands [q, qe), all of them uniform (wall_side:
 * on all the side's rows, their own strips on all their columns and rows) - a function of its own, so that its band
 * loop keeps its state in the 386's registers */
static void __attribute__((noinline)) wall_uni_row(WBand *q, WBand *const qe, int s, int r, uint8_t *const d, int ph,
                                                   int sp) {
    const int16_t *const cu = wh_cu[0];
    int16_t *const holes = wh_holes;
    for (; q < qe; q++) {
        const uint8_t *const rp0 = wb_row(q, 0, r);
        const int ce = q->c1;
        int c = q->f[ph], nh = 0, l0 = 1;
        if (sp == 2 && q->l1ok) {
            /* a hole tries level 1 at once - its row looked up at the band-row's first hole - as wall_holes' first
             * pass would; the holes it leaves go on from level 2 */
            const uint8_t *rp1 = NULL;
            for (; c < ce; c += 2) {
                uint8_t p = rp0[cu[c]];
                if (!p) {
                    if (!rp1) rp1 = wb_row(q, 1, r);
                    if (!(p = rp1[wh_cu[1][c]])) { holes[nh++] = (int16_t)c; continue; }
                }
                d[c] = wall_lt[p];
            }
            l0 = 2;
        } else if (sp == 2)                         /* (alpha 1/2: a constant step, a register more) */
            for (; c < ce; c += 2) {
                const uint8_t p = rp0[cu[c]];
                if (p) d[c] = wall_lt[p];
                else holes[nh++] = (int16_t)c;
            }
        else
            for (; c < ce; c += sp) {
                const uint8_t p = rp0[cu[c]];
                if (p) d[c] = wall_lt[p];
                else holes[nh++] = (int16_t)c;
            }
        if (nh > 0 && q->nl > l0) wall_holes(q, s, r, d, nh, l0);
    }
}
/* A checkerboard shared by all bands of a side. Walk down each column, with the
 * source rows of the current strip and the ones below it in a rolling table. */
static int __attribute__((noinline)) wall_columns(const WBand *bb, int nb, int s, int ra, int end) {
    const uint8_t *row[8][240];
    int h, j, l, r, c;
    const int pitch = T.w, n = end - ra;
    uint8_t *const pix = T.pix;
    /* Check every dependency before touching the destination. The six
     * most recent strips fit in the eight slots, even after wraparound. */
    if (n < 1 || n > 240) return 0;
    for (h = 0; h < nb; h++) {
        const WBand *q = bb + h;
        if (q->nl > h + 1) return 0;
        for (l = 0; l < q->nl; l++)
            if (q->k[l] != bb[h - l].k[0]) return 0;
    }
    for (h = 0; h < nb; h++) {
        const WBand *q = bb + h;
        const BlitCap *k = q->k[0];
        const uint8_t **cur = row[h & 7];
        const uint32_t first = (uint32_t)k->vf0 + (uint32_t)(ra - k->r0) * (uint32_t)k->dvf;
        const int v = ((int32_t)first >> 16) - 8192;
        /* The fractional carry steps down at most one row, without a
         * multiply per sample. Use cap_row for clamps, wrap or larger steps. */
        const unsigned delta = ((first & 65535u) + (unsigned)(n - 1) * (unsigned)k->dvf) >> 16;
        if ((unsigned)k->dvf <= 65536 && v >= k->iv0 && v + (int)delta <= k->iv1 && v + (int)delta < 24576) {
            unsigned step = (unsigned)k->dvf, frac = first & 65535;
            const uint8_t *src = k->pix + (v - k->ty) * k->w;
            for (r = 0; r < n; r++) {
                cur[r] = src;
                frac += step;
                if (frac >= 65536) { src += k->w; frac -= 65536; }
            }
        } else {
            for (r = 0; r < n; r++) cur[r] = cap_row(k, ra + r);
        }
        for (c = q->c0; c < q->c1; c++) {
            const int u0 = wh_cu[0][c];
            int pos, nh = 0;
            r = (c ^ ra) & 1;
            pos = (ra + r) * pitch + c;
            /* The first two visible strips resolve nearly all pixels. Keep
             * the rows that need a deeper layer out of the inner loop. */
            for (l = 1; l < q->nl && wh_cu[l][c] < 0; l++) {}
            if (l == q->nl && q->lo < 1) {
                #pragma GCC unroll 4
                for (; r < n; r += 2, pos += 2 * pitch) {
                    const uint8_t p = cur[r][u0];
                    if (p) pix[pos] = wall_lt[p];
                }
                continue;
            }
            {
                const uint8_t **lower = l < q->nl ? row[(h - l) & 7] : cur;
                const int u1 = l < q->nl ? wh_cu[l][c] : u0;
                #pragma GCC unroll 4
                for (; r < n; r += 2, pos += 2 * pitch) {
                    uint8_t p = cur[r][u0];
                    if (p || (p = lower[r][u1])) pix[pos] = wall_lt[p];
                    else wh_holes[nh++] = (int16_t)r;
                }
            }
            for (l++; l < q->nl && nh; l++) {
                const int u = wh_cu[l][c];
                const uint8_t **lower = row[(h - l) & 7];
                int i, m = 0;
                if (u < 0) continue;
                for (i = 0; i < nh; i++) {
                    const int y = wh_holes[i], p = lower[y][u];
                    if (p) pix[(ra + y) * pitch + c] = wall_lt[p];
                    else wh_holes[m++] = (int16_t)y;
                }
                nh = m;
            }
            if (q->lo > 0) while (nh) {
                uint8_t p = 0;
                r = ra + wh_holes[--nh];
                for (j = q->lo; j >= 1 && !p; j--) {
                    const BlitCap *b = &ws[s][j].k;
                    if (ws[s][j].stamp == wh.stamp && c >= b->c0 && c < b->c1 && r >= b->r0 && r < b->r1)
                        p = cap_row(b, r)[cap_cu(b, c)];
                }
                if (p) pix[r * pitch + c] = wall_lt[p];
            }
        }
    }
    return 1;
}
static void wall_side(int s) {
    WallStrip (*const wss)[64] = ws;
    WBand bb[WH_MAX], *q;
    int nb = 0, h, c, r, rmin = 1 << 30, rmax = -1, thr = 0, dith = 0, j, l, st[4], st_ok;
    int16_t *const holes = wh_holes;
    const uint32_t *bs = NULL, *bd = NULL;
    const uint8_t *inv = G.inv565, *lut = NULL;
    for (h = 0; h < wh.n; h++) {
        int i = wh.idx[h];
        if (wh.side[h] != s || wh.c0[h] >= wh.c1[h] || wh.r0[h] >= wh.r1[h]) continue;
        q = &bb[nb];
        /* the strips that may show in this band: this one and those under it, the latest first */
        for (q->nl = 0, j = i; j >= 1 && q->nl < WH_LV; j--)
            if (wss[s][j].stamp == wh.stamp) q->k[q->nl++] = &wss[s][j].k;
        q->lo = j;                                       /* (deeper ones: from j down, by the captures) */
        q->r0 = wh.r0[h]; q->r1 = wh.r1[h]; q->c0 = wh.c0[h]; q->c1 = wh.c1[h];
        for (l = 0; l < q->nl; l++) {
            const BlitCap *k = q->k[l];
            for (c = q->c0; c < q->c1; c++) wh_cu[l][c] = (int16_t)(c >= k->c0 && c < k->c1 ? cap_cu(k, c) : -1);
            q->vl[l] = -0x40000000;
            q->rq[l] = NULL;
        }
        if (q->r0 < rmin) rmin = q->r0;
        if (q->r1 > rmax) rmax = q->r1;
        nb++;
    }
    if (!nb) return;
    {
        const BlitCap *k0 = bb[0].k[0];
        dith = k0->dith;
        thr = dith ? k0->a256 >> 4 : 16;
        lut = k0->lut;
        if (k0->mode == MODE_ALPHA && !dith) { blend_later(k0->a256); blend_need(); bs = bl_s; bd = bl_d; }
    }
    /* the screen door: from column c of row r the next column at a dot (4 when the row has none: never used) */
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++) {
            int d;
            for (d = 1; d <= 4 && !(bayer4[r][(c + d) & 3] < thr); d++) {}
            wh_nd[r][c] = (uint8_t)(d > 4 ? 4 : d);
        }
    /* (round 14) dithered strips whose rows' dots are each a fixed step apart - 1, 2 or 4 columns, 0: none (alpha 1/2:
     * every second column, a checkerboard) - are walked by that step, each band from its first dot in the row (f, as
     * below: c0, else the next dot); each level's columns in the band classed once (cov: a level without any skipped,
     * one with all without the test), each level's source row pointer kept while its source row does not change
     * (wb_row), the colour table at a fixed address (wall_lt) - the same dots, the same texels, the same order of
     * levels: asr255d's walls 182 -> 106 ms a frame in DOS.  A row of another pattern, or blended strips: the loop
     * below as before */
    st_ok = !bs;
    for (r = 0; r < 4; r++) {
        unsigned m = 0;
        for (c = 0; c < 4; c++) m |= (unsigned)(bayer4[r][c] < thr) << c;
        st[r] = m == 15 ? 1 : m == 5 || m == 10 ? 2 : m == 1 || m == 2 || m == 4 || m == 8 ? 4 : m == 0 ? 0 : -1;
        if (st[r] < 0) st_ok = 0;
    }
    if (st_ok) {
        int uni = 1;
        if (lut) memcpy(wall_lt, lut, 256);
        else for (c = 0; c < 256; c++) wall_lt[c] = (uint8_t)c;
        for (h = 0; h < nb; h++) {
            q = &bb[h];
            for (r = 0; r < 4; r++) {
                c = q->c0;
                if (!(bayer4[r][c & 3] < thr)) c += wh_nd[r][c & 3];
                q->f[r] = c;
            }
            /* each level's columns in the band: 0 none, 2 all, 1 some */
            for (l = 0; l < q->nl; l++) {
                int n = 0;
                for (c = q->c0; c < q->c1; c++) n += wh_cu[l][c] >= 0;
                q->cov[l] = (uint8_t)(n == 0 ? 0 : n == q->c1 - q->c0 ? 2 : 1);
            }
            /* the rows [ra, ra + rn) where its own strip has a row (none: its columns none) */
            {
                const BlitCap *k = q->k[0];
                const int a = q->r0 > k->r0 ? q->r0 : k->r0, b = q->r1 < k->r1 ? q->r1 : k->r1;
                q->ra = a;
                q->rn = q->cov[0] && b > a ? b - a : 0;
            }
            /* (all bands on all rows of the side, their own strips on all their columns and rows - Asriel's tunnel:
             * the loop without those tests) */
            if (!(q->r0 == rmin && q->r1 == rmax && q->ra == rmin && q->rn == rmax - rmin && q->cov[0] == 2)) uni = 0;
            q->l1ok = (uint8_t)(q->nl > 1 && q->cov[1] == 2 && q->k[1]->r0 <= rmin && q->k[1]->r1 >= rmax);
        }
        if (uni && thr == 8 && wall_columns(bb, nb, s, rmin, rmax)) return;
        for (r = rmin; r < rmax; r++) {
            const int ph = r & 3, sp = st[ph];
            uint8_t *const d = T.pix + r * T.w;
            const int16_t *const cu = wh_cu[0];
            if (!sp) continue;
            if (uni) {
                wall_uni_row(bb, bb + nb, s, r, d, ph, sp);
                continue;
            }
            for (q = bb; q < bb + nb; q++) {
                const int ce = q->c1;
                int nh = 0;
                c = q->f[ph];
                if ((unsigned)(r - q->r0) >= (unsigned)(q->r1 - q->r0) || c >= ce) continue;
                if ((unsigned)(r - q->ra) < (unsigned)q->rn) {
                    const uint8_t *const rp0 = wb_row(q, 0, r);
                    if (q->cov[0] == 2)
                        for (; c < ce; c += sp) {
                            const uint8_t p = rp0[cu[c]];
                            if (p) d[c] = wall_lt[p];
                            else holes[nh++] = (int16_t)c;
                        }
                    else
                        for (; c < ce; c += sp) {
                            const int u = cu[c];
                            uint8_t p;
                            if (u >= 0 && (p = rp0[u]) != 0) d[c] = wall_lt[p];
                            else holes[nh++] = (int16_t)c;
                        }
                } else
                    for (; c < ce; c += sp) holes[nh++] = (int16_t)c;
                if (nh > 0 && q->nl > 1) wall_holes(q, s, r, d, nh, 1);
            }
        }
        return;
    }
    for (r = rmin; r < rmax; r++) {
        uint8_t *d = T.pix + r * T.w;
        const uint8_t *brow = bayer4[r & 3], *nd = wh_nd[r & 3];
        int c1st, nh;
        if (!(brow[0] < thr || brow[1] < thr || brow[2] < thr || brow[3] < thr)) continue;
        for (h = 0; h < nb; h++) {
            const int ce = (q = &bb[h])->c1;
            const uint8_t *rp0;
            const int16_t *cu = wh_cu[0];
            if (r < q->r0 || r >= q->r1) continue;
            c1st = q->c0;
            if (!(brow[c1st & 3] < thr)) c1st += nd[c1st & 3];
            /* its own strip first (most dots), the holes after */
            {
                const BlitCap *k = q->k[0];
                rp0 = r >= k->r0 && r < k->r1 ? cap_row(k, r) : NULL;
            }
            nh = 0;
            if (rp0) {
                if (bs) {
                    for (c = c1st; c < ce; c += nd[c & 3]) {
                        const int u = cu[c];
                        uint8_t p;
                        if (u < 0 || !(p = rp0[u])) { holes[nh++] = (int16_t)c; continue; }
                        if (lut) p = lut[p];
                        {
                            const uint32_t v = bs[p] + bd[d[c]];
                            d[c] = inv[blend_565(v)];
                        }
                    }
                } else if (lut) {
                    for (c = c1st; c < ce; c += nd[c & 3]) {
                        const int u = cu[c];
                        uint8_t p;
                        if (u < 0 || !(p = rp0[u])) { holes[nh++] = (int16_t)c; continue; }
                        d[c] = lut[p];
                    }
                } else {
                    for (c = c1st; c < ce; c += nd[c & 3]) {
                        const int u = cu[c];
                        uint8_t p;
                        if (u < 0 || !(p = rp0[u])) { holes[nh++] = (int16_t)c; continue; }
                        d[c] = p;
                    }
                }
            } else for (c = c1st; c < ce; c += nd[c & 3]) holes[nh++] = (int16_t)c;
            /* the holes, a level at a time: each level's row once, the holes it does not fill kept for the next (round
             * 14: the same first texel from the top for each, as hole by hole down the levels - each of the ~10k holes
             * a frame of asr255d paid every level's row test there) */
            for (l = 1; l < q->nl && nh > 0; l++) {
                const BlitCap *k = q->k[l];
                const int16_t *cul = wh_cu[l];
                const uint8_t *rpl;
                int i, m = 0;
                if (r < k->r0 || r >= k->r1) continue;
                rpl = cap_row(k, r);
                for (i = 0; i < nh; i++) {
                    const int cc = holes[i], u = cul[cc];
                    uint8_t p;
                    if (u < 0 || !(p = rpl[u])) { holes[m++] = (int16_t)cc; continue; }
                    if (lut) p = lut[p];
                    if (bs) {
                        const uint32_t v = bs[p] + bd[d[cc]];
                        d[cc] = inv[blend_565(v)];
                    } else d[cc] = p;
                }
                nh = m;
            }
            if (q->nl == WH_LV)
                while (nh > 0) {
                    uint8_t p = 0;
                    c = holes[--nh];
                    for (j = q->lo; j >= 1 && !p; j--) {
                        const BlitCap *k = &wss[s][j].k;
                        if (wss[s][j].stamp == wh.stamp && c >= k->c0 && c < k->c1 && r >= k->r0 && r < k->r1)
                            p = cap_row(k, r)[cap_cu(k, c)];
                    }
                    if (!p) continue;
                    if (lut) p = lut[p];
                    if (bs) {
                        const uint32_t v = bs[p] + bd[d[c]];
                        d[c] = inv[blend_565(v)];
                    } else d[c] = p;
                }
        }
    }
}
static void wall_down(void) {
    PROF_PUSH(P_BLIT);
    wall_side(0);
    wall_side(1);
    PROF_POP();
    wh.n = 0;
}
/* (round 15) asriel_wall's tests and the band's columns from integers where its doubles are whole numbers - the part's
 * box, x and the scales whole (b->iw ..), the view's scale 1 or 0.5 and its offset whole: the first fight's strips at
 * the battles' view.  The double code's values there are exact (sums of whole numbers, their products with 0.5, the
 * halves less 0.5), so are its tests, and ceil(n - 0.5) = n, ceil((n - 1) / 2) = floor(n / 2); the part's width over
 * |xscale| a whole number when it divides.  Without a 387 the doubles were ~27 soft-float operations a strip (asr255d:
 * 32 strips a frame).  1: *pi, *pside, *pc0, *pc1 made; 0: the double code returns 0 too; -1: the double code decides */
static int aw_int(int spr, const BlitArgs *b, int *pi, int *pside, int *pc0, int *pc1) {
#if UT_FIXED_PATHS
    const uint64_t ab = dbits(b->alpha);
    int ixs, iys, ix, gx, k, ng, i, wp, lo, hi, n0, n1;
    if (!b->iw || !dbl_get_int(&b->xs, &ixs) || !dbl_get_int(&b->ys, &iys) || !dwhole21(&b->x, &ix) ||
        !dwhole21(&g_xo, &gx) || !dpow2(g_xs, &k, &ng) || ng || (k != 0 && k != -1))
        return -1;
    /* alpha > 0 (+inf too, not a NaN), rotation 0, rt == 0, rh >= the sprite's height, rw > 0 */
    if (!((int64_t)ab > 0 && ab <= 0x7FF0000000000000ull) || !dzero(b->rot) || b->irt != 0 || b->irh < G.spr[spr].h ||
        b->irw <= 0)
        return 0;
    /* |xs| > 0, == |ys|, whole in [1, 64) (g_xs > 0: a power of two) */
    i = ixs < 0 ? -ixs : ixs;
    if (!i || i != (iys < 0 ? -iys : iys) || i >= 64) return 0;
    if (b->irw % i) return -1;
    wp = b->irw / i;
    if (ixs > 0) { lo = ix; hi = ix + wp; } else { lo = ix - wp; hi = ix; }
    if (k == 0) {                                    /* X = n - 0.5 */
        n0 = lo + gx;
        n1 = hi + gx;
        if (!(n0 >= -29999 && n1 <= 30000)) return 0;
        *pc0 = n0;
        *pc1 = n1;
    } else {                                         /* X = (n - 1) / 2 */
        n0 = lo + 2 * gx;
        n1 = hi + 2 * gx;
        if (!(n0 >= -59998 && n1 <= 60000)) return 0;
        *pc0 = n0 >> 1;                              /* (floor: an arithmetic shift) */
        *pc1 = n1 >> 1;
    }
    *pi = i;
    *pside = ixs < 0;
    return 1;
#else
    (void)spr; (void)b; (void)pi; (void)pside; (void)pc0; (void)pc1;
    return -1;
#endif
}
static int asriel_wall(int spr, double sub, BlitArgs *b) {
    double ax, wp, lo, hi;
    int c0, c1, r0, r1, i, side, nk, j;
    BlitCap *ks[64];
    extern uint32_t g_frame;
    if (!aw.init) {
        int n;
        aw.init = 1;
        aw.spr = -1;
        for (n = 0; n < G.nspr; n++)
            if (G.spr[n].name && !strcmp(G.spr[n].name->s, "spr_asrielbg")) { aw.spr = n; break; }
        aw_spr = aw.spr;                         /* (draw_sprite_general calls this only for that sprite from now on) */
        aw.edge = find_object("obj_roundedge");
        aw.fin = find_object("obj_afinal_body");
    }
    if (spr != aw.spr || spr < 0 || (unsigned)g_draw_inst->obj >= (unsigned)G.nobj) return 0;
    if (g_draw_inst->obj == aw.fin) return g_lite ? asriel_final_wall_lite(spr, sub, b) : asriel_final_wall(spr, sub, b);
    if (g_draw_inst->obj != aw.edge) return 0;
    if (g_lite) return asriel_edge_lite(spr, sub, b);
    if (T.w > WALL_W || !wall_mem()) return 0;
    if ((j = aw_int(spr, b, &i, &side, &c0, &c1)) == 0) return 0;
    if (j < 0) {
        if (!(b->alpha > 0) || !dzero(b->rot) || !(b->rt == 0) || !(b->rh >= G.spr[spr].h) || !(b->rw > 0)) return 0;
        ax = fabs(b->xs);
        if (!(ax > 0) || !(ax == fabs(b->ys)) || !(g_xs > 0) || !dbl_get_int(&ax, &i) || i < 1 || i >= 64) return 0;
        wp = b->rw / ax;
        if (!(wp > 0)) return 0;
        side = b->xs < 0;
        if (b->xs > 0) { lo = b->x; hi = b->x + wp; } else { lo = b->x - wp; hi = b->x; }
        /* the band's target columns, as the blit rounds its own box: ceil(X - 0.5) */
        {
            const double X0 = lo * g_xs + g_xo - 0.5, X1 = hi * g_xs + g_xo - 0.5;
            if (!(X0 > -30000 && X1 < 30000)) return 0;
            c0 = iceil(X0);
            c1 = iceil(X1);
        }
    }
    ws[side][i].stamp = 0;
    if (!wall_cap(spr, sub, b, &ws[side][i].k)) return 0;          /* (drawn as before) */
    ws[side][i].stamp = g_frame + 1;
    /* the strips under this one: this frame's of the same side, the latest first */
    for (nk = 0, j = i; j >= 1; j--)
        if (ws[side][j].stamp == g_frame + 1) ks[nk++] = &ws[side][j].k;
    if (!wall_ok(ks, nk)) {
        ws[side][i].stamp = 0;
        return 0;
    }
    r0 = 0; r1 = T.h;
    if (c0 < 0) c0 = 0;
    if (c1 > T.w) c1 = T.w;
    if (c1 > 2048) c1 = 2048;
    if (gc_on) {
        if (c0 < gc_x0) c0 = gc_x0;
        if (c1 > gc_x1) c1 = gc_x1;
        if (r0 < gc_y0) r0 = gc_y0;
        if (r1 > gc_y1) r1 = gc_y1;
    }
    /* held with this frame's others (anything held before goes down first: the order of the calls) */
    if (!(pc_on && pc_fn == wall_down && pc_t.pix == T.pix && pc_t.w == T.w && wh.stamp == g_frame + 1 && wh.n < WH_MAX)) {
        gfx_flush();
        wh.n = 0;
        wh.stamp = g_frame + 1;
        pc_t = T;
        pc_fn = wall_down;
        pc_on = 1;
    }
    wh.side[wh.n] = (uint8_t)side; wh.idx[wh.n] = (uint8_t)i;
    wh.c0[wh.n] = (int16_t)c0; wh.c1[wh.n] = (int16_t)c1; wh.r0[wh.n] = (int16_t)r0; wh.r1[wh.n] = (int16_t)r1;
    wh.n++;
    return 1;
}
/* obj_afinal_body (the final form) draws each side's wall as three strips with the same destination, size and scale
 * (texture offsets side, side + 60, side + 120) at alpha 0.5: with -lite each pixel once, by the third, else the second,
 * else the first (the topmost with a texel there), as above.  A strip is held back (the held copy's place: pc_on, drawn
 * as before by gfx_flush when anything else draws or reads, or the frame ends) until the third with its destination
 * comes.  Calls that do not come so are drawn as before, in their order. */
static struct { int n, spr; double sub; BlitArgs b[2]; uint64_t key[9]; double gxs, gys, gxo, gyo; } awp;
static void awp_down(void) {
    /* (pc_down: T is the target the strips were held for; the view transform theirs too) */
    const double sxs = g_xs, sys = g_ys, sxo = g_xo, syo = g_yo;
    const int n = awp.n, tr = dbits(sxs) != dbits(awp.gxs) || dbits(sys) != dbits(awp.gys) || dbits(sxo) != dbits(awp.gxo) ||
                              dbits(syo) != dbits(awp.gyo);
    int k;
    awp.n = 0;
    if (tr) gfx_set_transform(awp.gxs, awp.gys, awp.gxo, awp.gyo);
    for (k = 0; k < n; k++) {
        PROF_PUSH(P_SPRSETUP);
        draw_sprite_general_qw(awp.spr, awp.sub, &awp.b[k]);
        PROF_POP();
    }
    if (tr) gfx_set_transform(sxs, sys, sxo, syo);
}
/* Scenery: Reduced (spec 082 as written): of each side's three strips only the third, opaque; the two held dropped */
/* the final form's two walls (obj_afinal_body's third strips under Scenery: Reduced), kept per side: the frame they
 * were drawn in (+1), their rectangle and pixels; put back on the next drawn frame instead of drawn (fw_skip) */
static struct { uint8_t *pix; int box[4], valid; uint32_t frame1; } fw[2];
static uint32_t fw_cur1;
static int fw_skip, fw_last_skip;
static int fw_frame(void) {                     /* at a third strip: decide this drawn frame once */
    extern uint32_t g_frame;
    if (fw_cur1 != g_frame + 1) {
        fw_cur1 = g_frame + 1;
        fw_skip = !g_null_render && T.pix == g_screen.pix && !gc_on && !fw_last_skip &&
                  fw[0].valid && fw[1].valid && g_frame + 1 - fw[0].frame1 <= 4 && wk_room == g_room_serial;
        fw_last_skip = fw_skip;
        if (g_null_render || T.pix != g_screen.pix || gc_on) fw[0].valid = fw[1].valid = 0;
    }
    return fw_skip;
}
static int fw_put_back(int sd) {
    const int *bx = fw[sd].box;
    int r;
    if (!fw_frame() || !fw[sd].valid) return 0;
    gfx_flush();
    for (r = bx[2]; r < bx[3]; r++)
        memcpy(T.pix + r * T.w + bx[0], fw[sd].pix + (size_t)(r - bx[2]) * (bx[1] - bx[0]), (size_t)(bx[1] - bx[0]));
    return 1;
}
static void fw_keep(int sd, const int *bx) {
    extern uint32_t g_frame;
    const int w = bx[1] - bx[0], h = bx[3] - bx[2];
    int r;
    fw[sd].valid = 0;
    if (fw_skip || g_null_render || T.pix != g_screen.pix || gc_on || w <= 0 || h <= 0 || w > T.w || h > T.h) return;
    if (!fw[sd].pix && !(fw[sd].pix = (uint8_t *)malloc((size_t)T.w * T.h))) return;   /* (drawn every frame) */
    for (r = bx[2]; r < bx[3]; r++) memcpy(fw[sd].pix + (size_t)(r - bx[2]) * w, T.pix + r * T.w + bx[0], (size_t)w);
    memcpy(fw[sd].box, bx, sizeof fw[sd].box);
    fw[sd].valid = 1;
    fw[sd].frame1 = g_frame + 1;
    wk_room = g_room_serial;
}
static int asriel_final_wall_lite(int spr, double sub, BlitArgs *b) {
    uint64_t key[9];
    if (!(b->alpha > 0) || !dzero(b->rot)) return 0;
    key[0] = dbits(b->x); key[1] = dbits(b->y); key[2] = dbits(b->xs); key[3] = dbits(b->ys); key[4] = dbits(b->rw);
    key[5] = dbits(b->rh); key[6] = dbits(b->rt); key[7] = dbits(b->alpha); key[8] = (uint64_t)b->col << 32 | (uint32_t)spr;
    if (pc_on && pc_fn == awp_down && awp.n && pc_t.pix == T.pix && !memcmp(awp.key, key, sizeof key) &&
        dbits(sub) == dbits(awp.sub)) {
        if (awp.n == 1) { awp.b[1] = *b; awp.n = 2; return 1; }
        /* the third: the two held strips are under it, whole - dropped; this one opaque */
        pc_on = 0;
        awp.n = 0;
        b->alpha = 1;
        {
            /* (round 8, spec 082's "every other frame": of two drawn frames the second puts back the first's wall, its
             * rectangle as wall_lite2 drew it - over the top half's black fill the event draws first) */
            const int sd = b->xs < 0;
            int box[4];
            if (fw_put_back(sd)) return 1;
            box[0] = box[1] = 0;
            if (wall_lite2(spr, sub, b, -32768, 32767, box)) { fw_keep(sd, box); return 1; }
        }
        PROF_PUSH(P_SPRSETUP);
        draw_sprite_general_qw(spr, sub, b);
        PROF_POP();
        return 1;
    }
    gfx_flush();                                /* (whatever is held goes down first: the order of the calls) */
    awp.n = 1;
    awp.spr = spr;
    awp.sub = sub;
    awp.b[0] = *b;
    memcpy(awp.key, key, sizeof key);
    awp.gxs = g_xs; awp.gys = g_ys; awp.gxo = g_xo; awp.gyo = g_yo;
    pc_t = T;
    pc_fn = awp_down;
    pc_on = 1;
    return 1;
}
static int asriel_final_wall(int spr, double sub, BlitArgs *b) {
    uint64_t key[9];
    if (T.w > WALL_W || !wall_mem()) return 0;
    if (!(b->alpha > 0) || !dzero(b->rot)) return 0;
    key[0] = dbits(b->x); key[1] = dbits(b->y); key[2] = dbits(b->xs); key[3] = dbits(b->ys); key[4] = dbits(b->rw);
    key[5] = dbits(b->rh); key[6] = dbits(b->rt); key[7] = dbits(b->alpha); key[8] = (uint64_t)b->col << 32 | (uint32_t)spr;
    if (pc_on && pc_fn == awp_down && awp.n && pc_t.pix == T.pix && !memcmp(awp.key, key, sizeof key) &&
        dbits(sub) == dbits(awp.sub)) {
        if (awp.n == 1) { awp.b[1] = *b; awp.n = 2; return 1; }
        /* the third: the three put together (the held two captured with their transform, the current one) */
        if (dbits(g_xs) == dbits(awp.gxs) && dbits(g_ys) == dbits(awp.gys) && dbits(g_xo) == dbits(awp.gxo) &&
            dbits(g_yo) == dbits(awp.gyo)) {
            static BlitCap kc[3];
            BlitCap *ks[3];
            int c0, c1, r0, r1;
            if (wall_cap(spr, sub, b, &kc[0]) && wall_cap(awp.spr, awp.sub, &awp.b[1], &kc[1]) &&
                wall_cap(awp.spr, awp.sub, &awp.b[0], &kc[2])) {
                ks[0] = &kc[0]; ks[1] = &kc[1]; ks[2] = &kc[2];
                if (wall_ok(ks, 3)) {
                    pc_on = 0;                       /* (the two held: put together here) */
                    awp.n = 0;
                    c0 = kc[0].c0; c1 = kc[0].c1; r0 = kc[0].r0; r1 = kc[0].r1;
                    if (kc[1].c0 < c0) c0 = kc[1].c0;
                    if (kc[2].c0 < c0) c0 = kc[2].c0;
                    if (kc[1].c1 > c1) c1 = kc[1].c1;
                    if (kc[2].c1 > c1) c1 = kc[2].c1;
                    if (kc[1].r0 < r0) r0 = kc[1].r0;
                    if (kc[2].r0 < r0) r0 = kc[2].r0;
                    if (kc[1].r1 > r1) r1 = kc[1].r1;
                    if (kc[2].r1 > r1) r1 = kc[2].r1;
                    if (gc_on) {
                        if (c0 < gc_x0) c0 = gc_x0;
                        if (c1 > gc_x1) c1 = gc_x1;
                        if (r0 < gc_y0) r0 = gc_y0;
                        if (r1 > gc_y1) r1 = gc_y1;
                    }
                    gfx_flush();
                    PROF_PUSH(P_BLIT);
                    wall_comp(ks, 3, c0, c1, r0, r1);
                    PROF_POP();
                    return 1;
                }
            }
        }
        gfx_flush();                                /* (the two held down as before; this one too) */
        return 0;
    }
    gfx_flush();                                /* (whatever is held goes down first: the order of the calls) */
    awp.n = 1;
    awp.spr = spr;
    awp.sub = sub;
    awp.b[0] = *b;
    memcpy(awp.key, key, sizeof key);
    awp.gxs = g_xs; awp.gys = g_ys; awp.gxo = g_xo; awp.gyo = g_yo;
    pc_t = T;
    pc_fn = awp_down;
    pc_on = 1;
    return 1;
}

void gfx_flush(void) {
    int k;
    uint8_t *p;
    if (__builtin_expect(!pq.any, 1)) return;
    if (__builtin_expect(pc_on, 0)) pc_down();
    if (pf_on) {
        pf_on = 0;
        if (pd_on && pd_pix == pf_pix && pd_w == pf_w && pd_h == pf_h) {
            int y;
            PROF_PUSH(P_FLUSH);
            pd_on = 0;
            for (y = 0; y < pf_h; y++) {
                /* memset(row, pf_ci) and dither_span(row, 0, w, y, pd_ci, thr): the same bytes */
                const uint8_t *brow = bayer4[y & 3];
                int thr = pd_rows ? pd_row[y] : pd_thr, x;
                uint32_t m = 0, v;
                uint8_t *d = pf_pix + y * pf_w;
                for (k = 0; k < 4; k++) if (brow[k] < thr) m |= 0xFFu << (8 * k);
                v = ((pf_ci * 0x01010101u) & ~m) | ((pd_ci * 0x01010101u) & m);
                fill_pat32(d, v, pf_w >> 2);
                for (x = pf_w & ~3; x < pf_w; x++) d[x] = (uint8_t)(v >> (8 * (x & 3)));
            }
            pd_rows = 0;
            PROF_POP();
        } else memset(pf_pix, pf_ci, (size_t)pf_w * pf_h);
    }
    if (pd_on) {
        int y;
        PROF_PUSH(P_FLUSH);
        pd_on = 0;
        for (y = 0; y < pd_h; y++) dither_span(pd_pix + y * pd_w, 0, pd_w, y, pd_ci, pd_rows ? pd_row[y] : pd_thr);
        pd_rows = 0;
        PROF_POP();
    }
    if (!pend_on) return;
    PROF_PUSH(P_FLUSH);
    pend_on = 0;
    p = pend_pix;
    for (k = 0; k < pend_n; k++) p[k] = pend_map[p[k]];
    PROF_POP();
}
static void pend_drop(void) {
    if (pf_on && pf_pix != T.pix) gfx_flush();    /* (another target's: down first) */
    /* (a held copy: dropped when this whole target is overwritten; a clear within a clip, or another target's: down) */
    if (pc_on) { if (gc_on || pc_t.pix != T.pix || pc_t.w != T.w || pc_t.h != T.h) pc_down(); else pc_on = 0; }
    pend_on = 0; pd_on = 0; pf_on = 0;
}
int gfx_pending(void) { return pend_on || pd_on; }   /* draw.c */
static void pend_blend(uint8_t ci, int a256) {
    uint8_t m[256];
    int i;
    if (pend_on && (pend_pix != T.pix || pend_n != T.w * T.h)) gfx_flush();
    if (DITHER_ALPHA) {
        /* dither patterns are position dependent: no remap, but same-colour layers merge */
        int thr = a256 >> 4;
        if (pd_on && pd_pix == T.pix && pd_w == T.w && pd_h == T.h && pd_ci == ci) {
            if (pd_rows) {
                int y;
                for (y = 0; y < pd_h; y++) if (thr > pd_row[y]) pd_row[y] = (uint8_t)thr;
            } else if (thr > pd_thr) pd_thr = thr;
            return;
        }
        if (pd_on || pend_on || (pf_on && (pf_pix != T.pix || pf_w != T.w || pf_h != T.h))) gfx_flush();
        pd_rows = 0;
        pd_on = 1;
        pd_pix = T.pix;
        pd_w = T.w;
        pd_h = T.h;
        pd_ci = ci;
        pd_thr = thr;
        return;
    }
    if (pd_on) gfx_flush();
    blend_setup(a256);
    for (i = 0; i < 256; i++) m[i] = blend_sum(bl_s[ci] + bl_d[i]);
    if (pend_on) for (i = 0; i < 256; i++) pend_map[i] = m[pend_map[i]];
    else {
        memcpy(pend_map, m, 256);
        pend_on = 1;
        pend_pix = T.pix;
        pend_n = T.w * T.h;
    }
}

/* a dithered fill of rows [r0, r1) across the whole target width (clipped), colour ci, alpha a256 < 256: into the
 * pending layer (pend_blend's), merged row by row; 0 when it cannot be (another kind of layer is pending, a target
 * taller than pd_row) and the caller draws it */
static int pend_band(int r0, int r1, uint8_t ci, int a256) {
    int thr = a256 >> 4, y;
    if (!DITHER_ALPHA || pend_on || T.h > (int)sizeof pd_row) return 0;
    if (r0 < 0) r0 = 0;
    if (r1 > T.h) r1 = T.h;
    if (r0 >= r1) return 1;
    if ((pd_on && !(pd_pix == T.pix && pd_w == T.w && pd_h == T.h && pd_ci == ci)) ||
        (pf_on && (pf_pix != T.pix || pf_w != T.w || pf_h != T.h)))
        gfx_flush();
    if (!pd_on) {
        pd_on = 1;
        pd_pix = T.pix;
        pd_w = T.w;
        pd_h = T.h;
        pd_ci = ci;
        pd_thr = 0;
        pd_rows = 1;
        memset(pd_row, 0, (size_t)pd_h);
    } else if (!pd_rows) {
        memset(pd_row, pd_thr, (size_t)pd_h);
        pd_rows = 1;
    }
    for (y = r0; y < r1; y++) if (thr > pd_row[y]) pd_row[y] = (uint8_t)thr;
    g_st_fill += (unsigned long)T.w * (r1 - r0);
    return 1;
}

/* ------------------------------------------------------------ primitives */
static void hspan(int y, int x0, int x1, uint8_t ci, int a256) {
    uint8_t *d;
    int k;
    if (g_null_render || y < 0 || y >= T.h || dr_dry) return;
    if ((y & 1) && flowey_row_step() == 2) return;
    if (gc_on && (y < gc_y0 || y >= gc_y1)) return;
    if (pq.any) gfx_flush();   /* (a deferred fill, blend or copy pending: the call, else nothing to do) */
    if (x0 < 0) x0 = 0;
    if (x1 > T.w) x1 = T.w;
    if (gc_on) { if (x0 < gc_x0) x0 = gc_x0; if (x1 > gc_x1) x1 = gc_x1; }
    if (x0 >= x1) return;
    d = T.pix + y * T.w;
    g_st_fill += x1 - x0;
    if (a256 >= 256) fill_run(d + x0, ci, x1 - x0);
    else if (DITHER_ALPHA) dither_span(d, x0, x1, y, ci, a256 >> 4);
    else {
        uint32_t sp;
        blend_setup(a256);
        sp = bl_s[ci];
        for (k = x0; k < x1; k++) d[k] = blend_sum(sp + bl_d[d[k]]);
    }
}

static int alpha256(double a) {
    int v = (int)(a * 256 + 0.5);
    if (v >= 252 || !g_alphablend) v = 256;
    return v;
}

/* fill rectangle given in fb coords (continuous), pixel-center rule */
static void fill_fb_rect_body(double X0, double Y0, double X1, double Y1, uint8_t ci, int a256);
static void fill_fb_rect(double X0, double Y0, double X1, double Y1, uint8_t ci, int a256) {
    PROF_PUSH(P_FILL);
    fill_fb_rect_body(X0, Y0, X1, Y1, ci, a256);
    PROF_POP();
}
static void fill_fb_box(int c0, int c1, int r0, int r1, uint8_t ci, int a256);
/* fill_fb_rect for exact fixed-point corners (fixed.h): the same pixel box, no double arithmetic */
static void fill_fx(int64_t X0, int64_t Y0, int64_t X1, int64_t Y1, uint8_t ci, int a256) {
    int64_t t;
    PROF_PUSH(P_FILL);
    if (X0 > X1) { t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { t = Y0; Y0 = Y1; Y1 = t; }
    fill_fb_box(fx_ceil(X0 - FX_HALF), fx_ceil(X1 - FX_HALF), fx_ceil(Y0 - FX_HALF), fx_ceil(Y1 - FX_HALF), ci, a256);
    PROF_POP();
}
static void fill_fb_rect_body(double X0, double Y0, double X1, double Y1, uint8_t ci, int a256) {
    if (X0 > X1) { double t = X0; X0 = X1; X1 = t; }
    if (Y0 > Y1) { double t = Y0; Y0 = Y1; Y1 = t; }
    fill_fb_box(iceil(X0 - 0.5), iceil(X1 - 0.5), iceil(Y0 - 0.5), iceil(Y1 - 0.5), ci, a256);
}
/* the pixel box [c0,c1) x [r0,r1) of a fill, in target pixels */
/* Scenery: Reduced, spec 089 a: the two full-screen shadings - obj_mettattackgen's black rectangle (Mettaton's attacks)
 * and the darkener of Undyne's fights (an obj_npc_marker with sprite 1084 over the whole screen) - are decoration:
 * about the same share of the pixels is blackened in whole rows (those whose ls_rowpat is below the screen door's
 * threshold: every other row at alpha 0.5, fewer while it fades in) instead of the screen door's checkerboard, a plain
 * fill of the rows instead of masked words.  Only above the target row that shows room y 395: from there down (the HP
 * line at room y ~400-420, the buttons at ~430-475, under the shading too) the exact screen door, in rows their digits
 * break up.  Not while obj_upbox_pl or obj_upbox_new_pl exists (they can hurt and are drawn at the generator's
 * depth); the darkener while obj_undyne_ex, obj_undyneboss or obj_ripoff_undyne exists (session A checked what is
 * drawn under both in battle groups 40-100: nothing that can hurt; Sans's short obj_npc_marker with sprite 1084 is
 * left alone).  Drawn at once only (an op drawn from dr.c's record: as before). */
static const uint8_t ls_rowpat[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
/* obj_mettattackgen, obj_npc_marker, the two upboxes, obj_undyne_ex, obj_undyneboss, obj_ripoff_undyne */
static int ls_obj[7] = {-2, -2, -2, -2, -2, -2, -2};
static int __attribute__((noinline)) lite_shade(void) {
    extern int dr_replaying;
    const Instance *in = g_draw_inst;
    if (dr_replaying) return 0;
    if (ls_obj[0] == -2) {
        ls_obj[0] = find_object("obj_mettattackgen");
        ls_obj[1] = find_object("obj_npc_marker");
        ls_obj[2] = find_object("obj_upbox_pl");
        ls_obj[3] = find_object("obj_upbox_new_pl");
        ls_obj[4] = find_object("obj_undyne_ex");
        ls_obj[5] = find_object("obj_undyneboss");
        ls_obj[6] = find_object("obj_ripoff_undyne");
    }
    if (in->obj < 0) return 0;
    if (in->obj == ls_obj[0])
        return !(ls_obj[2] >= 0 && inst_resolve_first(ls_obj[2])) && !(ls_obj[3] >= 0 && inst_resolve_first(ls_obj[3]));
    if (in->obj == ls_obj[1] && in->sprite_index == 1084)
        return (ls_obj[4] >= 0 && inst_resolve_first(ls_obj[4])) || (ls_obj[5] >= 0 && inst_resolve_first(ls_obj[5])) ||
               (ls_obj[6] >= 0 && inst_resolve_first(ls_obj[6]));
    return 0;
}
static void fill_fb_box(int c0, int c1, int r0, int r1, uint8_t ci, int a256) {
    int r, row_step = flowey_row_step();
    if (dr_dry) return;
    if (__builtin_expect(g_lite != 0, 0) && a256 < 256 && g_draw_inst && lite_shade()) {
        const int t = a256 >> 4;
        if (g_null_render) return;
        if (g_w200_xcov && !gc_on && c0 <= 0 && r0 <= 0 && c1 >= T.w && r1 >= T.h) w200_cover(c0, c1, r0, r1);
        if (gc_on) {
            if (r0 < gc_y0) r0 = gc_y0;
            if (r1 > gc_y1) r1 = gc_y1;
            if (c0 < gc_x0) c0 = gc_x0;
            if (c1 > gc_x1) c1 = gc_x1;
        }
        if (r0 < 0) r0 = 0;
        if (r1 > T.h) r1 = T.h;
        if (c0 < 0) c0 = 0;
        if (c1 > T.w) c1 = T.w;
        if (r0 >= r1 || c0 >= c1) return;
        gfx_flush();
        {
            /* the rows above the one that shows room y 395 (the HP line and the buttons below: hspan, the screen door
             * or the blend as the whole-target layer gives them) */
            const double yd = 395 * g_ys + g_yo;
            const int rs = yd < (double)r0 ? r0 : yd >= (double)r1 ? r1 : (int)floor(yd);
            for (r = r0; r < rs; r++) if (ls_rowpat[r & 15] < t) fill_run(T.pix + r * T.w + c0, ci, c1 - c0);
            for (r = rs; r < r1; r++) hspan(r, c0, c1, ci, a256);
        }
        return;
    }
    if (gc_on) {
        /* (dr.c) the fill restricted to the clip, every row drawn as it goes: the same pixels as the whole-target
         * remap / dither layer would give them there */
        if (g_null_render) return;
        if (r0 < gc_y0) r0 = gc_y0;
        if (r1 > gc_y1) r1 = gc_y1;
        if (c0 < gc_x0) c0 = gc_x0;
        if (c1 > gc_x1) c1 = gc_x1;
        if (r0 >= r1 || c0 >= c1) return;
        if (a256 >= 256) {
            uint8_t *d = T.pix + r0 * T.w + c0;
            gfx_flush();
            for (r = r0; r < r1; r++, d += T.w) fill_run(d, ci, c1 - c0);
        } else
            for (r = r0; r < r1; r++) hspan(r, c0, c1, ci, a256);
        return;
    }
    if (!g_null_render && !g_no_fastfill && c0 <= 0 && r0 <= 0 && c1 >= T.w && r1 >= T.h) {
        if (a256 >= 256) {
            pend_drop();
            pf_on = 1; pf_pix = T.pix; pf_w = T.w; pf_h = T.h; pf_ci = ci;
        }
        else {
            if (g_w200_xcov) w200_cover(c0, c1, r0, r1);     /* (a fade, a 320x200 mode, after rotated text: win200.c) */
            pend_blend(ci, a256);
        }
        return;
    }
    /* clip once instead of in every row's hspan (many fills are off screen: Waterfall's falls are
     * drawn as 20x20 rectangles across the whole room) */
    if (g_null_render) return;
    if (r0 < 0) r0 = 0;
    if (r1 > T.h) r1 = T.h;
    if (c0 < 0) c0 = 0;
    if (c1 > T.w) c1 = T.w;
    if (r0 >= r1 || c0 >= c1) return;
    if (row_step == 2) r0 += r0 & 1;
    if (a256 >= 256) {
        uint8_t *d = T.pix + r0 * T.w + c0;
        int n = c1 - c0;
        gfx_flush();
        g_st_fill += (unsigned long)n * ((r1 - r0 + row_step - 1) >> (row_step - 1));
        for (r = r0; r < r1; r += row_step, d += T.w * row_step) fill_run(d, ci, n);
        return;
    }
    if (g_w200_xcov) w200_cover(c0, c1, r0, r1);         /* (translucent: as above) */
    if (c0 == 0 && c1 == T.w && !g_no_fastfill && pend_band(r0, r1, ci, a256)) return;
    for (r = r0; r < r1; r += row_step) hspan(r, c0, c1, ci, a256);
}

#if UT_FIXED_PATHS
/* ceil((v + add1) 2^k + o - 0.5) for the view's offset o (2^-24 units), from v in 2^-32, where that value lies farther than
 * 2^-20 from a whole number (geo_cnear); 0 otherwise or for |v| >= 2^20 */
static int rect_ceil(double v, int add1, int k, int64_t o24, int *out) {
    int64_t V;
    if (dfix(v, &V)) {
        /* a multiple of 2^-12 below 2^24: exact in fixed point (the fixed path above), on a whole number too */
        if (add1) V += FX_ONE;
        *out = fx_ceil(fx_scale(V, k) + o24 - FX_HALF);
        return 1;
    }
    if (!dfixn(v, 32, &V) || V <= -(1ll << 52) || V >= (1ll << 52)) return 0;
    if (add1) V += 1ll << 32;
    V = k >= 0 ? (int64_t)((uint64_t)V << k) : V >> -k;
    V += (int64_t)((uint64_t)o24 << 8) - (1ll << 31);
    return geo_cnear(V, out);
}
#endif
/* prim_rect's alpha below 1: *a = alpha256(alpha), -1 where the doubles return (alpha <= 1/64) - kept for the last few
 * alphas by their bits (a gradient's bands, the same every frame: Asgore's battle draws ~30 a frame); 0 for a NaN */
static int rect_alpha(const double *alpha, int *a) {
    static uint32_t kh[64], kl[64];
    static int ka[64], kab[64];
    static uint8_t kv[64];
    const uint32_t hi = DBL_HI(alpha), lo = DBL_LO(alpha);
    unsigned i;
    if ((hi & 0x7FFFFFFFu) > 0x7FF00000u || ((hi & 0x7FFFFFFFu) == 0x7FF00000u && lo)) return 0;     /* (a NaN) */
    i = (hi ^ (hi >> 9) ^ lo ^ (lo >> 17)) & 63;
    if (kv[i] && kh[i] == hi && kl[i] == lo && kab[i] == g_alphablend) { *a = ka[i]; return 1; }
    kv[i] = 1; kh[i] = hi; kl[i] = lo;
    kab[i] = g_alphablend;
    ka[i] = alpha256(*alpha);
    if (*alpha <= 1.0 / 64) ka[i] = -1;
    *a = ka[i];
    return 1;
}
void prim_rect(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline) {
    if (__builtin_expect(g_lite != 0, 0) && g_draw_inst && aw.init && g_draw_inst->obj == aw.edge && aw.edge >= 0) wk_dirty = 1;
    if (g_lcell_on && T.pix == g_screen.pix && !g_null_render) {
        extern int lcell_bigrect(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline);
        double xx[4] = {x1, x2, x2, x1}, yy[4] = {y1, y1, y2, y2};
        if (!lcell_bigrect(x1, y1, x2, y2, col, alpha, outline)) lcell_pts(xx, yy, 4, 1, 1);
    }
    uint8_t ci;
    if (g_ffast_on) ffast_cover(x1, y1, x2, y2, alpha, outline);   /* the Flowey fight: a full-screen cover? */
    if (g_null_render) return;          /* a skipped frame: nothing to set up either */
    if (dr_rec && T.pix == g_screen.pix) {
        extern int w200_wants_boxes(void);
        if (g_w200 && !outline && w200_wants_boxes()) {   /* (win200.c finds message boxes as they are drawn: now) */
            int sv = dr_rec;
            dr_rec = 0;
            dr_dry = 1;
            prim_rect(x1, y1, x2, y2, col, alpha, outline);
            dr_dry = 0;
            dr_rec = sv;
        }
        dr_op_rect(x1, y1, x2, y2, col, alpha, outline);
        return;
    }
    ci = col_index(col);
    int a, kgx, kgy, ngx, ngy;
    int64_t fx1, fy1, fx2, fy2, gxo, gyo;
    double X0, Y0, X1, Y1;
    if (UT_FIXED_PATHS && gt_fixed() && dfix(x1, &fx1) && dfix(y1, &fy1) && dfix(x2, &fx2) && dfix(y2, &fy2) &&
        (done(alpha) || rect_alpha(&alpha, &a))) {
        /* the same boxes as below in exact fixed point (alpha 1: a = 256; else rect_alpha's a, nothing drawn at -1) */
        int64_t t, A0, B0, A1, B1, lw, lh;
        if (done(alpha)) a = 256;
        else if (a < 0) return;
        kgx = gt_kx; kgy = gt_ky; gxo = gt_xo; gyo = gt_yo; ngx = ngy = 0;
        (void)ngx; (void)ngy;
        if (fx1 > fx2) { t = fx1; fx1 = fx2; fx2 = t; }
        if (fy1 > fy2) { t = fy1; fy1 = fy2; fy2 = t; }
        A0 = fx_scale(fx1, kgx) + gxo;
        B0 = fx_scale(fy1, kgy) + gyo;
        A1 = fx_scale(fx2 + FX_ONE, kgx) + gxo;
        B1 = fx_scale(fy2 + FX_ONE, kgy) + gyo;
        if (!outline) {
            /* 320x200 modes: message boxes are found as they are drawn (win200.c) */
            if (g_w200) w200_fill(fx_ceil(A0 - FX_HALF), fx_ceil(A1 - FX_HALF), fx_ceil(B0 - FX_HALF), fx_ceil(B1 - FX_HALF), ci, a);
            fill_fx(A0, B0, A1, B1, ci, a);
        }
        else {
            lw = kgx < 0 ? FX_ONE : fx_scale(FX_ONE, kgx);      /* g_xs < 1 ? 1 : g_xs */
            lh = kgy < 0 ? FX_ONE : fx_scale(FX_ONE, kgy);
            fill_fx(A0, B0, A1, B0 + lh, ci, a);
            fill_fx(A0, B1 - lh, A1, B1, ci, a);
            fill_fx(A0, B0 + lh, A0 + lw, B1 - lh, ci, a);
            fill_fx(A1 - lw, B0 + lh, A1, B1 - lh, ci, a);
        }
        return;
    }
#if UT_FIXED_PATHS
    if (!outline && gt_fixed() && (done(alpha) || rect_alpha(&alpha, &a))) {
        /* corners that are no multiples of 2^-12 (a gradient's bands: Asgore's battle, ~30 rectangles a frame) - the
         * box's columns and rows ceil(X - 0.5), X = x g_xs + g_xo, from x in 2^-32 where X - 0.5 lies farther than
         * 2^-20 from a whole number (geo_cnear): the doubles' X - 0.5 is within 2^-31 of the exact value (three
         * roundings below 2^21), the 2^-32 one within 1.5 units of 2^-32.  Else the doubles below. */
        const double *lo_x = &x1, *hi_x = &x2, *lo_y = &y1, *hi_y = &y2;
        int c0, c1, r0, r1;
        if (done(alpha)) a = 256;
        if (dbl_less(&x2, &x1)) { lo_x = &x2; hi_x = &x1; }
        if (dbl_less(&y2, &y1)) { lo_y = &y2; hi_y = &y1; }
        if (rect_ceil(*lo_x, 0, gt_kx, gt_xo, &c0) && rect_ceil(*hi_x, 1, gt_kx, gt_xo, &c1) &&
            rect_ceil(*lo_y, 0, gt_ky, gt_yo, &r0) && rect_ceil(*hi_y, 1, gt_ky, gt_yo, &r1)) {
            if (a < 0) return;
#ifdef UT_SELFCHECK
            {
                double sx0 = *lo_x * g_xs + g_xo, sy0 = *lo_y * g_ys + g_yo, sx1 = (*hi_x + 1) * g_xs + g_xo, sy1 = (*hi_y + 1) * g_ys + g_yo;
                SELFCHECK(c0 == iceil(sx0 - 0.5) && c1 == iceil(sx1 - 0.5) && r0 == iceil(sy0 - 0.5) && r1 == iceil(sy1 - 0.5), "rect corners");
            }
#endif
            if (g_w200) w200_fill(c0, c1, r0, r1, ci, a);
            PROF_PUSH(P_FILL);
            fill_fb_box(c0, c1, r0, r1, ci, a);
            PROF_POP();
            return;
        }
    }
#endif
    a = alpha256(alpha);
    if (alpha <= 1.0 / 64) return;
    if (x1 > x2) { double t = x1; x1 = x2; x2 = t; }
    if (y1 > y2) { double t = y1; y1 = y2; y2 = t; }
    X0 = x1 * g_xs + g_xo;
    Y0 = y1 * g_ys + g_yo;
    X1 = (x2 + 1) * g_xs + g_xo;
    Y1 = (y2 + 1) * g_ys + g_yo;
    if (!outline) {
        if (g_w200) w200_fill(iceil(DMIN(X0, X1) - 0.5), iceil(DMAX(X0, X1) - 0.5), iceil(DMIN(Y0, Y1) - 0.5), iceil(DMAX(Y0, Y1) - 0.5), ci, a);
        fill_fb_rect(X0, Y0, X1, Y1, ci, a);
    } else {
        double lw = g_xs < 1 ? 1 : g_xs, lh = g_ys < 1 ? 1 : g_ys;
        fill_fb_rect(X0, Y0, X1, Y0 + lh, ci, a);
        fill_fb_rect(X0, Y1 - lh, X1, Y1, ci, a);
        fill_fb_rect(X0, Y0 + lh, X0 + lw, Y1 - lh, ci, a);
        fill_fb_rect(X1 - lw, Y0 + lh, X1, Y1 - lh, ci, a);
    }
}

/* convex polygon fill in fb coords */
/* the first row r in [r0, r1) with y <= r + 0.5, decided by that comparison itself (r1 if none) */
static int poly_first_row(double y, int r0, int r1) {
    int a;
    if (y <= r0 + 0.5) return r0;
    if (!(y <= (r1 - 1) + 0.5)) return r1;
    a = iceil(y - 0.5);                   /* y is inside the drawn rows here: no overflow */
    if (a < r0) a = r0;
    if (a > r1 - 1) a = r1 - 1;
    while (a < r1 && a + 0.5 < y) a++;
    while (a > r0 && a - 1 + 0.5 >= y) a--;
    return a;
}
/* fill_poly_fb's spans recorded instead of drawn (el_fill below): the same calls in the same order */
#define EL_ROWS 16
static int pf_cap, pf_cap_n, pf_cap_bad;
static int16_t pf_cap_r[EL_ROWS], pf_cap_a[EL_ROWS], pf_cap_b[EL_ROWS];
extern int g_ffast_mark;                   /* ffast.c: the held-back drawing's spans are marked (Lite) */
void ffast_mark_span(int y, int x0, int x1);
#define PF_SPAN(r, a, b) do { int pr_ = (r), pa_ = (a), pb_ = (b); if (!pf_cap) { hspan(pr_, pa_, pb_, ci, a256); if (g_ffast_mark) ffast_mark_span(pr_, pa_, pb_); } \
        else if (pf_cap_n < EL_ROWS && pa_ >= -32768 && pa_ <= 32767 && pb_ >= -32768 && pb_ <= 32767) { \
            pf_cap_r[pf_cap_n] = (int16_t)pr_; pf_cap_a[pf_cap_n] = (int16_t)pa_; pf_cap_b[pf_cap_n] = (int16_t)pb_; \
            pf_cap_n++; } else pf_cap_bad = 1; } while (0)
/* Lite's Flowey fight (ffast.c sets g_flite_draw on its drawn frames): polygons and lines in 16.16 fixed point - the
 * same pixel rule (a row's centre; a span from ceil(xl - 1/2) to ceil(xr - 1/2)) within a pixel, without a double
 * division per edge and row (the vine attack's flat vines and warning lines: ~70 ms of a 386DX-40's drawn frame) */
int g_flite_draw;
static int fx16_ok(double v, int32_t *o) {
#if UT_INT_DBLOPS
    /* (from the bits: |v| < 16000, and floor(v * 2^16) - the product is exact, a power of two) */
    uint32_t hi = DBL_HI(&v), lo = DBL_LO(&v), a = hi & 0x7FFFFFFF, mh, ip, fr;
    int e, sh;
    if (a >= 0x40CF4000u) return 0;                 /* 16000 or more, inf, NaN */
    e = (int)(a >> 20) - 1023;
    if (e < -16) { *o = (int32_t)hi < 0 && (a | lo) ? -1 : 0; return 1; }
    mh = (a & 0xFFFFF) | 0x100000;
    sh = 36 - e;                                    /* 23 .. 52 */
    if (sh >= 32) { ip = mh >> (sh - 32); fr = (mh & ((1u << (sh - 32)) - 1)) | lo; }
    else { ip = (mh << (32 - sh)) | (lo >> sh); fr = lo & ((1u << sh) - 1); }
    *o = (int32_t)hi < 0 ? -(int32_t)ip - (fr != 0) : (int32_t)ip;
    return 1;
#else
    if (!(v > -16000.0 && v < 16000.0)) return 0;
    *o = (int32_t)floor(v * 65536.0);
    return 1;
#endif
}
static inline int fx_ceil_half(int64_t x) { return (int)((x - 0x8000 + 0xFFFF) >> 16); }   /* ceil(x - 1/2), x 16.16 */
static int fill_poly_int(const double *px, const double *py, int n, uint8_t ci, int a256) {
    int32_t X[8], Y[8], ylo = 0x7FFFFFFF, yhi = -0x7FFFFFFF;
    int i, r, r0, r1, row_step = flowey_row_step();
    /* each edge: its rows [s, e), x at the current row's centre and its step per row (16.16, 32-bit: stepped, not
     * multiplied - a 64-bit product per edge and row was most of a 386's fill) */
    struct { int s, e; int32_t x; uint32_t dx; } ed[8];
    if (n < 3 || n > 8 || dr_dry || gc_on) return 0;
    for (i = 0; i < n; i++) {
        if (!fx16_ok(px[i], &X[i]) || !fx16_ok(py[i], &Y[i])) return 0;
        if (Y[i] < ylo) ylo = Y[i];
        if (Y[i] > yhi) yhi = Y[i];
    }
    r0 = fx_ceil_half(ylo);          /* rows whose centre r + 1/2 lies in [ylo, yhi) */
    r1 = fx_ceil_half(yhi);
    if (r0 < 0) r0 = 0;
    if (r1 > T.h) r1 = T.h;
    if (r0 >= r1) return 1;
    for (i = 0; i < n; i++) {
        int j = (i + 1) % n;
        int32_t ya = Y[i], yb = Y[j], xa = X[i], xb = X[j];
        int64_t dx, x0;
        if (ya == yb) { ed[i].s = ed[i].e = 0; continue; }
        if (ya > yb) { int32_t t = ya; ya = yb; yb = t; t = xa; xa = xb; xb = t; }
        ed[i].s = fx_ceil_half(ya);
        ed[i].e = fx_ceil_half(yb);
        if (ed[i].s < r0) ed[i].s = r0;
        if (ed[i].e > r1) ed[i].e = r1;
        {
            /* (the quotient fits 30 bits when |xb - xa| < (yb - ya) * 2^14: the one divide instruction) */
            int32_t ddx = xb - xa, ady = yb - ya;
            if ((ddx < 0 ? -(int64_t)ddx : (int64_t)ddx) < ((int64_t)ady << 14)) dx = div64_32((int64_t)ddx << 16, ady);
            else dx = ((int64_t)ddx << 16) / ady;
        }
        x0 = xa + ((dx * (((int64_t)ed[i].s << 16) + 0x8000 - ya)) >> 16);
        if (dx < -0x40000000LL || dx > 0x40000000LL || x0 < -0x40000000LL || x0 > 0x40000000LL) return 0;
        /* Match the original edge walk at the first even row. */
        if (row_step == 2 && (ed[i].s & 1)) { ed[i].s++; x0 += dx; }
        ed[i].dx = (uint32_t)dx * row_step;
        ed[i].x = (int32_t)x0;
    }
    gfx_flush();
    if (row_step == 2) r0 += r0 & 1;
    for (r = r0; r < r1; r += row_step) {
        int32_t xl = 0x7FFFFFFF, xr = -0x7FFFFFFF;
        int a, b;
        for (i = 0; i < n; i++) {
            if (r < ed[i].s || r >= ed[i].e) continue;
            if (ed[i].x < xl) xl = ed[i].x;
            if (ed[i].x > xr) xr = ed[i].x;
            ed[i].x += ed[i].dx;
        }
        if (xl > xr) continue;
        a = fx_ceil_half(xl);
        b = fx_ceil_half(xr);
        if (a < 0) a = 0;
        if (b > T.w) b = T.w;
        if (a >= b) continue;
        if (a256 >= 256) { g_st_fill += b - a; fill_run(T.pix + r * T.w + a, ci, b - a); }
        else hspan(r, a, b, ci, a256);
        if (g_ffast_mark) ffast_mark_span(r, a, b);
    }
    return 1;
}
/* a line of single pixels as prim_line draws it (steps = the longer side, a pixel at floor of each step's point), the
 * point stepped in 16.16 and the steps outside the target skipped */
static int line_int(double X0, double Y0, double dx, double dy, int steps, uint8_t ci, int a) {
    int32_t x, y, sx, sy;
    int i, i0 = 0, i1 = steps;
    uint8_t *pix = T.pix;
    int w = T.w, h = T.h, skip_odd = flowey_row_step() == 2;
    if (!fx16_ok(X0, &x) || !fx16_ok(Y0, &y) || !(dx > -16000 && dx < 16000 && dy > -16000 && dy < 16000)) return 0;
    sx = (int32_t)floor(dx * 65536.0 / steps);
    sy = (int32_t)floor(dy * 65536.0 / steps);
    /* (the steps inside [-1, w + 1) x [-1, h + 1), found from the 16.16 values; each pixel is still tested) */
    {
        int64_t lo, hi;
        int k;
        for (k = 0; k < 2; k++) {
            int32_t p = k ? y : x, s = k ? sy : sx, m = k ? h : w;
            if (s == 0) { if ((p >> 16) < -1 || (p >> 16) > m) return 1; continue; }
            lo = ((int64_t)(-1) << 16) - p;      /* steps with -1 <= p + i*s < m + 1 */
            hi = ((int64_t)(m + 1) << 16) - p;
            if (s > 0) { int64_t a0 = lo / s - 1, a1 = hi / s + 1; if (a0 > i0) i0 = (int)(a0 > steps ? steps + 1 : a0); if (a1 < i1) i1 = (int)(a1 < -1 ? -1 : a1); }
            else { int64_t a0 = hi / s - 1, a1 = lo / s + 1; if (a0 > i0) i0 = (int)(a0 > steps ? steps + 1 : a0); if (a1 < i1) i1 = (int)(a1 < -1 ? -1 : a1); }
        }
        if (i0 < 0) i0 = 0;
        if (i1 > steps) i1 = steps;
    }
    if (i0 > i1) return 1;
    gfx_flush();
    if (a < 256) blend_setup(a);
    x += sx * i0;
    y += sy * i0;
    {
        /* (the marked spans for the held-back drawing: one per row the line passes, not one per pixel) */
        int mr = -1, m0 = 0, m1 = 0;
        for (i = i0; i <= i1; i++, x += sx, y += sy) {
            int qx = x >> 16, qy = y >> 16;
            uint8_t *d;
            if ((unsigned)qx >= (unsigned)w || (unsigned)qy >= (unsigned)h || (skip_odd && (qy & 1))) continue;
            d = pix + qy * w + qx;
            *d = a >= 256 ? ci : blend_idx(ci, *d, a);
            if (g_ffast_mark) {
                if (qy != mr) { if (mr >= 0) ffast_mark_span(mr, m0, m1); mr = qy; m0 = qx; m1 = qx + 1; }
                else { if (qx < m0) m0 = qx; if (qx + 1 > m1) m1 = qx + 1; }
            }
        }
        if (mr >= 0) ffast_mark_span(mr, m0, m1);
    }
    return 1;
}
#if UT_FIXED_PATHS
/* An edge's x at a row's centre without doubles (the beams of Sans's Gaster Blasters: ~1000 edge rows a frame, ~750
 * instructions of soft float each).  The double code's span end is ceil(fl(xx - 1/2)), xx = fl(xa + fl(t fl(xb - xa))),
 * t = fl(fl(yc - ya) / fl(yb - ya)): within u (5 |xb - xa| + 2 |xx| + 1/2) of the exact value (u = 2^-53 and a little,
 * the 387's double rounding included; t in [0, 1] for the edge's rows) - below 2^-35 for coordinates below 2^14.  Here
 * the coordinates rounded to 2^-24 (each off by 2^-25 at most), the slope K = DX 2^24 / DY truncated, x at the edge's
 * first row XA + (YC - YA) K / 2^24 (truncated) and then + K a row: off from the exact x by under 1/2 + 3/2 |k| (the
 * rounded ends, |yb - ya| >= 1) + |DY| / 2^24 (K's truncation) + 1 (the start's) units of 2^-24.  A row's end is taken
 * where x - 1/2 lies farther than that and the double code's error (pe_g units) from a whole number: there the double
 * code's ceil is the same; else, and for an edge not so (shorter than a unit, coordinates from 2^14 on, |k| from 4096
 * on), the double code itself.  An edge with xa and xb the same double: xx is xa at every row (t (xb - xa) is a zero).
 * The span's ends are min and max of the edges' ceil(fl(xx - 1/2)) - ceil and the roundings are monotonic, so the same
 * as ceil of the least and greatest xx. */
static int64_t pe_x[64], pe_k[64];
static int32_t pe_g[64], pe_c[64];
static int8_t pe_m[64];                    /* 0: the double code, 1: the 2^-24 walk, 2: xa at every row (pe_c) */
/* (a b) / 2^24 toward zero for a quotient below 2^63 (the 128-bit product from four 32 x 32 -> 64 products) */
static int64_t mul_shr24(int64_t a, int64_t b) {
    const int neg = (a < 0) != (b < 0);
    const uint64_t x = a < 0 ? (uint64_t)0 - (uint64_t)a : (uint64_t)a, y = b < 0 ? (uint64_t)0 - (uint64_t)b : (uint64_t)b;
    const uint32_t xl = (uint32_t)x, xh = (uint32_t)(x >> 32), yl = (uint32_t)y, yh = (uint32_t)(y >> 32);
    const uint64_t ll = (uint64_t)xl * yl, lh = (uint64_t)xl * yh, hl = (uint64_t)xh * yl, hh = (uint64_t)xh * yh;
    const uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;
    const uint64_t hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32), lo = (mid << 32) | (uint32_t)ll;
    const uint64_t q = (hi << 40) | (lo >> 24);
    return neg ? -(int64_t)q : (int64_t)q;
}
/* the double code's end for edge i (to vertex j) at row r */
static int pf_xd(const double *px, const double *py, int i, int j, int r) {
    const double yc = r + 0.5, ya = py[i], yb = py[j];
    const double t = (yc - ya) / (yb - ya);
    const double xx = px[i] + t * (px[j] - px[i]);
    return iceil(xx - 0.5);
}
/* floor(2 y) and whether 2 y is a whole number, from the bits (|y| < 2^28; 0 otherwise) */
static inline int y2fl(double y, int *m, int *whole) {
    const uint64_t b = dbits(y);
    const int e = (int)((b >> 52) & 0x7FF);
    uint64_t mt, ip, fr;
    int sh;
    if (e >= 1023 + 28) return 0;                    /* |y| >= 2^28, inf, NaN */
    if (e < 1023 - 2) {                              /* |2 y| < 1/2 */
        const int z = !(b << 1);
        *m = !z && (b >> 63) ? -1 : 0;
        *whole = z;
        return 1;
    }
    mt = (b & 0xFFFFFFFFFFFFFull) | (1ull << 52);    /* |2 y| = mt 2^(e - 1074) */
    sh = 1074 - e;                                   /* 24 .. 53 */
    ip = mt >> sh;
    fr = mt & ((1ull << sh) - 1);
    *m = (b >> 63) ? -(int)ip - (fr != 0) : (int)ip;
    *whole = !fr;
    return 1;
}
/* ceil(y - 1/2) exactly from y2fl's floor(2 y) and wholeness.  The double code's iceil(fl(y - 0.5)) is the same for
 * y >= 1/4 (the difference is exact there: Sterbenz below 1, 1/2 a multiple of y's unit above); below, both are 0 or less */
static inline int ceil_half(int m, int whole) { return whole ? m >> 1 : (m + 1) >> 1; }
static void pf_edge(const double *px, const double *py, int i, int j, int es, int ee) {
    const int64_t LIM = (int64_t)1 << 38;  /* 2^14 */
    int64_t XA, YA, XB, YB, DX, DY, K, aK, aDY, g;
    pe_m[i] = 0;
    if (es >= ee) return;
    if (dbits(px[i]) == dbits(px[j]) && ((dbits(px[i]) >> 52) & 0x7FF) != 0x7FF) {
        int m, wh;
        /* (x >= 1/4: ceil(x - 1/2) exactly, the double code's) */
        if (UT_FIXED_PATHS && !(dbits(px[i]) >> 63) && dbits(px[i]) >= 0x3FD0000000000000ull && y2fl(px[i], &m, &wh))
            pe_c[i] = ceil_half(m, wh);
        else pe_c[i] = iceil(px[i] - 0.5);
        SELFCHECK(pe_c[i] == iceil(px[i] - 0.5), "polygon's upright edge");
        pe_m[i] = 2;
        return;
    }
    if (!dfixn(px[i], 24, &XA) || !dfixn(py[i], 24, &YA) || !dfixn(px[j], 24, &XB) || !dfixn(py[j], 24, &YB)) return;
    if (XA <= -LIM || XA >= LIM || YA <= -LIM || YA >= LIM || XB <= -LIM || XB >= LIM || YB <= -LIM || YB >= LIM) return;
    DX = XB - XA;
    DY = YB - YA;
    aDY = DY < 0 ? -DY : DY;
    if (aDY < ((int64_t)1 << 24)) return;
    K = (DX * ((int64_t)1 << 24)) / DY;
    aK = K < 0 ? -K : K;
    if (aK >= ((int64_t)1 << 36)) return;
    g = 8 + 2 * (aK >> 24) + (aDY >> 24);
    if (g >= ((int64_t)1 << 22)) return;
    pe_x[i] = XA + mul_shr24(((int64_t)(2 * es + 1) << 23) - YA, K);
    pe_k[i] = K;
    pe_g[i] = (int32_t)g;
    pe_m[i] = 1;
}
#endif
void fill_poly_fb(const double *px, const double *py, int n, uint8_t ci, int a256) {
    double miny = 1e30, maxy = -1e30;
    int i, r, r0, r1, yi = 0;
#if UT_FIXED_PATHS
    static int ym[64], yw[64];
#endif
    if (g_flite_draw && !gc_on && !pf_cap && fill_poly_int(px, py, n, ci, a256)) return;
#if UT_FIXED_PATHS
    /* (the rows from y's bits: |y| < 2^28 - then finite, and the double comparisons are the bits' order) */
    if (n <= 64) {
        int lo = 0, hi = 0;
        for (yi = 1, i = 0; i < n && yi; i++) yi = y2fl(py[i], &ym[i], &yw[i]);
        if (yi) {
            for (i = 1; i < n; i++) {
                if (dbl_less_fin(&py[i], &py[lo])) lo = i;
                if (dbl_less_fin(&py[hi], &py[i])) hi = i;
            }
            r0 = ceil_half(ym[lo], yw[lo]);
            r1 = ceil_half(ym[hi], yw[hi]);
            SELFCHECK((r0 < 0 ? 0 : r0) == (iceil(py[lo] - 0.5) < 0 ? 0 : iceil(py[lo] - 0.5)) &&
                      (r1 <= 0 ? 0 : r1) == (iceil(py[hi] - 0.5) <= 0 ? 0 : iceil(py[hi] - 0.5)), "polygon's rows");
        }
    }
#endif
    if (!yi) {
        for (i = 0; i < n; i++) {
            if (py[i] < miny) miny = py[i];
            if (py[i] > maxy) maxy = py[i];
        }
        r0 = iceil(miny - 0.5);
        r1 = iceil(maxy - 0.5);
    }
    if (r0 < 0) r0 = 0;
    if (r1 > T.h) r1 = T.h;
    /* restricted to a rectangle (dr.c): only its rows (hspan would cut the others; each row's span is the same) */
    if (gc_on) { if (r0 < gc_y0) r0 = gc_y0; if (r1 > gc_y1) r1 = gc_y1; }
    if (r0 >= r1) return;
    /* Edge i crosses row r when (ya <= yc < yb) or (yb <= yc < ya), yc = r + 0.5: the rows form an
     * interval [es, ee).  It is found once per edge, with those same comparisons deciding its ends,
     * so each row tests integers instead of 4n double comparisons (library calls without a 387). */
    {
        static int es[64], ee[64], fr[64];
        if (n <= 64) {
            /* within the drawn rows: an edge's rows run from the first row with lo <= r + 0.5 to the first with
             * hi <= r + 0.5 (poly_first_row); that depends on the y alone, so it is found once per vertex (each
             * vertex ends two edges) */
#if UT_FIXED_PATHS
            if (yi)
                for (i = 0; i < n; i++) {
                    /* (the first row with y <= r + 1/2 is ceil(y - 1/2), within [r0, r1]) */
                    const int a = ceil_half(ym[i], yw[i]);
                    fr[i] = a < r0 ? r0 : a > r1 ? r1 : a;
                    SELFCHECK(fr[i] == poly_first_row(py[i], r0, r1), "polygon vertex's first row");
                }
            else
#endif
                for (i = 0; i < n; i++) fr[i] = poly_first_row(py[i], r0, r1);
            for (i = 0; i < n; i++) {
                int j = (i + 1) % n;
                const int lt = yi ? dbl_less_fin(&py[i], &py[j]) : py[i] < py[j], gt = yi ? dbl_less_fin(&py[j], &py[i]) : py[j] < py[i];
                if (lt) { es[i] = fr[i]; ee[i] = fr[j]; }                       /* lo = py[i], hi = py[j] */
                else if (gt) { es[i] = fr[j]; ee[i] = fr[i]; }                  /* lo = py[j], hi = py[i] */
                else es[i] = ee[i] = 0;                                       /* horizontal (or nan): never */
#if UT_FIXED_PATHS
                pf_edge(px, py, i, j, es[i], ee[i]);
#endif
            }
#if UT_FIXED_PATHS
            for (r = r0; r < r1; r++) {
                int a = 0x7FFFFFFF, b = -0x7FFFFFFF, any = 0;
                for (i = 0; i < n; i++) {
                    int v;
                    if (r < es[i] || r >= ee[i]) continue;
                    if (pe_m[i] == 1) {
                        const int64_t z = pe_x[i] - ((int64_t)1 << 23);
                        const uint32_t f = (uint32_t)z & 0xFFFFFFu, g = (uint32_t)pe_g[i];
                        pe_x[i] += pe_k[i];
                        if (f - g <= 0xFFFFFFu - 2 * g) v = (int)(z >> 24) + 1;
                        else v = pf_xd(px, py, i, i + 1 < n ? i + 1 : 0, r);
                    } else if (pe_m[i] == 2) v = pe_c[i];
                    else v = pf_xd(px, py, i, i + 1 < n ? i + 1 : 0, r);
                    SELFCHECK(v == pf_xd(px, py, i, i + 1 < n ? i + 1 : 0, r), "polygon edge's end at a row");
                    if (v < a) a = v;
                    if (v > b) b = v;
                    any = 1;
                }
                if (any) PF_SPAN(r, a, b);
            }
#else
            /* (the 387 program: the double code - DOSBox counts an x87 instruction as one) */
            for (r = r0; r < r1; r++) {
                double yc = r + 0.5, xl = 1e30, xr = -1e30;
                for (i = 0; i < n; i++) {
                    int j;
                    double ya, yb, t, xx;
                    if (r < es[i] || r >= ee[i]) continue;
                    j = (i + 1) % n;
                    ya = py[i];
                    yb = py[j];
                    t = (yc - ya) / (yb - ya);
                    xx = px[i] + t * (px[j] - px[i]);
                    if (xx < xl) xl = xx;
                    if (xx > xr) xr = xx;
                }
                if (xl <= xr) PF_SPAN(r, iceil(xl - 0.5), iceil(xr - 0.5));
            }
#endif
            return;
        }
    }
    for (r = r0; r < r1; r++) {
        double yc = r + 0.5, xl = 1e30, xr = -1e30;
        for (i = 0; i < n; i++) {
            int j = (i + 1) % n;
            double ya = py[i], yb = py[j];
            if ((ya <= yc && yb > yc) || (yb <= yc && ya > yc)) {
                double t = (yc - ya) / (yb - ya);
                double xx = px[i] + t * (px[j] - px[i]);
                if (xx < xl) xl = xx;
                if (xx > xr) xr = xx;
            }
        }
        if (xl <= xr) PF_SPAN(r, iceil(xl - 0.5), iceil(xr - 0.5));
    }
}

#if UT_FIXED_PATHS
/* v * 2^k + o (o whole) as the doubles give it, from the bits: the product by the exponent (v normal, the result too, or
 * a zero), the sum where o is 0 (a zero becomes +0) or dbl_add_int can; 0 where it cannot */
static inline int vt_exact(double v, int k, int o, double *out) {
    uint64_t b = dbits(v);
    const int e = (int)((b >> 52) & 0x7FF);
    double t;
    if (b << 1) {
        if (e == 0 || e == 0x7FF || e + k <= 0 || e + k >= 0x7FF) return 0;
        b += (uint64_t)(int64_t)k << 52;
    }
    memcpy(&t, &b, 8);
    if (!(b << 1)) {
        if (o < -SMALL_INT_MAX || o > SMALL_INT_MAX) return 0;
        *out = o ? int_dbl(o) : 0.0;
        return 1;
    }
    if (o && !dbl_add_int(&t, o)) return 0;
    *out = t;
    return 1;
}
#endif
void prim_poly(const double *x, const double *y, int n, uint32_t col, double alpha) {
    double px[64], py[64];
    int i;
#if UT_FIXED_PATHS
    int kx, nx, ky, ny, ix, iy, vok;
#endif
    if (g_null_render) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_poly(x, y, n, col, alpha); return; }
    if (g_lcell_on && T.pix == g_screen.pix && n > 0) lcell_pts(x, y, n, 1, 1);
    if (n > 64) n = 64;
    if (alpha <= 1.0 / 64) return;
#if UT_FIXED_PATHS
    /* (the view's transform by the bits: scales powers of two, offsets whole - the battles' x 0.5) */
    vok = dpow2(g_xs, &kx, &nx) && !nx && dpow2(g_ys, &ky, &ny) && !ny && dbl_get_int(&g_xo, &ix) && dbl_get_int(&g_yo, &iy);
#endif
    for (i = 0; i < n; i++) {
#if UT_FIXED_PATHS
        if (vok && vt_exact(x[i], kx, ix, &px[i]) && vt_exact(y[i], ky, iy, &py[i])) {
            SELFCHECK(dbits(px[i]) == dbits(x[i] * g_xs + g_xo) && dbits(py[i]) == dbits(y[i] * g_ys + g_yo), "polygon vertex");
            continue;
        }
#endif
        px[i] = x[i] * g_xs + g_xo;
        py[i] = y[i] * g_ys + g_yo;
    }
    fill_poly_fb(px, py, n, col_index(col), alpha256(alpha));
}

static void plot_fb(int x, int y, uint8_t ci, int a) {
    if (g_null_render || x < 0 || y < 0 || x >= T.w || y >= T.h) return;
    gfx_flush();
    if (a >= 256) T.pix[y * T.w + x] = ci;
    else { blend_setup(a); T.pix[y * T.w + x] = blend_idx(ci, T.pix[y * T.w + x], a); }
}

#if UT_FIXED_PATHS
/* prim_line's points without doubles: the double code's point i is floor(fl(X0 + fl(dx fl(i / steps)))) (y alike),
 * within u (3 |dx| + |X0|) < 2^-37 of the exact X0 + dx i / steps for |X0| < 2^14, |dx| < 2^15.  Here X0 and dx rounded
 * to 2^-32 (each off by half a unit at most) and dx i / steps stepped exactly (K = floor(DX / steps) a step, the
 * remainder R counted in acc): the value (X0' + q) + acc / steps, under 1.04 units from the exact one.  Where X0' + q is
 * 2 units or more above a whole number and 3 or more below the next, its floor is the double code's; else the double
 * code (Asriel's final form: the trails' lines, ~300 points a frame, ~70 instructions of soft float each) */
/* Two kinds of coordinate are whole numbers at every point, where the guard above sends each to the doubles: dx = 0
 * (the value is X0 at every point: fl(0 t) is a zero) and the long side of a line between whole points, |dx| = steps
 * with X0 whole (Mettaton's ratings graph: ~250 points a frame).  There the double code's sum is fl(X0 + p_i) with p_i
 * = fl(dx fl(i / steps)) = +-(i + d_i), d_i the product's tiny distance from i (0 or an ulp or two: kept by steps, made
 * by the double code itself once a steps); its floor is X0 +- i where d_i = 0, else nw_floor(+-i, +-d_i, X0) */
typedef struct { int64_t x, k, r, acc; int mode, cv, sg, i, xw; const double *d; double X0; } LnAx;
static struct { int steps; double d[257]; } lnp[8];
static unsigned lnp_n;
static const double *ln_ptab(int steps) {
    int k, i;
    for (k = 0; k < 8; k++) if (lnp[k].steps == steps) return lnp[k].d;
    k = (int)(lnp_n++ & 7);
    lnp[k].steps = steps;
    for (i = 0; i <= steps; i++) {
        const double t = (double)i / steps;
        lnp[k].d[i] = steps * t - i;                /* (exact: within an ulp or two of i) */
    }
    return lnp[k].d;
}
static int ln_ax(LnAx *a, double X0, double dx, int steps) {
    int64_t X, D;
    if (!dfixn(X0, 32, &X) || !dfixn(dx, 32, &D)) return 0;
    if (X <= -((int64_t)1 << 46) || X >= ((int64_t)1 << 46) || D <= -((int64_t)1 << 47) || D >= ((int64_t)1 << 47)) return 0;
    a->mode = 0;
    a->i = 0;
    if (!(dbits(dx) << 1)) {
        if (!dfloor_i(X0, &a->cv)) return 0;
        a->mode = 1;
        return 1;
    }
    if (steps <= 256 && dbits(dx) << 1 == dbits(int_dbl(steps)) << 1 && dbl_get_int(&X0, &a->xw) &&
        a->xw > -(1 << 20) && a->xw < (1 << 20)) {
        a->mode = 2;
        a->sg = (int)(dbits(dx) >> 63) ? -1 : 1;
        a->d = ln_ptab(steps);
        a->X0 = X0;
        return 1;
    }
    a->x = X;
    a->k = D / steps;
    a->r = D - a->k * steps;
    if (a->r < 0) { a->k--; a->r += steps; }       /* floor: 0 <= r < steps */
    a->acc = 0;
    return 1;
}
/* the floor at the current point, 0x80000000 where the double code must say; then the next point */
static inline int32_t ln_ax_next(LnAx *a, int steps) {
    if (a->mode) {
        const int i = a->i++;
        uint64_t b;
        double p1, p2;
        int f;
        if (a->mode == 1) return a->cv;
        b = dbits(a->d[i]);
        if (!(b << 1)) return a->xw + a->sg * i;
        if (a->sg < 0) b ^= 1ull << 63;
        memcpy(&p2, &b, 8);
        p1 = int_dbl(a->sg * i);
        return nw_floor(p1, p2, a->X0, &f) ? f : (int32_t)0x80000000;
    }
    {
        const uint32_t f = (uint32_t)(uint64_t)a->x;
        const int32_t v = (f >= 2u && f <= 0xFFFFFFFCu) ? (int32_t)(a->x >> 32) : (int32_t)0x80000000;
        a->x += a->k;
        a->acc += a->r;
        if (a->acc >= steps) { a->acc -= steps; a->x++; }
        return v;
    }
}
#endif
void prim_line(double x1, double y1, double x2, double y2, uint32_t col, double alpha) {
    uint8_t ci;
    int a, steps, i;
    double X0, Y0, X1, Y1, dx, dy, th;
    if (g_null_render) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_line(x1, y1, x2, y2, col, alpha); return; }
    if (g_lcell_on && T.pix == g_screen.pix) { double xx[2] = {x1, x2}, yy[2] = {y1, y2}; lcell_pts(xx, yy, 2, 1, 1); }
    ci = col_index(col);
    a = alpha256(alpha);
    X0 = x1 * g_xs + g_xo; Y0 = y1 * g_ys + g_yo; X1 = x2 * g_xs + g_xo; Y1 = y2 * g_ys + g_yo;
    dx = X1 - X0; dy = Y1 - Y0;
    steps = iceil(fabs(dx) > fabs(dy) ? fabs(dx) : fabs(dy));
    th = g_xs > 1 ? g_xs : 1;
    if (alpha <= 1.0 / 64) return;
    if (steps < 1) steps = 1;
    if (g_flite_draw && th <= 1.01 && !dr_dry && line_int(X0, Y0, dx, dy, steps, ci, a)) return;
#if UT_FIXED_PATHS
    {
        LnAx lx, ly;
        const int fx = steps <= (1 << 15) && ln_ax(&lx, X0, dx, steps) && ln_ax(&ly, Y0, dy, steps);
        const int thin = th <= 1.01;                  /* (once a line: a comparison of soft float) */
        for (i = 0; i <= steps; i++) {
            int px, py;
            if (fx) {
                const int32_t ax = ln_ax_next(&lx, steps), ay = ln_ax_next(&ly, steps);
                px = ax != (int32_t)0x80000000 ? ax : ifloor(X0 + dx * ((double)i / steps));
                py = ay != (int32_t)0x80000000 ? ay : ifloor(Y0 + dy * ((double)i / steps));
                SELFCHECK(px == ifloor(X0 + dx * ((double)i / steps)) && py == ifloor(Y0 + dy * ((double)i / steps)), "line point");
            } else {
                double t = (double)i / steps;
                px = ifloor(X0 + dx * t);
                py = ifloor(Y0 + dy * t);
            }
            if (thin) plot_fb(px, py, ci, a);
            else {
                int ox, oy, tt = (int)th;
                for (oy = 0; oy < tt; oy++)
                    for (ox = 0; ox < tt; ox++) plot_fb(px + ox, py + oy, ci, a);
            }
        }
        return;
    }
#endif
    for (i = 0; i <= steps; i++) {
        double t = (double)i / steps;
        int px = ifloor(X0 + dx * t), py = ifloor(Y0 + dy * t);
        if (th <= 1.01) plot_fb(px, py, ci, a);
        else {
            int ox, oy, tt = (int)th;
            for (oy = 0; oy < tt; oy++)
                for (ox = 0; ox < tt; ox++) plot_fb(px + ox, py + oy, ci, a);
        }
    }
}

/* ---- Scenery: Reduced (g_lite), spec 083: the star bullets' trails in Asriel's final form (obj_ultimatrail's four
 * draw_line_width calls a frame each, widths 2, 4, 6, 8: a wide line's corners were a square root and four divisions
 * of soft float).  With -lite such a line is drawn with integer arithmetic only: the same segment, its ends on the
 * nearest whole pixels, in the same colour; at each step of its longer side a run of t pixels across it, t = the width
 * at the view's scale rounded (1, 2, 3, 4 at x 0.5: the tail still tapers; across a slanted line a little thinner than
 * the original's).  Opaque lines (alpha 1) only; others, and coordinates that are not simple, as before.  The trail's
 * history and draw_set_color run as before (the star reads its xprev[12]); only these pixels change. */
static int tr_obj = -2;                          /* obj_ultimatrail's index (-1: none), -2 before the first look */
static int tr_pt(double v, int k, int o, int *out) {
#if UT_FIXED_PATHS
    double t;
    return vt_exact(v, k, o, &t) && dbl_round_int(&t, out);
#else
    const double t = v * (k < 0 ? 1.0 / (1 << -k) : (double)(1 << k)) + o;
    if (!(t > -30000 && t < 30000)) return 0;
    *out = ifloor(t + 0.5);
    return 1;
#endif
}
static int trail_line(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha) {
    int kx, nx, ky, ny, ox, oy, X0, Y0, X1, Y1, iw, t, dx, dy, sx, sy, n, e, i, lo, hi, a, b;
    uint8_t ci;
    if (!done(alpha) || !dbl_get_int(&w, &iw) || iw < 1 || iw > 64) return 0;
    if (!dpow2(g_xs, &kx, &nx) || nx || !dpow2(g_ys, &ky, &ny) || ny || kx != ky || !dbl_get_int(&g_xo, &ox) ||
        !dbl_get_int(&g_yo, &oy))
        return 0;
    if (!tr_pt(x1, kx, ox, &X0) || !tr_pt(y1, ky, oy, &Y0) || !tr_pt(x2, kx, ox, &X1) || !tr_pt(y2, ky, oy, &Y1)) return 0;
    t = kx >= 0 ? iw << kx : (iw + (1 << (-kx - 1))) >> -kx;
    if (t < 1) t = 1;
    ci = col_index(col);
    gfx_flush();
    dx = X1 - X0; dy = Y1 - Y0;
    sx = dx < 0 ? -1 : 1; sy = dy < 0 ? -1 : 1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    lo = -(t - 1) / 2; hi = lo + t;              /* (the run across: [lo, hi) about the line) */
    {
        /* (the pixels in the target and in gc's rectangle, as one box [cx0, cx1) x [cy0, cy1) taken once: the
         * same pixels as testing each, without reloading the target and the rectangle for every one - a byte
         * stored may be any of them to the compiler) */
        uint8_t *const pix = T.pix, *q;
        const int W = T.w;
        int cx0 = 0, cx1 = T.w, cy0 = 0, cy1 = T.h, i0, i1;
        if (gc_on) {
            if (gc_x0 > cx0) cx0 = gc_x0;
            if (gc_x1 < cx1) cx1 = gc_x1;
            if (gc_y0 > cy0) cy0 = gc_y0;
            if (gc_y1 < cy1) cy1 = gc_y1;
        }
        /* A line wholly in the box (the rows it steps through are Y0 to Y1, the columns X0 to X1, and the run's [lo,
         * hi) across): no test at each step, a pointer moved along it, the run's t pixels stored from there - the
         * same pixels.  (asf256: ~90 lines a frame of 1 to 4 pixels across, the steps' tests the most of their cost) */
        if ((dx >= dy ? (X0 < X1 ? X0 : X1) >= cx0 && (X0 > X1 ? X0 : X1) < cx1 &&
                        (Y0 < Y1 ? Y0 : Y1) + lo >= cy0 && (Y0 > Y1 ? Y0 : Y1) + hi <= cy1
                      : (X0 < X1 ? X0 : X1) + lo >= cx0 && (X0 > X1 ? X0 : X1) + hi <= cx1 &&
                        (Y0 < Y1 ? Y0 : Y1) >= cy0 && (Y0 > Y1 ? Y0 : Y1) < cy1)) {
            const int ws = sy < 0 ? -W : W;
            if (dx >= dy) {                      /* along x: t pixels down from q, then a step right or left */
                q = pix + (Y0 + lo) * W + X0;
                if (t == 1)
                    for (n = dx, e = dx / 2; n >= 0; n--) { *q = ci; q += sx; if ((e -= dy) < 0) { e += dx; q += ws; } }
                else if (t == 2)
                    for (n = dx, e = dx / 2; n >= 0; n--) {
                        q[0] = ci; q[W] = ci;
                        q += sx; if ((e -= dy) < 0) { e += dx; q += ws; }
                    }
                else
                    for (n = dx, e = dx / 2; n >= 0; n--) {
                        uint8_t *r = q;
                        for (i = t; i > 0; i--, r += W) *r = ci;
                        q += sx; if ((e -= dy) < 0) { e += dx; q += ws; }
                    }
            } else {                             /* along y: t pixels right from q, then a step down or up */
                q = pix + Y0 * W + X0 + lo;
                for (n = dy, e = dy / 2; n >= 0; n--) {
                    for (i = 0; i < t; i++) q[i] = ci;
                    q += ws; if ((e -= dx) < 0) { e += dy; q += sx; }
                }
            }
        } else if (dx >= dy) {                   /* along x: runs down the column */
            for (n = 0, e = dx / 2, a = X0, b = Y0; n <= dx; n++, a += sx) {
                if (a >= cx0 && a < cx1) {
                    i0 = b + lo < cy0 ? cy0 : b + lo;
                    i1 = b + hi > cy1 ? cy1 : b + hi;
                    if (i0 < i1) for (i = i0, q = pix + i0 * W + a; i < i1; i++, q += W) *q = ci;
                }
                if ((e -= dy) < 0) { e += dx; b += sy; }
            }
        } else {                                 /* along y: runs along the row */
            for (n = 0, e = dy / 2, a = X0, b = Y0; n <= dy; n++, b += sy) {
                if (b >= cy0 && b < cy1) {
                    i0 = a + lo < cx0 ? cx0 : a + lo;
                    i1 = a + hi > cx1 ? cx1 : a + hi;
                    if (i0 < i1) for (i = i0, q = pix + b * W + i0; i < i1; i++) *q++ = ci;
                }
                if ((e -= dx) < 0) { e += dy; a += sx; }
            }
        }
    }
    return 1;
}
/* (round 8) a wide line's kind (a point, a thin line, a polygon) and corners kept by its arguments' bits and the view's
 * x scale (which decides a thin one): the same doubles, computed once.  Mettaton EX's ratings box draws the same 11
 * lines for frames (its graph moves on every 6 frames): each a square root and two divisions of soft float without a
 * 387 */
#define LW_N 32
static struct LwEnt { uint64_t k[6]; int kind; double px[4], py[4]; } *lw_cache;   /* [LW_N], made at the first use */
void prim_line_width(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha) {
    double dx, dy, len, nx, ny;
    double px[4], py[4];
    if (g_null_render) return;
    if (__builtin_expect(g_ffast_capture, 0)) { ffast_capture_linew(x1, y1, x2, y2, w, col, alpha); return; }  /* (ffast.c) */
    if (dr_rec && T.pix == g_screen.pix) { dr_op_linew(x1, y1, x2, y2, w, col, alpha); return; }
    if (g_lcell_on && T.pix == g_screen.pix) { double xx[2] = {x1, x2}, yy[2] = {y1, y2}; lcell_pts(xx, yy, 2, 1, fabs(w) / 2 + 1); }
    if (__builtin_expect(g_lite != 0, 0) && g_draw_inst) {
        if (tr_obj == -2) tr_obj = find_object("obj_ultimatrail");
        if (g_draw_inst->obj == tr_obj && tr_obj >= 0 && trail_line(x1, y1, x2, y2, w, col, alpha)) return;
    }
    {
        /* (the kind and the corners kept by the arguments' bits and the view's x scale: lw_cache) */
        const uint64_t k[6] = {dbits(x1), dbits(y1), dbits(x2), dbits(y2), dbits(w), dbits(g_xs)};
        const uint64_t hh = k[0] ^ k[1] * 3 ^ k[2] * 5 ^ k[3] * 7 ^ k[4] * 11 ^ k[5] * 13;
        static struct LwEnt one;                        /* (no table: every line computed, as before) */
        struct LwEnt *e;
        if (!lw_cache) lw_cache = (struct LwEnt *)calloc(LW_N, sizeof *lw_cache);
        e = lw_cache ? &lw_cache[(unsigned)(hh ^ hh >> 29 ^ hh >> 43) & (LW_N - 1)] : &one;
        if (!lw_cache) one.kind = 0;
        if (!e->kind || memcmp(e->k, k, sizeof k)) {
            memcpy(e->k, k, sizeof k);
            dx = x2 - x1; dy = y2 - y1; len = sqrt(dx * dx + dy * dy);
            if (len < 1e-9) e->kind = 1;
            else if (w * g_xs <= 1.01) e->kind = 2;
            else {
                e->kind = 3;
                nx = -dy / len * w / 2;
                ny = dx / len * w / 2;
                e->px[0] = x1 + nx; e->py[0] = y1 + ny;
                e->px[1] = x2 + nx; e->py[1] = y2 + ny;
                e->px[2] = x2 - nx; e->py[2] = y2 - ny;
                e->px[3] = x1 - nx; e->py[3] = y1 - ny;
            }
        }
        if (e->kind == 1) { prim_rect(x1 - w / 2, y1 - w / 2, x1 + w / 2 - 1, y1 + w / 2 - 1, col, alpha, 0); return; }
        if (e->kind == 2) { prim_line(x1, y1, x2, y2, col, alpha); return; }
        memcpy(px, e->px, sizeof px);
        memcpy(py, e->py, sizeof py);
    }
    prim_poly(px, py, 4, col, alpha);
}

/* Filled ellipses: the spans fill_poly_fb makes for one, kept while everything they come from is the same - its box
 * (x1, y1, x2, y2), the transform (g_xs, g_ys, g_xo, g_yo), the precision and the target's height, compared by their
 * bits - and drawn again from there through hspan (which cuts them to dr.c's rectangle).  The snow puzzle redraws
 * hundreds of resting dots a frame where moving ones changed the cells around them; each was a polygon made anew.
 * (-noelcache: off, a test switch)  A cached span is one of the hspan calls fill_poly_fb makes, in its order: the same
 * pixels.  Ellipses of more than EL_ROWS rows are drawn as before. */
#define EL_WAYS 4          /* (four places for each box, 256 sets of four) */
#define EL_SETBITS 8
#define EL_N (EL_WAYS << EL_SETBITS)
typedef struct { uint64_t k[4]; uint32_t gen, use; int16_t nr; int16_t r[EL_ROWS], a[EL_ROWS], b[EL_ROWS]; } ElSpan;
int g_el_cache = 1;
unsigned long g_st_elhit, g_st_elmiss;
static ElSpan *el_tab;
/* Spans depend on the transform, the precision and the target's height besides the box: each such set gets its own
 * generation number, never given twice (the table is cleared when the numbers run out), and an entry counts only
 * under its own.  The last EL_NT sets keep their numbers, so a frame that switches between the room's transform
 * and another (a GUI layer, a surface) keeps its entries. */
#define EL_NT 4
static struct { uint64_t t[4]; int n, h; uint32_t gen, used; } el_tr[EL_NT];
static uint32_t el_gen, el_gen_next = 1, el_use;
static int el_cur = -1;
unsigned long g_st_elnewgen;
static ElSpan *el_slot(double x1, double y1, double x2, double y2, int n, uint64_t *k) {
    uint64_t t[4];
    uint32_t h = 0;
    int w;
    memcpy(&t[0], &g_xs, 8); memcpy(&t[1], &g_ys, 8); memcpy(&t[2], &g_xo, 8); memcpy(&t[3], &g_yo, 8);
    if (el_cur < 0 || memcmp(t, el_tr[el_cur].t, sizeof t) || n != el_tr[el_cur].n || T.h != el_tr[el_cur].h) {
        int i, f = -1, lru = 0;
        for (i = 0; i < EL_NT; i++) {
            if (el_tr[i].gen && !memcmp(t, el_tr[i].t, sizeof t) && n == el_tr[i].n && T.h == el_tr[i].h) { f = i; break; }
            if (el_tr[i].used < el_tr[lru].used) lru = i;
        }
        if (f < 0) {
            if (el_gen_next == 0xFFFFFFFFu) {
                /* (numbers run out: every entry and set forgotten) */
                if (el_tab) memset(el_tab, 0, EL_N * sizeof(ElSpan));
                memset(el_tr, 0, sizeof el_tr);
                el_gen_next = 1; lru = 0;
            }
            f = lru;
            memcpy(el_tr[f].t, t, sizeof t); el_tr[f].n = n; el_tr[f].h = T.h;
            el_tr[f].gen = el_gen_next++;
            g_st_elnewgen++;
        }
        el_tr[f].used = ++el_use;
        el_cur = f;
        el_gen = el_tr[f].gen;
    }
    memcpy(&k[0], &x1, 8); memcpy(&k[1], &y1, 8); memcpy(&k[2], &x2, 8); memcpy(&k[3], &y2, 8);
    if (!el_tab) {
        el_tab = (ElSpan *)calloc(EL_N, sizeof(ElSpan));
        if (!el_tab) return NULL;
    }
    /* The set from all 256 bits of the box, in 32-bit steps, its top bits.  (The old index, bits 40-47 of a sum of
     * products, saw only the low 48 bits of each double: dots 4 pixels apart, which differ above those, shared one
     * place, and in a snow field 136 of 300 dots fell on the same one.) */
    for (w = 0; w < 4; w++) { h ^= (uint32_t)k[w] ^ (uint32_t)(k[w] >> 32); h *= 0x9E3779B1u; }
    {
        /* the box's set: the entry made for it under this generation, else the one used longest ago (or unused) */
        ElSpan *set = &el_tab[(h >> (32 - EL_SETBITS)) * EL_WAYS], *v = set;
        for (w = 0; w < EL_WAYS; w++) {
            ElSpan *e = &set[w];
            if (e->gen == el_gen && !memcmp(e->k, k, 4 * sizeof *k)) { v = e; break; }
            if (e->gen != el_gen) { if (v->gen == el_gen || e->use < v->use) v = e; }
            else if (v->gen == el_gen && e->use < v->use) v = e;
        }
        v->use = ++el_use;
        return v;
    }
}
static void el_draw(const ElSpan *e, uint32_t col, double alpha) {
    uint8_t ci = col_index(col);
    int a256 = alpha256(alpha), i;
    for (i = 0; i < e->nr; i++) hspan(e->r[i], e->a[i], e->b[i], ci, a256);
}

/* The simplified snow (-snowlite, the "reduced" snow of the set-up): a dot (outline ELL_DOT) is one fixed round dot
 * about the pixel corner nearest its centre.  Its spans are made once per size and scale, about a corner, and moved
 * there - instead of a 24-sided polygon at the dot's exact place each time a dot moves.  (About a corner, a dot of
 * radius 2.8 covers 24 pixels, as many as the exact ones do on average, so a field of dots 4 pixels apart stays solid;
 * about a pixel's middle it would cover 21 and leave holes.) */
int g_snow_simple;
/* the stamp of a dot of half sides rx, ry at the current scale and precision; NULL if it is too large for one */
typedef struct { int nr, rmin, rmax, amin, bmax; int16_t r[EL_ROWS], a[EL_ROWS], b[EL_ROWS]; } DotStamp;
static const DotStamp *dot_stamp(double rx, double ry) {
    static DotStamp d;
    static double d_rx = -1, d_ry, d_xs, d_ys;
    static int d_n = -1;
    int n = g_circle_prec < 4 ? 4 : g_circle_prec > 64 ? 64 : g_circle_prec, i;
    if (!(ry * fabs(g_ys) < EL_ROWS / 2 - 1) || !(rx * fabs(g_xs) < 1000) || T.h < 40) return NULL;
    /* (the box's half sides differ in their last bits from dot to dot - (x + r) - (x - r) - so they are compared to
     * a thousandth: one stamp for every dot of a size) */
    if (fabs(rx - d_rx) > 1e-3 || fabs(ry - d_ry) > 1e-3 || g_xs != d_xs || g_ys != d_ys || n != d_n) {
        /* (about 20, 20: rows above 0 would be cut off) */
        double tx[64], ty[64];
        int sg = gc_on;
        for (i = 0; i < n; i++) {
            double a = 2 * M_PI * i / n;
            tx[i] = 20 + rx * cos(a) * g_xs;
            ty[i] = 20 + ry * sin(a) * g_ys;
        }
        pf_cap = 1; pf_cap_n = 0; pf_cap_bad = 0; gc_on = 0;
        fill_poly_fb(tx, ty, n, 0, 0);
        pf_cap = 0; gc_on = sg;
        if (pf_cap_bad || !pf_cap_n) { d_n = -1; return NULL; }
        d.rmin = d.amin = 1 << 20; d.rmax = d.bmax = -(1 << 20);
        for (i = 0; i < pf_cap_n; i++) {
            d.r[i] = (int16_t)(pf_cap_r[i] - 20); d.a[i] = (int16_t)(pf_cap_a[i] - 20); d.b[i] = (int16_t)(pf_cap_b[i] - 20);
            if (d.r[i] < d.rmin) d.rmin = d.r[i];
            if (d.r[i] > d.rmax) d.rmax = d.r[i];
            if (d.a[i] < d.amin) d.amin = d.a[i];
            if (d.b[i] > d.bmax) d.bmax = d.b[i];
        }
        d.nr = pf_cap_n; d_rx = rx; d_ry = ry; d_xs = g_xs; d_ys = g_ys; d_n = n;
    }
    return &d;
}
static int el_dot(double x1, double y1, double x2, double y2, uint32_t col, double alpha) {
    const DotStamp *d = dot_stamp(fabs(x2 - x1) / 2, fabs(y2 - y1) / 2);
    double cx, cy;
    int i, px, py, a256;
    uint8_t ci;
    if (!d) return 0;
    if (alpha <= 1.0 / 64) return 1;
    cx = (x1 + x2) / 2 * g_xs + g_xo; cy = (y1 + y2) / 2 * g_ys + g_yo;
    if (!(cx > -1e6 && cx < 1e6 && cy > -1e6 && cy < 1e6)) return 1;
    px = ifloor(cx + 0.5); py = ifloor(cy + 0.5);
    ci = col_index(col); a256 = alpha256(alpha);
    for (i = 0; i < d->nr; i++) hspan(py + d->r[i], px + d->a[i], px + d->b[i], ci, a256);
    return 1;
}

/* a dot's place on the target: the pixel corner nearest it (0: none) */
static int dpi_ok, dpi_xo, dpi_yo;
static int dot_place(const double *p, int *px, int *py) {
    double X, Y;
    if (dpi_ok && dround_pos_i(p[0], px) && dround_pos_i(p[1], py)) { *px += dpi_xo; *py += dpi_yo; return 1; }
    X = p[0] * g_xs + g_xo; Y = p[1] * g_ys + g_yo;
    if (!(X > -1e6 && X < 1e6 && Y > -1e6 && Y < 1e6)) return 0;
    *px = ifloor(X + 0.5); *py = ifloor(Y + 0.5);
    return 1;
}
/* n simplified dots of radius r at xy[2i], xy[2i + 1] (a snow field's, natives.c): one op.  Drawn here with the
 * set-up done once - the stamp, the colour, the clip - and a dot wholly outside the clip (a replay within a few
 * changed cells draws a field's every dot) skipped before its rows. */
void prim_dots(const double *xy, int n, double r, uint32_t col, double alpha) {
    const DotStamp *d;
    int i, k, a256, cx0, cx1, cy0, cy1;
    uint8_t ci;
    if (g_null_render || n <= 0) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_dots(xy, n, r, col, alpha); return; }
    if (g_lcell_on && T.pix == g_screen.pix) lcell_pts(xy, xy + 1, n, 2, fabs(r) + 1);
    d = dot_stamp(r, r);
    if (!d) {
        for (i = 0; i < n; i++) prim_ellipse(xy[2 * i] - r, xy[2 * i + 1] - r, xy[2 * i] + r, xy[2 * i + 1] + r, col, alpha, 0);
        return;
    }
    if (alpha <= 1.0 / 64 || dr_dry) return;
    ci = col_index(col); a256 = alpha256(alpha);
    cx0 = 0; cx1 = T.w; cy0 = 0; cy1 = T.h;
    if (gc_on) { if (gc_x0 > cx0) cx0 = gc_x0; if (gc_x1 < cx1) cx1 = gc_x1; if (gc_y0 > cy0) cy0 = gc_y0; if (gc_y1 < cy1) cy1 = gc_y1; }
    if (cx0 >= cx1 || cy0 >= cy1) return;
    gfx_flush();
    /* (scale 1 at a whole view offset - the 320x240 rooms: the places from the bits, no floating point) */
    {
        int ixo, iyo;
        dpi_ok = g_xs == 1.0 && g_ys == 1.0 && dint(g_xo, &ixo) && dint(g_yo, &iyo);
        if (dpi_ok) { dpi_xo = ixo; dpi_yo = iyo; }
    }
    if (g_snow_simple == 2 && a256 >= 256 && n <= 64) {
        /* Plain (snow=plain): no dots - each dot a square block of its spacing (4 pixels at scale 1) about the corner
         * nearest it, the blocks of a row of dots joined into one run: an untouched field is a few white strips,
         * and pushed snow leaves holes and loose blocks */
        int bx[64], by[64], m = 0, k2, hs = (int)(r * 0.72 * (g_xs > g_ys ? g_xs : g_ys) + 0.5);
        if (hs < 1) hs = 1;
        for (i = 0; i < n; i++) {
            int px, py, j;
            if (!dot_place(xy + 2 * i, &px, &py)) continue;
            if (py + hs <= cy0 || py - hs >= cy1 || px + hs <= cx0 || px - hs >= cx1) continue;
            /* (sorted by row, then column: insertion) */
            for (j = m; j > 0 && (by[j - 1] > py || (by[j - 1] == py && bx[j - 1] > px)); j--) { bx[j] = bx[j - 1]; by[j] = by[j - 1]; }
            bx[j] = px; by[j] = py; m++;
        }
        for (i = 0; i < m; i = k2) {
            int x0 = bx[i] - hs, x1 = bx[i] + hs, y, ya, yb;
            k2 = i + 1;
            while (k2 < m && by[k2] == by[i] && bx[k2] - hs <= x1) { if (bx[k2] + hs > x1) x1 = bx[k2] + hs; k2++; }
            ya = by[i] - hs; yb = by[i] + hs;
            if (ya < cy0) ya = cy0;
            if (yb > cy1) yb = cy1;
            if (x0 < cx0) x0 = cx0;
            if (x1 > cx1) x1 = cx1;
            if (x0 >= x1) continue;
            for (y = ya; y < yb; y++) { fill_run(T.pix + y * T.w + x0, ci, x1 - x0); g_st_fill += x1 - x0; }
        }
        return;
    }
    for (i = 0; i < n; i++) {
        int px, py;
        if (!dot_place(xy + 2 * i, &px, &py)) continue;
        if (py + d->rmax < cy0 || py + d->rmin >= cy1 || px + d->bmax <= cx0 || px + d->amin >= cx1) continue;
        if (a256 < 256) {
            for (k = 0; k < d->nr; k++) hspan(py + d->r[k], px + d->a[k], px + d->b[k], ci, a256);
            continue;
        }
        for (k = 0; k < d->nr; k++) {
            int y = py + d->r[k], x0 = px + d->a[k], x1 = px + d->b[k];
            if (y < cy0 || y >= cy1) continue;
            if (x0 < cx0) x0 = cx0;
            if (x1 > cx1) x1 = cx1;
            if (x0 < x1) { fill_run(T.pix + y * T.w + x0, ci, x1 - x0); g_st_fill += x1 - x0; }
        }
    }
}

void prim_ellipse(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline) {
    double cx, cy, rx, ry;
    if (g_null_render) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_ellipse(x1, y1, x2, y2, col, alpha, outline); return; }
    if (g_lcell_on && T.pix == g_screen.pix) { double xx[4] = {x1, x2, x2, x1}, yy[4] = {y1, y1, y2, y2}; lcell_pts(xx, yy, 4, 1, 1); }
    if (outline == ELL_DOT) { if (el_dot(x1, y1, x2, y2, col, alpha)) return; outline = 0; }
    {
        /* An ellipse whose box lies wholly outside the target draws nothing: its vertices stay
         * inside the box (within rounding) and lines are at most g_xs thick.  Decided from integer
         * parts with a 4 pixel margin, before any double arithmetic (a snow puzzle room draws 400
         * circles a frame, most of them off screen). */
        int ix1, iy1, ix2, iy2, igx, igy, kx, ky, nx, ny;
        if (dpow2(g_xs, &kx, &nx) && dpow2(g_ys, &ky, &ny) && !nx && !ny && dfloor_i(x1, &ix1) && dfloor_i(x2, &ix2) &&
            dfloor_i(y1, &iy1) && dfloor_i(y2, &iy2) && dfloor_i(g_xo, &igx) && dfloor_i(g_yo, &igy)) {
            int64_t lx = ix1 < ix2 ? ix1 : ix2, hx = (ix1 < ix2 ? ix2 : ix1) + 1;
            int64_t ly = iy1 < iy2 ? iy1 : iy2, hy = (iy1 < iy2 ? iy2 : iy1) + 1;
            int64_t mx = 4 + (kx > 0 ? (1 << kx) : 1), my = 4 + (ky > 0 ? (1 << ky) : 1);
            /* screen = room * 2^k + offset, rounded down: within a pixel of the exact values */
            lx = (kx >= 0 ? (int64_t)((uint64_t)lx << kx) : lx >> -kx) + igx;     /* (unsigned shifts: see above) */
            hx = (kx >= 0 ? (int64_t)((uint64_t)hx << kx) : (hx >> -kx) + 1) + igx + 1;
            ly = (ky >= 0 ? (int64_t)((uint64_t)ly << ky) : ly >> -ky) + igy;
            hy = (ky >= 0 ? (int64_t)((uint64_t)hy << ky) : (hy >> -ky) + 1) + igy + 1;
            if (hx < -mx || lx > T.w + mx || hy < -my || ly > T.h + my) return;
        }
    }
    cx = (x1 + x2) / 2; cy = (y1 + y2) / 2; rx = fabs(x2 - x1) / 2; ry = fabs(y2 - y1) / 2;
    int n = g_circle_prec < 4 ? 4 : g_circle_prec > 64 ? 64 : g_circle_prec, i;
    double px[64], py[64];
    ElSpan *es = NULL;
    uint64_t ek[4];
    if (!outline && g_el_cache && ry * fabs(g_ys) < EL_ROWS / 2 - 1) {
        /* (prim_poly would return at once: nothing drawn either way) */
        if (alpha <= 1.0 / 64) return;
        es = el_slot(x1, y1, x2, y2, n, ek);
        if (es && es->gen == el_gen && !memcmp(es->k, ek, sizeof ek)) { g_st_elhit++; el_draw(es, col, alpha); return; }
    }
    /* cos and sin of the n angles, made once per precision with the same expressions as before */
    static double ec[64], esn[64];
    static int en = -1;
    if (n != en) {
        for (i = 0; i < n; i++) {
            double a = 2 * M_PI * i / n;
            ec[i] = cos(a);
            esn[i] = sin(a);
        }
        en = n;
    }
    for (i = 0; i < n; i++) {
        px[i] = cx + rx * ec[i];
        py[i] = cy + ry * esn[i];
    }
    if (es) {
        /* prim_poly's transform, then fill_poly_fb's spans recorded (whole: no rectangle) and kept, then drawn */
        double tx[64], ty[64];
        int sg = gc_on;
        for (i = 0; i < n; i++) {
            tx[i] = px[i] * g_xs + g_xo;
            ty[i] = py[i] * g_ys + g_yo;
        }
        g_st_elmiss++;
        pf_cap = 1; pf_cap_n = 0; pf_cap_bad = 0; gc_on = 0;
        fill_poly_fb(tx, ty, n, 0, 0);
        pf_cap = 0; gc_on = sg;
        if (!pf_cap_bad) {
            memcpy(es->k, ek, sizeof ek);
            es->gen = el_gen;
            es->nr = (int16_t)pf_cap_n;
            memcpy(es->r, pf_cap_r, sizeof pf_cap_r); memcpy(es->a, pf_cap_a, sizeof pf_cap_a); memcpy(es->b, pf_cap_b, sizeof pf_cap_b);
            el_draw(es, col, alpha);
        } else {
            es->gen = 0;
            fill_poly_fb(tx, ty, n, col_index(col), alpha256(alpha));
        }
        return;
    }
    if (!outline) prim_poly(px, py, n, col, alpha);
    else for (i = 0; i < n; i++) prim_line(px[i], py[i], px[(i + 1) % n], py[(i + 1) % n], col, alpha);
}

void prim_circle(double x, double y, double r, uint32_t col, double alpha, int outline) {
    prim_ellipse(x - r, y - r, x + r, y + r, col, alpha, outline);
}

void prim_point(double x, double y, uint32_t col, double alpha) {
    double X, Y;
    if (g_null_render) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_point(x, y, col, alpha); return; }
    if (g_lcell_on && T.pix == g_screen.pix) lcell_pts(&x, &y, 1, 1, 1);
    X = x * g_xs + g_xo; Y = y * g_ys + g_yo;
    fill_fb_rect(X, Y, X + (g_xs > 1 ? g_xs : 1), Y + (g_ys > 1 ? g_ys : 1), col_index(col), alpha256(alpha));
}

/* gradient rectangle (bilinear) */
void prim_rect_color(double x1, double y1, double x2, double y2, uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4,
                     double alpha, int outline) {
    double X0, Y0, X1, Y1;
    if (g_null_render) return;
    int c0, cc1, r0, r1, r, c, a = alpha256(alpha);
    if (c1 == c2 && c2 == c3 && c3 == c4) { prim_rect(x1, y1, x2, y2, c1, alpha, outline); return; }
    if (outline) { prim_rect(x1, y1, x2, y2, c1, alpha, 1); return; }
    if (dr_rec && T.pix == g_screen.pix) { dr_op_rectc(x1, y1, x2, y2, c1, c2, c3, c4, alpha, outline); return; }
    if (g_lcell_on && T.pix == g_screen.pix) { double xx[4] = {x1, x2, x2, x1}, yy[4] = {y1, y1, y2, y2}; lcell_pts(xx, yy, 4, 1, 1); }
    if (x1 > x2) { double t = x1; x1 = x2; x2 = t; }
    if (y1 > y2) { double t = y1; y1 = y2; y2 = t; }
    X0 = x1 * g_xs + g_xo; Y0 = y1 * g_ys + g_yo;
    X1 = (x2 + 1) * g_xs + g_xo; Y1 = (y2 + 1) * g_ys + g_yo;
    c0 = iceil(X0 - 0.5); cc1 = iceil(X1 - 0.5);
    r0 = iceil(Y0 - 0.5); r1 = iceil(Y1 - 0.5);
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (cc1 > T.w) cc1 = T.w;
    if (r1 > T.h) r1 = T.h;
    for (r = r0; r < r1; r++) {
        double fy = (Y1 - Y0) > 0 ? (r + 0.5 - Y0) / (Y1 - Y0) : 0;
        for (c = c0; c < cc1; c++) {
            double fx = (X1 - X0) > 0 ? (c + 0.5 - X0) / (X1 - X0) : 0;
            double w1 = (1 - fx) * (1 - fy), w2 = fx * (1 - fy), w3 = fx * fy, w4 = (1 - fx) * fy;
            int rr = (int)((c1 & 255) * w1 + (c2 & 255) * w2 + (c3 & 255) * w3 + (c4 & 255) * w4);
            int gg = (int)(((c1 >> 8) & 255) * w1 + ((c2 >> 8) & 255) * w2 + ((c3 >> 8) & 255) * w3 + ((c4 >> 8) & 255) * w4);
            int bb = (int)(((c1 >> 16) & 255) * w1 + ((c2 >> 16) & 255) * w2 + ((c3 >> 16) & 255) * w3 + ((c4 >> 16) & 255) * w4);
            plot_fb(c, r, rgb_index(rr, gg, bb), a);
        }
    }
}

void prim_triangle_color(double x1, double y1, double x2, double y2, double x3, double y3,
                         uint32_t c1, uint32_t c2, uint32_t c3, double alpha, int outline) {
    double px[3], py[3];
    if (g_null_render) return;
    if (dr_rec && T.pix == g_screen.pix) { dr_op_tri(x1, y1, x2, y2, x3, y3, c1, c2, c3, alpha, outline); return; }
    if (g_lcell_on && T.pix == g_screen.pix) { double xx[3] = {x1, x2, x3}, yy[3] = {y1, y2, y3}; lcell_pts(xx, yy, 3, 1, 1); }
    if (outline || (c1 == c2 && c2 == c3)) {
        if (outline) {
            prim_line(x1, y1, x2, y2, c1, alpha);
            prim_line(x2, y2, x3, y3, c2, alpha);
            prim_line(x3, y3, x1, y1, c3, alpha);
        } else {
            px[0] = x1; py[0] = y1; px[1] = x2; py[1] = y2; px[2] = x3; py[2] = y3;
            prim_poly(px, py, 3, c1, alpha);
        }
        return;
    }
    {
        /* per-pixel barycentric gradient */
        double X[3], Y[3], minx, maxx, miny, maxy, den;
        int r, c, a = alpha256(alpha);
        X[0] = x1 * g_xs + g_xo; Y[0] = y1 * g_ys + g_yo;
        X[1] = x2 * g_xs + g_xo; Y[1] = y2 * g_ys + g_yo;
        X[2] = x3 * g_xs + g_xo; Y[2] = y3 * g_ys + g_yo;
        den = (Y[1] - Y[2]) * (X[0] - X[2]) + (X[2] - X[1]) * (Y[0] - Y[2]);
        if (fabs(den) < 1e-9) return;
        minx = DMIN(X[0], DMIN(X[1], X[2])); maxx = DMAX(X[0], DMAX(X[1], X[2]));
        miny = DMIN(Y[0], DMIN(Y[1], Y[2])); maxy = DMAX(Y[0], DMAX(Y[1], Y[2]));
        if (minx < 0) minx = 0;
        if (miny < 0) miny = 0;
        if (maxx > T.w) maxx = T.w;
        if (maxy > T.h) maxy = T.h;
        for (r = (int)miny; r < iceil(maxy); r++)
            for (c = (int)minx; c < iceil(maxx); c++) {
                double qx = c + 0.5, qy = r + 0.5;
                double l1 = ((Y[1] - Y[2]) * (qx - X[2]) + (X[2] - X[1]) * (qy - Y[2])) / den;
                double l2 = ((Y[2] - Y[0]) * (qx - X[2]) + (X[0] - X[2]) * (qy - Y[2])) / den;
                double l3 = 1 - l1 - l2;
                if (l1 < 0 || l2 < 0 || l3 < 0) continue;
                plot_fb(c, r, rgb_index((int)((c1 & 255) * l1 + (c2 & 255) * l2 + (c3 & 255) * l3),
                                        (int)(((c1 >> 8) & 255) * l1 + ((c2 >> 8) & 255) * l2 + ((c3 >> 8) & 255) * l3),
                                        (int)(((c1 >> 16) & 255) * l1 + ((c2 >> 16) & 255) * l2 + ((c3 >> 16) & 255) * l3)), a);
            }
    }
}

static void gfx_clear_body(uint32_t col, double alpha);
void gfx_clear(uint32_t col, double alpha) {
    if (dr_rec && T.pix == g_screen.pix) { if (!g_null_render) dr_op_clear(col, alpha); return; }
    if (g_lcell_on && T.pix == g_screen.pix) lcell_full();
    PROF_PUSH(P_CLEAR);
    gfx_clear_body(col, alpha);
    PROF_POP();
}
static void gfx_clear_body(uint32_t col, double alpha) {
    uint8_t ci = col_index(col);
    if (g_null_render) return;
    pend_drop();
    if (alpha <= 0.01 && T.pix != g_screen.pix) ci = 0;
    if (gc_on) {
        int r;
        for (r = gc_y0; r < gc_y1; r++) memset(T.pix + r * T.w + gc_x0, ci, (size_t)(gc_x1 - gc_x0));
        return;
    }
    memset(T.pix, ci, (size_t)T.w * T.h);
}

/* ------------------------------------------------------------- text */
Glyph *font_glyph(Font *f, int ch) {
    int lo, hi;
    if (ch < 256) return f->ascii[ch];
    lo = 0;
    hi = f->nglyphs - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].ch == ch) return &f->glyphs[mid];
        if (f->glyphs[mid].ch < ch) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

/* decode one UTF-8 character */
int utf8_next(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    int c = *s;
    if (c < 0x80) { *p += 1; return c; }
    if ((c & 0xE0) == 0xC0 && s[1]) { *p += 2; return ((c & 0x1F) << 6) | (s[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && s[1] && s[2]) { *p += 3; return ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        *p += 4;
        return ((c & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
    }
    *p += 1;
    return c;
}

Font *cur_font(void) {
    Font *f = g_draw_font >= 0 && g_draw_font < G.nfont ? &G.font[g_draw_font] : G.nfont ? &G.font[0] : NULL;
    if (f && !f->glyphs) font_glyphs_load(f);      /* (a Japanese font's first use) */
    return f;
}

/* ---- glyph images.  A font page is one 256x1024 image (256 KB) that is mostly empty; text is
 * drawn from small images of the glyphs instead, cut out of the page the first time the font is
 * used, after which the page is let go.  A glyph image covers exactly the glyph's rectangle (as
 * clipped by the page), and is passed with that rectangle's position as its image origin, so the
 * blit samples the same pixels it sampled in the page. */
typedef struct { uint8_t *pix; uint32_t *srow; uint16_t *runs; int w, h; } GlyphImg;
static GlyphImg **glyph_imgs;      /* [font] -> [glyph], NULL until the font is first drawn */
static uint8_t *glyph_full;        /* [font]: every glyph cut out, not only the ASCII ones */
unsigned long g_st_glyphbytes;
static void gfx_unload(int gid) {
    Gfx *g = &G.gfx[gid];
    if (!g->pix || (g->flags & 1)) return;
    ld_del(gid);
    half_free(gid);
    gfx_mem -= (size_t)g->w * g->h + span_bytes(g);
    free(g->pix);
    free(g->srow);
    free(g->runs);
    g->pix = NULL;
    g->srow = NULL;
    g->runs = NULL;
}
/* cut glyphs out of the font's page: the printable ASCII ones when the font is first drawn
 * (English text needs nothing else: about 95 KB with run indexes for the four fonts in use,
 * instead of 360 KB of pages), all the others the first time one of them is missing.  Every
 * glyph gets its run index like the page had: the blit picks its path by whether runs exist,
 * and the run-less paths treat translucent text differently (blend instead of dither). */
static GlyphImg *font_glyph_imgs(int fi, Font *f, int all) {
    Gfx *g;
    GlyphImg *a;
    const uint8_t *page;
    int k, was_loaded;
    if (!glyph_imgs) {
        glyph_imgs = (GlyphImg **)xcalloc((size_t)G.nfont, sizeof(GlyphImg *));
        glyph_full = (uint8_t *)xcalloc((size_t)G.nfont, 1);
    }
    if (glyph_imgs[fi] && (!all || glyph_full[fi])) return glyph_imgs[fi];
    if (f->gfx < 0 || f->gfx >= G.ngfx || f->nglyphs <= 0) return NULL;
    g = &G.gfx[f->gfx];
    was_loaded = g->pix != NULL;
    page = gfx_pixels(f->gfx);
    if (!page) return NULL;
    a = glyph_imgs[fi];
    if (!a) a = (GlyphImg *)xcalloc((size_t)f->nglyphs, sizeof(GlyphImg));
    for (k = 0; k < f->nglyphs; k++) {
        const Glyph *q = &f->glyphs[k];
        int w = q->w, h = q->h, y;
        Gfx tmp;
        if (a[k].pix) continue;
        if (!all && (q->ch < 32 || q->ch > 126)) continue;
        if (q->x < 0 || q->y < 0 || q->x >= g->w || q->y >= g->h) continue;   /* drawn from the page */
        if (q->x + w > g->w) w = g->w - q->x;
        if (q->y + h > g->h) h = g->h - q->y;
        if (w <= 0 || h <= 0) continue;
        a[k].pix = (uint8_t *)xmalloc((size_t)w * h);
        for (y = 0; y < h; y++) memcpy(a[k].pix + (size_t)y * w, page + (size_t)(q->y + y) * g->w + q->x, (size_t)w);
        a[k].w = w;
        a[k].h = h;
        memset(&tmp, 0, sizeof tmp);
        tmp.pix = a[k].pix;
        tmp.w = (uint16_t)w;
        tmp.h = (uint16_t)h;
        g_st_glyphbytes += (size_t)w * h + build_spans(&tmp);
        a[k].srow = tmp.srow;
        a[k].runs = tmp.runs;
    }
    glyph_imgs[fi] = a;
    if (all) glyph_full[fi] = 1;
    if (!was_loaded) gfx_unload(f->gfx);
    return a;
}

/* Text drawn at exactly half size (640-space text on a 320x240 screen): sampling keeps every
 * other pixel and the 1-pixel strokes of the smaller fonts vanish ("What's" read "Whal's").  Such
 * glyphs are drawn from a half-size copy instead, in which a pixel is ink when at least two of the
 * four it stands for are; the alignment of the 2x2 cells is picked per glyph to keep the most ink
 * (fonts drawn at twice their size come out exactly).  A visual change against the regular port:
 * -thintext keeps the sampled glyphs. */
/* span: first, end column per row; wmask: per row, (w + 3) / 4 words with 0xFF bytes on ink */
typedef struct { uint8_t *pix, *span; uint32_t *wmask; int w, h, px, py, nw, ix0, iy0, ix1, iy1; } GlyphHalf;
static GlyphHalf **glyph_halves;   /* [font] -> [glyph], made when first drawn at half size */
int g_thin_text;
unsigned long g_st_halfglyphs;
static int ink_at(const GlyphImg *gi, int x, int y) {
    return x >= 0 && y >= 0 && x < gi->w && y < gi->h && gi->pix[y * gi->w + x];
}
static int ink4(const GlyphImg *gi, int x, int y) {
    return ink_at(gi, x, y) + ink_at(gi, x + 1, y) + ink_at(gi, x, y + 1) + ink_at(gi, x + 1, y + 1);
}
/* parts minus holes (8-connected ink, 4-connected background) of a w x h image (ink = nonzero),
 * from its 2x2 windows (Gray's bit quads): (n1 - n3 - 2 nd) / 4.  The dot of an i and the hole
 * of an o, which a half-size copy should keep, both show in it. */
static int euler8(const uint8_t *m, int w, int h) {
    int x, y, n1 = 0, n3 = 0, nd = 0;
    for (y = -1; y < h; y++) {
        const uint8_t *r0 = y >= 0 ? m + y * w : NULL, *r1 = y + 1 < h ? m + (y + 1) * w : NULL;
        for (x = -1; x < w; x++) {
            int a = r0 && x >= 0 && r0[x] != 0, b = r0 && x + 1 < w && r0[x + 1] != 0;
            int c = r1 && x >= 0 && r1[x] != 0, d = r1 && x + 1 < w && r1[x + 1] != 0;
            int n = a + b + c + d;
            if (n == 1) n1++;
            else if (n == 3) n3++;
            else if (n == 2 && a == d) nd++;    /* the two on a diagonal */
        }
    }
    return (n1 - n3 - 2 * nd) / 4;
}
static const GlyphHalf *glyph_half(int fi, const Font *f, int k, const GlyphImg *gi) {
    GlyphHalf *gh;
    int hw = (gi->w + 2) / 2, hh = (gi->h + 2) / 2, px, py, X, Y, e0, best = 0, bmatch = -1;
    uint8_t cand[64 * 64], *cp = cand;
    if (!glyph_halves) glyph_halves = (GlyphHalf **)xcalloc((size_t)G.nfont, sizeof(GlyphHalf *));
    if (!glyph_halves[fi]) glyph_halves[fi] = (GlyphHalf *)xcalloc((size_t)f->nglyphs, sizeof(GlyphHalf));
    gh = &glyph_halves[fi][k];
    if (gh->pix) return gh;
    if ((size_t)hw * hh > sizeof cand) cp = (uint8_t *)xmalloc((size_t)hw * hh);
    e0 = euler8(gi->pix, gi->w, gi->h);
    gh->pix = (uint8_t *)xmalloc((size_t)hw * hh);
    gh->span = (uint8_t *)xmalloc((size_t)hh * 2);
    /* cell (X, Y) holds source pixels 2X - px .. 2X - px + 1 (rows alike); of the four alignments
     * the one keeping the glyph's parts and holes, then the most ink for the fewest added pixels */
    for (py = 1; py >= 0; py--)
        for (px = 1; px >= 0; px--) {
            int score = 0, match;
            for (Y = 0; Y < hh; Y++)
                for (X = 0; X < hw; X++) {
                    int n = ink4(gi, 2 * X - px, 2 * Y - py);
                    cp[Y * hw + X] = n >= 2;
                    if (n >= 2) score += 2 * n - 4;
                }
            match = euler8(cp, hw, hh) == e0;
            if (match > bmatch || (match == bmatch && score > best)) {
                bmatch = match;
                best = score;
                gh->px = px;
                gh->py = py;
                memcpy(gh->pix, cp, (size_t)hw * hh);
            }
        }
    if (cp != cand) free(cp);
    gh->nw = (hw + 3) / 4;
    gh->wmask = (uint32_t *)xcalloc((size_t)gh->nw * hh, sizeof(uint32_t));
    for (Y = 0; Y < hh; Y++) {
        int a = 0, b = hw;
        while (a < hw && !gh->pix[Y * hw + a]) a++;
        while (b > a && !gh->pix[Y * hw + b - 1]) b--;
        gh->span[2 * Y] = (uint8_t)a;
        gh->span[2 * Y + 1] = (uint8_t)b;
        for (X = 0; X < hw; X++)
            if (gh->pix[Y * hw + X]) gh->wmask[Y * gh->nw + X / 4] |= 0xFFu << (8 * (X & 3));
    }
    gh->w = hw;
    gh->h = hh;
    /* the full-size glyph's ink box (sharp text) */
    gh->ix0 = gi->w; gh->iy0 = gi->h; gh->ix1 = 0; gh->iy1 = 0;
    for (Y = 0; Y < gi->h; Y++)
        for (X = 0; X < gi->w; X++)
            if (gi->pix[Y * gi->w + X]) {
                if (X < gh->ix0) gh->ix0 = X;
                if (X + 1 > gh->ix1) gh->ix1 = X + 1;
                if (Y < gh->iy0) gh->iy0 = Y;
                if (Y + 1 > gh->iy1) gh->iy1 = Y + 1;
            }
    g_st_halfglyphs += (unsigned long)hw * hh;
    return gh;
}
/* ---- sharp text.  A 640x480 room drawn at 320x240 gets its text at half size (above).  With sharp
 * text the screen is 640x480 for such rooms: the frame is doubled and every half-size glyph is
 * drawn again at full size over its doubled pixels (gfx_sharp_apply), with the pixels it covered
 * put back first.  A glyph that something else drew over afterwards (its box on the frame no
 * longer holds what it left) stays as drawn at 320x240, so nothing comes out in a wrong order. */
int g_sharp_text = 0;    /* option: battle text at 640x480 (gfx_set_battle_text) */
int g_sharp_on;          /* recording this frame (draw.c: a 640 room drawn at 320, screen can do 640) */
typedef struct {
    const GlyphImg *gi;
    const GlyphHalf *gh;
    int cx, cy;                 /* the half copy's cell (0, 0) on the frame */
    int bx0, by0, bx1, by1;     /* its ink box on the frame, clipped: cells [bx0, bx1) x [by0, by1) */
    int X0, Y0;                 /* the full glyph's pixel (0, 0) on the 640x480 screen */
    uint8_t fixed;
    uint32_t pre;               /* the box's pixels before the glyph, then after it: offsets in sg_mem */
    uint32_t post;
    int ok;
} SharpGlyph;
static SharpGlyph *sg;
static int sg_n, sg_cap;
static uint8_t *sg_mem;
static size_t sg_mem_n, sg_mem_cap;
static uint32_t sg_sig[240];    /* per frame row: a signature of the sharp glyphs on it (0: none) */
static int *sg_idx, sg_idx_cap, sg_first[241];   /* glyphs by frame row: sg_idx[sg_first[y] ..] */
unsigned long g_st_sharp, g_st_sharp_ok;   /* debug: glyphs recorded / drawn sharp */
void gfx_sharp_begin(int on) {
    memset(sg_sig, 0, sizeof sg_sig);
    sg_n = 0;
    sg_mem_n = 0;
    g_sharp_on = on;
}
/* the frame pixels of a glyph's box, row after row */
static void sharp_copy_box(const SharpGlyph *e, uint8_t *to) {
    int Y, X, bw = e->bx1 - e->bx0;
    for (Y = e->by0; Y < e->by1; Y++, to += bw) {
        const uint8_t *p = g_fb320 + Y * 320 + e->bx0;
        for (X = 0; X < bw; X++) to[X] = p[X];
    }
}
static int sharp_record(const GlyphHalf *gh, const GlyphImg *gi, int cx, int cy, double dx, double dy, uint8_t fixed) {
    int x0 = gh->w, x1 = 0, y0 = -1, y1 = 0, Y, n, X0 = iceil(2 * dx - 0.5), Y0 = iceil(2 * dy - 0.5);
    SharpGlyph *e;
    for (Y = 0; Y < gh->h; Y++)
        if (gh->span[2 * Y] < gh->span[2 * Y + 1]) {
            if (y0 < 0) y0 = Y;
            y1 = Y + 1;
            if (gh->span[2 * Y] < x0) x0 = gh->span[2 * Y];
            if (gh->span[2 * Y + 1] > x1) x1 = gh->span[2 * Y + 1];
        }
    if (y0 < 0 || gh->ix1 <= gh->ix0) return 0;
    x0 += cx; x1 += cx; y0 += cy; y1 += cy;
    /* and the frame cells the full-size ink falls on */
    {
        int fx0 = (X0 + gh->ix0) >> 1, fx1 = (X0 + gh->ix1 + 1) >> 1, fy0 = (Y0 + gh->iy0) >> 1, fy1 = (Y0 + gh->iy1 + 1) >> 1;
        if (fx0 < x0) x0 = fx0;
        if (fx1 > x1) x1 = fx1;
        if (fy0 < y0) y0 = fy0;
        if (fy1 > y1) y1 = fy1;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > T.w) x1 = T.w;
    if (y1 > T.h) y1 = T.h;
    if (x0 >= x1 || y0 >= y1) return 0;
    n = 2 * (x1 - x0) * (y1 - y0);
    if (sg_n == sg_cap) {
        sg_cap = sg_cap ? sg_cap * 2 : 64;
        sg = (SharpGlyph *)xrealloc(sg, sizeof(SharpGlyph) * sg_cap);
    }
    if (sg_mem_n + n > sg_mem_cap) {
        sg_mem_cap = (sg_mem_n + n) * 2 + 4096;
        sg_mem = (uint8_t *)xrealloc(sg_mem, sg_mem_cap);
    }
    e = &sg[sg_n++];
    e->gi = gi;
    e->gh = gh;
    e->cx = cx;
    e->cy = cy;
    e->bx0 = x0; e->bx1 = x1; e->by0 = y0; e->by1 = y1;
    /* the full-size blit's first column and row: iceil(X - 0.5) of the 640 position */
    e->X0 = X0;
    e->Y0 = Y0;
    e->fixed = fixed;
    e->pre = (uint32_t)sg_mem_n;
    e->post = (uint32_t)(sg_mem_n + n / 2);
    e->ok = 0;
    sharp_copy_box(e, sg_mem + e->pre);
    sg_mem_n += n;
    return 1;
}
/* after the glyph is drawn: its box as it left it */
static void sharp_record_post(void) {
    sharp_copy_box(&sg[sg_n - 1], sg_mem + sg[sg_n - 1].post);
}
/* the half-size copy has ink at frame cell (X, Y) */
static inline int half_ink(const SharpGlyph *e, int X, int Y) {
    int hx = X - e->cx, hy = Y - e->cy;
    return hx >= 0 && hy >= 0 && hx < e->gh->w && hy < e->gh->h && e->gh->pix[hy * e->gh->w + hx];
}
/* after the frame: keep the glyphs whose box still holds exactly what they left (ink where they
 * have ink, the old pixels elsewhere); index them by frame row */
void gfx_sharp_finish(void) {
    int i, y, n = 0;
    if (!g_sharp_on) return;
    for (i = 0; i < sg_n; i++) {
        SharpGlyph *e = &sg[i];
        int ok = 1, X, Y, bw = e->bx1 - e->bx0;
        const uint8_t *post = sg_mem + e->post;
        for (Y = e->by0; Y < e->by1 && ok; Y++, post += bw) {
            const uint8_t *cur = g_fb320 + Y * 320 + e->bx0;
            for (X = 0; X < bw; X++)
                if (cur[X] != post[X]) { ok = 0; break; }
        }
        e->ok = ok;
        g_st_sharp_ok += ok;
        if (ok) {
            /* what the screen copy compares with the last frame on that page: which glyph, where,
             * in which colour (the pixels under it are in the frame row it compares too) */
            uint32_t h = (uint32_t)(uintptr_t)e->gi * 2654435761u ^ (uint32_t)(e->X0 * 4099 + e->Y0 * 131) ^ e->fixed * 16777619u;
            n += e->by1 - e->by0;
            for (Y = e->by0; Y < e->by1; Y++) sg_sig[Y] = (sg_sig[Y] * 31 + h) | 1;
        }
    }
    g_st_sharp += (unsigned long)sg_n;
    if (sg_idx_cap < n + 1) {
        sg_idx_cap = n * 2 + 64;
        sg_idx = (int *)xrealloc(sg_idx, sizeof(int) * sg_idx_cap);
    }
    memset(sg_first, 0, sizeof sg_first);
    for (i = 0; i < sg_n; i++)
        if (sg[i].ok) for (y = sg[i].by0; y < sg[i].by1; y++) sg_first[y + 1]++;
    for (y = 0; y < 240; y++) sg_first[y + 1] += sg_first[y];
    {
        int pos[240];
        for (y = 0; y < 240; y++) pos[y] = sg_first[y];
        for (i = 0; i < sg_n; i++)
            if (sg[i].ok) for (y = sg[i].by0; y < sg[i].by1; y++) sg_idx[pos[y]++] = i;
    }
}
/* the signatures of the frame rows (NULL when the frame has no sharp text) */
const uint32_t *gfx_sharp_sigs(void) { return g_sharp_on ? sg_sig : NULL; }
int gfx_sharp_frame(void) { return g_sharp_on; }
/* a 320x240 frame with sharp text as the 640x480 screen shows it: doubled, the text at full size
 * (the SDL window and frame dumps; the DOS screen copy does the same row by row) */
void gfx_sharp_compose(const uint8_t *fb, uint8_t *out) {
    int x, y;
    for (y = 0; y < 240; y++) {
        uint8_t *a = out + 2 * y * 640, *b = a + 640;
        for (x = 0; x < 320; x++) a[2 * x] = a[2 * x + 1] = fb[y * 320 + x];
        memcpy(b, a, 640);
        if (sg_sig[y]) gfx_sharp_apply(y, a, b);
    }
}
/* frame row y doubled into a (screen row 2y) and b (2y + 1): the sharp glyphs on it */
void gfx_sharp_apply(int y, uint8_t *a, uint8_t *b) {
    int k, X;
    if (!g_sharp_on) return;
    /* the pixels under the half-size ink first, then the full-size ink over them */
    for (k = sg_first[y]; k < sg_first[y + 1]; k++) {
        const SharpGlyph *e = &sg[sg_idx[k]];
        int bw = e->bx1 - e->bx0;
        const uint8_t *pre = sg_mem + e->pre + (size_t)(y - e->by0) * bw;
        for (X = e->bx0; X < e->bx1; X++)
            if (half_ink(e, X, y)) a[2 * X] = a[2 * X + 1] = b[2 * X] = b[2 * X + 1] = pre[X - e->bx0];
    }
    for (k = sg_first[y]; k < sg_first[y + 1]; k++) {
        const SharpGlyph *e = &sg[sg_idx[k]];
        int r;
        for (r = 0; r < 2; r++) {
            int gy = 2 * y + r - e->Y0, x0, x1;
            const uint8_t *src;
            uint8_t *d = r ? b : a;
            if (gy < 0 || gy >= e->gi->h) continue;
            src = e->gi->pix + gy * e->gi->w;
            x0 = e->X0 < 0 ? -e->X0 : 0;
            x1 = e->X0 + e->gi->w > 640 ? 640 - e->X0 : e->gi->w;
            for (X = x0; X < x1; X++)
                if (src[X]) d[e->X0 + X] = e->fixed;
        }
    }
}

/* 320x200 modes (win200.c): record a half-size glyph (g_w200_glyph 1), or draw it in a squashed battle with
 * every row on the frame row that is shown (2: the same pixels as draw_glyph_half, rows moved); 1 if drawn.
 * Kept out of draw_glyph_half so that stays as small as it was. */
static int __attribute__((noinline)) w200_glyph_half(const GlyphHalf *gh, int cx, int cy, uint8_t fixed, int a256) {
    const uint8_t *map;
    int n, X, Y;
    if (T.pix != g_screen.pix) return 0;
    if (g_w200_glyph == 1) {
        if (a256 >= 256) w200_glyph(gh->pix, gh->w, gh->h, gh->w, cx, cy, fixed);
        return 0;
    }
    if (T.h != 240 || cy < 0 || cy >= 240) return 0;
    map = g_w200_map + g_w200_inv[cy];
    n = 200 - g_w200_inv[cy];
    if (n > gh->h) n = gh->h;
    if (a256 >= 256 && cx >= 0 && cx + 4 * gh->nw <= T.w) {
        uint32_t c4 = fixed * 0x01010101u;
        const uint32_t *wm = gh->wmask;
        for (Y = 0; Y < n; Y++, wm += gh->nw) {
            int i;
            uint8_t *d;
            if (gh->span[2 * Y] >= gh->span[2 * Y + 1]) continue;
            d = T.pix + map[Y] * 320 + cx;
            for (i = 0; i < gh->nw; i++) {
                uint32_t mm = wm[i], v;
                if (!mm) continue;
                memcpy(&v, d + 4 * i, 4);
                v = (v & ~mm) | (c4 & mm);
                memcpy(d + 4 * i, &v, 4);
            }
        }
        return 1;
    }
    for (Y = 0; Y < n; Y++) {
        int x0 = gh->span[2 * Y], x1 = gh->span[2 * Y + 1];
        const uint8_t *m = gh->pix + Y * gh->w;
        uint8_t *d;
        if (x0 >= x1) continue;
        if (cx + x0 < 0) x0 = -cx;
        if (cx + x1 > T.w) x1 = T.w - cx;
        d = T.pix + map[Y] * 320 + cx;
        if (a256 >= 256) { for (X = x0; X < x1; X++) if (m[X]) d[X] = fixed; }
        else for (X = x0; X < x1; X++) if (m[X]) d[X] = blend_idx(fixed, d[X], a256);
    }
    return 1;
}
/* ---- low-resolution battle fonts.  The battle fonts that exist only at 640x480 size (the speech
 * bubbles, the HUD) are 4-6 pixels tall at half size, too small for any filtering of their glyphs.
 * In battle rooms drawn at 320x240 they are drawn from bitmap fonts designed for that size instead
 * (the .txt files in fonts/, made into lrfont.h by fonts/mkfont.py), at the positions the game gives.  The
 * writers place every character themselves (fnt_plain 9 or 8 half pixels apart), so most glyphs
 * are 3 pixels wide; a few (m, w, M, W ...) have a wider form, used when the glyph drawn just
 * before on the same line and the usual pitch leave a blank column on both sides.  Whole strings
 * (the HUD) get the next character's position from the font instead.  Drawn 4 pixels at a time
 * with row masks like the half-size copies.  Option: F1 "Battle text" (g_lr_text). */
#include "lrfont.h"
int g_lr_text = 1;                 /* option: the low-res fonts (off: reduced or sharp text) */
static signed char *lr_map;        /* [game font] -> lr_fontdefs index + 1 (0: none) */
static uint8_t *lr_rooms;          /* [room] -> 1 for the battle rooms */
static uint32_t lr_nib[16];        /* 4 row bits -> byte mask */
static struct { const uint8_t *pix; uint32_t frame; int lf, top, x2, right; } lr_prev;   /* the last glyph drawn */
unsigned long g_st_lrglyphs;       /* debug: glyphs drawn from the low-res fonts */
/* dr.c -drcheck: the frame's text drawn again from its start (no glyph drawn before it in this frame) */
void gfx_lr_forget(void) { lr_prev.frame = g_frame - 1; }
/* F1 "Battle text", -btext, battletext= (gfx.h BT_*): the low-res fonts, sharp text or the reduced glyphs */
int g_battle_text = BT_FONT;
void gfx_set_battle_text(int mode) {
    g_battle_text = mode;
    g_lr_text = mode == BT_FONT;
    g_sharp_text = mode == BT_SHARP;
}
/* the low-res font for game font f in the current room, or NULL */
static void lr_init(void) {
    static const char *const battle_rooms[] = {"room_battle", "room_floweybattle", "room_fastbattle", "room_storybattle",
                                               "room_floweyx", "room_asrieltest", "room_afinaltest", "TESTROOM", "bullettest",
                                               "room_papdate", "room_adate", "room_creditsdodger"};
    int i, k;
    if (!lr_map) {
        lr_map = (signed char *)xcalloc((size_t)G.nfont + 1, 1);
        lr_rooms = (uint8_t *)xcalloc((size_t)G.nroom + 1, 1);
        for (i = 0; i < G.nfont; i++)
            for (k = 0; k < LR_NFONTS; k++)
                if (G.font[i].name && !strcmp(G.font[i].name->s, lr_fontdefs[k].name)) lr_map[i] = (signed char)(k + 1);
        for (i = 0; i < G.nroom; i++)
            for (k = 0; k < (int)(sizeof battle_rooms / sizeof battle_rooms[0]); k++)
                if (G.room[i].name && !strcmp(G.room[i].name->s, battle_rooms[k])) lr_rooms[i] = 1;
        for (i = 0; i < 16; i++)
            lr_nib[i] = (i & 1 ? 0xFFu : 0) | (i & 2 ? 0xFF00u : 0) | (i & 4 ? 0xFF0000u : 0) | (i & 8 ? 0xFF000000u : 0);
    }
}
/* the current room is one of the battle rooms above (the "battles only" level of the still text, natives.c) */
int gfx_room_battle(void) {
    lr_init();
    return R.index >= 0 && R.index < G.nroom && lr_rooms[R.index];
}
const LrFontDef *gfx_lr_font(const Font *f) {
    int k;
    lr_init();
    k = lr_map[f - G.font];
    if (!k || R.index < 0 || R.index >= G.nroom || !lr_rooms[R.index]) return NULL;
    return &lr_fontdefs[k - 1];
}
/* ---- the speech-bubble letters (6.24).  The plain forms above are 3 pixels wide so that the writers' 4.5-pixel
 * spacing keeps them apart wherever they land; M, N, W, m, w suffer.  The reg forms are a proportional font (1-5
 * pixels, most 4), which needs its own layout - and that needs the whole line, or a line would grow and shrink as it
 * is typed.  When the writer's whole text is known (natives.c writer_text; none in this tree: 6.23's letters),
 * each line is laid out once: its first letter where the game puts it, letters 1 pixel apart, words 4 (else 3)
 * apart, and the line ending no further than the old letters did, or two pixels inside its last letter's cell (the
 * bubbles are made for the game's letters: some have their edge on the cell's last pixel).  If a line would not fit, letters of up to three kinds (in lrb_order:
 * those whose plain form loses least) take their plain forms, then the words go 2 apart; if even that is not enough,
 * the whole text is drawn as 6.23 drew it.  A letter keeps
 * the writer's row for it (its shake up and down too), but not the shake sideways: letters 1 pixel apart would touch
 * (the monsters' bubbles wave every letter by a pixel or so).  Only letters of writers (obj_base_writer) in fnt_plain
 * in the battle rooms, drawn at half size: anything else is untouched. */
int g_lr_bubble = 1;                /* -oldbubblefont: 0 */
static const char lrb_order[] = "ETFLYSCZJPBKRXVADGHOUQNMWseaykgbdhnopqumw234567890#$%&@?~";
static struct {
    unsigned serial;                /* the writer_text it was made for (0: none) */
    double xs, xo;                  /* and the view transform */
    int hint;                       /* the letter after the last one asked for */
    short left[WT_MAX];             /* each letter's left column (target pixels) */
    unsigned char form[WT_MAX];     /* 0 reg, 1 plain, 2 drawn as before (not laid out) */
} lrb;
unsigned long g_st_lrbubble;        /* debug: letters laid out */
/* one line, letters [a, b) of t with pens p2[] (half pixels of the target) and spacing P2: 0 if it cannot fit */
static int lrb_line(const LrFontDef *lf, const WrText *t, int a, int b, const int *p2, int P2) {
    int k, first = -1, last = -1, Lm, R, need, G, kinds, j, x;
    const char *o;
    for (k = a; k < b; k++) {
        int c = t->ch[k];
        lrb.form[k] = 2;
        lrb.left[k] = 0;
        /* ('#' is a new line to draw_text: nothing shows - a gap, as a space) */
        if (c > 32 && c < 127 && c != '#' && lf->reg[c - 32].w && lf->g[c - 32].w) {
            lrb.form[k] = 0;
            if (first < 0) first = k;
            last = k;
        }
    }
    if (first < 0) return 1;
    Lm = p2[first] >> 1;
    /* not past the last letter's cell less two pixels, nor past where its old (plain) form ended if that is further:
     * a bubble's edge can be the cell's last pixel ("Part Of A Complete Breakfast": the old letters kept a pixel off
     * it), and a line ending in a narrow '!' or '.' keeps the room its cell gives */
    R = ((p2[last] + P2) >> 1) - 3;
    {
        const LrGlyph *og = &lf->g[t->ch[last] - 32];
        int orr = ((p2[last] + og->b) >> 1) + og->x0 + og->w - 1;
        if (orr > R) R = orr;
    }
#define LRB_W(k) (lrb.form[k] ? lf->g[t->ch[k] - 32].w : lf->reg[t->ch[k] - 32].w)
    /* the width needed: letters, 1-pixel gaps inside words, G between words (and 4 more for every space after the
     * first of a gap) */
#define LRB_NEED(G_) do { \
        for (need = 0, k = first; k <= last; k++) { \
            if (lrb.form[k] < 2) need += LRB_W(k) + (k > first ? (lrb.form[k - 1] < 2 ? 1 : 0) : 0); \
            else need += k > first && lrb.form[k - 1] < 2 ? (G_) : 4; \
        } } while (0)
    for (G = 4;; G--) {
        LRB_NEED(G);
        if (need <= R - Lm + 1 || G == 3) break;
    }
    for (kinds = 0, o = lrb_order; need > R - Lm + 1 && *o; o++) {
        int hit = 0;
        for (k = first; k <= last; k++)
            if (t->ch[k] == (unsigned char)*o && lrb.form[k] == 0 && lf->g[*o - 32].w < lf->reg[*o - 32].w) {
                need -= lf->reg[*o - 32].w - lf->g[*o - 32].w;
                lrb.form[k] = 1;
                hit = 1;
            }
        if (hit && ++kinds >= 3) break;
    }
    if (need > R - Lm + 1) { G = 2; LRB_NEED(G); }      /* (then words 2 apart) */
#undef LRB_NEED
    if (need > R - Lm + 1) return 0;
    /* the letters from the left end */
    for (x = Lm, k = first; k <= last; k++) {
        const LrGlyph *g;
        if (lrb.form[k] == 2) { x += k > first && lrb.form[k - 1] < 2 ? G - 1 : 4; continue; }
        g = lrb.form[k] ? &lf->g[t->ch[k] - 32] : &lf->reg[t->ch[k] - 32];
        j = x - (((p2[k] + g->b) >> 1) + g->x0);
        if (j < -100 || j > 100) return 0;               /* (far from the writer's place: something else) */
        lrb.left[k] = (short)x;
        x += g->w + 1;
    }
#undef LRB_W
    return 1;
}
static void lrb_layout(const LrFontDef *lf, const WrText *t) {
    int p2[WT_MAX];                 /* (on the stack: made only when a text is new) */
    int k, a, P2 = ifloor(2 * t->spc * g_xs + 0.5);
    lrb.serial = t->serial;
    lrb.xs = g_xs;
    lrb.xo = g_xo;
    lrb.hint = 0;
    for (k = 0; k < t->n; k++) p2[k] = ifloor(2 * ((t->x[k] + t->xoff) * g_xs + g_xo) + 0.5);
    for (a = 0; a < t->n; a = k) {
        for (k = a; k < t->n && t->line[k] == t->line[a]; k++) {}
        if (P2 < 4 || !lrb_line(lf, t, a, k, p2, P2)) {
            /* (a line that cannot fit: the whole text as before - its lines alike) */
            memset(lrb.form, 2, sizeof lrb.form);
            return;
        }
    }
}
/* TX_ENTRY (gfxtext.h): the string to draw instead of the one-letter s, in out (1), or 0 (s as it is) */
int lr_bubble_letter(double x, const char *s, double xs, double ys, double rot, char *out) {
    extern Instance *g_draw_inst;
    const LrFontDef *lf;
    const LrGlyph *g;
    const WrText *t;
    double mx, my;
    int i, n, dx;
    if (!g_draw_inst || !g_lr_text || g_thin_text || !(lf = gfx_lr_font(cur_font())) || !lf->reg) return 0;
    if (!(dzero(rot) || fmod(rot, 360.0) == 0) || !dmul_half(xs, g_xs) || !dmul_half(ys, g_ys)) return 0;
    if (!(t = writer_text(g_draw_inst)) || !writer_pen(g_draw_inst, &mx, &my)) return 0;
    if (lrb.serial != t->serial || memcmp(&lrb.xs, &g_xs, sizeof(double)) || memcmp(&lrb.xo, &g_xo, sizeof(double))) lrb_layout(lf, t);
    /* the letter at the pen (in order: the one after the last, nearly always) */
    n = t->n;
    i = lrb.hint;
    if (i >= n || memcmp(&t->x[i], &mx, sizeof(double)) || memcmp(&t->y[i], &my, sizeof(double)))
        for (i = 0; i < n && (memcmp(&t->x[i], &mx, sizeof(double)) || memcmp(&t->y[i], &my, sizeof(double))); i++) {}
    if (i >= n || t->ch[i] != (unsigned char)s[0]) return 0;
    lrb.hint = i + 1;
    if (lrb.form[i] == 2) return 0;
    /* the shift from where this draw would put the letter (the shake sideways in it) to the layout's column */
    g = lrb.form[i] ? &lf->g[s[0] - 32] : &lf->reg[s[0] - 32];
    {
        /* floor(2 (x g_xs + g_xo) + 0.5): exactly so in fixed point when x and the view's offset are multiples of 2^-12
         * and its scale a power of two (the doubles' sums are then exact: fixed.h) */
        int64_t xf;
        int c2;
        if (UT_FIXED_PATHS && gt_fixed() && dfix(x, &xf)) {
            c2 = fx_floor(fx_scale(fx_scale(xf, gt_kx) + gt_xo, 1) + FX_HALF);
            SELFCHECK(c2 == ifloor(2 * (x * g_xs + g_xo) + 0.5), "bubble letter column");
        } else c2 = ifloor(2 * (x * g_xs + g_xo) + 0.5);
        dx = lrb.left[i] - (((c2 + g->b) >> 1) + g->x0);
    }
    if (dx < -127 || dx > 127) return 0;
    out[0] = LR_ESC;
    out[1] = (char)(0x10 + lrb.form[i]);
    out[2] = (char)(1 + (dx & 0xF));
    out[3] = (char)(1 + ((dx >> 4) & 0xF));
    out[4] = s[0];
    out[5] = 0;
    g_st_lrbubble++;
    return 1;
}
/* 200-line output, squashed frame: an opaque glyph drawn 1:1 on the screen (320x240 text, or text at
 * twice its size in a 640x480 room) is put back at its full height (win200.c).  Its corner as the blit
 * below places it: column iceil(X - 0.5) of X = (xs * g_xs) * gl->x + (gx - gl->x * xs) * g_xs + g_xo,
 * which is gx * g_xs + g_xo in fixed point when the text's position is */
static void __attribute__((noinline)) w200_text_glyph(const GlyphImg *gi, const Glyph *gl, double gx, double gy,
                                                      double xs, double ys, double rot, uint32_t col, double alpha) {
    int cx, cy, a;
    int64_t gxf, gyf;
    uint8_t c;
    if (T.pix != g_screen.pix || !dzero(rot)) return;
    a = done(alpha) ? 256 : alpha256(alpha);
    if (a < 256 || alpha <= 1.0 / 64 || !done(xs * g_xs) || !done(ys * g_ys)) return;
    if (UT_FIXED_PATHS && dfix(gx, &gxf) && dfix(gy, &gyf) && gt_fixed()) {
        /* exact fixed-point values: X = gx * g_xs + g_xo exactly (see fixed.h) */
        cx = fx_ceil(fx_scale(gxf, gt_kx) + gt_xo - FX_HALF);
        cy = fx_ceil(fx_scale(gyf, gt_ky) + gt_yo - FX_HALF);
    } else {
        double bx = (gx - gl->x * xs) * g_xs + g_xo, by = (gy - gl->y * ys) * g_ys + g_yo;
        cx = iceil((xs * g_xs) * gl->x + bx - 0.5);
        cy = iceil((ys * g_ys) * gl->y + by - 0.5);
    }
    c = col_index(col & 0xFFFFFF);
    w200_glyph(gi->pix, gi->w, gi->h, gi->w, cx, cy, c ? c : 1);
}
/* The same glyph on a squashed fixed screen of -lite (win200.c: g_w200_tg2 - the map is known while the frame is
 * drawn): its rows put on the frame rows that the screen rows inv[cy], inv[cy] + 1, .. show, in place of the blit. */
int g_w200_tg2;
static int __attribute__((noinline)) w200_text_glyph2(const GlyphImg *gi, const Glyph *gl, double gx, double gy,
                                                      double xs, double ys, uint32_t col, double alpha) {
    int cx, cy, a, o, X, Y, x0, x1;
    int64_t gxf, gyf;
    uint8_t c;
    if (T.pix != g_screen.pix || T.h != 240 || T.w != 320 || g_null_render) return 0;
    a = done(alpha) ? 256 : alpha256(alpha);
    if (a < 256 || alpha <= 1.0 / 64 || !done(xs * g_xs) || !done(ys * g_ys)) return 0;
    if (UT_FIXED_PATHS && dfix(gx, &gxf) && dfix(gy, &gyf) && gt_fixed()) {
        cx = fx_ceil(fx_scale(gxf, gt_kx) + gt_xo - FX_HALF);
        cy = fx_ceil(fx_scale(gyf, gt_ky) + gt_yo - FX_HALF);
    } else {
        double bx = (gx - gl->x * xs) * g_xs + g_xo, by = (gy - gl->y * ys) * g_ys + g_yo;
        cx = iceil((xs * g_xs) * gl->x + bx - 0.5);
        cy = iceil((ys * g_ys) * gl->y + by - 0.5);
    }
    if (cy < 0 || cy >= 240) return 0;
    c = col_index(col & 0xFFFFFF);
    if (!c) c = 1;
    x0 = cx < 0 ? -cx : 0;
    x1 = cx + gi->w > T.w ? T.w - cx : gi->w;
    o = g_w200_inv[cy];
    gfx_flush();
    for (Y = 0; Y < gi->h && o < 200; Y++, o++) {
        const uint8_t *m = gi->pix + (long)Y * gi->w;
        uint8_t *d = T.pix + (long)g_w200_map[o] * 320 + cx;
        for (X = x0; X < x1; X++) if (m[X]) d[X] = c;
    }
    return 1;
}
/* 200-line output, squashed frame: a rotated glyph (draw_text_transformed with an angle: the settings screen's seasonal
 * lines, the naming screen's growing name) was drawn with the frame's rows and lost some on the way to the screen
 * (row-dropped: it looked damaged).  It has no ready mask, so its ink is found as it is drawn: begin keeps its box's
 * pixels and gives the ones of the glyph's colour another value, the blit (opaque, one colour: it does not read the
 * target) draws as always, end takes its colour's pixels as the ink and puts every other pixel of the box back - the
 * frame is exactly what the blit alone makes - and records the glyph like an upright one, to be put back at its full
 * height (win200.c).  Only the 200-row picture changes. */
static int xg_x, xg_y, xg_w, xg_h;
static uint8_t xg_col, *xg_before;      /* (in win200.c's mask pool: no memory kept for this rare text) */
int w200_glyph_ex(const uint8_t *mask, int mw, int mh, int x, int y, uint8_t col, const uint8_t *before);
uint8_t *w200_mask_get(int n);
uint8_t *w200_xglyph_box(void);
static int __attribute__((noinline)) w200_xglyph_begin(const Glyph *gl, double gx, double gy, double xs, double ys,
                                                       double rot, uint32_t col, double alpha) {
    static uint64_t rbits = 1;          /* the angle of the last call: a text's glyphs share theirs (no co-processor:  */
    static double ca = 1, sa = 0;       /* a sine is a library call of thousands of clocks) */
    double lx[4], ly[4], mnx = 1e30, mxx = -1e30, mny = 1e30, mxy = -1e30;
    int k, a, x0, y0, x1, y1, j;
    uint8_t c;
    if (T.pix != g_screen.pix) return 0;
    if (dbits(rot) != rbits) {
        double rad = rot * M_PI / 180.0;
        rbits = dbits(rot);
        ca = cos(rad);
        sa = sin(rad);
    }
    a = done(alpha) ? 256 : alpha256(alpha);
    if (a < 256 || alpha <= 1.0 / 64) return 0;
    lx[0] = 0; ly[0] = 0; lx[1] = gl->w * xs; ly[1] = 0; lx[2] = 0; ly[2] = gl->h * ys; lx[3] = lx[1]; ly[3] = ly[2];
    for (k = 0; k < 4; k++) {
        /* the box's corners on the target (the glyph's own pixels: gfxtext.h's rule for its pen) */
        double px = (gx + lx[k] * ca + ly[k] * sa) * g_xs + g_xo, py = (gy - lx[k] * sa + ly[k] * ca) * g_ys + g_yo;
        if (px < mnx) mnx = px;
        if (px > mxx) mxx = px;
        if (py < mny) mny = py;
        if (py > mxy) mxy = py;
    }
    if (!(mnx > -4096 && mxx < 4096 && mny > -4096 && mxy < 4096)) return 0;
    x0 = (int)floor(mnx) - 2;
    x1 = (int)ceil(mxx) + 2;
    y0 = (int)floor(mny) - 2;
    y1 = (int)ceil(mxy) + 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > T.w) x1 = T.w;
    if (y1 > T.h) y1 = T.h;
    if (x1 <= x0 || y1 <= y0 || x1 - x0 > 64 || y1 - y0 > 64) return 0;
    xg_before = w200_xglyph_box();
    c = col_index(col & 0xFFFFFF);
    xg_col = c ? c : 1;      /* the colour the blit gives a mask glyph */
    xg_x = x0;
    xg_y = y0;
    xg_w = x1 - x0;
    xg_h = y1 - y0;
    gfx_flush();             /* (what the blit does first anyway): the box as the glyph will find it */
    for (j = 0; j < xg_h; j++) {
        uint8_t *d = T.pix + (xg_y + j) * T.w + xg_x;
        int i;
        memcpy(xg_before + j * xg_w, d, xg_w);
        for (i = 0; i < xg_w; i++) if (d[i] == xg_col) d[i] = xg_col ^ 0x80;
    }
    return 1;
}
static void __attribute__((noinline)) w200_xglyph_end(void) {
    uint8_t *m = w200_mask_get(xg_w * xg_h);
    int i, j, any = 0;
    for (j = 0; j < xg_h; j++) {
        uint8_t *d = T.pix + (xg_y + j) * T.w + xg_x;
        const uint8_t *b = xg_before + j * xg_w;
        for (i = 0; i < xg_w; i++) {
            int ink = d[i] == xg_col;
            if (!ink) d[i] = b[i];
            if (m) m[j * xg_w + i] = (uint8_t)ink;
            any |= ink;
        }
    }
    if (m && any) w200_glyph_ex(m, xg_w, xg_h, xg_x, xg_y, xg_col, xg_before);
}
unsigned long g_st_tcalls, g_st_tchars, g_st_tglyphs;   /* debug: text calls, characters, glyphs drawn */
static int w200_lr_put(const LrGlyph *g, int lfi, int x2, int left, int top, uint8_t ci, int a256);
/* ---- Plain's scaled text (6.24).  The book soul's words are text drawn stretched (draw_text_transformed, a word to
 * 100 pixels wide and 4.2 times as tall): every letter a scaled blit, ~32 ms of a 386DX-40's frame for the six or so
 * on the screen.  In Plain (the Flowey fight's lossy mode) a text of one line drawn scaled, unrotated, opaque, on the
 * screen is drawn once - at its position rounded to whole pixels - into a scratch picture of its box, and its pixels
 * kept (one colour: the glyphs' blits in their mask mode write the colour's index or nothing); then, and every later
 * time the same text with the same font, scales, colour and alignment is drawn, the kept pixels are put at the
 * rounded position.  So a word moves in whole pixels and its letters are as at a whole-pixel position (up to half a
 * pixel off); the game is not touched (drawing only). */
#define STC_N 32
#define STC_LEN 32
typedef struct {
    int used, font, len, ha, va, tw, th, ox, oy, w, h;
    unsigned use;
    uint32_t col, xs[2], ys[2], gx[2], gy[2];
    uint8_t c;
    char s[STC_LEN];
    uint8_t *m;                   /* w * h: 1 where the text writes c */
} StcEnt;
static StcEnt *stc;               /* [STC_N], made at the first use (6.24: Plain's fight only) */
static unsigned stc_clock;
static int stc_busy;
unsigned long g_st_stc[2];        /* debug: texts put from the kept pixels, texts drawn to keep them */
int g_stc_on = 1;                 /* -nostc (test) */
extern int g_flowey_fast, g_flite_exact;
int ffast_fight_room(void);
/* the entry for this text (NULL: none; *slot: where a new one would go) */
static StcEnt *stc_find(int font, const char *s, int len, double xs, double ys, uint32_t col, int *slot) {
    int i, j = 0;
    uint32_t b[8];
    if (!stc && !(stc = (StcEnt *)calloc(STC_N, sizeof(StcEnt)))) { *slot = -1; return NULL; }
    memcpy(b, &xs, 8); memcpy(b + 2, &ys, 8); memcpy(b + 4, &g_xs, 8); memcpy(b + 6, &g_ys, 8);
    for (i = 0; i < STC_N; i++) {
        StcEnt *e = &stc[i];
        if (!e->used) { j = i; continue; }
        if (e->font == font && e->len == len && e->col == col && e->ha == g_halign && e->va == g_valign && e->tw == T.w &&
            e->th == T.h && !memcmp(e->xs, b, 8) && !memcmp(e->ys, b + 2, 8) && !memcmp(e->gx, b + 4, 8) &&
            !memcmp(e->gy, b + 6, 8) && !memcmp(e->s, s, (size_t)len)) {
            e->use = ++stc_clock;
            return e;
        }
        if (stc[j].used && e->use < stc[j].use) j = i;
    }
    *slot = j;
    return NULL;
}
/* the kept pixels of e with the text's rounded origin at (ix, iy) */
static void stc_put(const StcEnt *e, int ix, int iy) {
    int r, X0 = ix + e->ox, Y0 = iy + e->oy, c0 = X0 < 0 ? -X0 : 0, c1 = X0 + e->w > T.w ? T.w - X0 : e->w;
    for (r = 0; r < e->h; r++) {
        int Y = Y0 + r, k;
        const uint8_t *m;
        uint8_t *d;
        if (Y < 0 || Y >= T.h) continue;
        m = e->m + r * e->w;
        d = T.pix + Y * T.w + X0;
        for (k = c0; k < c1; k++) if (m[k]) d[k] = e->c;
    }
}
/* Plain's scaled text: 1 if the text was put from kept pixels (or drawn and kept), 0 to draw it as usual; body: the
 * text code's copy that calls it (gfxtext.h), which draws the text to be kept */
typedef void (*StcBody)(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha);
static int stc_text(Font *f, double x, double y, const char *s, double xs, double ys, uint32_t col, double alpha, StcBody body) {
    StcEnt *e;
    int len, slot = 0, ix, iy, i, n, x0, y0, x1, y1, bad = 0, bx0, by0, sw, sh;
    uint8_t c, sen, *scr;
    double ax, ay, W, H, l, t;
    /* (Plain, and the 386 level: g_flowey_fast 3 and 4) */
    if (!g_stc_on || stc_busy || g_flowey_fast < 3 || g_flite_exact || T.pix != g_screen.pix || gc_on || g_text_measure ||
        !done(alpha) || !ffast_fight_room())
        return 0;
    for (len = 0; s[len]; len++)
        if (len >= STC_LEN - 1 || s[len] == '\n' || s[len] == '#') return 0;
    if (!len) return 0;
    ax = x * g_xs + g_xo;
    ay = y * g_ys + g_yo;
    if (!(ax > -4096 && ax < 4096 && ay > -4096 && ay < 4096)) return 0;
    ix = ifloor(ax + 0.5);
    iy = ifloor(ay + 0.5);
    {
        /* (a text the screen's edge would cut: not kept - its box from the font's measures, with room to spare) */
        W = text_width(s) * fabs(xs * g_xs); H = (f->line_h + 4) * fabs(ys * g_ys); l = ax; t = ay;
        if (g_halign == 1) l -= W / 2;
        else if (g_halign == 2) l -= W;
        if (g_valign == 1) t -= H / 2;
        else if (g_valign == 2) t -= H;
        if (xs < 0) l -= W;
        if (ys < 0) t -= H;
        if (!(l > 4 && t > 4 && l + W < T.w - 5 && t + H < T.h - 5)) return 0;
    }
    if ((e = stc_find((int)(f - G.font), s, len, xs, ys, col, &slot)) != NULL) {
        stc_put(e, ix, iy);
        g_st_stc[0]++;
        return 1;
    }
    if (slot < 0) return 0;                               /* (no memory for the entries) */
    /* drawn at the rounded place into a scratch picture of the text's box and a margin (made for it and given back: no
     * screen-sized buffer kept on an 8 MB PC), filled with a value the text cannot write; the text at whole pixels from
     * the box's corner (bx0, by0) */
    c = col_index(col & 0xFFFFFF);
    if (!c) c = 1;
    sen = (uint8_t)(c ^ 0x80);
    bx0 = ifloor(l) - 8;
    by0 = ifloor(t) - 8;
    sw = (int)ceil(W) + 18;
    sh = (int)ceil(H) + 18;
    if (sw > 640 || sh > 480) return 0;
    n = sw * sh;
    if (!(scr = (uint8_t *)malloc((size_t)n))) return 0;
    memset(scr, sen, (size_t)n);
    {
        Target save = T;
        T.pix = scr;
        T.w = sw;
        T.h = sh;
        stc_busy = 1;
        body((ix - bx0 - g_xo) / g_xs, (iy - by0 - g_yo) / g_ys, s, xs, ys, 0, col, alpha);
        stc_busy = 0;
        T = save;
    }
    x0 = sw; y0 = sh; x1 = -1; y1 = -1;
    for (i = 0; i < n; i++)
        if (scr[i] != sen) {
            int X = i % sw, Y = i / sw;
            if (scr[i] != c) bad = 1;
            if (X < x0) x0 = X;
            if (X > x1) x1 = X;
            if (Y < y0) y0 = Y;
            if (Y > y1) y1 = Y;
        }
    /* (a text that reached the scratch's edge - its whole maybe not seen - or of other colours: drawn as usual, nothing
     * kept) */
    if (bad || x1 < 0 || x0 == 0 || y0 == 0 || x1 == sw - 1 || y1 == sh - 1) { free(scr); return 0; }
    e = &stc[slot];
    free(e->m);
    e->m = (uint8_t *)malloc((size_t)(x1 - x0 + 1) * (y1 - y0 + 1));
    if (!e->m) { e->used = 0; free(scr); return 0; }
    e->used = 1;
    e->use = ++stc_clock;
    e->font = (int)(f - G.font); e->len = len; e->col = col; e->ha = g_halign; e->va = g_valign; e->tw = T.w; e->th = T.h;
    memcpy(e->xs, &xs, 8); memcpy(e->ys, &ys, 8); memcpy(e->gx, &g_xs, 8); memcpy(e->gy, &g_ys, 8);
    memcpy(e->s, s, (size_t)len);
    e->c = c;
    e->ox = x0 - (ix - bx0); e->oy = y0 - (iy - by0); e->w = x1 - x0 + 1; e->h = y1 - y0 + 1;
    for (i = 0; i < e->h; i++) {
        int k;
        for (k = 0; k < e->w; k++) e->m[i * e->w + k] = scr[(y0 + i) * sw + x0 + k] == c;
    }
    free(scr);
    stc_put(e, ix, iy);
    g_st_stc[1]++;
    return 1;
}
/* a whole number as a double: from its bits when small (gm.h int_dbl), else converted */
#if UT_INT_DBLOPS
static inline double tx_int_dbl(int n) { return (unsigned)(n + SMALL_INT_MAX) <= 2u * SMALL_INT_MAX ? int_dbl(n) : (double)n; }
#else
static inline double tx_int_dbl(int n) { return (double)n; }
#endif
/* the text code (gfxtext.h) as it is, and its copy with the hooks of the 320x200 modes (gfx.h draw_text_raw) */
#define TX_HOOK 0
#define TX(name) name
#define TX_STATIC
#define TX_ENTRY draw_text_plain
#define TX_PUT_ATTR
#include "gfxtext.h"
#undef TX_HOOK
#undef TX
#undef TX_STATIC
#undef TX_ENTRY
#undef TX_PUT_ATTR
#define TX_HOOK 1
#define TX(name) name##_w200
#define TX_STATIC static
#define TX_ENTRY draw_text_w200
#define TX_PUT_ATTR __attribute__((noipa))   /* (its body is lr_put's: not merged with it, which would un-inline lr_put) */
#include "gfxtext.h"
#undef TX_HOOK
#undef TX
#undef TX_STATIC
#undef TX_ENTRY
#undef TX_PUT_ATTR
/* gfx.h draw_text_raw: the copy while a 320x200 mode records glyphs or moves their rows */
void (*g_draw_text)(double x, double y, const char *s, double xs, double ys, double rot, uint32_t col, double alpha) = draw_text_plain;
void w200_glyph_mode(int mode) {
    g_w200_glyph = mode;
    g_draw_text = mode ? draw_text_w200 : draw_text_plain;
}
/* 320x200 modes (win200.c): glyph g of low-res font lfi, its line's top at frame row top.  Squashed
 * fixed screens (g_w200_glyph 1): recorded with its line, to be put back whole (returns 0: drawn as
 * always).  Band-squashed battles (2): each row drawn on the frame row the screen shows it, the line
 * where win200.c puts it (whole, its lines kept apart) */
static int w200_lr_put(const LrGlyph *g, int lfi, int x2, int left, int top, uint8_t ci, int a256) {
    static uint8_t **masks;     /* [g->row]: the glyph's ink as bytes, rows from the line's top */
    const uint8_t *rw;
    uint32_t c4 = ci * 0x01010101u;
    int o, Y, X, fast;
    if (T.pix != g_screen.pix || T.h != 240 || g->y0 < 0) return 0;
    if (g_w200_glyph == 1) {
        uint8_t *m;
        if (a256 < 256) return 0;
        if (!masks) masks = (uint8_t **)xcalloc(sizeof lr_rows, sizeof *masks);
        if (!(m = masks[g->row])) {
            m = masks[g->row] = (uint8_t *)xcalloc((size_t)(g->y0 + g->h) * g->w, 1);
            for (Y = 0; Y < g->h; Y++)
                for (X = 0; X < g->w; X++) m[(g->y0 + Y) * g->w + X] = lr_rows[g->row + Y] >> X & 1;
        }
        if (w200_glyph(m, g->w, g->y0 + g->h, g->w, left, top, ci)) w200_glyph_line(lfi, x2);
        return 0;
    }
    o = w200_text_line(lfi, top, x2) + g->y0;
    rw = lr_rows + g->row;
    fast = a256 >= 256 && left >= 0 && left + (g->w > 4 ? 8 : 4) <= T.w;
    for (Y = 0; Y < g->h; Y++, o++) {
        uint8_t *d;
        if (o < 0) continue;
        if (o >= 200) break;
        d = T.pix + g_w200_map[o] * T.w + left;
        if (fast) {   /* lr_put's pixels, (w & ~m) | (c & m) 4 at a time */
            uint32_t m = lr_nib[rw[Y] & 15], v;
            memcpy(&v, d, 4);
            v = (v & ~m) | (c4 & m);
            memcpy(d, &v, 4);
            if (rw[Y] >> 4) {
                m = lr_nib[rw[Y] >> 4];
                memcpy(&v, d + 4, 4);
                v = (v & ~m) | (c4 & m);
                memcpy(d + 4, &v, 4);
            }
        } else
            for (X = 0; X < g->w; X++)
                if ((rw[Y] >> X & 1) && left + X >= 0 && left + X < T.w) d[X] = a256 >= 256 ? ci : blend_idx(ci, d[X], a256);
    }
    return 1;
}

double text_width(const char *s) {
    Font *f = cur_font();
    int best = 0, w = 0;       /* (sums of whole numbers: the doubles' values exactly, without a conversion and a sum a letter) */
    const char *p = s;
    if (!f) return 0;
    while (*p) {
        int c;
        Glyph *gl;
        if (*p == '\n' || (*p == '#' && (p == s || p[-1] != '\\'))) {
            if (w > best) best = w;
            w = 0;
            p++;
            continue;
        }
        c = utf8_next(&p);
        if (c == '\\' && *p == '#') continue;
        gl = font_glyph(f, c);
        if (gl) w += gl->shift;
    }
    return tx_int_dbl(w > best ? w : best);
}

double text_height(const char *s) {
    Font *f = cur_font();
    int n = 1;
    const char *p;
    if (!f) return 0;
    for (p = s; *p; p++)
        if (*p == '\n' || (*p == '#' && (p == s || p[-1] != '\\'))) n++;
    return (double)n * f->line_h;
}

/* ------------------------------------------------------------ surfaces */
#define MAX_SURF 64
typedef struct Surf { int used; int w, h; uint8_t *pix; } Surf;
static Surf surfs[MAX_SURF];
static uint32_t surf_ser[MAX_SURF], surf_ser_next;     /* dr.c: what a surface holds (a new number at each change) */
uint32_t surface_serial(int id) { return id > 0 && id < MAX_SURF ? surf_ser[id] : 0; }
static int cur_target = -1;

static int surface_create_body(int w, int h);
int surface_create(int w, int h) {
    int r;
    PROF_PUSH(P_SURF);
    r = surface_create_body(w, h);
    PROF_POP();
    return r;
}
static int surface_create_body(int w, int h) {
    int i;
    for (i = 1; i < MAX_SURF; i++)
        if (!surfs[i].used) {
            surfs[i].used = 1;
            surfs[i].w = w;
            surfs[i].h = h;
            surfs[i].pix = (uint8_t *)xcalloc((size_t)w * h, 1);
            surf_ser[i] = ++surf_ser_next;
            return i;
        }
    return -1;
}
void surface_free(int id) {
    if (id > 0 && id < MAX_SURF && surfs[id].used) {
        if (cur_target == id) surface_reset();
        free(surfs[id].pix);
        surfs[id].used = 0;
        surf_ser[id] = ++surf_ser_next;
    }
}
int surface_exists(int id) { return id == 0 || (id > 0 && id < MAX_SURF && surfs[id].used); }
int surface_w(int id) {
    if (id == 0) return 640;
    return (id > 0 && id < MAX_SURF && surfs[id].used) ? surfs[id].w : -1;
}
int surface_h(int id) {
    if (id == 0) return 480;
    return (id > 0 && id < MAX_SURF && surfs[id].used) ? surfs[id].h : -1;
}
static int surface_set_body(int id);
int surface_set(int id) {
    int r;
    PROF_PUSH(P_SURF);
    r = surface_set_body(id);
    PROF_POP();
    return r;
}
static int surface_set_body(int id) {
    if (id <= 0 || id >= MAX_SURF || !surfs[id].used) return 0;
    dr_flush();                 /* (dr.c: the frame is drawn at once from here on) */
    surf_ser[id] = ++surf_ser_next;
    gfx_flush();
    if (cur_target < 0) gfx_push_identity();
    cur_target = id;
    T.pix = surfs[id].pix;
    T.w = surfs[id].w;
    T.h = surfs[id].h;
    gt_gen++;
    g_xs = g_ys = 1;
    g_xo = g_yo = 0;
    return 1;
}
static void surface_reset_body(void);
void surface_reset(void) {
    PROF_PUSH(P_SURF);
    surface_reset_body();
    PROF_POP();
}
static void surface_reset_body(void) {
    if (cur_target < 0) return;
    gfx_flush();
    cur_target = -1;
    T = g_screen;
    gfx_pop_transform();
}
static void surface_draw_body(int id, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha);
void surface_draw(int id, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha) {
    if (g_lcell_on && T.pix == g_screen.pix) lcell_full();
    if (dr_rec && T.pix == g_screen.pix) {
        if (!g_null_render && id > 0 && id < MAX_SURF && surfs[id].used) dr_op_surf(id, x, y, xs, ys, rot, col, alpha);
        return;
    }
    PROF_PUSH(P_SURF);
    surface_draw_body(id, x, y, xs, ys, rot, col, alpha);
    PROF_POP();
}
static void surface_draw_body(int id, double x, double y, double xs, double ys, double rot, uint32_t col, double alpha) {
    if (id == 0 || g_null_render) return;   /* application surface is the screen itself */
    if (id < 0 || id >= MAX_SURF || !surfs[id].used) return;
    blit_image(surfs[id].pix, surfs[id].w, surfs[id].h, 0, 0, 0, 0, surfs[id].w, surfs[id].h,
               x, y, 0, 0, xs, ys, rot, col, alpha, 0);
}
/* copy a region of the screen (room coordinates) or a surface into a new pixel buffer */
uint8_t *grab_region(int surf, double x, double y, int w, int h) {
    uint8_t *p = (uint8_t *)xcalloc((size_t)w * h, 1);
    dr_flush();
    gfx_flush();
    int r, c;
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx, sy;
            uint8_t v = 0;
            if (surf > 0 && surf < MAX_SURF && surfs[surf].used) {
                sx = (int)x + c; sy = (int)y + r;
                if (sx >= 0 && sy >= 0 && sx < surfs[surf].w && sy < surfs[surf].h) v = surfs[surf].pix[sy * surfs[surf].w + sx];
            } else {
                sx = ifloor((x + c + 0.5) * g_xs + g_xo);
                sy = ifloor((y + r + 0.5) * g_ys + g_yo);
                if (sx >= 0 && sy >= 0 && sx < g_screen.w && sy < g_screen.h) v = g_screen.pix[sy * g_screen.w + sx];
            }
            p[r * w + c] = v;
        }
    return p;
}
uint32_t gfx_getpixel(double x, double y) {
    dr_flush();
    gfx_flush();
    int sx = ifloor(x * g_xs + g_xo), sy = ifloor(y * g_ys + g_yo);
    if (sx < 0 || sy < 0 || sx >= T.w || sy >= T.h) return 0;
    return index_col(T.pix[sy * T.w + sx]);
}

void gfx_select_screen(int w, int h) {
    if (w != 320 && !g_fb640) g_fb640 = (uint8_t *)xcalloc(640 * 480, 1);
    g_screen.pix = (w == 320) ? g_fb320 : g_fb640;
    g_screen.w = w;
    g_screen.h = h;
    if (cur_target < 0) T = g_screen;
}
