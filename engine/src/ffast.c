/* ffast.c: the reduced ("fast") picture of the Photoshop Flowey fight for slow PCs.
 *
 * In room_floweyx the 640x480 room is drawn at 320x240 with about 130 sprites a frame, most of
 * them rotated (the 78 pieces of the three pipe rings, the eyes, the mouth, the vines of the
 * attacks) or scaled by a few per cent (the "breathing" body layers).  The exact blitter maps
 * every one of those pixels back through the transform: about a second per frame on a 386DX-40.
 *
 * Here such a sprite is drawn from a pre-transformed copy instead:
 *   - its transform is quantised: the angle to 1/8..1 degree and the scales to 1/32..1/512 (finer
 *     for bigger sprites, so the error stays near a pixel), the position to the nearest pixel;
 *   - the copy is made once at the quantised values (by an integer walk through the image, the
 *     same in every program) and kept as runs of opaque pixels (an LRU cache inside the graphics
 *     budget);
 *   - a draw is then a run copy (with the tint table, or dithered for translucency), or on DOS a
 *     call of the copy's rows turned into machine code (below).
 * Unrotated sprites keep one copy per x scale (snapped to 1:2 when within 2.5 %); their y scale,
 * a flip and a mirror image are applied while copying (rows are picked, runs copied backwards), so
 * the breathing of the body layers stays continuous.  The 62-frame side stalks are drawn with
 * every 8th frame.
 *
 * Only the picture changes.  The Draw events run as before (they hold game logic and random
 * numbers), the same sprites are drawn in the same order, text and shapes are drawn exactly, and
 * nothing here reads or writes game state.  All of it is integer code (no 387 instruction per
 * sprite or pixel in either DOS program), so the DOS programs and the Linux builds draw the same
 * picture.  Off (UNDERTAL.CFG floweyfast=off, F1 menu, -exactflowey): the exact picture.
 */
#include "gm.h"
#include "gfx.h"
#include "plat.h"
#include "prof.h"
#include "fixed.h"
#include "copyrun.h"
/* v << k for a v that may be negative, through unsigned: the same bits as the plain shift, without C's undefined
 * left shift of a negative value (UBSan, the room sweep 2026-11-19) */
static inline int64_t shl64(int64_t v, int k) { return (int64_t)((uint64_t)v << k); }
static inline int32_t shl32(int32_t v, int k) { return (int32_t)((uint32_t)v << k); }

int g_flowey_fast = -1;     /* setting: -1 automatic (on when the fight is drawn at 320x240), 0 off (Exact), 1 on (Fast), 2 Lite,
                             * 3 Plain, 4 386 - each level has what the one before has (tests: >= 2 Lite, >= 3 Plain) */
int g_flowey_low_rows;     /* this fight frame uses 100-row mode Y output */
int g_flowey_half_draw;     /* skip odd screen rows outside a retained body capture */
/* Lite (floweyfast=lite, -liteflowey; an option for slow PCs): the fast picture cut further - the breathing body
 * layers and the TV drawn at one size (their x and y scale within 12 % of 1:2 snapped to it: they stop changing, so
 * the retained frame leaves them alone), the rotations in steps four times coarser (fewer copies), the side stalks
 * with every 16th frame.  As with Fast, only the picture: the same sprites at the same places, the game the same.
 * Plain (floweyfast=plain, -plainflowey): Lite with simpler attacks - fewer pictures of the big animations, sizes in
 * steps of 1/16, coarser angles, the scaled words kept as pictures (gfx.c stc_text), the flytrap and the bombs' blasts
 * held back and drawn on top of the kept body (bg_kind).
 * 386 (floweyfast=386, -386flowey; the fastest): Plain and, for 386 PCs, the gloves turned with spec 024's cheaper
 * numbers (natives.c) and the cuts F386_* below.  What the player dodges is still drawn every frame at its place.
 * (The TV and the book's page columns kept and drawn anew on every 4th drawn frame were tried: putting the kept pixels
 * back costs about what drawing them from their copies does, and the capture more - slower, left out.) */
int g_ffast_active;         /* this frame draws the reduced picture */
int g_ffast_on;             /* this frame (drawn or not) is the fight's with the reduced picture */
int g_flite_exact;          /* -liteexact (test): Lite with the exact game (hit tests, natives as Fast) */
int g_flite_noapprox;       /* -litenoapprox (test): Lite and Plain without the parked eye shots (natives.c) */
int g_f386_off;             /* -no386cut MASK (test): the 386 level without these cuts (F386_*, below) */
/* the 386 level's cuts of the heavy attacks (each one off with -no386cut and its bit) */
#define F386_HOLD 1         /* everything that hurts held back and drawn on top: the body kept in every attack (bg_kind) */
#define F386_FLAME 2        /* the flames and eye shots from their unturned copies at 1:2 too (ffast_sprite_body) */
#define F386_BLAST 4        /* the bombs' blasts drawn whole while they fade, down to 3/8 (ffast_sprite_body) */
#define F386(bit) (g_flowey_fast >= 4 && !g_flite_exact && !(g_f386_off & (bit)))
extern int g_lcell_on;      /* (Lite's cells, below: what a frame drew over the kept picture) */
void lcell_px(int x0, int y0, int x1, int y1);
uint8_t *g_flite_vis;       /* Lite: per object, a body layer that only decorates (ffast_frame) */
int g_ffast_nocover;        /* -nocover (test): draw what a full-screen cover hides */
unsigned long g_st_ffhits, g_st_ffmiss, g_st_ffexact, g_st_ffdda, g_st_ffbytes_max, g_st_ffcovered, g_st_bgkept, g_st_bgreused;
unsigned long g_st_bgwhy[4];   /* kept frames: no picture, its turn, another run, the view moved too far (-debug) */

extern int g_null_render, g_dither_alpha, g_alphablend;
extern uint32_t g_frame;
/* gfx.c */
const uint8_t *gfx_ffast_tint(uint32_t col);
void gfx_ffast_charge(long bytes);
size_t gfx_budget_bytes(void);

/* ------------------------------------------------------------ integer views of doubles */
/* v * 2^16, truncated toward zero, for |v| < 2^15; 0 = cannot (too big, inf, nan) */
static inline __attribute__((always_inline)) int ffx16(double v, int32_t *out) {
    uint64_t b = dbits(v);
    uint32_t hi = (uint32_t)(b >> 32), lo = (uint32_t)b, mh, r;
    int e = (int)((hi >> 20) & 0x7FF), sh;
    if (e >= 1023 + 15) return 0;
    if (e < 1023 - 17) { *out = 0; return 1; }      /* below 2^-17 (zero, subnormal too) */
    /* v = m * 2^(e-1075), m = mh:lo (53 bits); v * 2^16 = m * 2^-sh, 22 <= sh <= 53: in 32-bit
     * halves (a 64-bit shift is a library call or a dozen instructions on a 386) */
    mh = (hi & 0xFFFFFu) | 0x100000u;
    sh = 1059 - e;
    r = sh >= 32 ? mh >> (sh - 32) : (mh << (32 - sh)) | (lo >> sh);
    *out = (hi >> 31) ? -(int32_t)r : (int32_t)r;
    return 1;
}
static inline int32_t rnd16(int32_t v) { return (v + 32768) >> 16; }  /* round half up to an integer */

/* ------------------------------------------------------------ the cache of transformed copies */
typedef struct XEnt {
    struct XEnt *hnext, *lprev, *lnext;
    int gid;
    int32_t ka, kx, ky, kq, kox, koy;   /* key: angle (1/8 degree, -1 = unrotated), scales (1/kq), origin (1/4) */
    uint32_t col;                       /* and the tint the pixels have (0xFFFFFF: none) */
    uint32_t used;                      /* frame last drawn */
    uint32_t keepk;                     /* the background composite's kept picture it was last drawn in (0: none) */
    int w, h, ax, ay;                   /* box; the origin's pixel corner inside it */
    uint32_t bytes;                     /* allocated */
    uint32_t acct;                      /* counted against the cache's size: the same on every platform */
    void *jc[2];                        /* the rows as machine code, plain and mirrored (DOS) */
    uint16_t nd[2];                     /* draws that could have used them */
    int tr;                             /* in trans[] at tr - 1 (a vine's or a flame's: freed soon after its last use) */
    uint32_t *roff;                     /* h + 1: first run of each row */
    uint32_t *poff;                     /* h: first pixel of each row */
    uint16_t *runs;                     /* x, length */
    uint8_t *pix;
} XEnt;
#define NBUCK 1024
static XEnt *buck[NBUCK];
static XEnt lru = {0};                  /* list head: lnext = most recent */
static uint32_t ent_bytes, ent_n;
static int cache_room = -1;

static unsigned hkey(int gid, int32_t ka, int32_t kx, int32_t ky, uint32_t col) {
    return ((unsigned)gid * 2654435761u ^ (unsigned)ka * 40503u ^ (unsigned)kx * 9973u ^ (unsigned)ky * 30011u ^ col * 7u) >> 6 & (NBUCK - 1);
}
static void lru_unlink(XEnt *e) { e->lprev->lnext = e->lnext; e->lnext->lprev = e->lprev; }
/* The copies of the attacks' vines and flames: each used for a second or so, then never again; they are given back 16
 * frames after their last use instead of filling the cache (and an 8 MB PC's memory, which then drops images that have
 * to be read again) until the oldest copies go. */
#define NTRANS 256
static XEnt *trans[NTRANS];
static int ntrans;
static void trans_del(XEnt *e) {
    int k = e->tr - 1;
    if (k < 0 || k >= ntrans || trans[k] != e) return;
    trans[k] = trans[--ntrans];
    trans[k]->tr = k + 1;
    e->tr = 0;
}
static void lru_front(XEnt *e) { e->lnext = lru.lnext; e->lprev = &lru; lru.lnext->lprev = e; lru.lnext = e; }
static void jit_free(XEnt *e, int v);
static void ent_free(XEnt *e) {
    XEnt **pp = &buck[hkey(e->gid, e->ka, e->kx, e->ky, e->col)];
    while (*pp && *pp != e) pp = &(*pp)->hnext;
    if (*pp) *pp = e->hnext;
    lru_unlink(e);
    if (e->tr) trans_del(e);
    jit_free(e, 0);
    jit_free(e, 1);
    ent_bytes -= e->acct;
    ent_n--;
    gfx_ffast_charge(-(long)e->bytes);
    free(e);
}
static uint8_t *tmp;
static size_t tmpcap;
/* make: per row of the scratch box the columns dda_draw wrote, [lo, hi) (every one of them, the transparent ones as 0;
 * the rest of the box is not written, nor read), then the row's first and last opaque column; NULL: dda_draw draws */
static int16_t *dd_rows;
static int16_t *tmprows;
static uint16_t *mk_run;                /* make: the scratch box's opaque runs (column, length), by row from mk_rs */
static uint32_t mk_cap, mk_rs[1025];
static const uint8_t **dd_rp;           /* dda_draw: the image's rows */
static int dd_rpcap;
void ffast_flush(void) {
    if (!lru.lnext) { lru.lnext = lru.lprev = &lru; return; }
    while (lru.lprev != &lru) ent_free(lru.lprev);
    free(tmp);
    tmp = NULL;
    tmpcap = 0;
    free(tmprows);
    tmprows = NULL;
    free(mk_run);
    mk_run = NULL;
    mk_cap = 0;
    free((void *)dd_rp);
    dd_rp = NULL;
    dd_rpcap = 0;
}
/* The cache's size: the same on every PC with 8 MB or more (the graphics budget is then 1.3 MB or
 * more, and the full-size images are needed only to make new copies), so which sprites are drawn
 * from copies, and the picture, do not depend on the memory.  Smaller budgets get a smaller share. */
#define CACHE_KB 768
/* a copy's header as counted (its size in memory differs between 16-, 32- and 64-bit programs) */
#define XENT_ACCT 100
static uint32_t cache_cap(void) {
    size_t b = gfx_budget_bytes() / 5 * 3;
    if (b > CACHE_KB * 1024u) b = CACHE_KB * 1024u;
    if (b < 128u * 1024) b = 128u * 1024;
    return (uint32_t)b;
}

/* A copy is made only for a transform asked for twice within 64 frames: what changes every frame
 * (the TV's static jitters in size, a vine grows) is drawn exactly and does not push out the
 * copies that are used again (the pipes cycle through their sizes, the stalks through frames). */
#define NREC 1024
/* (allocated in the fight and given back after it: 36 KB an 8 MB PC needs for its caches the rest of the game) */
static struct FRec { int32_t gid, ka, kx, ky, kq, kox, koy; uint32_t col, frame; } *rec;
static int asked_before(int gid, int32_t ka, int32_t kx, int32_t ky, int32_t kq, int32_t kox, int32_t koy, uint32_t col) {
    unsigned h = (hkey(gid, ka, kx, ky, col) ^ (unsigned)kox * 7u ^ (unsigned)koy * 13u) & (NREC - 1);
    if (!rec) rec = (struct FRec *)xcalloc(NREC, sizeof *rec);
    int hit = rec[h].gid == gid && rec[h].ka == ka && rec[h].kx == kx && rec[h].ky == ky && rec[h].kq == kq &&
              rec[h].kox == kox && rec[h].koy == koy && rec[h].col == col && g_frame - rec[h].frame <= 64 && rec[h].frame;
    rec[h].gid = gid; rec[h].ka = ka; rec[h].kx = kx; rec[h].ky = ky; rec[h].kq = kq; rec[h].kox = kox; rec[h].koy = koy;
    rec[h].col = col;
    rec[h].frame = g_frame ? g_frame : 1;
    return hit;
}

static XEnt *find(int gid, int32_t ka, int32_t kx, int32_t ky, int32_t kq, int32_t kox, int32_t koy, uint32_t col) {
    XEnt *e;
    for (e = buck[hkey(gid, ka, kx, ky, col)]; e; e = e->hnext)
        if (e->gid == gid && e->ka == ka && e->kx == kx && e->ky == ky && e->kq == kq && e->kox == kox && e->koy == koy &&
            e->col == col)
            return e;
    return NULL;
}
static uint32_t bg_keep_serial;         /* kept pictures of the background composite so far (below) */
static int bg_mode, bg_state;           /* (the composite, below) */
static void insert(XEnt *e) {
    unsigned hb;
    /* room for it: oldest copies out - but not those of the body in the last two kept pictures: the
     * body is drawn on a few frames only (the composite copies it back on the others), while what
     * passes by (the vines of an attack, each at its own angle) is drawn every frame and would push
     * the body's copies out, each one an image to read and unpack again */
    while (ent_n && ent_bytes + e->acct > cache_cap()) {
        XEnt *v = lru.lprev;
        /* (Lite: the body is drawn again only rarely - its copies are not kept back; the room goes to the images of
         * the TV and the bullets, which an 8 MB PC otherwise read from the disk again and again) */
        if (g_flowey_fast < 2 || g_flite_exact)
            while (v != &lru && v->keepk && bg_keep_serial - v->keepk <= 1) v = v->lprev;
        ent_free(v != &lru ? v : lru.lprev);
    }
    hb = hkey(e->gid, e->ka, e->kx, e->ky, e->col);
    e->hnext = buck[hb];
    buck[hb] = e;
    lru_front(e);
    ent_bytes += e->acct;
    ent_n++;
    if (ent_bytes > g_st_ffbytes_max) g_st_ffbytes_max = ent_bytes;
    gfx_ffast_charge((long)e->bytes);
}
/* a copy of w with its pixels through a tint table */
static XEnt *clone_tint(const XEnt *w, uint32_t col, const uint8_t *lut) {
    XEnt *e = (XEnt *)xmalloc(w->bytes);
    uint32_t n = w->poff[w->h - 1] + 0, i;
    memcpy(e, w, w->bytes);
    e->jc[0] = e->jc[1] = NULL;
    e->tr = 0;
    e->nd[0] = e->nd[1] = 0;
    e->roff = (uint32_t *)(e + 1);
    e->poff = e->roff + e->h + 1;
    e->runs = (uint16_t *)(e->poff + e->h);
    e->pix = (uint8_t *)(e->runs + 2 * e->roff[e->h]);
    /* the pixel count: the last row's first pixel plus its run lengths */
    {
        uint32_t k;
        for (k = w->roff[w->h - 1]; k < w->roff[w->h]; k++) n += w->runs[2 * k + 1];
    }
    for (i = 0; i < n; i++) e->pix[i] = lut[w->pix[i]];
    e->col = col;
    insert(e);
    return e;
}

/* make the copy: the stored image (w x h at tx, ty) with the quantised transform, its origin at an
 * integer point of a scratch box, drawn by the integer walk below (the same in every program, and
 * no 387 code: on a real 386 the exact blitter's rotation costs some 150 clocks a pixel with a
 * 387); then cut to its opaque runs */
static void sincos8(int ka, int32_t *c, int32_t *s);
static int dda_draw(Target *dt, int gid, int32_t fx, int32_t fy, int ka, int32_t sxe, int32_t sye, int32_t fox, int32_t foy,
                    const uint8_t *lut, int thr);
