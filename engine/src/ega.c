/* ega.c: the picture of the EGA mode - 320x200 in the 16 EGA colours, BIOS mode 0Dh (the user's wish, 2026-11-19) -
 * and of VGA 640x480 in 16 colours.
 *
 * The nearest colour, plain: UNDERTALE has many simple colours (its monsters are white on black), so every palette
 * colour becomes the nearest of the 16 EGA colours by a weighted RGB distance (3:4:2) - except that a clearly coloured
 * one (chroma, max - min, at least 60) is matched only among the EGA colours of a similar hue (within 30 degrees) and
 * the greys, so Snowdin's wood becomes brown, not light red, while a muted colour may still become grey.  A pattern
 * (25, 50 or 75% of a second colour in a 4x4 ordered grid) only where even that is far off (error above 30000 - the
 * strong oranges and golds the EGA lacks: 5 of the palette's 256) and the pattern cuts the error to under 40%; its
 * second colour is of the same group and itself near (within 2.5x the error), the mix taken in linear light.  The
 * snowy ground of Snowdin is white (below).
 * (The first version dithered every colour - a spread of 100 - "WAY TOO MUCH dithering", the user, 2026-11-19.)
 * Chosen by eye on Ruins, Snowdin, Waterfall, Hotland, the intro and battles against OKLab nearest colours (paths and
 * floors merged, Waterfall one blue, silhouettes grey or blue) and looser patterns (dotted floors and walls) - scratch
 * ega/tune*.py.  Integers only (the no-FPU build computes it as fast).  Tests: UT_EGAT=N the pattern threshold (a big
 * one: no patterns), UT_EGAPLAN=FILE writes each palette colour's 16 cells.
 *
 * VGA 640x480 in 16 colours is not held to the EGA's colours (the user, 2026-11-19): its DAC takes any 16, so pal16_update
 * picks 16 for what the screen shows - the frame's colours (a quarter of its pixels counted) clustered by weighted
 * k-means (weight: the square root of a colour's count, so a small sprite's colour still pulls a cluster; a cluster
 * mostly one colour takes that colour exactly), each new colour put in the slot of the nearest old one.  They are
 * chosen again only when the frame is shown much worse than the frame they were chosen for (a new room, a fade: the
 * colours follow it down to black and up again); the nearest-colour rule above maps the palette to them (without the
 * EGA's hue groups and white snow; a pattern only where even the nearest is far off). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ega.h"

const uint8_t ega_rgb[16][3] = {
    {0x00, 0x00, 0x00}, {0x00, 0x00, 0xAA}, {0x00, 0xAA, 0x00}, {0x00, 0xAA, 0xAA},
    {0xAA, 0x00, 0x00}, {0xAA, 0x00, 0xAA}, {0xAA, 0x55, 0x00}, {0xAA, 0xAA, 0xAA},
    {0x55, 0x55, 0x55}, {0x55, 0x55, 0xFF}, {0x55, 0xFF, 0x55}, {0x55, 0xFF, 0xFF},
    {0xFF, 0x55, 0x55}, {0xFF, 0x55, 0xFF}, {0xFF, 0xFF, 0x55}, {0xFF, 0xFF, 0xFF}};
static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
/* sRGB -> linear light, 0..65535 (the exact sRGB curve) */
static const uint16_t lin16[256] = {
        0,    20,    40,    60,    80,    99,   119,   139,   159,   179,   199,   219,   241,   264,   288,   313,
      340,   367,   396,   427,   458,   491,   526,   562,   599,   637,   677,   718,   761,   805,   851,   898,
      947,   997,  1048,  1101,  1156,  1212,  1270,  1330,  1391,  1453,  1517,  1583,  1651,  1720,  1790,  1863,
     1937,  2013,  2090,  2170,  2250,  2333,  2418,  2504,  2592,  2681,  2773,  2866,  2961,  3058,  3157,  3258,
     3360,  3464,  3570,  3678,  3788,  3900,  4014,  4129,  4247,  4366,  4488,  4611,  4736,  4864,  4993,  5124,
     5257,  5392,  5530,  5669,  5810,  5953,  6099,  6246,  6395,  6547,  6700,  6856,  7014,  7174,  7335,  7500,
     7666,  7834,  8004,  8177,  8352,  8528,  8708,  8889,  9072,  9258,  9445,  9635,  9828, 10022, 10219, 10417,
    10619, 10822, 11028, 11235, 11446, 11658, 11873, 12090, 12309, 12530, 12754, 12980, 13209, 13440, 13673, 13909,
    14146, 14387, 14629, 14874, 15122, 15371, 15623, 15878, 16135, 16394, 16656, 16920, 17187, 17456, 17727, 18001,
    18277, 18556, 18837, 19121, 19407, 19696, 19987, 20281, 20577, 20876, 21177, 21481, 21787, 22096, 22407, 22721,
    23038, 23357, 23678, 24002, 24329, 24658, 24990, 25325, 25662, 26001, 26344, 26688, 27036, 27386, 27739, 28094,
    28452, 28813, 29176, 29542, 29911, 30282, 30656, 31033, 31412, 31794, 32179, 32567, 32957, 33350, 33745, 34143,
    34544, 34948, 35355, 35764, 36176, 36591, 37008, 37429, 37852, 38278, 38706, 39138, 39572, 40009, 40449, 40891,
    41337, 41785, 42236, 42690, 43147, 43606, 44069, 44534, 45002, 45473, 45947, 46423, 46903, 47385, 47871, 48359,
    48850, 49344, 49841, 50341, 50844, 51349, 51858, 52369, 52884, 53401, 53921, 54445, 54971, 55500, 56032, 56567,
    57105, 57646, 58190, 58737, 59287, 59840, 60396, 60955, 61517, 62082, 62650, 63221, 63795, 64372, 64952, 65535,
};