static XEnt *make(int gid, int32_t ka, int32_t kx, int32_t ky, int32_t kq, int32_t kox, int32_t koy) {
    Gfx *g = &G.gfx[gid];
    int32_t sxe = (int32_t)(shl64(kx, 16) / kq), sye = (int32_t)(shl64(ky, 16) / kq);
    int32_t fox = kox * 16384, foy = koy * 16384, c16, s16;
    int64_t minx = 0, maxx = 0, miny = 0, maxy = 0;
    int k, bw, bh, ax, ay, r, x0 = 1 << 30, x1 = -1, y0 = 1 << 30, y1 = -1;
    uint32_t nruns = 0, npix = 0, bytes, acct;
    Target dst;
    XEnt *e;
    if (!gfx_pixels(gid)) return NULL;
    sincos8(ka < 0 ? 0 : ka, &c16, &s16);
    /* the corners relative to the origin, in 1/65536 (as dda_draw finds them) */
    for (k = 0; k < 4; k++) {
        int64_t lu = (int64_t)(k & 1 ? g->tx + g->w : g->tx) * 65536 - fox, lv = (int64_t)(k & 2 ? g->ty + g->h : g->ty) * 65536 - foy;
        int64_t su = (lu * sxe) >> 16, sv = (lv * sye) >> 16;
        int64_t px = (c16 * su + s16 * sv) >> 16, py = (-s16 * su + c16 * sv) >> 16;
        if (!k || px < minx) minx = px;
        if (!k || px > maxx) maxx = px;
        if (!k || py < miny) miny = py;
        if (!k || py > maxy) maxy = py;
    }
    /* integer box with two pixels of slack; the origin at (ax, ay) */
    ax = 2 - (int)(minx >> 16);
    ay = 2 - (int)(miny >> 16);
    bw = ax + (int)((maxx + 65535) >> 16) + 3;
    bh = ay + (int)((maxy + 65535) >> 16) + 3;
    if (bw <= 0 || bh <= 0 || bw > 1024 || bh > 1024) return NULL;
    if ((size_t)bw * bh > tmpcap) {
        tmpcap = (size_t)bw * bh;
        tmp = (uint8_t *)xrealloc(tmp, tmpcap);
    }
    if (!tmprows) tmprows = (int16_t *)xmalloc(sizeof(int16_t) * 2 * 1024);
    /* (no clearing of the box: dda_draw writes every column of a row it walks, and only those are read) */
    memset(tmprows, 0, sizeof(int16_t) * 2 * bh);
    dst.pix = tmp;
    dst.w = bw;
    dst.h = bh;
    dd_rows = tmprows;
    k = dda_draw(&dst, gid, shl32(ax, 16), shl32(ay, 16), ka < 0 ? 0 : ka, sxe, sye, fox, foy, NULL, 16);
    dd_rows = NULL;
    if (!k) return NULL;
    /* the opaque runs of each row, found once (four bytes at a time over the long transparent and opaque stretches:
     * on a 386 a byte tested in a loop is ~12 clocks, and the box was tested twice - to count, then to copy) and kept
     * in mk_run as absolute columns; then the copy's pixels by run */
    {
        uint32_t nr = 0;
        for (r = 0; r < bh; r++) {
            const uint8_t *p = tmp + (size_t)r * bw;
            int c = tmprows[2 * r], ce = tmprows[2 * r + 1];
            uint32_t r1st = nr;
            mk_rs[r] = nr;
            while (c < ce) {
                uint32_t v;
                int st;
                while (c + 4 <= ce && (memcpy(&v, p + c, 4), v == 0)) c += 4;
                while (c < ce && !p[c]) c++;
                if (c >= ce) break;
                st = c;
                while (c + 4 <= ce && (memcpy(&v, p + c, 4), !((v - 0x01010101u) & ~v & 0x80808080u))) c += 4;
                while (c < ce && p[c]) c++;
                if (2 * nr + 2 > mk_cap) {
                    mk_cap = mk_cap ? 2 * mk_cap : 8192;
                    mk_run = (uint16_t *)xrealloc(mk_run, sizeof(uint16_t) * mk_cap);
                }
                mk_run[2 * nr] = (uint16_t)st;
                mk_run[2 * nr + 1] = (uint16_t)(c - st);
                nr++;
                npix += (uint32_t)(c - st);
            }
            if (nr > r1st) {
                if (r < y0) y0 = r;
                y1 = r;
                if (mk_run[2 * r1st] < x0) x0 = mk_run[2 * r1st];
                if (mk_run[2 * (nr - 1)] + mk_run[2 * (nr - 1) + 1] - 1 > x1) x1 = mk_run[2 * (nr - 1)] + mk_run[2 * (nr - 1) + 1] - 1;
            }
        }
        mk_rs[bh] = nr;
        if (y1 < 0) { x0 = y0 = 0; x1 = y1 = -1; nr = 0; }
        else nruns = mk_rs[y1 + 1] - mk_rs[y0];
    }
    {
        int h = y1 - y0 + 1, w = x1 - x0 + 1;
        uint32_t kr = 0, kp = 0;
        acct = (uint32_t)(sizeof(uint32_t) * (2 * h + 1) + sizeof(uint16_t) * 2 * nruns + npix);
        bytes = (uint32_t)sizeof(XEnt) + acct;
        bytes = (bytes + 3) & ~3u;
        acct = (XENT_ACCT + acct + 3) & ~3u;
        e = (XEnt *)xmalloc(bytes);
        memset(e, 0, sizeof *e);
        e->roff = (uint32_t *)(e + 1);
        e->poff = e->roff + h + 1;
        e->runs = (uint16_t *)(e->poff + h);
        e->pix = (uint8_t *)(e->runs + 2 * nruns);
        e->w = w;
        e->h = h;
        e->ax = ax - x0;
        e->ay = ay - y0;
        for (r = 0; r < h; r++) {
            const uint8_t *p = tmp + (size_t)(r + y0) * bw;
            uint32_t k, k1 = mk_rs[r + y0 + 1];
            e->roff[r] = kr;
            e->poff[r] = kp;
            for (k = mk_rs[r + y0]; k < k1; k++) {
                int st = mk_run[2 * k], n = mk_run[2 * k + 1];
                copy_run(e->pix + kp, p + st, n);
                kp += (uint32_t)n;
                e->runs[2 * kr] = (uint16_t)(st - x0);
                e->runs[2 * kr + 1] = (uint16_t)n;
                kr++;
            }
        }
        e->roff[h] = kr;
    }
    e->gid = gid;
    e->ka = ka; e->kx = kx; e->ky = ky; e->kq = kq; e->kox = kox; e->koy = koy;
    e->col = 0xFFFFFF;
    e->bytes = bytes;
    e->acct = acct;
    insert(e);
    return e;
}

/* ------------------------------------------------------------ drawing a copy */
static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

/* one run: n pixels from s to d (s backwards when rev), as mode says */
static inline void put_run(uint8_t *d, const uint8_t *s, int n, int rev, const uint8_t *lut, int thr, int dx, int row) {
    int q;
    if (thr < 16) {
        const uint8_t *br = bayer[row & 3];
        for (q = 0; q < n; q++) {
            if (br[(dx + q) & 3] < thr) {
                uint8_t p = rev ? s[-q] : s[q];
                d[q] = lut ? lut[p] : p;
            }
        }
        return;
    }
    if (rev) {
        if (lut) for (q = 0; q < n; q++) d[q] = lut[s[-q]];
        else {
            /* backwards copy, four bytes at a time when long */
            for (q = 0; q + 4 <= n; q += 4) {
                uint32_t v;
                memcpy(&v, s - q - 3, 4);
                v = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
                memcpy(d + q, &v, 4);
            }
            for (; q < n; q++) d[q] = s[-q];
        }
        return;
    }
    if (lut) for (q = 0; q < n; q++) d[q] = lut[s[q]];
    else copy_run(d, s, n);
}

/* row j of e at screen row r: entry column i goes to screen column c0 + i (or c0 + w - 1 - i when
 * mirrored), clipped to the target */
static inline void put_row(const XEnt *e, int j, int r, int c0, int mir, const uint8_t *lut, int thr) {
    uint8_t *drow = T.pix + (size_t)r * T.w;
    uint32_t k = e->roff[j], k1 = e->roff[j + 1];
    const uint8_t *p = e->pix + e->poff[j];
    for (; k < k1; k++) {
        int x = e->runs[2 * k], n = e->runs[2 * k + 1];
        if (!mir) {
            int a = c0 + x, b = a + n, skip = 0;
            if (a < 0) { skip = -a; a = 0; }
            if (b > T.w) b = T.w;
            if (b > a) put_run(drow + a, p + skip, b - a, 0, lut, thr, a, r);
        } else {
            /* entry columns x .. x+n-1 land on screen columns c0+w-1-x down to c0+w-n-x */
            int hi = c0 + e->w - 1 - x, lo = hi - n + 1, skip = 0;
            if (hi >= T.w) { skip = hi - (T.w - 1); hi = T.w - 1; }
            if (lo < 0) lo = 0;
            /* screen column hi shows entry pixel x + skip; going left the entry index grows */
            if (hi >= lo) put_run(drow + lo, p + skip + (hi - lo), hi - lo + 1, 1, lut, thr, lo, r);
        }
        p += n;
    }
}

/* row j of e at screen row r, its columns ilo..ihi only (not mirrored) */
static void put_span(const XEnt *e, int j, int r, int c0, int ilo, int ihi, const uint8_t *lut, int thr) {
    uint8_t *drow = T.pix + (size_t)r * T.w;
    uint32_t k = e->roff[j], k1 = e->roff[j + 1];
    const uint8_t *p = e->pix + e->poff[j];
    int lo = c0 + ilo, hi = c0 + ihi + 1;
    if (lo < 0) lo = 0;
    if (hi > T.w) hi = T.w;
    for (; k < k1; k++) {
        int x = e->runs[2 * k], n = e->runs[2 * k + 1];
        int a = c0 + x, b = a + n, skip = 0;
        if (a < lo) { skip = lo - a; a = lo; }
        if (b > hi) b = hi;
        if (b > a) put_run(drow + a, p + skip, b - a, 0, lut, thr, a, r);
        p += n;
    }
}
static inline int32_t fdiv32(int32_t a, int32_t b) { int32_t q = a / b; if ((a % b) && ((a < 0) != (b < 0))) q--; return q; }
static inline int32_t cdiv32(int32_t a, int32_t b) { int32_t q = a / b; if ((a % b) && ((a < 0) == (b < 0))) q++; return q; }
static void sincos8(int ka, int32_t *c, int32_t *s);
/* a rotated copy (its origin at column c0, row r0) cut across its axis: a pixel whose centre lies less than L16
 * (1/65536 pixel) from the origin along the axis is left out.  The copy's pixel (i, j) has its centre at
 * (i + 1/2 - ax, j + 1/2 - ay) from the origin, at su = c dx - s dy along the axis (make: x = c su + s sv). */
static void put_cut(const XEnt *e, int c0, int r0, int ka, int32_t L16, const uint8_t *lut, int thr) {
    int32_t c, s, bnd, step;
    int j = r0 < 0 ? -r0 : 0, ac;
    sincos8(ka, &c, &s);
    ac = c < 0 ? -c : c;
    if (ac < 4096) {
        /* (an axis within 4 degrees of vertical: a row is either kept or not) */
        for (; j < e->h && r0 + j < T.h; j++) {
            int32_t Q = 2 * L16 + s * (2 * j + 1 - 2 * e->ay);
            if (Q > 0) continue;
            put_span(e, j, r0 + j, c0, 0, e->w - 1, lut, thr);
        }
        return;
    }
    /* the boundary column i = (Q / c - 1) / 2 + ax in 1/256, stepped per row by s / c (no division per row) */
    {
        int32_t Q = 2 * L16 + s * (2 * j + 1 - 2 * e->ay);
        bnd = (int32_t)((((int64_t)Q << 8) / c - 256) / 2) + (e->ax << 8);
        step = (int32_t)(((int64_t)s << 8) / c);
    }
    for (; j < e->h && r0 + j < T.h; j++, bnd += step) {
        int ilo = 0, ihi = e->w - 1;
        if (c > 0) ilo = (bnd + 255) >> 8;
        else ihi = bnd >> 8;
        if (ilo < 0) ilo = 0;
        if (ihi > e->w - 1) ihi = e->w - 1;
        if (ihi >= ilo) put_span(e, j, r0 + j, c0, ilo, ihi, lut, thr);
    }
}

/* the four bytes of v in reverse order (a 386 has no bswap: two byte swaps and a rotation) */
static inline uint32_t rev4(uint32_t v) {
#if defined(__i386__)
    __asm__("xchgb %b0, %h0\n\trorl $16, %0\n\txchgb %b0, %h0" : "+Q"(v));
    return v;
#else
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
#endif
}
/* m pixels from s (going right) to d (going left from d) */
static inline void copy_rev(uint8_t *d, const uint8_t *s, int m) {
    for (; m >= 4; m -= 4, d -= 4, s += 4) {
        uint32_t v;
        memcpy(&v, s, 4);
        v = rev4(v);
        memcpy(d - 3, &v, 4);
    }
    for (; m > 0; m--) *d-- = *s++;
}

/* rows that reach past the left or right edge, without translucency: each run clipped */
static void put_row_clip(const XEnt *e, int j, uint8_t *drow, int c0, int mir, const uint8_t *lut) {
    uint32_t k = e->roff[j], k1 = e->roff[j + 1];
    const uint8_t *p = e->pix + e->poff[j];
    const uint16_t *ru = e->runs + 2 * k;
    int tw = T.w;
    for (; k < k1; k++, ru += 2) {
        int x = ru[0], n = ru[1];
        if (!mir) {
            int a = c0 + x, b = a + n, skip = 0;
            if (a < 0) { skip = -a; a = 0; }
            if (b > tw) b = tw;
            if (b > a) {
                const uint8_t *s = p + skip;
                uint8_t *d = drow + a;
                int m = b - a;
                if (lut) for (; m > 0; m--) *d++ = lut[*s++];
                else copy_run(d, s, m);
            }
        } else {
            int hi = c0 + e->w - 1 - x, lo = hi - n + 1, skip = 0;
            if (hi >= tw) { skip = hi - (tw - 1); hi = tw - 1; }
            if (lo < 0) lo = 0;
            if (hi >= lo) {
                /* screen column hi shows run pixel skip; going left the run index grows */
                const uint8_t *s = p + skip;
                uint8_t *d = drow + hi;
                int m = hi - lo + 1;
                if (lut) for (; m > 0; m--) *d-- = lut[*s++];
                else copy_rev(d, s, m);
            }
        }
        p += n;
    }
}

/* the common cases on their own: a copy whose columns are all on the screen, without translucency */
static inline __attribute__((always_inline)) void put_row_fwd(const XEnt *e, int j, uint8_t *d, const uint8_t *lut) {
    uint32_t k = e->roff[j], k1 = e->roff[j + 1];
    const uint8_t *p = e->pix + e->poff[j];
    const uint16_t *ru = e->runs + 2 * k;
    if (!lut) {
        for (; k < k1; k++, ru += 2) { int n = ru[1]; copy_run(d + ru[0], p, n); p += n; }
        return;
    }
    for (; k < k1; k++, ru += 2) {
        uint8_t *q = d + ru[0];
        int n = ru[1];
        for (; n >= 4; n -= 4, q += 4, p += 4) { q[0] = lut[p[0]]; q[1] = lut[p[1]]; q[2] = lut[p[2]]; q[3] = lut[p[3]]; }
        for (; n > 0; n--) *q++ = lut[*p++];
    }
}
/* mirrored: entry column i at d[w - 1 - i] */
static inline __attribute__((always_inline)) void put_row_rev(const XEnt *e, int j, uint8_t *d, const uint8_t *lut) {
    uint32_t k = e->roff[j], k1 = e->roff[j + 1];
    const uint8_t *p = e->pix + e->poff[j];
    const uint16_t *ru = e->runs + 2 * k;
    uint8_t *dend = d + e->w - 1;
    for (; k < k1; k++, ru += 2) {
        uint8_t *q = dend - ru[0];         /* the run's first pixel; the rest go left */
        int n = ru[1];
        if (lut) {
            for (; n >= 4; n -= 4, q -= 4, p += 4) { q[0] = lut[p[0]]; q[-1] = lut[p[1]]; q[-2] = lut[p[2]]; q[-3] = lut[p[3]]; }
            for (; n > 0; n--) *q-- = lut[*p++];
        } else {
            copy_rev(q, p, n);
            p += n;
        }
    }
}

/* ------------------------------------------------------------ copies as machine code (DOS)
 * A run copy costs some 30 instructions a run and 25 a row besides the pixels, and the fight's
 * copies are mostly short runs (the 78 small pieces of the pipe rings are a run or two a row): on a
 * 386 that is most of the time.  So a copy drawn again and again has its rows turned into x86 code
 * that stores the pixels as immediate values (a "compiled sprite": one instruction per 4 pixels,
 * nothing read), and a row is then a call.  The same pixels are written as by the run copy, so the
 * picture does not depend on it (the Linux builds use the run copy).  The code is kept for the
 * copies drawn most recently, within JIT_KB. */
#if !defined(FFAST_NO_JIT) && (defined(__DJGPP__) || (defined(__i386__) && defined(__linux__)))
#define FF_JIT 1
#else
#define FF_JIT 0
#endif
unsigned long g_st_ffjrows, g_st_ffjmade, g_st_ffjbytes_max;
#if FF_JIT
#if defined(__linux__)
#include <sys/mman.h>
#endif
#define JIT_KB 192
typedef struct JCode {
    uint32_t bytes;                     /* the block's size */
    uint32_t off[1];                    /* h: each row's code, from the start of the block */
} JCode;
typedef void (__attribute__((regparm(1))) *JRow)(uint8_t *);
static uint32_t jit_bytes, jit_frame, jit_frame_bytes;
static void *jit_alloc(uint32_t n) {
#if defined(__linux__)
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
#else
    return malloc(n);       /* DJGPP: the code segment covers the same memory as the data segment */
#endif
}
static void jit_release(JCode *c) {
#if defined(__linux__)
    munmap(c, c->bytes);
#else
    free(c);
#endif
}
static void jit_free(XEnt *e, int v) {
    JCode *c = (JCode *)e->jc[v];
    if (!c) return;
    jit_bytes -= c->bytes;
    gfx_ffast_charge(-(long)c->bytes);
    jit_release(c);
    e->jc[v] = NULL;
    e->nd[v] = 0;
}
/* the stores of n pixels b at byte off of the row (the code's eax: the row + 128, so that offsets
 * 0..255 fit a byte); size only when o is NULL */