uint8_t (*ega_cell)[256];
uint32_t (*ega_tab)[8][256];          /* [y & 3][bit position k][index]: the pixel's bit in each plane's byte */
uint32_t (*ega_tab2)[4][256];         /* [y & 3][source pixel j of 4][index]: its two screen pixels' bits (VGA 640x480) */
uint8_t ega_out[16][3];               /* the colours the tables map to (ega_rgb, or pal16's) */
int ega_ax, ega_ay;                   /* the patterns' anchoring for ega_rgb_row */
static uint8_t built_pal[768], built_cols[16][3];
static long built_t = -1;
static int built_rules = -1;
static uint32_t col_err[256];         /* each palette colour's error as the tables show it (pal16) */

static long wdist(int r, int g, int b, const uint8_t *e) {
    long dr = r - e[0], dg = g - e[1], db = b - e[2];
    return 3 * dr * dr + 4 * dg * dg + 2 * db * db;
}
static int chroma(int r, int g, int b) {
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    return mx - mn;
}
static int hue10(int r, int g, int b) {      /* the HSV hue in tenths of a degree (0..3599), chroma > 0 */
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), c = chroma(r, g, b);
    long h;
    if (mx == r) h = 600L * (g - b) / c;
    else if (mx == g) h = 600L * (b - r) / c + 1200;
    else h = 600L * (r - g) / c + 2400;
    return (int)((h % 3600 + 3600) % 3600);
}
static int unlin(long v) {                   /* linear 0..65535 -> the nearest sRGB value */
    int lo = 0, hi = 255;
    while (lo < hi) { int m = (lo + hi) / 2; if (lin16[m] < v) lo = m + 1; else hi = m; }
    if (lo > 0 && v - lin16[lo - 1] < lin16[lo] - v) lo--;
    return lo;
}

/* the tables for palette pal and the 16 colours cols: ega_rules 1 = the EGA set's (hue groups, white snow), 0 = plain
 * nearest (pal16's own colours) */