static uint32_t jit_span(uint8_t *o, int off, const uint8_t *b, int n) {
    uint32_t len = 0;
    while (n > 0) {
        int sz = n >= 4 ? 4 : n >= 2 ? 2 : 1, d = off - 128, sh = d >= -128 && d <= 127;
        uint32_t k = (sz == 2) + 2 + (sh ? 1 : 4) + sz;
        if (o) {
            uint8_t *q = o + len;
            if (sz == 2) *q++ = 0x66;                       /* operand size: 16 bits */
            *q++ = sz == 1 ? 0xC6 : 0xC7;                   /* mov r/m, imm */
            *q++ = sh ? 0x40 : 0x80;                        /* [eax + disp8] / [eax + disp32] */
            if (sh) *q++ = (uint8_t)d;
            else { q[0] = (uint8_t)d; q[1] = (uint8_t)(d >> 8); q[2] = (uint8_t)(d >> 16); q[3] = (uint8_t)(d >> 24); q += 4; }
            memcpy(q, b, (size_t)sz);
        }
        len += k;
        off += sz;
        b += sz;
        n -= sz;
    }
    return len;
}
/* row j's code (mirrored: copy column i at row byte w - 1 - i), ending in ret */
static uint32_t jit_row(uint8_t *o, const XEnt *e, int j, int mir) {
    uint32_t k = e->roff[j], k1 = e->roff[j + 1], len = 0;
    const uint8_t *p = e->pix + e->poff[j];
    uint8_t rb[1024];
    for (; k < k1; k++) {
        int x = e->runs[2 * k], n = e->runs[2 * k + 1];
        if (!mir) len += jit_span(o ? o + len : NULL, x, p, n);
        else {
            int t;
            for (t = 0; t < n; t++) rb[t] = p[n - 1 - t];
            len += jit_span(o ? o + len : NULL, e->w - x - n, rb, n);
        }
        p += n;
    }
    if (o) o[len] = 0xC3;                                   /* ret */
    return len + 1;
}
static JCode *jit_make(XEnt *e, int mir) {
    uint32_t hdr = (uint32_t)(sizeof(uint32_t) * (1 + e->h)), n = hdr, o;
    JCode *c;
    XEnt *x;
    int j;
    if (e->w > 1024) return NULL;
    for (j = 0; j < e->h; j++) n += jit_row(NULL, e, j, mir);
    n = (n + 15) & ~15u;
    if (n > JIT_KB * 1024u / 4) return NULL;
    /* room: the code of the copies drawn longest ago, but not of those drawn in the last 8 frames */
    for (x = lru.lprev; jit_bytes + n > JIT_KB * 1024u && x != &lru && g_frame - x->used > 8; x = x->lprev) {
        jit_free(x, 0);
        jit_free(x, 1);
    }
    if (jit_bytes + n > JIT_KB * 1024u) return NULL;
    c = (JCode *)jit_alloc(n);
    if (!c) return NULL;
    c->bytes = n;
    for (j = 0, o = hdr; j < e->h; j++) {
        c->off[j] = o;
        o += jit_row((uint8_t *)c + o, e, j, mir);
    }
    jit_bytes += n;
    jit_frame_bytes += n;
    gfx_ffast_charge((long)n);
    if (jit_bytes > g_st_ffjbytes_max) g_st_ffjbytes_max = jit_bytes;
    g_st_ffjmade++;
    return c;
}
/* the code for drawing e (mirrored or not) without a tint table: made when it is drawn for the
 * fourth time with gaps of at most 8 frames (gap: frames since its last draw), up to 24 KB of code
 * a frame */
static const JCode *jit_for(XEnt *e, int mir, const uint8_t *lut, uint32_t gap) {
    if (lut) return NULL;
    if (e->jc[mir]) return (const JCode *)e->jc[mir];
    if (gap > 8) e->nd[mir] = 0;
    if (e->nd[mir] < 0xFFFF) e->nd[mir]++;
    if (e->nd[mir] < 4) return NULL;
    if (jit_frame != g_frame) { jit_frame = g_frame; jit_frame_bytes = 0; }
    if (jit_frame_bytes >= 24 * 1024u) return NULL;
    e->jc[mir] = jit_make(e, mir);
    if (!e->jc[mir]) e->nd[mir] = 0;                       /* no room: not before four more draws */
    return (const JCode *)e->jc[mir];
}
/* row j of e by its code on screen row drow, the copy's column 0 at c0.  A row that reaches past
 * the left or right edge by a little is drawn whole: the bytes its code stores beyond the row (the
 * ends of the rows above and below) are saved first and put back.  0: not drawn (the run copy
 * does it) */
static uint8_t jsave[2][64];
/* row j's code, p: the row's column 0 on the screen + 128 */
static inline __attribute__((always_inline)) void jit_call(const JCode *c, int j, uint8_t *p) {
    ((JRow)(void *)((const uint8_t *)c + c->off[j]))(p);
}
static int jit_edge(const JCode *c, const XEnt *e, int j, uint8_t *drow, int c0, int mir) {
    uint32_t k = e->roff[j], k1 = e->roff[j + 1];
    int lo, hi, nl, nr;
    size_t ro;
    uint8_t *p = (uint8_t *)((uintptr_t)drow + c0 + 128);
    if (k == k1) return 1;
    lo = e->runs[2 * k];
    hi = e->runs[2 * (k1 - 1)] + e->runs[2 * (k1 - 1) + 1];
    if (mir) { int t = e->w - hi; hi = e->w - lo; lo = t; }
    lo += c0;
    hi += c0;                       /* the row's pixels: screen columns lo .. hi - 1 */
    if (lo >= 0 && hi <= T.w) { jit_call(c, j, p); g_st_ffjrows++; return 1; }
    if (hi <= 0 || lo >= T.w) return 1;                      /* all off the screen */
    nl = lo < 0 ? -lo : 0;
    nr = hi > T.w ? hi - T.w : 0;
    ro = (size_t)(drow - T.pix);
    if (nl > 64 || nr > 64 || ro < (size_t)nl || ro + T.w + nr > (size_t)T.w * T.h) return 0;
    if (nl) copy_run(jsave[0], drow - nl, nl);
    if (nr) copy_run(jsave[1], drow + T.w, nr);
    jit_call(c, j, p);
    if (nl) copy_run(drow - nl, jsave[0], nl);
    if (nr) copy_run(drow + T.w, jsave[1], nr);
    g_st_ffjrows++;
    return 1;
}
#else
typedef struct JCode JCode;
static void jit_free(XEnt *e, int v) { (void)e; (void)v; }
#endif

/* ------------------------------------------------------------ the entry point */
static int sidestalk = -2;
/* The vine attack's vines (obj_gigavine) grow from their base for about 12 frames (image_xscale 0.1 to 1), each at its
 * own angle: every frame was a new transform, walked pixel by pixel.  Here a vine is drawn from one copy at its full
 * length, made the first time it is seen (-texvines; normally Fast and Lite draw a flat band, flat_vine); while it grows, that copy slides out of its base instead (moved back along
 * its axis by what it lacks, the part behind the base left out: the tip leads, as when it stretches, and the base is
 * behind Flowey's mouth).  Lite: the vine at its full length from its first visible frame.  The flames of the flamethrowers (obj_floweyx_flame) home in on the heart,
 * so their angle changes every frame: their angles go in steps of 4 degrees (Lite: drawn unrotated), their copies
 * made at once.  Only the picture: their hit boxes are the game's. */
static int vine_spr = -2, flame_spr = -2, eyeshot_spr = -2;
int g_ffast_novine;                   /* -novinecut (test): the vines and flames as before */
int g_ffast_texvine;                  /* -texvines (test): Fast draws the vines with their texture, sliding out */
/* Fast and Lite: a vine as one flat band - its image's average colour, between the rows where it is mostly solid - turned to its
 * angle and drawn as a polygon (its tint and its fade as the sprite's): no copies, no image kept in memory */
static int flat_gid = -1, flat_v0, flat_v1;
static uint32_t flat_col;
static int flat_vine(int gid, double x, double y, double ox, double oy, double xs, double ys, double rot, uint32_t col, double alpha) {
    Gfx *g = &G.gfx[gid];
    double u0, u1, v0, v1, c, s, px[4], py[4];
    uint32_t r, gg, b;
    if (flat_gid != gid) {
        const uint8_t *p = gfx_pixels(gid);
        long sr = 0, sg = 0, sb = 0, n = 0, rmax = 0, *rc;
        int i, j;
        if (!p || g->w <= 0 || g->h <= 0) return 0;
        rc = (long *)xcalloc((size_t)g->h, sizeof(long));
        for (j = 0; j < g->h; j++)
            for (i = 0; i < g->w; i++) {
                uint32_t q;
                if (!p[(size_t)j * g->w + i]) continue;
                q = index_col(p[(size_t)j * g->w + i]);
                sr += q & 0xFF; sg += (q >> 8) & 0xFF; sb += (q >> 16) & 0xFF; n++; rc[j]++;
            }
        for (j = 0; j < g->h; j++) if (rc[j] > rmax) rmax = rc[j];
        flat_v0 = 0; flat_v1 = g->h;
        while (flat_v0 < g->h && rc[flat_v0] * 2 < rmax) flat_v0++;
        while (flat_v1 > flat_v0 && rc[flat_v1 - 1] * 2 < rmax) flat_v1--;
        free(rc);
        if (!n) return 0;
        flat_col = (uint32_t)(sr / n) | (uint32_t)(sg / n) << 8 | (uint32_t)(sb / n) << 16;
        flat_gid = gid;
    }
    r = (flat_col & 0xFF) * (col & 0xFF) / 255;
    gg = ((flat_col >> 8) & 0xFF) * ((col >> 8) & 0xFF) / 255;
    b = ((flat_col >> 16) & 0xFF) * ((col >> 16) & 0xFF) / 255;
    u0 = (g->tx - ox) * xs; u1 = (g->tx + g->w - ox) * xs;
    v0 = (g->ty + flat_v0 - oy) * ys; v1 = (g->ty + flat_v1 - oy) * ys;
    c = cos(rot * (M_PI / 180)); s = sin(rot * (M_PI / 180));
    px[0] = x + u0 * c + v0 * s; py[0] = y - u0 * s + v0 * c;
    px[1] = x + u1 * c + v0 * s; py[1] = y - u1 * s + v0 * c;
    px[2] = x + u1 * c + v1 * s; py[2] = y - u1 * s + v1 * c;
    px[3] = x + u0 * c + v1 * s; py[3] = y - u0 * s + v1 * c;
    gfx_flush();
    prim_poly(px, py, 4, r | gg << 8 | b << 16, alpha);
    return 1;
}
/* drawing what the composite held back (below): the box it drew in, or the whole screen when not known */
static int g_ffast_posting, post_boxed, post_full, post_x0, post_y0, post_x1, post_y1;
/* Lite: what the held-back drawing touched, row by row ([x0, x1) per row; gfx.c's polygon fill and lines mark their
 * spans while g_ffast_mark is set): the layers in front are put back only there - the whole screen's front layers
 * were ~9 ms of a 386DX-40's drawn frame in the vine attack */
int g_ffast_mark;
static int16_t pm_x0[256], pm_x1[256];
void ffast_mark_span(int y, int x0, int x1) {
    if ((unsigned)y >= 256u) return;
    if (x0 < 0) x0 = 0;
    if (x1 > 320) x1 = 320;
    if (x0 >= x1) return;
    if (x0 < pm_x0[y]) pm_x0[y] = (int16_t)x0;
    if (x1 > pm_x1[y]) pm_x1[y] = (int16_t)x1;
}
static void post_box(int x, int y, int w, int h) {
    if (x < post_x0) post_x0 = x;
    if (y < post_y0) post_y0 = y;
    if (x + w > post_x1) post_x1 = x + w;
    if (y + h > post_y1) post_y1 = y + h;
    if (g_ffast_mark) { int r; for (r = y < 0 ? 0 : y; r < y + h && r < 256; r++) ffast_mark_span(r, x, x + w); }
}
static int ff_trace = -2, ff_trace2;    /* FFAST_TRACE=frame[-last] (test): each sprite's way on those frames, to stderr */
#define FFTRACE(what) do { if (ff_trace >= 0 && g_frame >= (uint32_t)ff_trace && g_frame <= (uint32_t)ff_trace2) \
        fprintf(stderr, "[fftrace] %s %s f%d ka %d kx %d ky %d kq %d col %06x\n", G.spr[spr].name->s, what, f, (int)ka, (int)kx, (int)ky, (int)kq, (unsigned)col); } while (0)
/* the TV's inside, its noise and its face: drawn at a random size every frame (a jitter of a tenth);
 * their sizes in steps of 1/16 instead, so that the copies are used again */
static int tv_spr[3] = {-2, -2, -2};
int g_lite_nuke_explosion = -1;        /* draw_sprite_frame: Lite screen draws only */
static int find_sprite(const char *name) {
    int i;
    for (i = 0; i < G.nspr; i++)
        if (G.spr[i].name && !strcmp(G.spr[i].name->s, name)) return i;
    return -1;
}

/* ------------------------------------------------------------ one-off rotated sprites
 * A rotated sprite whose transform is not cached (its first frame, or one that changes every frame:
 * a vine that grows) is drawn straight to the screen by an integer walk through the source: each
 * screen pixel centre maps to (u, v) = origin + S^-1 R^-1 (pixel - position), stepped per column and
 * row in 1/65536.  Close to the exact blitter's choice of source pixels, at a third of its cost on
 * a 387 and with no floating point at all. */
static int32_t sin8[721];          /* sin of 0..90 degrees in 1/8 degree, times 65536 */
static int sin8_ok;
/* the table from integers only (a Taylor series in 2^-60 fixed point), so that every program
 * gets the same one */
static void sin8_init(void) {
    const int64_t one = 1ll << 60;
    /* pi / 1440 (1/8 degree) in 2^-60: 3.14159265358979323846 / 1440 * 2^60 */
    const int64_t step = 2515370713553543ll;
    int i;
    for (i = 0; i <= 720; i++) {
        int64_t x = step * i, x2, term = x, sum = x;
        int k;
        /* x * x in 2^-60, without overflow: split x in 30-bit halves */
        {
            uint64_t xh = (uint64_t)x >> 30, xl = (uint64_t)x & ((1ull << 30) - 1);
            x2 = (int64_t)(xh * xh + ((2 * xh * xl) >> 30) + ((xl * xl) >> 60));
        }
        for (k = 1; k < 12; k++) {
            uint64_t th = (uint64_t)term >> 30, tl = (uint64_t)term & ((1ull << 30) - 1);
            uint64_t x2h = (uint64_t)x2 >> 30, x2l = (uint64_t)x2 & ((1ull << 30) - 1);
            int64_t prod = (int64_t)(th * x2h + ((th * x2l + tl * x2h) >> 30) + ((tl * x2l) >> 60));
            term = prod / ((2 * k) * (2 * k + 1));
            sum += (k & 1) ? -term : term;
            if (!term) break;
        }
        (void)one;
        sin8[i] = (int32_t)((sum + (1ll << 43)) >> 44);       /* to 2^-16, rounded */
    }
    sin8[720] = 65536;
    sin8_ok = 1;
}
static void sincos8(int ka, int32_t *c, int32_t *s) {
    int a = ka % 720, quad = ka / 720;
    int32_t sv, cv;
    if (!sin8_ok) sin8_init();
    sv = sin8[a];
    cv = sin8[720 - a];
    switch (quad & 3) {
    case 0: *s = sv; *c = cv; break;
    case 1: *s = cv; *c = -sv; break;
    case 2: *s = -sv; *c = -cv; break;
    default: *s = -cv; *c = sv; break;
    }
}
/* screen position of the origin (fx, fy), scales on screen (sxe, sye) and origin (fox, foy), all in
 * 1/65536; angle ka in 1/8 degree */
static int dda_draw(Target *dt, int gid, int32_t fx, int32_t fy, int ka, int32_t sxe, int32_t sye, int32_t fox, int32_t foy,
                    const uint8_t *lut, int thr) {
    Gfx *g = &G.gfx[gid];
    const uint8_t *pix = gfx_pixels(gid);
    int32_t c16, s16, duc, dvc, dur, dvr;
    int64_t cx[4], cy[4], minx, maxx, miny, maxy;
    int k, r, r0, r1, c0, c1, w, h;
    const uint8_t **rp;
    if (!pix || (g->flags & 4)) return 0;
    w = g->w;
    h = g->h;
    sincos8(ka, &c16, &s16);
    /* corners of the stored image on the screen (1/65536):
     * P = position + R S (q - origin), R = [c s; -s c] */
    for (k = 0; k < 4; k++) {
        int64_t lu = (int64_t)((k & 1 ? g->tx + w : g->tx) * 65536 - fox), lv = (int64_t)((k & 2 ? g->ty + h : g->ty) * 65536 - foy);
        int64_t su = (lu * sxe) >> 16, sv = (lv * sye) >> 16;
        cx[k] = fx + ((c16 * su + s16 * sv) >> 16);
        cy[k] = fy + ((-s16 * su + c16 * sv) >> 16);
    }
    minx = maxx = cx[0];
    miny = maxy = cy[0];
    for (k = 1; k < 4; k++) {
        if (cx[k] < minx) minx = cx[k];
        if (cx[k] > maxx) maxx = cx[k];
        if (cy[k] < miny) miny = cy[k];
        if (cy[k] > maxy) maxy = cy[k];
    }
    c0 = (int)(minx >> 16) - 1; c1 = (int)(maxx >> 16) + 2;
    r0 = (int)(miny >> 16) - 1; r1 = (int)(maxy >> 16) + 2;
    if (c0 < 0) c0 = 0;
    if (r0 < 0) r0 = 0;
    if (c1 > dt->w) c1 = dt->w;
    if (r1 > dt->h) r1 = dt->h;
    if (c0 >= c1 || r0 >= r1) return 1;
    /* q - origin = S^-1 R^T (P - position): per screen column (c/sx, s/sy), per row (-s/sx, c/sy) */
    duc = (int32_t)(shl64(c16, 16) / sxe);
    dvc = (int32_t)(shl64(s16, 16) / sye);
    dur = (int32_t)(shl64(-(int64_t)s16, 16) / sxe);
    dvr = (int32_t)(shl64(c16, 16) / sye);
    /* the image's rows by pointer (no multiplication per pixel: an imul is 9 to 38 clocks on a 386) */
    if (h > dd_rpcap) {
        dd_rpcap = h;
        dd_rp = (const uint8_t **)xrealloc((void *)dd_rp, sizeof(*dd_rp) * (size_t)h);
    }
    rp = dd_rp;
    for (k = 0; k < h; k++) rp[k] = pix + (size_t)k * w;
    for (r = r0; r < r1; r++) {
        int64_t dx = (int64_t)c0 * 65536 + 32768 - fx, dy = (int64_t)r * 65536 + 32768 - fy;
        /* u, v of (c0, r) in 1/65536 of the stored image's pixels */
        int64_t u0 = fox - (int64_t)g->tx * 65536 + ((dx * duc + dy * dur) >> 16);
        int64_t v0 = foy - (int64_t)g->ty * 65536 + ((dx * dvc + dy * dvr) >> 16);
        int ca = c0, cb = c1, c;
        int32_t u, v;
        uint8_t *d = dt->pix + (size_t)r * dt->w;
        /* the columns inside the image: u in [0, w), v in [0, h), each linear in the column */
        {
            int64_t lo = ca, hi = cb;     /* [lo, hi) */
            int64_t a0[2] = {u0, v0}, st[2] = {duc, dvc}, lim[2] = {(int64_t)w << 16, (int64_t)h << 16};
            int t;
            for (t = 0; t < 2; t++) {
                int64_t a = a0[t] - (int64_t)ca * st[t], s = st[t];    /* value at column 0 */
                if (s == 0) { if (a0[t] < 0 || a0[t] >= lim[t]) { lo = hi; } continue; }
                if (s > 0) {
                    /* a + c s >= 0  <=>  c >= ceil(-a / s);  a + c s < lim  <=>  c < ceil((lim - a) / s) */
                    int64_t l = (-a + s - 1) >= 0 ? (-a + s - 1) / s : -((a) / s);
                    int64_t m = (lim[t] - a + s - 1) >= 0 ? (lim[t] - a + s - 1) / s : -((a - lim[t]) / s);
                    if (l > lo) lo = l;
                    if (m < hi) hi = m;
                } else {
                    int64_t sp = -s;
                    /* a - c sp >= 0  <=>  c <= floor(a / sp);  a - c sp < lim  <=>  c > floor((a - lim) / sp) */
                    int64_t m = a >= 0 ? a / sp : -((-a + sp - 1) / sp);
                    int64_t l = (a - lim[t]) >= 0 ? (a - lim[t]) / sp : -((lim[t] - a + sp - 1) / sp);
                    if (l + 1 > lo) lo = l + 1;
                    if (m + 1 < hi) hi = m + 1;
                }
            }
            if (lo >= hi) continue;
            ca = (int)lo;
            cb = (int)hi;
        }
        /* (u and v stay inside the image on [ca, cb): ca and cb were made so, exactly - no test per pixel) */
        u = (int32_t)(u0 + (int64_t)(ca - c0) * duc);
        v = (int32_t)(v0 + (int64_t)(ca - c0) * dvc);
        if (thr < 16) {
            const uint8_t *br = bayer[r & 3];
            for (c = ca; c < cb; c++, u += duc, v += dvc) {
                uint8_t p = rp[v >> 16][u >> 16];
                if (p && br[c & 3] < thr) d[c] = lut ? lut[p] : p;
            }
        } else if (lut) {
            for (c = ca; c < cb; c++, u += duc, v += dvc) {
                uint8_t p = rp[v >> 16][u >> 16];
                if (p) d[c] = lut[p];
            }
        } else if (dd_rows) {
            /* (make's scratch box: every column of [ca, cb) written, transparent ones as 0) */
            dd_rows[2 * r] = (int16_t)ca;
            dd_rows[2 * r + 1] = (int16_t)cb;
            if (!dvc) {
                const uint8_t *sr = rp[v >> 16];        /* (unturned: one source row) */
                for (c = ca; c < cb; c++, u += duc) d[c] = sr[u >> 16];
            } else
                for (c = ca; c < cb; c++, u += duc, v += dvc) d[c] = rp[v >> 16][u >> 16];
        } else {
            for (c = ca; c < cb; c++, u += duc, v += dvc) {
                uint8_t p = rp[v >> 16][u >> 16];
                if (p) d[c] = p;
            }
        }
    }
    return 1;
}

/* ------------------------------------------------------------ what a full-screen cover hides
 * In the soul segments the fight draws all of Flowey, then a black rectangle over the whole screen
 * (obj_flowey_master's darkness), then the TV and the attacks: most of the drawing is hidden.  When
 * the previous tick (drawn or not) had such an opaque fill over the whole screen, drawn by an
 * instance at depth D, the reduced picture leaves out the sprites of instances deeper than D (their
 * Draw events run as always, and the copy cache sees the same requests).  The darkness fades out
 * from alpha 1 in steps of 0.05: its first frame then misses the hidden layers at 5 %. */
extern Instance *g_draw_inst;           /* draw.c */
static uint32_t cover_tick;             /* the tick after the one that had the cover (0: none) */
static uint64_t cover_key;              /* the frontmost cover's depth (dkey: ordered like the double) */
void ffast_cover(double x1, double y1, double x2, double y2, double alpha, int outline) {
    int kgx, kgy, ngx, ngy;
    int32_t a, b, c, d, gx, gy;
    uint64_t k;
    if (outline || !done(alpha) || !g_draw_inst || T.pix != g_screen.pix || g_ffast_nocover) return;
    if (!dpow2(g_xs, &kgx, &ngx) || !dpow2(g_ys, &kgy, &ngy) || ngx || ngy) return;
    if (!ffx16(x1, &a) || !ffx16(y1, &b) || !ffx16(x2, &c) || !ffx16(y2, &d) || !ffx16(g_xo, &gx) || !ffx16(g_yo, &gy)) return;
    if (a > c) { int32_t t = a; a = c; c = t; }
    if (b > d) { int32_t t = b; b = d; d = t; }
    /* on the screen (1/65536 pixel): the whole of it? */
    a = (kgx >= 0 ? a << kgx : a >> -kgx) + gx;
    c = (kgx >= 0 ? c << kgx : c >> -kgx) + gx;
    b = (kgy >= 0 ? b << kgy : b >> -kgy) + gy;
    d = (kgy >= 0 ? d << kgy : d >> -kgy) + gy;
    if (a > 0 || b > 0 || c < T.w * 65536 || d < T.h * 65536) return;
    k = dkey(g_draw_inst->depth);
    if (dnan(g_draw_inst->depth)) return;
    if (cover_tick != g_frame + 1 || k < cover_key) cover_key = k;
    cover_tick = g_frame + 1;
}
/* the Draw event running now draws behind last tick's cover */
int ffast_hidden(void) {
    return g_ffast_active && cover_tick == g_frame && g_draw_inst && !dnan(g_draw_inst->depth) &&
           dkey(g_draw_inst->depth) > cover_key;
}

static int pl_venus_o = -2, pl_venusbg_o = -1, pl_nukex_o = -1;    /* (Plain: held back - bg_kind, ffast_sprite) */
/* The 386 level: what hurts the heart (the descendants of obj_floweybullet_parent: each has a collision event with the
 * heart) and lies between the body's layers - the flytrap and its flies, the flamethrowers and their flames, the
 * bombs' blasts, the mouth's beam - is held back and drawn after the body, on top of it (draw.c ffast_post), so that
 * the body stays kept through those attacks too (in 1a857b4 each of them ended the kept run and the body's front -
 * pipes, face, eyes, vines - was drawn anew on every drawn frame: about half of a drawn frame in the flytrap attack).
 * On top: never hidden by the body's front layers, even where the true order has a pipe or the face in front.  Only
 * those without a Draw event of their own (the default draw: nothing in the game changes when it runs later in the
 * frame) and the flytrap's two (they only draw its sprite - Plain holds them back too).  Not the vines of the vine
 * attack (held back as in Lite: under the layers in front of them). */
static uint8_t *f386_tab;          /* per object: 1 held back (made at the first use; given back after the fight) */
static void f386_make(void);
static inline int f386_held(const Instance *in) {
    if (__builtin_expect(!f386_tab, 0)) f386_make();
    return (unsigned)in->obj < (unsigned)G.nobj && f386_tab[in->obj];
}
static void f386_make(void) {
    {
        int bp = find_object("obj_floweybullet_parent"), o;
        int vine = find_object("obj_gigavine"), venus = find_object("obj_venus_pl"), venusbg = find_object("obj_venus_pl_bg");
        f386_tab = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
        if (bp >= 0)
            for (o = 0; o < G.nobj; o++)
                if (o != bp && o != vine && G.obj[o].pre >= G.obj[bp].pre && G.obj[o].pre <= G.obj[bp].post &&
                    (o == venus || o == venusbg || !((G.obj[o].evmask[0] >> EV_DRAW) & 1)))
                    f386_tab[o] = 1;
    }
}
extern Instance *g_draw_inst;            /* draw.c */
/* Plain (floweyfast=plain): which frames of an animated sprite are shown - frame f as f & ~mask.  Big animations
 * (64x64 or more, 8 frames or more) every 4th frame, 16 or more every 8th, 32 or more (the bombs' blast: 43 frames in
 * 22 steps, the finger guns' 55) every 16th - at the 3-6 pictures a second of a 386 they were seen as 2-4 pictures
 * anyway; the flytrap every 2nd, its flies' wings held,
 * their bursts every 2nd.  Small sprites and short animations of other kinds keep every frame (some show a state, a
 * pressed button, in their frame). */
static int pl_venus = -2, pl_fly, pl_flyburst;
static uint8_t *pl_fm;               /* Plain: per image, its frame mask + 1 (0: not yet known; given back after the fight) */
static int plain_frame_mask(int spr, const Sprite *s, const Gfx *g) {
    if (pl_venus == -2) {
        pl_venus = find_sprite("spr_venus_placeholder");
        pl_fly = find_sprite("spr_floweyfly");
        pl_flyburst = find_sprite("spr_floweyfly_burst");
    }
    if (spr == pl_venus || spr == pl_flyburst) return 1;
    if (spr == pl_fly) return 1;
    if (s->nframes >= 8 && (int64_t)g->w * g->h >= 64 * 64) return s->nframes >= 32 ? 15 : s->nframes >= 16 ? 7 : 3;
    return 0;
}

/* a sprite frame drawn by draw_sprite_general in the reduced picture: 1 if drawn here, 0 for the
 * exact blitter */