static int build_tables(const uint8_t *pal, const uint8_t (*cols)[3], int ega_rules) {
    const char *ts = getenv("UT_EGAT"), *plan = ega_rules ? getenv("UT_EGAPLAN") : NULL;
    long T = ts ? atol(ts) : 30000;
    int y, x, p, c, e;
    FILE *pf;
    if (!ega_cell) ega_cell = (uint8_t (*)[256])malloc(16 * 256);
    if (!ega_tab) ega_tab = (uint32_t (*)[8][256])malloc(4 * sizeof *ega_tab);
    if (!ega_tab2) ega_tab2 = (uint32_t (*)[4][256])malloc(4 * sizeof *ega_tab2);
    if (!ega_cell || !ega_tab || !ega_tab2) return 0;
    if (T == built_t && ega_rules == built_rules && !memcmp(pal, built_pal, 768) && !memcmp(cols, built_cols, 48)) return 1;
    for (p = 0; p < 256; p++) {
        int r = pal[p * 3], g = pal[p * 3 + 1], b = pal[p * 3 + 2], ch = chroma(r, g, b), h = ch ? hue10(r, g, b) : 0;
        int cand[16], nc = 0, e1 = -1, j, k, t, bj = -1, bt = 0;
        long d[16], best = 0x7FFFFFFFL;
        for (e = 0; e < 16; e++) {
            const uint8_t *q = cols[e];
            int ech = chroma(q[0], q[1], q[2]);
            d[e] = wdist(r, g, b, q);
            if (ega_rules && ch >= 60 && ech >= 24) {   /* a coloured shade: only the EGA colours of a similar hue, and the greys */
                int dh = hue10(q[0], q[1], q[2]) - h;
                if (dh < 0) dh = -dh;
                if (dh > 1800) dh = 3600 - dh;
                if (dh > 300) continue;
            }
            cand[nc++] = e;
            if (e1 < 0 || d[e] < d[e1]) e1 = e;
        }
        /* Snowdin's snowy ground (133,163,216: a cool pale blue of middle lightness) is white snow, as the user asked
         * (2026-11-19) - by nearness it is light grey.  Narrow on purpose: brighter or less blue colours (Toriel's room,
         * the Ruins' and Undyne's pale cyans, greys) keep their nearest colour */
        if (ega_rules) {
            int luma = (77 * r + 150 * g + 29 * b) >> 8;
            if (b >= g && g >= r && luma >= 150 && luma <= 175 && b - r >= 70 && b - r <= 90) e1 = 15;
        }
        for (c = 0; c < 16; c++) ega_cell[c][p] = (uint8_t)e1;
        col_err[p] = (uint32_t)d[e1];
        if (ega_rules ? (e1 == 15 || ch < 60 || d[e1] <= T) : d[e1] <= T) continue;
        /* far off: a 25/50/75% pattern with a second colour of the group, near itself (EGA: not two greys) */
        for (k = 0; k < nc; k++) {
            const uint8_t *q1 = cols[e1], *q2;
            j = cand[k];
            q2 = cols[j];
            if (j == e1 || 2 * d[j] > 5 * d[e1] || !memcmp(q1, q2, 3) ||
                (ega_rules && chroma(q1[0], q1[1], q1[2]) < 24 && chroma(q2[0], q2[1], q2[2]) < 24)) continue;
            for (t = 4; t <= 12; t += 4) {
                int m[3];
                long dm;
                for (c = 0; c < 3; c++) m[c] = unlin(((long)lin16[q1[c]] * (16 - t) + (long)lin16[q2[c]] * t + 8) / 16);
                dm = 3L * (r - m[0]) * (r - m[0]) + 4L * (g - m[1]) * (g - m[1]) + 2L * (b - m[2]) * (b - m[2]);
                if (dm < best) { best = dm; bj = j; bt = t; }
            }
        }
        if (bj >= 0 && 5 * best < 2 * d[e1]) {
            for (y = 0; y < 4; y++)
                for (x = 0; x < 4; x++)
                    ega_cell[(y << 2) | x][p] = (uint8_t)(bayer[y][x] < bt ? bj : e1);
            col_err[p] = (uint32_t)best;
        }
    }
    {
        /* colour col at bit position x of a byte: its bit in each plane's byte (16 x 8 values, then lookups: the
         * tables are made again for each set of pal16's colours, on a 386 too) */
        uint32_t spread[16][8];
        for (c = 0; c < 16; c++)
            for (x = 0; x < 8; x++) {
                uint32_t v = 0;
                for (e = 0; e < 4; e++)
                    if (c & (1 << e)) v |= 1u << (8 * e + 7 - x);
                spread[c][x] = v;
            }
        for (y = 0; y < 4; y++)
            for (x = 0; x < 8; x++) {
                const uint8_t *cl = ega_cell[(y << 2) | (x & 3)];
                const uint32_t *sp = spread[0] + x;
                uint32_t *t = ega_tab[y][x];
                for (p = 0; p < 256; p++) t[p] = sp[cl[p] * 8];
            }
    }
    for (y = 0; y < 4; y++)
        for (x = 0; x < 4; x++)
            for (p = 0; p < 256; p++)
                ega_tab2[y][x][p] = ega_tab[y][2 * x][p] | ega_tab[y][2 * x + 1][p];
    memcpy(built_pal, pal, 768);
    memcpy(built_cols, cols, 48);
    memcpy(ega_out, cols, 48);
    built_t = T;
    built_rules = ega_rules;
    if (plan && (pf = fopen(plan, "w")) != NULL) {
        for (p = 0; p < 256; p++) {
            fprintf(pf, "%3d %3d %3d %3d ->", p, pal[p * 3], pal[p * 3 + 1], pal[p * 3 + 2]);
            for (c = 0; c < 16; c++) fprintf(pf, " %d", ega_cell[c][p]);
            fprintf(pf, "\n");
        }
        fclose(pf);
    }
    return 1;
}
int ega_build(const uint8_t *pal) { return build_tables(pal, ega_rgb, 1); }