static int ffast_sprite_body(int spr, int f, int gid, double rl, double rt, double rw, double rh, double x, double y,
                             double ox, double oy, double xs, double ys, double rot, uint32_t col, double alpha, int hid) {
    Gfx *g = &G.gfx[gid];
    int32_t fx, fy, fxs, fys, frot, fa, fgx, fgy, fox, foy, sxe, sye, axs, ays, kq, ka, kx, ky, q;
    int kgx, kgy, ngx, ngy, a256, thr, md, mir = 0, unrot, big, grow = 0;
    int32_t L16 = 0, D16 = 0;
    const uint8_t *lut = NULL;
    XEnt *e;
    if (T.pix != g_screen.pix || (g->flags & 1)) return 0;
    if (g->flags & 4) return 0;          /* one colour (known once loaded, kept when evicted): the exact fill is cheap */
    /* the whole frame only (the region's numbers read as integers: no floating point here) */
    {
        int il, it, iw, ih;
        if (!dint(rl, &il) || !dint(rt, &it) || !dint(rw, &iw) || !dint(rh, &ih)) return 0;
        if (!(il <= g->tx && it <= g->ty && il + iw >= g->tx + g->w && it + ih >= g->ty + g->h)) return 0;
    }
    /* view scale a power of two (1/2 here), offsets and the values in range */
    if (!dpow2(g_xs, &kgx, &ngx) || !dpow2(g_ys, &kgy, &ngy) || ngx || ngy) return 0;
    {
        /* (the view's offset is the same for every sprite of a frame: converted when its bits change; rot 0 and
         * alpha 1, the usual values, read off at once - the same numbers ffx16 gives) */
        static uint64_t vxb, vyb;
        static int32_t vfx, vfy;
        static int vok, vset;
        uint64_t bx = dbits(g_xo), by = dbits(g_yo);
        if (!vset || bx != vxb || by != vyb) { vset = 1; vxb = bx; vyb = by; vok = ffx16(g_xo, &vfx) && ffx16(g_yo, &vfy); }
        if (!vok) return 0;
        fgx = vfx;
        fgy = vfy;
        if (!dbits(rot)) frot = 0;
        else if (!ffx16(rot, &frot)) return 0;
        if (dbits(alpha) == 0x3FF0000000000000ull) fa = 65536;
        else if (!ffx16(alpha, &fa)) return 0;
    }
    if (!ffx16(x, &fx) || !ffx16(y, &fy) || !ffx16(xs, &fxs) || !ffx16(ys, &fys) || !ffx16(ox, &fox) || !ffx16(oy, &foy))
        return 0;
    if (!fxs || !fys) return 1;                               /* draws nothing (the exact code returns too) */
    if (vine_spr == -2) {
        vine_spr = find_sprite("spr_gigavine");
        flame_spr = find_sprite("spr_floweyx_flame_move");
    }
    if (spr == vine_spr && (g_flowey_fast >= 2 || !g_ffast_texvine) && !g_ffast_novine && T.pix == g_screen.pix) {
        if (hid) return 1;
        if (!flat_vine(gid, x, y, ox, oy, xs, ys, rot, col & 0xFFFFFF, alpha)) return 0;
        if (g_ffast_mark) post_boxed = 1;          /* (its rows' spans marked by the polygon fill) */
        return 1;
    }
    a256 = (fa * 256 + 32768) >> 16;
    if (a256 <= 4) return 1;                                  /* alpha <= 1/64: nothing */
    if (a256 >= 252 || !g_alphablend) a256 = 256;
    /* (the 386 level: a fading blast drawn whole down to 3/8, then dithered as before: a dithered pixel is a test and a
     * table read each, the whole rows a copy - the blast's place and size as before) */
    if (a256 < 256 && a256 >= 96 && spr == g_lite_nuke_explosion && spr >= 0 && F386(F386_BLAST)) a256 = 256;
    if (a256 < 256 && !DITHER_ALPHA) return 0;              /* real blending: exact */
    thr = a256 < 256 ? a256 >> 4 : 16;
    col &= 0xFFFFFF;
    if (col != 0xFFFFFF) lut = gfx_ffast_tint(col);
    /* the 62 frames of the side stalks: every 8th (their copies would not fit the cache, and each copy
     * made is an image of 56 KB read and unpacked: 160 ms on a 386DX-40) */
    if (sidestalk == -2) sidestalk = find_sprite("spr_sidestalk");
    if (vine_spr == -2) {
        vine_spr = find_sprite("spr_gigavine");
        flame_spr = find_sprite("spr_floweyx_flame_move");
    }
    if (tv_spr[0] == -2) {
        tv_spr[0] = find_sprite("spr_tvinside_old");
        tv_spr[1] = find_sprite("spr_noise");
        tv_spr[2] = find_sprite("spr_tv_floweyface");
    }
    if (spr == sidestalk && (f & (g_flowey_fast >= 2 ? 15 : 7))) {
        Sprite *s = &G.spr[spr];
        int f2 = f & (g_flowey_fast >= 2 ? ~15 : ~7);
        if (f2 < s->nframes && s->frames[f2] >= 0) { gid = s->frames[f2]; g = &G.gfx[gid]; }
    } else if (g_flowey_fast >= 3 && !g_flite_exact && f > 0 && spr != tv_spr[0] && spr != tv_spr[1] && spr != tv_spr[2] &&
               spr != sidestalk) {
        /* (Plain: fewer pictures of every big animation - every 16th of the longest (the finger guns' 55, the bombs'
         * blast 43), every 8th of the flames' 39 and the mouth balls' 30, every 4th of the others - and the flytrap and its flies at
         * fewer: on an 8 MB PC the fight's cache is ~0.75-1.3 MB, and the guns' and the flytrap's frames were read and
         * unpacked again and again, ~110 ms of a 386DX-40's drawn frame in the flytrap attack.  Which frame the game is
         * at is unchanged (the hit masks, its logic); only the picture shown steps less often) */
        Sprite *s = &G.spr[spr];
        int m;
        /* (the mask by image, kept: it depends on the sprite and this image's size only) */
        if (pl_fm && (unsigned)gid < (unsigned)G.ngfx && pl_fm[gid]) m = pl_fm[gid] - 1;
        else {
            m = plain_frame_mask(spr, s, g);
            if (!pl_fm) pl_fm = (uint8_t *)xcalloc((size_t)G.ngfx + 1, 1);
            if ((unsigned)gid < (unsigned)G.ngfx) pl_fm[gid] = (uint8_t)(m + 1);
        }
        if ((f & m) && s->frames[f & ~m] >= 0) { gid = s->frames[f & ~m]; g = &G.gfx[gid]; }
    } else if (g_flowey_fast >= 2 && !g_flite_exact && (f & 1) && spr != tv_spr[0] && spr != tv_spr[1] && spr != tv_spr[2] &&
               spr != sidestalk) {
        /* (Lite: a big sprite that animates - the hand gun, the explosions - every second frame: each frame shown is an
         * image read and unpacked when it is not in memory, ~3 ms a step in the eye attack on an 8 MB 386) */
        Sprite *s = &G.spr[spr];
        if (s->nframes >= 8 && (int64_t)g->w * g->h >= 64 * 64 && s->frames[f & ~1] >= 0) { gid = s->frames[f & ~1]; g = &G.gfx[gid]; }
    }
    /* screen position of the origin and the scales on screen, in 1/65536 */
    fx = (kgx >= 0 ? fx << kgx : fx >> -kgx) + fgx;
    fy = (kgy >= 0 ? fy << kgy : fy >> -kgy) + fgy;
    if (g_flowey_fast >= 2 && !g_flite_exact && (spr == tv_spr[0] || spr == tv_spr[1] || spr == tv_spr[2])) {
        /* (Lite: the TV's picture jumps by a random 0..2 pixels every frame - on a 4-pixel grid it stays put, and the
         * card is not sent the TV's 7500 pixels again each frame for it) */
        fx = (fx + 2 * 65536) & ~(4 * 65536 - 1);
        fy = (fy + 2 * 65536) & ~(4 * 65536 - 1);
    }
    sxe = kgx >= 0 ? fxs << kgx : fxs >> -kgx;
    sye = kgy >= 0 ? fys << kgy : fys >> -kgy;
    /* a growing vine: the copy at its full length (the quanta below too), moved back along its axis by D16 = the length it
     * lacks, the part closer than L16 to the copy's origin left out (all in 1/65536 pixel on the screen) */
    {
        int32_t sfull = kgx >= 0 ? 65536 << kgx : 65536 >> -kgx;
        grow = 0;
        if (spr == vine_spr && !g_ffast_novine && sxe > 0 && sxe < sfull && sye > 0) {
            if (g_flowey_fast < 2) {
                int64_t far = (int64_t)(g->tx + g->w) * 65536 - fox, near = (int64_t)g->tx * 65536 - fox;
                int64_t d = ((far * sfull) >> 16) - ((far * sxe) >> 16), l = d + ((near * sxe) >> 16);
                if (d > 0 && d < (1 << 26) && l > -(1 << 26) && l < (1 << 26)) { grow = 1; D16 = (int32_t)d; L16 = (int32_t)l; }
            }
            sxe = sfull;
        }
    }
    /* (Plain: sizes on the screen in steps of 1/16 - the mouth balls and their trails pulse in size every frame and
     * the flies shrink step by step, so that each picture was a scaled copy made anew (with the mouth balls' 30
     * frames: the flytrap attack's draw was ~570 ms of a 386DX-40's frame in Lite); a size is then off by up to 3 % of
     * the sprite, its place by a pixel or two, the hit boxes not at all) */
    if (g_flowey_fast >= 3 && !g_flite_exact && spr != vine_spr) {
        int32_t sx0 = sxe, sy0 = sye;
        sxe = (sxe < 0 ? -1 : 1) * (((sxe < 0 ? -sxe : sxe) + 2048) & ~4095);
        sye = (sye < 0 ? -1 : 1) * (((sye < 0 ? -sye : sye) + 2048) & ~4095);
        if (!sxe) sxe = sx0 < 0 ? -4096 : 4096;
        if (!sye) sye = sy0 < 0 ? -4096 : 4096;
    }
    axs = sxe < 0 ? -sxe : sxe;
    ays = sye < 0 ? -sye : sye;
    if (axs > 4 * 65536 || ays > 4 * 65536 || axs < 1024 || ays < 1024) return 0;
    {
        /* the quanta: finer for bigger sprites (size on screen of the longer side) */
        int dmax = g->w > g->h ? g->w : g->h, scr = (int)(((int64_t)dmax * (axs > ays ? axs : ays)) >> 16);
        kq = dmax <= 48 ? 32 : dmax <= 96 ? 64 : dmax <= 192 ? 128 : dmax <= 384 ? 256 : 512;
        q = scr <= 48 ? 8 : scr <= 96 ? 4 : scr <= 192 ? 2 : 1;
        big = (int64_t)g->w * g->h >= 4096;
        if (spr == tv_spr[0] || spr == tv_spr[1] || spr == tv_spr[2]) kq = g_flowey_fast >= 2 && !g_flite_exact ? 8 : 16;
        if (g_flowey_fast >= 2) q = scr <= 96 ? 64 : q * 4;     /* (Lite: 8 degree steps up to 96 pixels, else 1/2 .. 4) */
        /* (Plain: 22.5 degrees up to 96 pixels - the knives, the mouths' wobble (always upright now), the gloves -,
         * 4 up to 192, else 2: far fewer turned copies to make and keep) */
        if (g_flowey_fast >= 3 && !g_flite_exact) q = scr <= 96 ? 180 : scr <= 192 ? 32 : 16;
    }
    /* angle in 1/8 degree, quantised, 0..2879 */
    ka = (int32_t)(((int64_t)frot * 8 + 32768) >> 16);
    ka = (ka % 2880 + 2880) % 2880;
    if (spr == flame_spr && !g_ffast_novine) {
        if (g_flowey_fast >= 2) ka = 0;           /* (Lite: the flames unrotated) */
        else q = 32;                              /* (4 degrees) */
    }
    /* (Lite: the eye shots unturned too - they spin by 10 degrees a step while they grow: a copy for every angle and
     * size, evicted and made again, was ~30 ms of a 386DX-40's drawn frame in the eye attack) */
    if (g_flowey_fast >= 2 && !g_flite_exact) {
        if (eyeshot_spr == -2) eyeshot_spr = find_sprite("spr_eyeshot_a");
        if (spr == eyeshot_spr) ka = 0;
    }
    ka = (ka + q / 2) / q * q;
    if (ka >= 2880) ka -= 2880;
    unrot = ka == 0;
    if (unrot) grow = 0;                                      /* (a vine pointing right: at its full length) */
    if (unrot) {
        /* a sprite drawn 1:2 and small enough is left to the exact code (it is cheap there and the
         * heart, buttons and bullets keep their exact look) */
        /* (the 386 level: not the flames and the eye shots - turned, though Lite's copies of them are not: Plain's sizes in
         * steps of 1/16 put most of them at 1:2, and the exact blitter turned each one: ~40 % of a drawn frame in the
         * flamethrower attack, a third in the eye attack) */
        if (axs == 32768 && ays == 32768 && !big &&
            !((spr == flame_spr || spr == eyeshot_spr) && spr >= 0 && frot && F386(F386_FLAME))) {
            g_st_ffexact++; kx = ky = 0; FFTRACE("exact-small");
            if (g_ffast_posting && g_ffast_mark) {
                /* (the exact blitter draws it: its box from the sprite's size and origin, a pixel of margin) */
                Sprite *sp = &G.spr[spr];
                int bx = rnd16(fx) - (sp->ox + 1) / 2 - 1, by = rnd16(fy) - (sp->oy + 1) / 2 - 1;
                post_box(bx, by, (sp->w + 1) / 2 + 3, (sp->h + 1) / 2 + 3);
                post_boxed = 1;
            }
            return 0;
        }
        /* x: snapped to 1:2 within 2.5 %, else quantised; y: one copy at 1:2 for +-12 %, else
         * quantised coarsely; the rest of y, a flip and a mirror image happen while copying */
        if (g_flowey_fast >= 2 && axs >= 28836 && axs <= 36700 && ays >= 28836 && ays <= 36700) {
            /* (Lite: one size, the rows 1:1 too) */
            sye = sye < 0 ? -32768 : 32768;
            ays = 32768;
        }
        if (axs >= (g_flowey_fast >= 2 ? 28836 : 31948) && axs <= (g_flowey_fast >= 2 ? 36700 : 33588)) kx = kq / 2;
        else kx = (int32_t)(((int64_t)axs * kq + 32768) >> 16);
        if (ays >= 28836 && ays <= 36700) ky = kq / 2;
        else {
            int32_t kq4 = kq / 4;
            ky = (int32_t)(((int64_t)ays * kq4 + 32768) >> 16) * 4;
        }
        if (kx < 1) kx = 1;
        if (ky < 1) ky = 1;
        mir = sxe < 0;
        ka = -1;
    } else {
        kx = (int32_t)(((int64_t)sxe * kq + (sxe < 0 ? -32768 : 32768)) >> 16);
        ky = (int32_t)(((int64_t)sye * kq + (sye < 0 ? -32768 : 32768)) >> 16);
        if (!kx) kx = sxe < 0 ? -1 : 1;
        if (!ky) ky = sye < 0 ? -1 : 1;
    }
    {
        /* the copy with the tint in its pixels, else the plain one drawn through the tint table (a
         * tinted copy is made from it when that tint is asked for again) */
        int32_t kox = (fox * 4 + 32768) >> 16, koy = (foy * 4 + 32768) >> 16;
        e = find(gid, ka, kx, ky, kq, kox, koy, col);
        if (ff_trace == -2) {
            const char *t_ = getenv("FFAST_TRACE");
            ff_trace = t_ ? atoi(t_) : -1;
            ff_trace2 = t_ && strchr(t_, '-') ? atoi(strchr(t_, '-') + 1) : ff_trace;
        }
        if (e) {
            g_st_ffhits++;
            FFTRACE("hit");
            lru_unlink(e);
            lru_front(e);
            lut = NULL;
        } else {
            XEnt *w = col != 0xFFFFFF ? find(gid, ka, kx, ky, kq, kox, koy, 0xFFFFFF) : NULL;
            if (w) {
                g_st_ffhits++;
                FFTRACE("hit-plain");
                lru_unlink(w);
                lru_front(w);
            } else {
                /* (the side stalks' 8 frames come round every 21 ticks: far apart with frame skipping
                 * and the composite, they would always be drawn exactly; their copies are made at once) */
                /* (Lite: a small sprite's copy is made at once - its coarse angles come round again soon - instead of
                 * the one-off walk, which costs about as much: the glove soul's 60 turning parts were walked every
                 * drawn frame) */
                if (spr != sidestalk && spr != g_lite_nuke_explosion &&
                    !((spr == vine_spr || spr == flame_spr) && !g_ffast_novine) &&
                    !(g_flowey_fast >= 2 && !g_flite_exact && (int64_t)g->w * g->h <= 96 * 96) &&
                    !asked_before(gid, ka, kx, ky, kq, kox, koy, 0xFFFFFF)) {
                    /* not cached: a rotated sprite by the integer walk, the rest by the exact blitter */
                    if (!unrot) {
                        if (hid) return 1;
                        gfx_flush();
                        int dd_;
                        if (g_lcell_on) {
                            /* (its reach about the origin, any angle) */
                            int64_t ax_ = (int64_t)g->tx * 65536 - fox, bx_ = (int64_t)(g->tx + g->w) * 65536 - fox;
                            int64_t ay_ = (int64_t)g->ty * 65536 - foy, by_ = (int64_t)(g->ty + g->h) * 65536 - foy;
                            int64_t ex_ = (ax_ < 0 ? -ax_ : ax_) > (bx_ < 0 ? -bx_ : bx_) ? (ax_ < 0 ? -ax_ : ax_) : (bx_ < 0 ? -bx_ : bx_);
                            int64_t ey_ = (ay_ < 0 ? -ay_ : ay_) > (by_ < 0 ? -by_ : by_) ? (ay_ < 0 ? -ay_ : ay_) : (by_ < 0 ? -by_ : by_);
                            int32_t rr_ = (int32_t)(((ex_ >> 16) * (sxe < 0 ? -(int64_t)sxe : sxe) + (ey_ >> 16) * (sye < 0 ? -(int64_t)sye : sye)) >> 16) + 4;
                            lcell_px(rnd16(fx) - rr_, rnd16(fy) - rr_, rnd16(fx) + rr_ + 1, rnd16(fy) + rr_ + 1);
                        }
                        PROF_PUSH(P_FFWALK);
                        dd_ = dda_draw(&T, gid, fx, fy, ka, sxe, sye, fox, foy, lut, thr);
                        PROF_POP();
                        if (dd_) { g_st_ffdda++; FFTRACE("walk"); return 1; }
                    }
                    g_st_ffexact++;
                    FFTRACE("exact-new");
                    return 0;
                }
                PROF_PUSH(P_FFMAKE);
                w = make(gid, ka, kx, ky, kq, kox, koy);
                PROF_POP();
                if (!w) return 0;
                if ((spr == vine_spr || spr == flame_spr) && !g_ffast_novine && ntrans < NTRANS) {
                    trans[ntrans++] = w;
                    w->tr = ntrans;
                }
                g_st_ffmiss++;
                FFTRACE("made");
                if (g->flags & 4) return 0;                  /* loaded now: it is one colour */
            }
            e = w;
            if (lut && w->h && asked_before(gid, ka, kx, ky, kq, kox, koy, col)) {
                e = clone_tint(w, col, lut);
                lut = NULL;
            }
        }
    }
#if FF_JIT
    uint32_t gap = g_frame - e->used;
#endif
    if (grow) {
        /* the vine slid back along its axis (x = c su, y = -s su) by what it lacks */
        int32_t c, s;
        sincos8(ka, &c, &s);
        fx -= (int32_t)(((int64_t)D16 * c) >> 16);
        fy += (int32_t)(((int64_t)D16 * s) >> 16);
    }
    if (g_ffast_posting && !unrot && e->h) {
        /* (held back after the body: its box, for ffast_post_end) */
        post_box(rnd16(fx) - e->ax, rnd16(fy) - e->ay, e->w, e->h);
        post_boxed = 1;
    }
    e->used = g_frame;
    if (bg_mode == 1 && bg_state == 1) e->keepk = bg_keep_serial;     /* drawn into the picture being kept */
    if (!e->h || hid) return 1;
    gfx_flush();                    /* a deferred full-screen fade goes under the sprite, as with the exact blit */
    md = thr;
    {
        int c0, r, j, inside, row_step = 1 + g_flowey_half_draw;
        int32_t ox0 = rnd16(fx), oy0 = rnd16(fy);
        /* For a positive half-scale sprite with a half-scale copy, the
         * general resampler's step is exactly 65536. Its first source row
         * begins at ceil(Y - 0.5) - ay, including when Y is a half pixel. */
        int straight_rows = g_flowey_fast >= 2 && !g_flite_exact && unrot &&
                            !mir && sye == 32768 && ky == kq / 2;
        if (!unrot || straight_rows) {
            int r0 = (straight_rows ? (fy + 32767) >> 16 : oy0) - e->ay;
            c0 = ox0 - e->ax;
            if (straight_rows && (r0 >= T.h || r0 + e->h <= 0)) return 1;
            if (g_lcell_on) lcell_px(c0 - 1, r0 - 1, c0 + e->w + 1, r0 + e->h + 1);
            if (grow) { put_cut(e, c0, r0, ka, L16, lut, md); return 1; }
            inside = c0 >= 0 && c0 + e->w <= T.w;
            j = r0 < 0 ? -r0 : 0;
            r = r0 + j;
            if (g_flowey_half_draw && (r & 1)) { r++; j++; }
            if (md < 16) {
                for (; j < e->h && r < T.h; j += row_step, r += row_step) put_row(e, j, r, c0, 0, lut, md);
                return 1;
            }
#if FF_JIT
            {
                const JCode *jc = jit_for(e, 0, lut, gap);
                if (jc) {
                    uint8_t *d = T.pix + (size_t)r * T.w;
                    int jend = e->h - j < T.h - r ? e->h : j + T.h - r;
                    if (inside) {
                        uint8_t *p = (uint8_t *)((uintptr_t)d + c0 + 128);
                        if (jend > j) g_st_ffjrows += (jend - j + g_flowey_half_draw) >> g_flowey_half_draw;
                        for (; j < jend; j += row_step, p += T.w * row_step) jit_call(jc, j, p);
                    } else
                        for (; j < jend; j += row_step, d += T.w * row_step)
                            if (!jit_edge(jc, e, j, d, c0, 0)) put_row_clip(e, j, d, c0, 0, lut);
                    return 1;
                }
            }
#endif
            if (inside) {
                uint8_t *d = T.pix + (size_t)r * T.w + c0;
                for (; j < e->h && r < T.h; j += row_step, r += row_step, d += T.w * row_step) put_row_fwd(e, j, d, lut);
            } else {
                uint8_t *d = T.pix + (size_t)r * T.w;
                for (; j < e->h && r < T.h; j += row_step, r += row_step, d += T.w * row_step) put_row_clip(e, j, d, c0, 0, lut);
            }
            return 1;
        }
        /* unrotated: columns 1:1 (mirrored if the x scale is negative), rows picked for the true y
         * scale: screen row r shows copy row floor(ay + (r + 0.5 - Y) * ky / (kq * sy)) */
        c0 = mir ? ox0 - (e->w - e->ax) : ox0 - e->ax;
        inside = c0 >= 0 && c0 + e->w <= T.w;
        {
            /* the copy row in 1/65536, stepped per screen row by ky / kq / sye (negative: a flip) */
            int64_t num = (int64_t)ky * 65536 * 65536 / kq;
            int32_t step = (int32_t)(num / sye), ev;
            int32_t rtop, rbot;
            /* screen rows covered: the copy's rows 0..h map to Y + (j - ay) * sye / (ky/kq) */
            int64_t ya = (int64_t)fy + (((int64_t)(0 - e->ay) * sye * kq) / ky);
            int64_t yb = (int64_t)fy + (((int64_t)(e->h - e->ay) * sye * kq) / ky);
            if (ya > yb) { int64_t t = ya; ya = yb; yb = t; }
            rtop = (int32_t)((ya + 32768) >> 16) - 1;
            rbot = (int32_t)((yb + 32768) >> 16) + 1;
            if (rtop < 0) rtop = 0;
            if (rbot > T.h) rbot = T.h;
            if (g_flowey_half_draw) rtop += rtop & 1;
            if (rtop >= rbot) return 1;
            if (g_lcell_on) lcell_px(c0 - 1, rtop, c0 + e->w + 1, rbot);
            /* (rtop + 0.5 - Y) times the step, then one step per row */
            ev = (int32_t)(shl64(e->ay, 16) + ((((int64_t)rtop * 65536 + 32768 - fy) * step) >> 16));
#if FF_JIT
            const JCode *jc = md == 16 ? jit_for(e, mir, lut, gap) : NULL;
#endif
            for (r = rtop; r < rbot; r += row_step, ev += (uint32_t)step * row_step) {
                int row = ev >> 16;
                uint8_t *d;
                if (row < 0 || row >= e->h) continue;
                d = T.pix + (size_t)r * T.w;
                if (md < 16) put_row(e, row, r, c0, mir, lut, md);
#if FF_JIT
                else if (jc && inside) jit_call(jc, row, (uint8_t *)((uintptr_t)d + c0 + 128));
                else if (jc && jit_edge(jc, e, row, d, c0, mir)) ;
#endif
                else if (!inside) put_row_clip(e, row, d, c0, mir, lut);
                else if (mir) put_row_rev(e, row, d + c0, lut);
                else put_row_fwd(e, row, d + c0, lut);
            }
        }
    }
    return 1;
}

/* A sprite behind last tick's cover goes through the same cache bookkeeping (lookups, copies made,
 * tint clones: the same copies afterwards as when it is drawn) and is then not drawn, nor by the
 * exact blitter. */
int ffast_sprite(int spr, int f, int gid, double rl, double rt, double rw, double rh, double x, double y, double ox,
                 double oy, double xs, double ys, double rot, uint32_t col, double alpha) {
    int hid = cover_tick == g_frame && T.pix == g_screen.pix && ffast_hidden(), r;
    if (hid) g_st_ffcovered++;
    post_boxed = 0;
    r = ffast_sprite_body(spr, f, gid, rl, rt, rw, rh, x, y, ox, oy, xs, ys, rot, col, alpha, hid) || hid;
    if (g_ffast_posting && !post_boxed && !hid) post_full = 1;
    return r;
}