/* ---- pal16: VGA 640x480's own 16 colours */
static uint32_t p16_hist[256];
static uint8_t p16_cols[16][3];      /* as the DAC shows them (6 bits a component, widened) */
static int p16_ok;                   /* chosen (and the tables built for them) */
static uint32_t p16_e0;              /* the mean error (x16) of the frame shown when they were chosen or last kept */
static int p16_cool;                 /* calls left after a change in which only a frame much worse may change them */
static FILE *p16_log;                /* test (UT_P16LOG=FILE): each choice */
static long p16_calls;
void pal16_reset(void) { p16_ok = 0; p16_cool = 0; }
static uint32_t isqrt32(uint32_t v) {
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return r;
}
static uint8_t dac6(int v) { int d = (v * 63 + 127) / 255; return (uint8_t)((d << 2) | (d >> 4)); }
/* up to 16 colours for the counted frame: *n of them in out */
static void choose16(const uint8_t *pal, uint8_t out[16][3], int *nout) {
    static int id[256], as[256];
    static uint32_t wt[256], D[256];
    long cen[16][3], sum[16][3];
    uint32_t W[16], top[16], tot[16];
    int n = 0, j, k, it, topj[16];
    for (j = 0; j < 256; j++)
        if (p16_hist[j]) { id[n] = j; wt[n] = isqrt32(p16_hist[j] * 16) + 1; as[n] = -1; n++; }
    if (n <= 16) {
        for (k = 0; k < n; k++) memcpy(out[k], pal + id[k] * 3, 3);
        *nout = n;
        return;
    }
    /* the first centre the heaviest colour; each next one the colour farthest from those so far, by weight */
    for (k = j = 0; j < n; j++) if (wt[j] > wt[k]) k = j;
    for (it = 0; it < 3; it++) cen[0][it] = pal[id[k] * 3 + it];
    for (j = 0; j < n; j++) D[j] = (uint32_t)wdist(pal[id[j] * 3], pal[id[j] * 3 + 1], pal[id[j] * 3 + 2], pal + id[k] * 3);
    for (k = 1; k < 16; k++) {
        int bj = 0;
        unsigned long long bv = 0;
        for (j = 0; j < n; j++) {
            unsigned long long v = (unsigned long long)wt[j] * D[j];
            if (v > bv) { bv = v; bj = j; }
        }
        for (it = 0; it < 3; it++) cen[k][it] = pal[id[bj] * 3 + it];
        for (j = 0; j < n; j++) {
            uint32_t d = (uint32_t)wdist(pal[id[j] * 3], pal[id[j] * 3 + 1], pal[id[j] * 3 + 2], pal + id[bj] * 3);
            if (d < D[j]) D[j] = d;
        }
    }
    /* k-means: each colour to its nearest centre, each centre the weighted mean of its colours */
    for (it = 0; it < 8; it++) {
        int changed = 0;
        memset(sum, 0, sizeof sum);
        memset(W, 0, sizeof W);
        memset(top, 0, sizeof top);
        memset(tot, 0, sizeof tot);
        for (j = 0; j < n; j++) {
            const uint8_t *c = pal + id[j] * 3;
            int a = 0;
            long bd = 0x7FFFFFFFL;
            for (k = 0; k < 16; k++) {
                long dr = c[0] - cen[k][0], dg = c[1] - cen[k][1], db = c[2] - cen[k][2], d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
                if (d < bd) { bd = d; a = k; }
            }
            if (a != as[j]) { as[j] = a; changed = 1; }
            sum[a][0] += (long)wt[j] * c[0]; sum[a][1] += (long)wt[j] * c[1]; sum[a][2] += (long)wt[j] * c[2];
            W[a] += wt[j];
            tot[a] += p16_hist[id[j]];
            if (p16_hist[id[j]] > top[a]) { top[a] = p16_hist[id[j]]; topj[a] = j; }
        }
        for (k = 0; k < 16; k++)
            if (W[k]) for (j = 0; j < 3; j++) cen[k][j] = (sum[k][j] + W[k] / 2) / W[k];
        if (!changed) break;
    }
    /* a cluster that is mostly one colour (a background, a floor) shows that colour exactly */
    for (k = 0; k < 16; k++) {
        if (W[k] && 10ull * top[k] >= 6ull * tot[k])
            for (j = 0; j < 3; j++) cen[k][j] = pal[id[topj[k]] * 3 + j];
        for (j = 0; j < 3; j++) out[k][j] = (uint8_t)cen[k][j];
    }
    *nout = 16;
}
static uint32_t mean_err(void) {
    unsigned long long s = 0, n = 0;
    int j;
    for (j = 0; j < 256; j++) { s += (unsigned long long)p16_hist[j] * col_err[j]; n += p16_hist[j]; }
    return n ? (uint32_t)(s * 16 / n) : 0;
}
/* the counted frame's error (x16) with colours cols, each palette colour plainly to its nearest, a colour weighted by
 * the square root of its count as in choose16 (a small sprite's colour counts: what a new set is judged by) */
static uint32_t salient_err(const uint8_t *pal, const uint8_t (*cols)[3], int plain) {
    unsigned long long s = 0, n = 0;
    int j, k;
    for (j = 0; j < 256; j++) {
        long bd = 0x7FFFFFFFL;
        uint32_t wt;
        if (!p16_hist[j]) continue;
        wt = plain ? p16_hist[j] : isqrt32(p16_hist[j] * 16) + 1;   /* (plain: by count, the mean error) */
        for (k = 0; k < 16; k++) { long d = wdist(pal[j * 3], pal[j * 3 + 1], pal[j * 3 + 2], cols[k]); if (d < bd) bd = d; }
        s += (unsigned long long)wt * (unsigned long)bd;
        n += wt;
    }
    return n ? (uint32_t)(s * 16 / n) : 0;
}
/* the frame's colours counted: every 4th pixel of one row in each 4 (dense: of every row), the row's phase and the
 * column's cycling so that over 16 such rows every phase of a 4x4 texture is counted - a fixed grid saw only even columns
 * of every 4th row (a checkered floor's second colour, 13% of a frame of Alphys's lab, was never counted); the dense
 * count takes every row (a one-pixel line along a row). A plain loop over a row: ~25 clocks a pixel on a 386 (a table
 * of block places cost twice that) */