/* ------------------------------------------------------------ the background composite
 * Flowey's body (the background pipes, arms, vines, stalks, the body, the pipe rings, the face) is
 * drawn first and is most of a drawn frame.  On every BG_EVERY-th drawn frame it is drawn as usual
 * and the screen is kept after it ("S2"); on the frames between, the body's instances run their
 * Draw events without drawing (as on a skipped frame: the game is the same) and S2 is copied back
 * instead; everything after the body (bullets, the TV, the heart when it is in front, text, the
 * HUD) is drawn every frame at its true place.
 * Small things can sit inside the body: the heart (P7: depth 10, behind the arms) and the healing
 * items that fall past it (depth 9).  They are a group: up to BG_NMEM instances one after the
 * other (the heart, or a sprite drawn by default with a box of at most BG_HBOX pixels).  On a kept
 * frame the screen before the group is kept too ("S1") and S2 is made without the group (where it
 * changed the screen and no later layer drew, S1); on the frames between, the group's boxes are
 * rebuilt in painter's order: S1, the group drawn at its true place, then the pixels the later
 * body layers changed (S2 != S1).
 * The body is the longest run of whitelisted objects and one such group at the start of the draw
 * list (objects with nothing to draw do not end it); a frame whose run differs from the kept one
 * (other instances, another view scale) draws everything and keeps a new one.  The view shakes by
 * a pixel or two nearly every frame here: the kept picture is copied back moved by the whole pixels
 * the view moved (the body can sit a pixel off; the strip that comes into view repeats the edge). */
#define BG_EVERY 3
#define BG_EVERY_LITE 24    /* (Lite: the body drawn again on every 24th drawn frame when no attack is on) */
#define BG_EVERY_NOW (g_flowey_fast >= 2 ? BG_EVERY_LITE : BG_EVERY)
static const char *bg_names[] = {"obj_bgpipe", "obj_floweyarm", "obj_vines_flowey", "obj_sidestalk", "obj_floweyx_behind",
                                 "obj_floweypipetest", "obj_floweypipetest_2", "obj_floweypipetest_3", "obj_flowey_bgdraw",
                                 "obj_fleshface", "obj_floweyx_mouth", "obj_floweyx_lefteye", "obj_floweyx_flipeye"};
#define BG_NAMES ((int)(sizeof bg_names / sizeof bg_names[0]))
static int bg_objs[BG_NAMES], bg_heart = -2;
static uint8_t *bg_s1, *bg_s2;
static int bg_mode;                   /* this frame: 0 nothing, 1 draw and keep, 2 copy back */
static int bg_state;                  /* 0 before the body, 1 in it, 2 after it */
static int bg_drawn;                  /* frames copied back since the last kept one */
static int bg_have;                   /* S2 (and S1 when bg_sig_h) hold the run below */
/* the group inside the body: its instances (this frame), their boxes on the screen, and on a kept
 * frame the screen in the boxes just after the group was drawn */
#define BG_HBOX 96
#define BG_NMEM 3
typedef struct { int x0, y0, x1, y1; } BgBox;
static Instance *bg_mem[BG_NMEM];
static BgBox bg_box[BG_NMEM];
static int bg_nmem, bg_grp, bg_gok;   /* members; 0 not reached, 1 drawing it, 2 done; boxes known */
static uint8_t (*bg_kpix)[BG_HBOX * BG_HBOX];        /* [BG_NMEM]: made in the fight, given back after it */
#define BG_SIG 64
static int bg_sig[BG_SIG], bg_nsig, bg_sig_h, bg_sigw, bg_sigh;      /* the kept run: instance ids (group: negative) */
static uint64_t bg_sig_v[2];          /* the view scale */
static int32_t bg_gx, bg_gy;          /* the view offset (1/65536 pixel) of the kept picture */
static int bg_dx, bg_dy;              /* this frame: the kept picture moved by */
/* row y of a kept picture moved by (bg_dx, bg_dy): the pixel at (x, y) shows kept (x - dx, y - dy),
 * clamped at the edges */
static void bg_row_moved(uint8_t *d, const uint8_t *k, int y, int x0, int x1) {
    int sy = y - bg_dy, x;
    const uint8_t *s;
    if (sy < 0) sy = 0;
    if (sy >= T.h) sy = T.h - 1;
    s = k + (size_t)sy * T.w;
    for (x = x0; x < x1; x++) {
        int sx = x - bg_dx;
        d[x] = s[sx < 0 ? 0 : sx >= T.w ? T.w - 1 : sx];
    }
}
static void bg_copy_moved(uint8_t *dst, const uint8_t *k) {
    int y;
    if (!bg_dx && !bg_dy) {
        if (!g_flowey_half_draw) memcpy(dst, k, (size_t)T.w * T.h);
        else for (y = 0; y < T.h; y += 2) memcpy(dst + y * T.w, k + y * T.w, (size_t)T.w);
        return;
    }
    for (y = 0; y < T.h; y += 1 + g_flowey_half_draw) {
        uint8_t *d = dst + (size_t)y * T.w;
        int sy = y - bg_dy, a = bg_dx > 0 ? bg_dx : 0, b = bg_dx < 0 ? T.w + bg_dx : T.w;
        const uint8_t *s;
        if (sy < 0) sy = 0;
        if (sy >= T.h) sy = T.h - 1;
        s = k + (size_t)sy * T.w;
        memcpy(d + a, s + a - bg_dx, (size_t)(b - a));
        if (a) memset(d, s[0], (size_t)a);
        if (b < T.w) memset(d + b, s[T.w - 1], (size_t)(T.w - b));
    }
}
/* gfx.c gfx_hold_copy: S2 onto the target, when something draws or reads there (the same frame: bg_dx, bg_dy and S2
 * are this frame's) */
static void bg_copy_held(void) {
    PROF_PUSH(P_PLATE);
    bg_copy_moved(T.pix, bg_s2);
    PROF_POP();
}
int g_ffast_nobg;                     /* -nobg (test): no composite */

/* ---- Lite: the cells a frame drew over the kept picture (present compares only those and the last frame's).
 * A frame drawn from the kept picture (bg_mode 2, not moved) is that picture everywhere but where something was drawn
 * after it went down; every drawing call then marks its box on the frame (generous: sprites by the reach of their
 * corners from the origin, whatever angle and a sixth more size - Lite's copies turn and scale in steps), in 8x8
 * cells.  Two such frames over the same kept picture differ only in the cells either marked: plat_dos.c's present
 * compares those (dr_pres_mask, as dr.c's frames) instead of the whole screen - ~10 ms of a 386DX-40's drawn frame.
 * Whatever is not boxed (a layer copy, a surface, a clear) leaves the frame unmarked: compared whole.
 * -lcellcheck (test): every drawn frame compared with the last, any change outside the cells counted. */
int g_lcell_on;                         /* marking: this frame's calls are boxed (gfx.c, gfxtext.h, draw.c) */
int g_lcell_pres;                       /* plat_dos.c: this present's dr_pres_mask is from the cells below */
int g_lcell_check;
static uint64_t lc_cur[30], lc_prev[30];
static int lc_cur_ok, lc_prev_ok;
static uint32_t lc_prev_serial, lc_prev_frame;
static unsigned long lc_n_tracked, lc_n_whole, lc_n_bad, lc_px_bad, lc_cells;
static uint8_t *lc_shadow;
void lcell_full(void) { lc_cur_ok = 0; g_lcell_on = 0; }
const char *g_lc_what = "?";            /* (test, LCELL_LOG=frame: each mark of that frame and what made it) */
static int lc_log = -2;
void lcell_px(int x0, int y0, int x1, int y1) {
    uint64_t m;
    int r;
    if (__builtin_expect(lc_log != -1, 0)) {
        if (lc_log == -2) { const char *e = getenv("LCELL_LOG"); lc_log = e ? atoi(e) : -1; }
        if (lc_log >= 0 && g_frame == (uint32_t)lc_log) fprintf(stderr, "[lcmark] %s %d,%d-%d,%d\n", g_lc_what, x0, y0, x1, y1);
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 320) x1 = 320;
    if (y1 > 240) y1 = 240;
    if (x0 >= x1 || y0 >= y1) return;
    x0 >>= 3; x1 = (x1 + 7) >> 3;
    m = (x1 >= 64 ? ~0ull : (1ull << x1) - 1) & ~((1ull << x0) - 1);
    for (r = y0 >> 3; r <= (y1 - 1) >> 3; r++) lc_cur[r] |= m;
}
/* a box in room units through the transform, m pixels to spare */
void lcell_room(double X0, double Y0, double X1, double Y1, int m) {
    double a = X0 * g_xs + g_xo, b = X1 * g_xs + g_xo, c = Y0 * g_ys + g_yo, d = Y1 * g_ys + g_yo, t;
    if (a > b) { t = a; a = b; b = t; }
    if (c > d) { t = c; c = d; d = t; }
    if (!(a > -30000) || !(c > -30000) || !(b < 30000) || !(d < 30000)) { lcell_px(0, 0, 320, 240); return; }
    lcell_px((int)floor(a) - m, (int)floor(c) - m, (int)ceil(b) + m, (int)ceil(d) + m);
}
/* a polygon in frame pixels (integers), band by band: each 8-row band marks the columns its edges cross within it
 * (a long thin vine across the screen marks a strip, not its whole box), pad pixels to spare */
static void lcell_ipoly(const int *X, const int *Y, int n, int pad) {
    int ymin = Y[0], ymax = Y[0], i, b;
    for (i = 1; i < n; i++) {
        if (Y[i] < ymin) ymin = Y[i];
        if (Y[i] > ymax) ymax = Y[i];
    }
    ymin -= pad; ymax += pad;
    if (ymin < 0) ymin = 0;
    if (ymax > 239) ymax = 239;
    for (b = ymin >> 3; b <= ymax >> 3 && ymin <= ymax; b++) {
        int ya = b * 8 - pad, yb = b * 8 + 7 + pad, xl = 1 << 30, xr = -(1 << 30);
        for (i = 0; i < n; i++) {
            int j = i + 1 == n ? 0 : i + 1, x0 = X[i], y0 = Y[i], x1 = X[j], y1 = Y[j], xa, xb, t;
            if (y0 > y1) { t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
            if (y1 < ya || y0 > yb) continue;
            if (y0 == y1) { xa = x0; xb = x1; }
            else {
                int lo = y0 < ya ? ya : y0, hi = y1 > yb ? yb : y1;
                xa = x0 + (x1 - x0) * (lo - y0) / (y1 - y0);
                xb = x0 + (x1 - x0) * (hi - y0) / (y1 - y0);
            }
            if (xa > xb) { t = xa; xa = xb; xb = t; }
            if (xa < xl) xl = xa;
            if (xb > xr) xr = xb;
        }
        if (xl <= xr) lcell_px(xl - pad, b * 8, xr + pad + 1, b * 8 + 8);
    }
}
/* points in room units through the transform, as frame pixels within +-16000 (0: farther) */
static int lcell_xform(const double *x, const double *y, int n, int step, int *X, int *Y) {
    int i;
    for (i = 0; i < n; i++) {
        double a = x[i * step] * g_xs + g_xo, c = y[i * step] * g_ys + g_yo;
        if (!(a > -16000 && a < 16000 && c > -16000 && c < 16000)) return 0;
        X[i] = (int)floor(a + 0.5);
        Y[i] = (int)floor(c + 0.5);
    }
    return 1;
}
/* a polygon or a line (n 2) in room units, pad view pixels to spare (gfx.c's shapes) */
void lcell_poly(const double *x, const double *y, int n, int step, double pad) {
    int X[16], Y[16], pd;
    double ps = fabs(g_xs) > fabs(g_ys) ? fabs(g_xs) : fabs(g_ys);
    if (n <= 0) return;
    pd = (int)(pad * ps) + 3;
    if (n > 16 || !lcell_xform(x, y, n, step, X, Y)) { lcell_px(0, 0, 320, 240); return; }
    lcell_ipoly(X, Y, n, pd);
}
/* sine and cosine of an angle in degrees from a table (to place a box: 1e-5 is plenty) */
static float lc_sin[1025];
static void lc_sincos(double deg, double *sn, double *cs) {
    double t;
    int i, k;
    if (lc_sin[256] == 0) for (k = 0; k <= 1024; k++) lc_sin[k] = (float)sin(k * (2 * M_PI / 1024));
    t = deg * (1024.0 / 360.0);
    if (!(t > -1e9 && t < 1e9)) t = 0;
    t -= floor(t / 1024.0) * 1024.0;
    i = (int)t;
    if (i < 0) i = 0;
    if (i > 1023) i = 1023;
    t -= i;
    k = (i + 256) & 1023;
    *sn = lc_sin[i] + (lc_sin[i + 1] - lc_sin[i]) * t;
    *cs = lc_sin[k] + (lc_sin[k + 1] - lc_sin[k]) * t;
}
/* a sprite's part (rl, rt, rw, rh: its frame's pixels) drawn at x, y about the origin ox, oy at scales xs, ys, by the
 * exact blitter (gfx.c draw_sprite_frame; Lite's own copies mark where they put their pixels, above) */
void lcell_sprite(int spr, double rl, double rt, double rw, double rh, double x, double y, double ox, double oy, double xs,
                  double ys, double rot) {
    double u0 = (rl - ox) * xs, u1 = (rl + rw - ox) * xs, v0 = (rt - oy) * ys, v1 = (rt + rh - oy) * ys;
    (void)spr;
    if (rot == 0) {
        lcell_room(x + (u0 < u1 ? u0 : u1), y + (v0 < v1 ? v0 : v1), x + (u0 < u1 ? u1 : u0), y + (v0 < v1 ? v1 : v0), 2);
        return;
    }
    {
        double c, sn, px[4], py[4];
        int X[4], Y[4];
        lc_sincos(rot, &sn, &c);
        px[0] = x + u0 * c + v0 * sn; py[0] = y - u0 * sn + v0 * c;
        px[1] = x + u1 * c + v0 * sn; py[1] = y - u1 * sn + v0 * c;
        px[2] = x + u1 * c + v1 * sn; py[2] = y - u1 * sn + v1 * c;
        px[3] = x + u0 * c + v1 * sn; py[3] = y - u0 * sn + v1 * c;
        if (!lcell_xform(px, py, 4, 1, X, Y)) { lcell_px(0, 0, 320, 240); return; }
        lcell_ipoly(X, Y, 4, 2);
    }
}
/* a big rectangle (a quarter of the frame or more: a dimming overlay) drawn the same as in the last frame changes nothing
 * by itself - what lies under or over it is marked by its own calls; one drawn anew, or no longer drawn, is marked */
typedef struct { double v[8]; uint32_t col; int outline, used; } LcRect;
#define LC_NRECT 8
static LcRect lc_rc[2][LC_NRECT];
static int lc_nrc[2], lc_rcur, lc_rc_over[2];
int lcell_bigrect(double x1, double y1, double x2, double y2, uint32_t col, double alpha, int outline) {
    LcRect r;
    int k, p = lc_rcur ^ 1;
    double w = fabs((x2 - x1) * g_xs), h = fabs((y2 - y1) * g_ys);
    if (w * h < 320 * 240 / 4) return 0;
    memset(&r, 0, sizeof r);
    r.v[0] = x1; r.v[1] = y1; r.v[2] = x2; r.v[3] = y2; r.v[4] = alpha; r.v[5] = g_xs; r.v[6] = g_xo; r.v[7] = g_yo + g_ys * 1e-9;
    r.col = col; r.outline = outline;
    if (lc_nrc[lc_rcur] < LC_NRECT) lc_rc[lc_rcur][lc_nrc[lc_rcur]++] = r;
    else lc_rc_over[lc_rcur] = 1;
    if (lc_rc_over[p]) return 0;
    for (k = 0; k < lc_nrc[p]; k++)
        if (!lc_rc[p][k].used && !memcmp(lc_rc[p][k].v, r.v, sizeof r.v) && lc_rc[p][k].col == col && lc_rc[p][k].outline == outline) {
            lc_rc[p][k].used = 1;
            if (lc_nrc[lc_rcur] <= LC_NRECT && !lc_rc_over[lc_rcur]) lc_rc[lc_rcur][lc_nrc[lc_rcur] - 1].used = 0;
            return 1;                                       /* (the same as last frame's: not marked) */
        }
    return 0;
}
/* the frame's end: last frame's big rectangles not drawn again, marked */
static void lcell_rect_end(void) {
    int k, p = lc_rcur ^ 1;
    for (k = 0; k < lc_nrc[p]; k++)
        if (!lc_rc[p][k].used) {
            const LcRect *r = &lc_rc[p][k];
            lcell_room(r->v[0] < r->v[2] ? r->v[0] : r->v[2], r->v[1] < r->v[3] ? r->v[1] : r->v[3],
                       r->v[0] < r->v[2] ? r->v[2] : r->v[0], r->v[1] < r->v[3] ? r->v[3] : r->v[1], 3);
        }
    if (lc_rc_over[p]) lcell_px(0, 0, 320, 240);
}
static void lcell_rect_next(void) {
    int k;
    lc_rcur ^= 1;
    lc_nrc[lc_rcur] = 0;
    lc_rc_over[lc_rcur] = 0;
    for (k = 0; k < LC_NRECT; k++) lc_rc[lc_rcur][k].used = 0;
}
/* the kept picture went down whole (ffast_bg_before): the frame is that picture, marking starts */
int g_lcell_opt;                        /* -lcells (test): off by default - on the rig the marks cost more than the
                                         * compare saved (2026-11-29: vines +4.5 ms of drawing, present -1 ms; eye shots
                                         * present +3 ms: half the screen marked in many short runs) */
static void lcell_start(void) {
    if (!g_lcell_opt || g_flowey_low_rows || g_flowey_fast < 2 || g_flite_exact || bg_dx || bg_dy ||
        T.pix != g_screen.pix || T.w != 320 || T.h != 240) return;
    memset(lc_cur, 0, sizeof lc_cur);
    lc_cur_ok = 1;
    g_lcell_on = 1;
    lcell_rect_next();
    if (!lc_prev_ok) lc_rc_over[lc_rcur ^ 1] = 1;       /* (the last frame's rectangles unknown: none matches) */
}
/* draw.c, after a drawn frame: the cells to present (with the last frame's), and the check */
void ffast_lcell_end(void) {
    int ok, r;
    if (lc_cur_ok && g_lcell_on) lcell_rect_end();
    ok = lc_cur_ok && g_lcell_on;
    g_lcell_on = 0;
    g_lcell_pres = 0;
    if (ok && lc_prev_ok && lc_prev_serial == bg_keep_serial) {
        extern int dr_pres_ok, dr_pres_sx, dr_pres_sy, dr_pres_x0, dr_pres_x1;
        extern uint64_t dr_pres_mask[30];
        for (r = 0; r < 30; r++) dr_pres_mask[r] = lc_cur[r] | lc_prev[r];
        dr_pres_ok = 1;
        dr_pres_sx = dr_pres_sy = dr_pres_x0 = dr_pres_x1 = 0;
        g_lcell_pres = 1;
        lc_n_tracked++;
        for (r = 0; r < 30; r++) lc_cells += (unsigned long)__builtin_popcountll(dr_pres_mask[r]);
        if (g_lcell_check && lc_shadow && lc_prev_frame) {
            int y, x, bad = 0;
            for (y = 0; y < 240; y++) {
                const uint8_t *a = T.pix + y * 320, *b = lc_shadow + y * 320;
                for (x = 0; x < 320; x++)
                    if (a[x] != b[x] && !((dr_pres_mask[y >> 3] >> (x >> 3)) & 1)) {
                        if (!bad && lc_n_bad < 20) fprintf(stderr, "[lcell] frame %u: pixel %d,%d changed outside the cells\n", (unsigned)g_frame, x, y);
                        bad++;
                    }
            }
            if (bad) { lc_n_bad++; lc_px_bad += (unsigned long)bad; }
        }
    } else lc_n_whole++;
    lc_prev_ok = ok;
    if (ok) { memcpy(lc_prev, lc_cur, sizeof lc_prev); lc_prev_serial = bg_keep_serial; }
    lc_cur_ok = 0;
    if (g_lcell_check && T.pix == g_screen.pix && T.w == 320 && T.h == 240) {
        if (!lc_shadow) lc_shadow = (uint8_t *)xmalloc(320 * 240);
        memcpy(lc_shadow, T.pix, 320 * 240);
        lc_prev_frame = g_frame;
    }
}
void ffast_lcell_report(void) {
    if (lc_n_tracked || lc_n_bad || g_lcell_check)
        printf("lite cells: %lu frames compared in their cells (%.0f cells of 1200 on average), %lu whole; %lu frames with changes outside (%lu pixels)\n",
               lc_n_tracked, lc_n_tracked ? (double)lc_cells / lc_n_tracked : 0.0, lc_n_whole, lc_n_bad, lc_px_bad);
}
void ffast_lcell_reset(void) { lc_n_tracked = lc_n_whole = lc_n_bad = lc_px_bad = lc_cells = 0; }

/* the box on the screen of a group member (the heart: draw_sprite at x, y, unscaled; another: its
 * sprite drawn by default, at any angle within its largest corner distance times its scale), with
 * margins; 0 when unknown or too big */
static int bg_member_box(const Instance *in, BgBox *b) {
    int x, y, kgx, kgy, ngx, ngy, gx, gy, l, t, r, bt;
    Sprite *s;
    if (in->sprite_index < 0 || in->sprite_index >= G.nspr) return 0;
    s = &G.spr[in->sprite_index];
    if (!dfloor_i(in->x, &x) || !dfloor_i(in->y, &y) || !dpow2(g_xs, &kgx, &ngx) || !dpow2(g_ys, &kgy, &ngy) || ngx || ngy ||
        !dint(g_xo, &gx) || !dint(g_yo, &gy) || kgx > 0 || kgy > 0)
        return 0;
    if (in->obj == bg_heart) {
        l = x - s->ox - 2; t = y - s->oy - 2; r = x - s->ox + s->w + 3; bt = y - s->oy + s->h + 3;
    } else {
        int32_t xs, ys, m;
        int64_t ex, ey, d2, rr = 0;
        if (!ffx16(in->image_xscale, &xs) || !ffx16(in->image_yscale, &ys)) return 0;
        if (xs < 0) xs = -xs;
        if (ys < 0) ys = -ys;
        m = xs > ys ? xs : ys;
        if (m > 4 * 65536) return 0;
        ex = s->ox > s->w - s->ox ? s->ox : s->w - s->ox;
        ey = s->oy > s->h - s->oy ? s->oy : s->h - s->oy;
        d2 = ex * ex + ey * ey;
        while (rr * rr < d2) rr++;
        rr = ((rr * m) >> 16) + 3;
        l = x - (int)rr; t = y - (int)rr; r = x + (int)rr + 1; bt = y + (int)rr + 1;
    }
    b->x0 = (l >> -kgx) + gx - 1;
    b->y0 = (t >> -kgy) + gy - 1;
    b->x1 = (r >> -kgx) + gx + 2;
    b->y1 = (bt >> -kgy) + gy + 2;
    if (b->x0 < 0) b->x0 = 0;
    if (b->y0 < 0) b->y0 = 0;
    if (b->x1 > T.w) b->x1 = T.w;
    if (b->y1 > T.h) b->y1 = T.h;
    if (b->x1 <= b->x0 || b->y1 <= b->y0) { b->x1 = b->x0; b->y1 = b->y0; }    /* off the screen: nothing */
    return b->x1 - b->x0 <= BG_HBOX && b->y1 - b->y0 <= BG_HBOX;
}
/* The vine attack: its vines (obj_gigavine, depth 9) and their warning lines (obj_gigavine_preview) lie between the
 * background pipes and the arms, and ended the body's run after its first layer - no composite through the whole
 * attack, the body drawn on every drawn frame.  They no longer end it: a vine (no Draw event: its sprite only) is drawn
 * right after the body instead, and a warning's Draw event runs in its place (it creates the vine: the game the same)
 * with its two lines kept and drawn after the body too.  So they show in front of the arms, not behind them. */
#define BG_NPOST 128
#define BG_NLINE 128
static int bg_vine = -2, bg_vwarn;
static Instance *bg_post[BG_NPOST];
static int bg_npost, bg_nline, bg_post_due;
/* S1v: the screen kept on a kept frame just before the first body layer in front of the vines (depth below theirs).
 * It is kept in S1, which otherwise only the group inside the body uses (the heart, depth 10): with a group, S1 as the
 * group keeps it (the screen before the group) serves as well, since S2 is kept without the group (no more memory for
 * it on an 8 MB PC). */
#define BG_VDEPTH 9.0
#define bg_s1v bg_s1
static uint32_t bg_s1v_serial;
static struct { double x1, y1, x2, y2, w, a; uint32_t col; } bg_line[BG_NLINE];
int g_ffast_capture;                  /* prim_line_width: keep the line (bg_line) instead of drawing it */
int g_ffast_nopost;                   /* -nopost (test): the vine attack ends the run, as before */
void ffast_capture_linew(double x1, double y1, double x2, double y2, double w, uint32_t col, double alpha) {
    if (bg_nline >= BG_NLINE) return;
    bg_line[bg_nline].x1 = x1; bg_line[bg_nline].y1 = y1; bg_line[bg_nline].x2 = x2; bg_line[bg_nline].y2 = y2;
    bg_line[bg_nline].w = w; bg_line[bg_nline].a = alpha; bg_line[bg_nline].col = col;
    bg_nline++;
}
/* draw.c, once the run has ended: the vines held back (to draw now) and the kept lines (drawn here, after them) */
int ffast_post_take(Instance ***list) {
    int n = bg_npost;
    *list = bg_post;
    bg_npost = 0;
    bg_post_due = 0;
    return n;
}
int ffast_post_due(void) { return bg_post_due; }
/* draw.c ffast_post: Plain's held-back flytrap and blasts (bg_kind) are drawn after the body's front layers went back
 * on top of the others - on top of everything the body has (the layers put back are those in front of depth 9: the arms
 * and stalks they lie in front of, and where held-back flies share their rows, the whole row's span of them); the face
 * and pipes in front of them are mostly elsewhere on the screen */
static int f386_held(const Instance *in);
int ffast_post_ontop(const Instance *in) {
    if (F386(F386_HOLD)) return f386_held(in);
    return g_flowey_fast >= 3 && !g_flite_exact && in->obj >= 0 &&
           (in->obj == pl_venus_o || in->obj == pl_venusbg_o || in->obj == pl_nukex_o);
}
void ffast_post_begin(void) {
    g_ffast_posting = 1;
    post_full = 0;
    g_ffast_mark = g_flowey_fast >= 2 && !g_flite_exact;
    if (g_ffast_mark) { int y; for (y = 0; y < 256; y++) { pm_x0[y] = 32767; pm_x1[y] = -1; } }
    post_x0 = post_y0 = 1 << 30;
    post_x1 = post_y1 = -(1 << 30);
}
/* Lite: the pixels where S2 differs from S1v as runs, found once per kept picture (the compare of the whole screen was
 * ~20 ms of a 386DX-40's drawn frame in the vine attack, and the kept picture now lasts) - the same pixels put back */
static uint32_t fm_serial;
static uint16_t *fm_run;       /* x0, x1 pairs */
static int fm_cap, fm_rs[242], fm_ok;
static void fm_build(void) {
    int y, x;
    if (fm_ok && fm_serial == bg_keep_serial && fm_rs[0] == -1 - T.h) return;
    {
        int nr = 0;
        fm_ok = 1;
        for (y = 0; y < T.h; y++) {
            const uint8_t *a = bg_s1v + (size_t)y * T.w, *kp = bg_s2 + (size_t)y * T.w;
            fm_rs[y + 1] = nr;
            x = 0;
            while (x < T.w) {
                int s;
                while (x + 4 <= T.w) {
                    uint32_t va, vk;
                    memcpy(&va, a + x, 4);
                    memcpy(&vk, kp + x, 4);
                    if (va != vk) break;
                    x += 4;
                }
                while (x < T.w && a[x] == kp[x]) x++;
                if (x >= T.w) break;
                s = x;
                while (x < T.w && a[x] != kp[x]) x++;
                if (nr + 2 > fm_cap) {
                    fm_cap = fm_cap ? fm_cap * 2 : 4096;
                    fm_run = (uint16_t *)xrealloc(fm_run, sizeof(uint16_t) * fm_cap);
                }
                fm_run[nr++] = (uint16_t)s;
                fm_run[nr++] = (uint16_t)x;
            }
        }
        fm_rs[T.h + 1] = nr;
        fm_rs[0] = -1 - T.h;
        fm_serial = bg_keep_serial;
    }
}
/* the lines, then the body's layers in front of the vines back on top: where the kept picture (S2) differs from the one
 * kept just before those layers (S1v) - both moved as the view moved (bg_dx, bg_dy) */
void ffast_post_end(void) {
    int k, n = bg_nline, x, y, x0, y0, x1, y1, row_step = flowey_row_step();
    bg_nline = 0;
    gfx_flush();
    for (k = 0; k < n; k++) prim_line_width(bg_line[k].x1, bg_line[k].y1, bg_line[k].x2, bg_line[k].y2, bg_line[k].w, bg_line[k].col, bg_line[k].a);
    gfx_flush();
    g_ffast_posting = 0;
    if (g_ffast_mark) {
        /* Lite: the front layers back only where the held-back drawing marked (the polygons, lines and boxes) */
        g_ffast_mark = 0;
        if (!post_full && bg_have && bg_s1v && (bg_sig_h || bg_s1v_serial == bg_keep_serial) && !bg_dx && !bg_dy &&
            T.w == 320 && T.h <= 240) {
            fm_build();
            for (y = 0; y < T.h; y += row_step) {
                int r, a0 = pm_x0[y], a1 = pm_x1[y];
                uint8_t *d;
                const uint8_t *kp;
                if (a1 <= a0) continue;
                d = T.pix + (size_t)y * T.w;
                kp = bg_s2 + (size_t)y * T.w;
                for (r = fm_rs[y + 1]; r < fm_rs[y + 2]; r += 2) {
                    int b0 = fm_run[r], b1 = fm_run[r + 1];
                    if (b0 < a0) b0 = a0;
                    if (b1 > a1) b1 = a1;
                    if (b0 < b1) memcpy(d + b0, kp + b0, (size_t)(b1 - b0));
                }
            }
            return;
        }
    }
    if (!bg_have || !bg_s1v || (!bg_sig_h && bg_s1v_serial != bg_keep_serial)) return;
    if (n || post_full) { x0 = 0; y0 = 0; x1 = T.w; y1 = T.h; }
    else { x0 = post_x0; y0 = post_y0; x1 = post_x1; y1 = post_y1; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (row_step == 2) y0 += y0 & 1;
    if (x1 > T.w) x1 = T.w;
    if (y1 > T.h) y1 = T.h;
    if (g_flowey_fast >= 2 && !bg_dx && !bg_dy && T.w == 320 && T.h <= 240) {
        fm_build();
        for (y = y0; y < y1; y += row_step) {
            int r;
            uint8_t *d = T.pix + (size_t)y * T.w;
            const uint8_t *kp = bg_s2 + (size_t)y * T.w;
            for (r = fm_rs[y + 1]; r < fm_rs[y + 2]; r += 2) {
                int a0 = fm_run[r], a1 = fm_run[r + 1];
                if (a0 < x0) a0 = x0;
                if (a1 > x1) a1 = x1;
                if (a0 < a1) memcpy(d + a0, kp + a0, (size_t)(a1 - a0));
            }
        }
        return;
    }
    for (y = y0; y < y1; y += row_step) {
        int sy = y - bg_dy;
        const uint8_t *a, *kp;
        uint8_t *d = T.pix + (size_t)y * T.w;
        if (sy < 0) sy = 0;
        if (sy >= T.h) sy = T.h - 1;
        a = bg_s1v + (size_t)sy * T.w;
        kp = bg_s2 + (size_t)sy * T.w;
        if (!bg_dx) {
            /* (four at a time where all four are alike: most of the screen) */
            for (x = x0; x < x1 && (x & 3); x++) if (a[x] != kp[x]) d[x] = kp[x];
            for (; x + 4 <= x1; x += 4) {
                uint32_t va, vk;
                memcpy(&va, a + x, 4);
                memcpy(&vk, kp + x, 4);
                if (va == vk) continue;
                if (a[x] != kp[x]) d[x] = kp[x];
                if (a[x + 1] != kp[x + 1]) d[x + 1] = kp[x + 1];
                if (a[x + 2] != kp[x + 2]) d[x + 2] = kp[x + 2];
                if (a[x + 3] != kp[x + 3]) d[x + 3] = kp[x + 3];
            }
            for (; x < x1; x++) if (a[x] != kp[x]) d[x] = kp[x];
        } else
            for (x = x0; x < x1; x++) {
                int sx = x - bg_dx;
                if (sx < 0) sx = 0;
                if (sx >= T.w) sx = T.w - 1;
                if (a[sx] != kp[sx]) d[x] = kp[sx];
            }
    }
}
static uint8_t *bg_isbody;           /* per object: one of bg_names (made with bg_objs; given back after the fight) */
static int bg_kind(const Instance *in) {     /* 1 body, 2 a group member, 3 held back (above), 0 nothing drawn, -1 anything else */
    int k;
    BgBox b;
    Handler *hd;
    if (in->marked || !in->active || !in->visible) return 0;
    if (bg_isbody && (unsigned)in->obj < (unsigned)G.nobj) { if (bg_isbody[in->obj]) return 1; }
    else for (k = 0; k < BG_NAMES; k++) if (in->obj == bg_objs[k]) return 1;
    if (bg_vine == -2) { bg_vine = find_object("obj_gigavine"); bg_vwarn = find_object("obj_gigavine_preview"); }
    if (!g_ffast_nopost && in->obj >= 0 && (in->obj == bg_vine || in->obj == bg_vwarn)) return 3;
    /* (Lite: the heart and the small things inside the body are held back like the vines - drawn after it, the layers
     * in front of them put back on top - instead of making a group: the heart's blinking after a hit, or a healing
     * item passing, then no longer changes the run and draws the whole body again) */
    if (in->obj == bg_heart) return g_flowey_fast >= 2 && !g_flite_exact && !g_ffast_nopost ? 3 : 2;
    /* (Plain: the flytrap (depth 7) and the bombs' blasts (depth 0) lie between the body's layers and ended its run, so
     * the body's front - the pipes, the face, the eyes - was drawn anew on every drawn frame of those attacks, its pipe
     * pieces turned again each time (rig 2026-12-03: the flytrap attack's draw ~310 ms with them).  Held back like the
     * vines instead, the body then kept, and drawn last of all (draw.c ffast_post, ffast_post_ontop): on top of the
     * body - correct for the arms and stalks behind them; the face and pipes in front of them are mostly elsewhere on
     * the screen.  Their Draw events only draw (the flytrap's draw_sprite_ext; the blasts have none): the game is the
     * same) */
    if (F386(F386_HOLD)) { if (!g_ffast_nopost && f386_held(in)) return 3; }    /* (the 386 level: above - Plain's three too) */
    else if (g_flowey_fast >= 3 && !g_flite_exact && !g_ffast_nopost) {
        if (pl_venus_o == -2) {
            pl_venus_o = find_object("obj_venus_pl");
            pl_venusbg_o = find_object("obj_venus_pl_bg");
            pl_nukex_o = find_object("obj_floweynukesplosion");
        }
        if (in->obj >= 0 && (in->obj == pl_venus_o || in->obj == pl_venusbg_o || in->obj == pl_nukex_o)) return 3;
    }
    hd = obj_handler(in->obj, EV_DRAW);
    if (in->sprite_index < 0 && !hd) return 0;
    if (!hd && bg_member_box(in, &b)) return g_flowey_fast >= 2 && !g_flite_exact && !g_ffast_nopost ? 3 : 2;
    return -1;
}
/* Lite: an attack is on (bullets, vines, their warnings): the body stays as kept until it is over (its layers still
 * run their Draw events every frame - the game is the same - and a change of the run draws it again) */
static int lite_obj[4] = {-2};
static int lite_attack(void) {
    int k, n = 0;
    if (g_flowey_fast < 2) return 0;
    if (lite_obj[0] == -2) {
        static const char *nm[4] = {"obj_floweybullet_parent", "obj_6bparent", "obj_gigavine_preview", "obj_6flasher"};
        for (k = 0; k < 4; k++) lite_obj[k] = find_object(nm[k]);
    }
    for (k = 0; k < 3; k++) if (lite_obj[k] >= 0) n += inst_number(lite_obj[k]);
    return n > 0;
}
/* draw.c, before the instances: this frame's run and what to do with it */
void ffast_bg_begin(Instance **dl, int n) {
    int i, sig[BG_SIG], ns = 0, started = 0, grp = 0, k;
    uint64_t v[2];
    int32_t gx, gy;
    bg_mode = 0;
    g_flowey_half_draw = g_flowey_low_rows;
    bg_state = 0;
    bg_grp = 0;
    bg_nmem = 0;
    bg_npost = bg_nline = bg_post_due = 0;
    if (g_ffast_nobg || T.pix != g_screen.pix || T.w != 320 || T.h > 240) { bg_have = 0; return; }
    if (bg_heart == -2) {
        for (k = 0; k < BG_NAMES; k++) bg_objs[k] = find_object(bg_names[k]);
        bg_heart = find_object("obj_vsflowey_heart");
    }
    if (!bg_isbody) {
        bg_isbody = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
        for (k = 0; k < BG_NAMES; k++) if ((unsigned)bg_objs[k] < (unsigned)G.nobj) bg_isbody[bg_objs[k]] = 1;
    }
    for (i = 0; i < n && ns < BG_SIG; i++) {
        int kd = bg_kind(dl[i]);
        if (kd == 0 || kd == 3) continue;
        if (kd == 1) { sig[ns++] = dl[i]->id; started = 1; if (grp == 1) grp = 2; continue; }
        /* the group: after the body has begun, its members one after the other, once */
        if (kd == 2 && started && grp < 2 && bg_nmem < BG_NMEM) { grp = 1; bg_mem[bg_nmem++] = dl[i]; sig[ns++] = -dl[i]->id; continue; }
        break;
    }
    if (grp == 1) { ns -= bg_nmem; bg_nmem = 0; }     /* no body after the group: the run ends before it */
    if (ns - bg_nmem < 4) { bg_have = 0; bg_nmem = 0; return; }       /* no body to speak of */
    v[0] = dbits(g_xs); v[1] = dbits(g_ys);
    if (!ffx16(g_xo, &gx) || !ffx16(g_yo, &gy)) { bg_have = 0; bg_nmem = 0; return; }
    if (bg_have && (bg_drawn < BG_EVERY_NOW - 1 || lite_attack()) && ns == bg_nsig && (bg_nmem > 0) == bg_sig_h && bg_sigw == T.w && bg_sigh == T.h &&
        !memcmp(sig, bg_sig, sizeof(int) * ns) && !memcmp(v, bg_sig_v, sizeof v)) {
        bg_dx = rnd16(gx - bg_gx);
        bg_dy = rnd16(gy - bg_gy);
        if (bg_dx >= -8 && bg_dx <= 8 && bg_dy >= -8 && bg_dy <= 8) {
            bg_mode = 2;
            bg_drawn++;
            g_st_bgreused++;
            return;
        }
        g_st_bgwhy[3]++;
    } else g_st_bgwhy[!bg_have ? 0 : bg_drawn >= BG_EVERY_NOW - 1 ? 1 : 2]++;
    if (!bg_s2) {
        bg_s1 = (uint8_t *)xmalloc(320 * 240);
        bg_s2 = (uint8_t *)xmalloc(320 * 240);
        gfx_ffast_charge(2 * 320 * 240);
    }
    memcpy(bg_sig, sig, sizeof(int) * ns);
    memcpy(bg_sig_v, v, sizeof v);
    bg_gx = gx;
    bg_gy = gy;
    bg_dx = bg_dy = 0;
    bg_nsig = ns;
    bg_sig_h = bg_nmem > 0;
    bg_sigw = T.w;
    bg_sigh = T.h;
    bg_have = 0;
    bg_mode = 1;
    /* A future view shift can read either parity from the saved body. */
    g_flowey_half_draw = 0;
    bg_drawn = 0;
    bg_keep_serial++;
    g_st_bgkept++;
}
/* the group's boxes now (at its first member: the instances do not move while the body is drawn) */
static void bg_group_boxes(void) {
    int m;
    bg_gok = 1;
    for (m = 0; m < bg_nmem; m++)
        if (!bg_member_box(bg_mem[m], &bg_box[m])) { bg_gok = 0; bg_box[m].x1 = bg_box[m].x0; bg_box[m].y1 = bg_box[m].y0; }
}
/* the group has been drawn */
static void bg_group_end(void) {
    int m, x, y;
    if (bg_grp != 1) return;
    bg_grp = 2;
    gfx_flush();
    for (m = 0; m < bg_nmem; m++) {
        const BgBox *b = &bg_box[m];
        int w = b->x1 - b->x0;
        if (bg_mode == 1) {
            /* a kept frame: the boxes as drawn */
            if (!bg_kpix) bg_kpix = (uint8_t (*)[BG_HBOX * BG_HBOX])xcalloc(BG_NMEM, sizeof *bg_kpix);
            for (y = b->y0; y < b->y1; y++) memcpy(bg_kpix[m] + (y - b->y0) * w, T.pix + (size_t)y * T.w + b->x0, (size_t)w);
            continue;
        }
        /* a copied-back frame: the body layers above the group back on it */
        if (g_lcell_on) lcell_px(b->x0, b->y0, b->x1, b->y1);
        for (y = b->y0 + (g_flowey_half_draw && (b->y0 & 1)); y < b->y1; y += 1 + g_flowey_half_draw) {
            int sy = y - bg_dy;
            const uint8_t *a, *k;
            uint8_t *d = T.pix + (size_t)y * T.w;
            if (sy < 0) sy = 0;
            if (sy >= T.h) sy = T.h - 1;
            a = bg_s1 + (size_t)sy * T.w;
            k = bg_s2 + (size_t)sy * T.w;
            for (x = b->x0; x < b->x1; x++) {
                int sx = x - bg_dx;
                if (sx < 0) sx = 0;
                if (sx >= T.w) sx = T.w - 1;
                if (a[sx] != k[sx]) d[x] = k[sx];
            }
        }
    }
}
/* the end of the run: keep S2 (without the group) */
static void bg_close(void) {
    if (bg_state != 1) return;
    bg_group_end();
    bg_state = 2;
    g_flowey_half_draw = g_flowey_low_rows;
    if (bg_npost || bg_nline) bg_post_due = 1;     /* (draw.c draws them now, after S2 is kept) */
    if (bg_mode == 1) {
        int m;
        gfx_flush();
        memcpy(bg_s2, T.pix, (size_t)T.w * T.h);
        bg_have = 1;
        if (!bg_nmem) return;
        if (bg_grp != 2 || !bg_gok) { bg_have = 0; return; }
        for (m = 0; m < bg_nmem; m++) {
            /* where the member changed the screen and nothing later drew: the screen from before it (S1v the same) */
            const BgBox *b = &bg_box[m];
            int x, y, w = b->x1 - b->x0, v = 0;
            for (y = b->y0; y < b->y1; y++) {
                uint8_t *d = bg_s2 + (size_t)y * T.w, *dv = v ? bg_s1v + (size_t)y * T.w : NULL;
                const uint8_t *a = bg_s1 + (size_t)y * T.w, *h = bg_kpix[m] + (y - b->y0) * w - b->x0;
                for (x = b->x0; x < b->x1; x++) {
                    if (d[x] == h[x] && h[x] != a[x]) d[x] = a[x];
                    if (dv && dv[x] == h[x] && h[x] != a[x]) dv[x] = a[x];
                }
            }
        }
    }
}
/* before an instance's Draw event: 1 = draw it as on a skipped frame */
int ffast_bg_before(Instance *in) {
    int kd, m;
    if (!bg_mode || bg_state == 2) return 0;
    kd = bg_kind(in);
    if (kd == 0) return 0;
    if (kd == 3) {
        /* (before the body: drawn in its place; held back only inside it) */
        if (bg_state != 1) return 0;
        if ((in->obj == bg_vine && !obj_handler(in->obj, EV_DRAW)) ||
            (g_flowey_fast >= 2 && !g_flite_exact && in->obj != bg_vwarn)) {
            /* (Lite: the heart's Draw event only draws its sprite: run later, nothing in the game changes) */
            if (bg_npost < BG_NPOST) { bg_post[bg_npost++] = in; return 2; }
        } else if (in->obj == bg_vwarn && bg_nline <= BG_NLINE - 4) return 3;
        bg_close();                  /* (more than there is room for: the run ends here, as before) */
        return 0;
    }
    for (m = 0; m < bg_nmem && bg_mem[m] != in; m++) ;
    if (kd == 1 || (kd == 2 && bg_state == 1 && m < bg_nmem)) {
        if (bg_state == 0) {
            bg_state = 1;
            if (bg_mode == 2) {
                /* the kept picture goes over the whole target (every row, to both edges): what is held for the
                 * target is dropped unwritten, and the copy itself is held (gfx.c) - in the soul segments the
                 * darkness, a fill of the whole screen, follows it before anything else draws */
                if (!g_flowey_half_draw) gfx_hold_copy(bg_copy_held);
                else { gfx_flush(); PROF_PUSH(P_PLATE); bg_copy_moved(T.pix, bg_s2); PROF_POP(); }
                lcell_start();
            }
        }
        if (kd == 1) {
            bg_group_end();
            if (bg_mode == 1 && !bg_nmem && bg_s1v_serial != bg_keep_serial && !g_ffast_nopost && in->depth < BG_VDEPTH) {
                gfx_flush();
                memcpy(bg_s1v, T.pix, (size_t)T.w * T.h);
                bg_s1v_serial = bg_keep_serial;
            }
            return bg_mode == 2;
        }
        if (bg_grp == 0) {
            /* the group begins: its boxes; a kept frame keeps the screen before it, a copied-back
             * frame puts that screen back in the boxes */
            bg_grp = 1;
            gfx_flush();
            bg_group_boxes();
            if (bg_mode == 1) memcpy(bg_s1, T.pix, (size_t)T.w * T.h);
            else {
                int k, y;
                int row_step = 1 + g_flowey_half_draw;
                for (k = 0; k < bg_nmem; k++) {
                    const BgBox *b = &bg_box[k];
                    y = b->y0 + (g_flowey_half_draw && (b->y0 & 1));
                    for (; y < b->y1; y += row_step)
                        bg_row_moved(T.pix + (size_t)y * T.w, bg_s1, y, b->x0, b->x1);
                }
            }
        }
        return 0;
    }
    bg_close();
    return 0;
}
/* draw.c: something else is drawn (a tile), or the instances are done */
void ffast_bg_barrier(void) { if (bg_mode) bg_close(); }

/* the reduced picture is drawn in the fight's room, when it is drawn at 320x240 */
static int fight_room = -2;
static void fight_room_find(void) {
    if (fight_room == -2) {
        int i;
        fight_room = -1;
        for (i = 0; i < G.nroom; i++)
            if (!strcmp(G.room[i].name->s, "room_floweyx")) { fight_room = i; break; }
        lru.lnext = lru.lprev = &lru;
    }
}
/* the current room is the fight's (draw.c: "486 full" draws it at 320x240 with the reduced picture) */
int ffast_fight_room(void) { fight_room_find(); return fight_room >= 0 && R.index == fight_room; }
int ffast_frame(int lowres, int native_lo) {
    int on;
    g_lcell_on = 0;                                       /* (Lite's cells: from the kept picture's copy on) */
    lc_cur_ok = 0;
    fight_room_find();
    {
        /* collide.c, step.c: the far-apart and outside-room tests without boxes, for this fight's
         * many moving rotated bullets (exact; not worth their cost elsewhere) */
        extern int g_reach_rejects, g_noreach;
        g_reach_rejects = R.index == fight_room && !g_noreach;
    }
    on = g_flowey_fast != 0 && R.index == fight_room && lowres && !native_lo && g_screen.w == 320 &&
         (g_flowey_fast > 0 || lowres);
    g_ffast_on = on;
    /* (6.22's Low - Lite at 100 rows in mode Y - was taken out in 6.23 at the user's word; its value 3 is now Plain,
     * which draws all 240 rows: the 100-row output stays off) */
    g_flowey_low_rows = 0;
    g_flowey_half_draw = 0;          /* pre-draw may be part of a full retained body */
    {
        /* vm.c: vm_run_event's fight and -objprof paths (one flag tested there) */
        extern int g_vm_cold, g_objprof;
        g_vm_cold = on || g_objprof;
    }
    {
        /* vm.c: on the fight's skipped frames sprite draws with pure arguments are jumped over */
        extern int g_nskip_on;
        if (!on && g_nskip_on) vm_nskip_restore();
        g_nskip_on = on;
    }
    if (!on && ent_n) ffast_flush();                      /* out of the fight: the memory back */
    if (on && ntrans) {
        int k;
        for (k = 0; k < ntrans; k++)
            if (g_frame - trans[k]->used > 16) { ent_free(trans[k]); k--; }
    }
    if (!on && (rec || bg_kpix || bg_isbody || f386_tab || pl_fm)) { free(rec); rec = NULL; free(bg_kpix); bg_kpix = NULL; free(bg_isbody); bg_isbody = NULL; free(f386_tab); f386_tab = NULL; free(pl_fm); pl_fm = NULL; }
    if (!on && bg_s2) {
        /* (the two 320x240 background pictures too: they kept 150 KB, counted against the graphics cache, for the rest
         * of the game) */
        free(bg_s1); free(bg_s2); bg_s1 = bg_s2 = NULL;
        gfx_ffast_charge(-2L * 320 * 240);
        bg_have = 0;
    }
    if (on && cache_room != R.index) { ffast_flush(); cache_room = R.index; }
    if (!on) cache_room = -1;
    g_ffast_active = on && !g_null_render;
    {
        extern int g_flite_draw, g_flite_col;   /* gfx.c: Lite's integer polygons and lines; collide.c: its heart test */
        g_flite_draw = g_ffast_active && g_flowey_fast >= 2;
        g_flite_col = on && g_flowey_fast >= 2 && !g_flite_exact;
        if (g_flite_col) {
            static int explosion = -2;
            if (explosion == -2) explosion = find_sprite("spr_floweynuke_explosion");
            g_lite_nuke_explosion = explosion;
        } else g_lite_nuke_explosion = -1;
        /* Lite: the body layers that only decorate (pipe rings, background pipes, side stalks, vines, the body behind,
         * the flesh face) run their Draw events only on the frames that draw them (the kept body's refresh): nothing
         * else reads what they work out (their siner, the rings' colours), they make no instances and draw no random
         * numbers; on the other frames they cost a 386DX-40 several ms a step */
        if (on && g_flowey_fast >= 2 && !g_flite_exact) {
            static uint8_t *vis;
            if (!vis) {
                static const char *nm[] = {"obj_floweypipetest", "obj_floweypipetest_2", "obj_floweypipetest_3", "obj_bgpipe",
                                           "obj_sidestalk", "obj_vines_flowey", "obj_flowey_bgdraw", "obj_fleshface"};
                int k;
                vis = (uint8_t *)xcalloc((size_t)G.nobj, 1);
                for (k = 0; k < (int)(sizeof nm / sizeof nm[0]); k++) { int o = find_object(nm[k]); if (o >= 0) vis[o] = 1; }
            }
            g_flite_vis = vis;
        } else g_flite_vis = NULL;
        {
            /* natives.c, step.c: the parked eye shots are left alone (Lite and Plain; not with -litenoapprox) */
            extern int g_park_obj;
            static int eyeshot = -2;
            if (eyeshot == -2) eyeshot = find_object("obj_eyeshot_a");
            g_park_obj = g_flite_vis && !g_flite_noapprox ? eyeshot : -1;
        }
    }
    if (g_debug && on && g_frame % 30 == 0) {
        static unsigned long h0, m0;
        XEnt *x;
        uint32_t wb = 0, wn = 0;
        for (x = lru.lnext; x != &lru; x = x->lnext) if (g_frame - x->used <= 30) { wb += x->bytes; wn++; }
        extern unsigned long g_st_nskip;
        printf("[ffast] frame %u: %u copies, %u KB (%u, %u KB drawn in the last 30 frames); last 30 frames %lu drawn, %lu made;"
               " code: %lu rows drawn, %lu made, peak %lu KB; %lu hidden by a cover; body kept %lu, copied back %lu"
               " (kept: %lu none, %lu turn, %lu other run, %lu moved); %lu draws skippable\n",
               (unsigned)g_frame, (unsigned)ent_n, (unsigned)(ent_bytes / 1024), (unsigned)wn, (unsigned)(wb / 1024),
               g_st_ffhits - h0, g_st_ffmiss - m0, g_st_ffjrows,
               g_st_ffjmade, g_st_ffjbytes_max / 1024, g_st_ffcovered, g_st_bgkept, g_st_bgreused, g_st_bgwhy[0], g_st_bgwhy[1],
               g_st_bgwhy[2], g_st_bgwhy[3], g_st_nskip);
        h0 = g_st_ffhits;
        m0 = g_st_ffmiss;
        if (g_frame % 300 == 0) {
            /* what the cache holds, by image */
            XEnt *x;
            for (x = lru.lnext; x != &lru; x = x->lnext) {
                XEnt *y;
                uint32_t n = 0, b = 0;
                for (y = lru.lnext; y != x && y->gid != x->gid; y = y->lnext) ;
                if (y != x) continue;          /* image counted already */
                for (y = x; y != &lru; y = y->lnext) if (y->gid == x->gid) { n++; b += y->bytes; }
                if (b >= 4096) printf("    gid %5d %3dx%-3d: %3u copies %4u KB\n", x->gid, G.gfx[x->gid].w, G.gfx[x->gid].h, (unsigned)n,
                                    (unsigned)(b / 1024));
            }
        }
    }
    return on;
}