static void count16(const uint8_t *fb, int w, int h, int dense) {
    int k, x, y;
    memset(p16_hist, 0, sizeof p16_hist);
    if (dense)
        for (y = 0; y < h; y++) {
            const uint8_t *r = fb + y * w;
            for (x = (y + (y >> 2)) & 3; x < w; x += 4) p16_hist[r[x]]++;
        }
    else
        for (k = 0; (y = 4 * k + (k & 3)) < h; k++) {
            const uint8_t *r = fb + y * w;
            for (x = ((k >> 2) + (k & 3)) & 3; x < w; x += 4) p16_hist[r[x]]++;
        }
}
int pal16_update(const uint8_t *pal, const uint8_t *fb, int w, int h, int look) {
    uint8_t nw[16][3], cols[16][3];
    int n, i, s, used_s[16], used_n[16];
    uint32_t e_now, sparse[256];
    p16_calls++;
    /* the quick look: a sixteenth of the pixels (on a 386 a pixel counted costs ~25 clocks: a quarter was 12 ms) */
    count16(fb, w, h, 0);
    memcpy(sparse, p16_hist, sizeof sparse);
    if (p16_cool > 0) p16_cool--;
    if (p16_ok && build_tables(pal, (const uint8_t (*)[3])p16_cols, 0)) {
        e_now = mean_err();
        /* (shortly after a change only a frame much worse - a fade, a new room - may change them again: Waterfall's
         * twinkles otherwise changed the colours every few frames, each change writing both pages whole) */
        if (p16_cool && e_now <= 2 * p16_e0 + 64 * 16) return 0;
        if (!look && e_now <= p16_e0 + p16_e0 / 4 + 64 * 16) return 0;
    } else e_now = 0xFFFFFFFFu;
    /* the frame shows worse, or the periodic second look: the colours counted densely (a quarter: small details) */
    count16(fb, w, h, 1);
    if (!p16_log && getenv("UT_P16LOG")) p16_log = fopen(getenv("UT_P16LOG"), "w");
    choose16(pal, nw, &n);
    if (n <= 0) return 0;
    for (i = 0; i < n; i++) for (s = 0; s < 3; s++) nw[i][s] = dac6(nw[i][s]);
    /* each new colour into the slot of the nearest old one (a fade changes the slots' colours, not the pixels' slots) */
    memcpy(cols, p16_cols, sizeof cols);
    if (!p16_ok) for (i = 0; i < 16; i++) memcpy(cols[i], nw[i < n ? i : 0], 3);
    else {
        int m;
        memset(used_s, 0, sizeof used_s);
        memset(used_n, 0, sizeof used_n);
        for (m = 0; m < n; m++) {
            int bi = -1, bs = -1;
            long bd = 0x7FFFFFFFL;
            for (i = 0; i < n; i++) {
                if (used_n[i]) continue;
                for (s = 0; s < 16; s++) {
                    long d;
                    if (used_s[s]) continue;
                    d = wdist(nw[i][0], nw[i][1], nw[i][2], p16_cols[s]);
                    if (d < bd) { bd = d; bi = i; bs = s; }
                }
            }
            used_n[bi] = used_s[bs] = 1;
            memcpy(cols[bs], nw[bi], 3);
        }
    }
    {
        uint32_t sn = salient_err(pal, (const uint8_t (*)[3])cols, 0), so = p16_ok ? salient_err(pal, (const uint8_t (*)[3])p16_cols, 0) : 0;
        if (p16_log) { fprintf(p16_log, "frame %ld: error %lu (chosen at %lu): new set %lu vs %lu%s\n", p16_calls, (unsigned long)e_now,
                               (unsigned long)p16_e0, (unsigned long)sn, (unsigned long)so, p16_ok && sn * 10ull >= so * 9ull ? " kept" : " TAKEN"); fflush(p16_log); }
        /* a new set must be 10% better (the periodic look: 25%, and its error by count no more than 10% worse, so small
         * details that come and go do not swap sets) */
        if (p16_ok && look && sn * 4ull < so * 3ull &&
            salient_err(pal, (const uint8_t (*)[3])cols, 1) * 10ull > salient_err(pal, (const uint8_t (*)[3])p16_cols, 1) * 11ull) sn = so;
        if (p16_ok && (look ? sn * 4ull >= so * 3ull : sn * 10ull >= so * 9ull)) {
            /* no better than the colours shown: keep those (and do not look again until the frame gets worse still) */
            if (!look) p16_e0 = e_now;
            return 0;
        }
    }
    if (!build_tables(pal, (const uint8_t (*)[3])cols, 0)) return -1;
    memcpy(p16_cols, cols, sizeof cols);
    p16_ok = 1;
    p16_cool = 16;                             /* (16 looks: ~64 presents, two seconds) */
    memcpy(p16_hist, sparse, sizeof sparse);   /* (the quick looks' yardstick: the sparse count's error) */
    p16_e0 = mean_err();
    return 1;
}

void ega_planes(const uint8_t *row, int y, int g0, int g1, uint8_t *p0, uint8_t *p1, uint8_t *p2, uint8_t *p3) {
    const uint32_t (*t)[256] = ega_tab[y & 3];
    int g;
    for (g = g0; g < g1; g++) {
        const uint8_t *s = row + g * 8;
        uint32_t v = t[0][s[0]] | t[1][s[1]] | t[2][s[2]] | t[3][s[3]] | t[4][s[4]] | t[5][s[5]] | t[6][s[6]] | t[7][s[7]];
        p0[g] = (uint8_t)v;
        p1[g] = (uint8_t)(v >> 8);
        p2[g] = (uint8_t)(v >> 16);
        p3[g] = (uint8_t)(v >> 24);
    }
}

void ega_planes_x2(const uint8_t *row, int y, int g0, int g1, uint8_t *p0, uint8_t *p1, uint8_t *p2, uint8_t *p3) {
    const uint32_t (*t)[256] = ega_tab2[y & 3];
    int g;
    for (g = g0; g < g1; g++) {
        const uint8_t *s = row + g * 4;
        uint32_t v = t[0][s[0]] | t[1][s[1]] | t[2][s[2]] | t[3][s[3]];
        p0[g] = (uint8_t)v;
        p1[g] = (uint8_t)(v >> 8);
        p2[g] = (uint8_t)(v >> 16);
        p3[g] = (uint8_t)(v >> 24);
    }
}

void ega_rgb_row(const uint8_t *row, int y, int w, uint8_t *out) {
    int x;
    for (x = 0; x < w; x++) {
        const uint8_t *c = ega_out[ega_cell[(((y + ega_ay) & 3) << 2) | ((x + ega_ax) & 3)][row[x]]];
        out[x * 3] = c[0];
        out[x * 3 + 1] = c[1];
        out[x * 3 + 2] = c[2];
    }
}
