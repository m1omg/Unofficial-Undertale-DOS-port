/* Bounding boxes and collision tests */
#include "gm.h"
#include "fixed.h"
#define MASKAFF_TRIG gm_trig     /* sin and cos through the builtins' memo (bi_core.c) */
#include "maskaff.h"

int inst_mask_sprite(Instance *in) {
    int s = in->mask_index >= 0 ? in->mask_index : in->sprite_index;
    if (s < 0 || s >= G.nspr) return -1;
    return s;
}

/* integer inclusive bbox like GameMaker */
int inst_bbox(Instance *in, BBox *bb) {
    if (!inst_bbox_cached(in)) return 0;
    inst_bc_dbl(in);
    bb->l = in->bc_l;
    bb->t = in->bc_t;
    bb->r = in->bc_r;
    bb->b = in->bc_b;
    return 1;
}
/* floor(v) for |v| < 2^30: the nearest whole number by the 1.5 * 2^52 addition, less one if it is
 * above v (exact in both builds: the addition is one rounded double operation) */
static inline int bb_floor(double v) {
    int f;
    union { double d; int32_t i[2]; } u;
    if (UT_FIXED_PATHS && dfloor_i(v, &f)) return f;
    u.d = v + 6755399441055744.0;
    return u.i[0] - (u.i[0] > v);
}
/* The rotated box's products (corner offsets times cos and sin) for an angle, scales and sprite:
 * the 72 spinning eye shots of the last Flowey fight share them in a frame.  Without a co-processor
 * each product is a library call; the box of each shot then costs only its additions (the same
 * doubles in the same order as the code below), compared as integer keys. */
/* The products are kept in 2-way sets of a 128-entry table, a set per instance id: a swarm keeps its
 * angles for a while (the True Lab's 67 butterflies: 15 frames each), which an 8-entry ring could not hold.
 * (The x87 program keeps bbox_fp: there its double arithmetic costs fewer instructions than these bit tests.) */
typedef struct {
    uint64_t ka, kx, ky; const Sprite *s; double xc[2], xs_[2], yc[2], ys_[2];
    int dbl;                                          /* xc .. ys_ made (else only the fixed values: rp_int) */
#if UT_FIXED_PATHS
    int fx; int64_t fxc[2], fxs[2], fyc[2], fys[2];   /* the products in 2^-40 (dfix40), below 2^14 */
#endif
} RotProd;
#define NRP 128
/* (round 14: the table made at its first use - 21 KB less at game start; not made, one set for all instances: the
 * same products, made again more often) */
static RotProd *rp_cache, rp_one[2];
static int rp_failed;
static uint8_t rp_lru[NRP / 2];
/* (round 14) a second table, 2-way sets by the key's bits (made at its first use): a set per instance misses when the
 * angle is new every frame, but in a swarm whose members turn alike the next member of the same age finds it - Glyde's
 * shots, ~45 new boxes a frame, 79 % of them made a moment before by another shot; each made one was ~1400
 * instructions without a 387 */
#define NRP2 64
static RotProd *rp_l2;
static uint8_t rp_l2_lru[NRP2 / 2];
/* the products as the double code makes them (the angle, scales and sprite are the entry's key) */
static void rp_dbl(RotProd *p, Instance *in, const Sprite *s) {
    double a = -in->image_angle * M_PI / 180.0, ca = gm_trig(1, a), sa = gm_trig(0, a), xs[2], ys[2];
    int i;
    xs[0] = (s->bl - s->ox) * in->image_xscale;
    xs[1] = (s->br + 1 - s->ox) * in->image_xscale;
    ys[0] = (s->bt - s->oy) * in->image_yscale;
    ys[1] = (s->bb + 1 - s->oy) * in->image_yscale;
    for (i = 0; i < 2; i++) { p->xc[i] = xs[i] * ca; p->xs_[i] = xs[i] * sa; p->yc[i] = ys[i] * ca; p->ys_[i] = ys[i] * sa; }
    p->dbl = 1;
}
#if UT_FIXED_PATHS
/* The fixed values without the doubles' sine and cosine (a turned bullet whose angle changes every frame - Napstablook's
 * tears - made them anew each time: two library sines and twelve soft-float products): fixed.h's integer sine and cosine
 * of -angle times the corner offsets as the double code rounds them (|offset| < 2^8): within 2^-38.8 of the double
 * code's products - far inside the walk below's 2^-30 margin, which keeps the double code's floors; the doubles are made
 * when the margin is not met (rp_dbl).  |angle| < 2^12. */
static int rp_int(RotProd *p, Instance *in, const Sprite *s) {
    double xs[2], ys[2];
    int64_t s62, c62, X[2], Y[2];
    int i;
    {
        const double na = -in->image_angle;
        if (!isc_sincos_whole(na, &s62, &c62) && !isc_sincos_deg(na, &s62, &c62)) return 0;
    }
    xs[0] = (s->bl - s->ox) * in->image_xscale;
    xs[1] = (s->br + 1 - s->ox) * in->image_xscale;
    ys[0] = (s->bt - s->oy) * in->image_yscale;
    ys[1] = (s->bb + 1 - s->oy) * in->image_yscale;
    for (i = 0; i < 2; i++) {
        if (!dfix40(xs[i], &X[i]) || !dfix40(ys[i], &Y[i]) || X[i] <= -(1ll << 48) || X[i] >= (1ll << 48) ||
            Y[i] <= -(1ll << 48) || Y[i] >= (1ll << 48))
            return 0;
    }
    for (i = 0; i < 2; i++) {
        p->fxc[i] = isc_smul62(X[i], c62); p->fxs[i] = isc_smul62(X[i], s62);
        p->fyc[i] = isc_smul62(Y[i], c62); p->fys[i] = isc_smul62(Y[i], s62);
    }
    p->fx = 1;
    p->dbl = 0;
#ifdef UT_SELFCHECK
    {
        RotProd q = *p;
        int64_t d;
        rp_dbl(&q, in, s);
        for (i = 0; i < 2; i++) {
            int64_t f;
            d = 0;
            if (dfix40(q.xc[i], &f)) { d = f - p->fxc[i]; SELFCHECK(d > -256 && d < 256, "box product"); }
            if (dfix40(q.xs_[i], &f)) { d = f - p->fxs[i]; SELFCHECK(d > -256 && d < 256, "box product"); }
            if (dfix40(q.yc[i], &f)) { d = f - p->fyc[i]; SELFCHECK(d > -256 && d < 256, "box product"); }
            if (dfix40(q.ys_[i], &f)) { d = f - p->fys[i]; SELFCHECK(d > -256 && d < 256, "box product"); }
        }
    }
#endif
    return 1;
}
#endif
static int bbox_rot_fixed(Instance *in, Sprite *s, int *b4) {
    uint64_t ka = dbits(in->image_angle), kx = dbits(in->image_xscale), ky = dbits(in->image_yscale);
    /* the set by instance: a swarm's members are consecutive instances, so they do not collide */
    unsigned set = (unsigned)in->id & (NRP / 2 - 1);
    RotProd *p, *base;
    double px[4], py[4];
    uint64_t kl, kr, kt, kb;
    int i, j, il = 0, ir = 0, it = 0, ib = 0;
    if (!rp_cache && !rp_failed && !(rp_cache = (RotProd *)calloc(NRP, sizeof *rp_cache))) rp_failed = 1;
    p = base = rp_cache ? &rp_cache[2 * set] : rp_one;
    if (p->s == s && p->ka == ka && p->kx == kx && p->ky == ky) rp_lru[set] = 0;
    else if (p[1].s == s && p[1].ka == ka && p[1].kx == kx && p[1].ky == ky) { p++; rp_lru[set] = 1; }
    else {
        const unsigned s2 = (((uint32_t)ka ^ (uint32_t)(ka >> 32)) * 0x9E3779B1u ^
                             ((uint32_t)(kx >> 32) ^ (uint32_t)(ky >> 20) ^ (uint32_t)(uintptr_t)s) * 0x85EBCA77u) >> 27;
        RotProd *f;
        rp_lru[set] ^= 1;
        p = base + rp_lru[set];
        if (!rp_l2) rp_l2 = (RotProd *)calloc(NRP2, sizeof *rp_l2);
        if (rp_l2) {
            f = &rp_l2[2 * s2];
            if (!(f->s == s && f->ka == ka && f->kx == kx && f->ky == ky)) f++;
            if (f->s == s && f->ka == ka && f->kx == kx && f->ky == ky) {
                rp_l2_lru[s2] = (uint8_t)(f - &rp_l2[2 * s2]);
                *p = *f;
                goto have;
            }
        }
        p->s = s; p->ka = ka; p->kx = kx; p->ky = ky;
#if UT_FIXED_PATHS
        if (!rp_int(p, in, s))
#endif
        {
        rp_dbl(p, in, s);
#if UT_FIXED_PATHS
        {
            const int64_t lim = (int64_t)1 << 54;          /* 2^14 in 2^-40 units */
            p->fx = 1;
            for (i = 0; i < 2; i++)
                p->fx &= dfix40(p->xc[i], &p->fxc[i]) && dfix40(p->xs_[i], &p->fxs[i]) && dfix40(p->yc[i], &p->fyc[i]) &&
                         dfix40(p->ys_[i], &p->fys[i]) && p->fxc[i] > -lim && p->fxc[i] < lim && p->fxs[i] > -lim &&
                         p->fxs[i] < lim && p->fyc[i] > -lim && p->fyc[i] < lim && p->fys[i] > -lim && p->fys[i] < lim;
        }
#endif
        }
        if (rp_l2) {
            rp_l2_lru[s2] ^= 1;
            rp_l2[2 * s2 + rp_l2_lru[s2]] = *p;
        }
    }
have:
#if UT_FIXED_PATHS
    if (p->fx) {
        /* The corners without double arithmetic.  The double code's px = (x + xc) - ys rounds twice and
         * l + 0.5 once more, every value below 2^15 (half an ulp: 2^-38): under 2^-36 in all; the exact sum
         * of the values in 2^-40 (each truncated by under 2^-40) is off by under 2^-38.  So where l + 0.5
         * (t, r, b alike) is more than 2^-30 from a whole number, its floor is the double code's. */
        int64_t X, Y, PX[4], PY[4], e[4];
        const int64_t lim = (int64_t)1 << 54, M = (int64_t)1 << 10, ONE = (int64_t)1 << 40;
        if (dfix40(in->x, &X) && dfix40(in->y, &Y) && X > -lim && X < lim && Y > -lim && Y < lim) {
            int k, ok = 1;
            for (i = 0; i < 2; i++)
                for (j = 0; j < 2; j++) {
                    PX[i * 2 + j] = X + p->fxc[i] - p->fys[j];
                    PY[i * 2 + j] = Y + p->fxs[i] + p->fyc[j];
                }
            e[0] = e[2] = PX[0]; e[1] = e[3] = PY[0];
            for (k = 1; k < 4; k++) {
                if (PX[k] < e[0]) e[0] = PX[k];
                if (PY[k] < e[1]) e[1] = PY[k];
                if (PX[k] > e[2]) e[2] = PX[k];
                if (PY[k] > e[3]) e[3] = PY[k];
            }
            for (k = 0; k < 4; k++) {
                int64_t z = e[k] + (ONE >> 1), f = z & (ONE - 1);
                if (f < M || f > ONE - M) ok = 0;
                b4[k] = (int)(z >> 40);
            }
            if (ok) {
                b4[2]--;
                b4[3]--;
                if (b4[2] < b4[0]) b4[2] = b4[0];
                if (b4[3] < b4[1]) b4[3] = b4[1];
                return 1;
            }
        }
    }
#endif
    /* px = in->x + xs[i] * ca - ys[j] * sa, py = in->y + xs[i] * sa + ys[j] * ca */
    if (!p->dbl) rp_dbl(p, in, s);
    for (i = 0; i < 2; i++)
        for (j = 0; j < 2; j++) {
            px[i * 2 + j] = in->x + p->xc[i] - p->ys_[j];
            py[i * 2 + j] = in->y + p->xs_[i] + p->yc[j];
            if (dnan(px[i * 2 + j]) || dnan(py[i * 2 + j])) return 0;
        }
    /* min and max as the double code takes them (first corner when equal does not matter: equal values) */
    kl = kr = dkey(px[0]); kt = kb = dkey(py[0]);
    for (i = 1; i < 4; i++) {
        uint64_t kx2 = dkey(px[i]), ky2 = dkey(py[i]);
        if (kx2 < kl) { kl = kx2; il = i; }
        if (kx2 > kr) { kr = kx2; ir = i; }
        if (ky2 < kt) { kt = ky2; it = i; }
        if (ky2 > kb) { kb = ky2; ib = i; }
    }
    {
        /* far inside the int range (|v| < 1e9) */
        double l = px[il], r = px[ir], t = py[it], b = py[ib];
        const uint64_t lo = dkey(-1e9), hi = dkey(1e9);
        if (!(kl > lo && kl < hi && kr > lo && kr < hi && kt > lo && kt < hi && kb > lo && kb < hi)) return 0;
        il = bb_floor(l + 0.5); it = bb_floor(t + 0.5); ir = bb_floor(r + 0.5) - 1; ib = bb_floor(b + 0.5) - 1;
        if (ir < il) ir = il;
        if (ib < it) ib = it;
        b4[0] = il;
        b4[1] = it;
        b4[2] = ir;
        b4[3] = ib;
    }
    return 1;
}
/* the box the general way: the edges as doubles */
void gm_sincos(double x, double *sn, double *cs);   /* bi_core.c */
static void bbox_fp(Instance *in, Sprite *s, BBox *bb) {
    double l, r, t, b;
    if (in->image_angle == 0) {
        l = in->x + (s->bl - s->ox) * in->image_xscale;
        r = in->x + (s->br + 1 - s->ox) * in->image_xscale;
        t = in->y + (s->bt - s->oy) * in->image_yscale;
        b = in->y + (s->bb + 1 - s->oy) * in->image_yscale;
        if (l > r) { double q = l; l = r; r = q; }
        if (t > b) { double q = t; t = b; b = q; }
    } else {
        double a = -in->image_angle * M_PI / 180.0, ca, sa;
        gm_sincos(a, &sa, &ca);                           /* (memo: the same values; 6.24: one reduction for both) */
        double xs[2], ys[2];
        int i, j;
        xs[0] = (s->bl - s->ox) * in->image_xscale;
        xs[1] = (s->br + 1 - s->ox) * in->image_xscale;
        ys[0] = (s->bt - s->oy) * in->image_yscale;
        ys[1] = (s->bb + 1 - s->oy) * in->image_yscale;
        l = t = 1e30;
        r = b = -1e30;
        for (i = 0; i < 2; i++)
            for (j = 0; j < 2; j++) {
                double px = in->x + xs[i] * ca - ys[j] * sa;
                double py = in->y + xs[i] * sa + ys[j] * ca;
                if (px < l) l = px;
                if (px > r) r = px;
                if (py < t) t = py;
                if (py > b) b = py;
            }
    }
    if (UT_FIXED_PATHS && l > -1e9 && l < 1e9 && r > -1e9 && r < 1e9 && t > -1e9 && t < 1e9 && b > -1e9 && b < 1e9) {
        /* floor(v + 0.5) of a value far inside the int range, without the software floor (four a
         * box, for every moving thing every frame; the x87 build inlines floor as frndint) */
        int il = bb_floor(l + 0.5), it = bb_floor(t + 0.5), ir = bb_floor(r + 0.5) - 1, ib = bb_floor(b + 0.5) - 1;
        if (ir < il) ir = il;
        if (ib < it) ib = it;
        bb->l = il;
        bb->t = it;
        bb->r = ir;
        bb->b = ib;
        return;
    }
    bb->l = floor(l + 0.5);
    bb->t = floor(t + 0.5);
    bb->r = floor(r + 0.5) - 1;
    bb->b = floor(b + 0.5) - 1;
    if (bb->r < bb->l) bb->r = bb->l;
    if (bb->b < bb->t) bb->b = bb->t;
}
/* The box of an instance that is not rotated, as whole numbers b4 = left, top, right, bottom,
 * without floating point work; 0 if the instance is not simple enough.  Two cases, each the
 * same box bbox_fp computes:
 *  - a scale that is a whole number (1 nearly always): the edges are x + k and y + k with
 *    whole k, and floor(x + k + 0.5) is k + floor(x + 0.5) (see dbl_round_guard);
 *  - position and scale with few binary places (halves, quarters, ...): 40.24 fixed point;
 *    every step of the double code is exact for such values. */
static int bbox_fast(Instance *in, Sprite *s, int *b4) {
    int sx, sy, rx, ry;
    int64_t fx, fy, fsx, fsy;
    if (!dzero(in->image_angle)) return 0;
    if (s->bl <= -4096 || s->br >= 4096 || s->bt <= -4096 || s->bb >= 4096 || s->ox <= -4096 || s->ox >= 4096 ||
        s->oy <= -4096 || s->oy >= 4096) return 0;
    if (dbl_get_int(&in->image_xscale, &sx) && dbl_get_int(&in->image_yscale, &sy) && sx >= -64 && sx <= 64 &&
        sy >= -64 && sy <= 64 && dbl_round_guard_any(&in->x, &rx) && dbl_round_guard_any(&in->y, &ry)) {
        int kl = (s->bl - s->ox) * sx, kr = (s->br + 1 - s->ox) * sx;
        int kt = (s->bt - s->oy) * sy, kb = (s->bb + 1 - s->oy) * sy;
        if (kl > kr) { int q = kl; kl = kr; kr = q; }
        if (kt > kb) { int q = kt; kt = kb; kb = q; }
        b4[0] = rx + kl;
        b4[1] = ry + kt;
        b4[2] = rx + kr - 1;
        b4[3] = ry + kb - 1;
    } else if (dfix(in->x, &fx) && dfix(in->y, &fy) && dfix(in->image_xscale, &fsx) && dfix(in->image_yscale, &fsy)) {
        int64_t fl = fx + (s->bl - s->ox) * fsx, fr = fx + (s->br + 1 - s->ox) * fsx;
        int64_t ft = fy + (s->bt - s->oy) * fsy, fb = fy + (s->bb + 1 - s->oy) * fsy;
        const int64_t lim = (int64_t)1 << 52;       /* boxes within +-2^28 */
        if (fl > fr) { int64_t q = fl; fl = fr; fr = q; }
        if (ft > fb) { int64_t q = ft; ft = fb; fb = q; }
        if (fl <= -lim || fr >= lim || ft <= -lim || fb >= lim) return 0;
        b4[0] = fx_floor(fl + FX_HALF);
        b4[1] = fx_floor(ft + FX_HALF);
        b4[2] = fx_floor(fr + FX_HALF) - 1;
        b4[3] = fx_floor(fb + FX_HALF) - 1;
    } else return 0;
    if (b4[2] < b4[0]) b4[2] = b4[0];
    if (b4[3] < b4[1]) b4[3] = b4[1];
    return 1;
}
extern int g_geo_int;     /* gfx.c */
int inst_bbox_update(Instance *in) {
    int si = inst_mask_sprite(in), b4[4];
    Sprite *s;
    BBox box, *bb = &box;
    if (si < 0) return 0;
    s = &G.spr[si];
    in->bc_ok = 1;
    in->bc_spr = si;
    dbl_copy(&in->bc_x, &in->x);
    dbl_copy(&in->bc_y, &in->y);
    dbl_copy(&in->bc_xs, &in->image_xscale);
    dbl_copy(&in->bc_ys, &in->image_yscale);
    dbl_copy(&in->bc_ang, &in->image_angle);
    /* (the 387 program too where its 387 is slow next to the CPU, g_geo_int: 4 fild/fmul/fadd and 4 floors a box made
     * the monster dust's ~960 moving boxes ~9% of a 386DX-40's frame; bbox_fast's box is bbox_fp's, SELFCHECK) */
    if ((UT_FIXED_PATHS || g_geo_int) && bbox_fast(in, s, b4)) {
#ifdef UT_SELFCHECK
        bbox_fp(in, s, bb);
        SELFCHECK(bb->l == b4[0] && bb->t == b4[1] && bb->r == b4[2] && bb->b == b4[3], "bbox");
#endif
        in->bi_l = b4[0];
        in->bi_t = b4[1];
        in->bi_r = b4[2];
        in->bi_b = b4[3];
        in->bi_ok = 1;
        in->bc_lazy = 1;                /* (the doubles when read: inst_bc_dbl) */
        return 1;
    }
    in->bc_lazy = 0;
    if (UT_FIXED_PATHS && !dzero(in->image_angle) && bbox_rot_fixed(in, s, b4)) {
#ifdef UT_SELFCHECK
        bbox_fp(in, s, bb);
        SELFCHECK(bb->l == b4[0] && bb->t == b4[1] && bb->r == b4[2] && bb->b == b4[3], "bbox rotated");
#endif
        /* what the double code below makes of the same box */
        dbl_set_int(&in->bc_l, b4[0]);
        dbl_set_int(&in->bc_t, b4[1]);
        dbl_set_int(&in->bc_r, b4[2]);
        dbl_set_int(&in->bc_b, b4[3]);
        in->bi_ok = b4[0] > -1000000000 && b4[0] < 1000000000 && b4[1] > -1000000000 && b4[1] < 1000000000 &&
                    b4[2] > -1000000000 && b4[2] < 1000000000 && b4[3] > -1000000000 && b4[3] < 1000000000;
        if (in->bi_ok) {
            in->bi_l = b4[0];
            in->bi_t = b4[1];
            in->bi_r = b4[2];
            in->bi_b = b4[3];
        }
        return 1;
    }
    bbox_fp(in, s, bb);
    in->bc_l = bb->l;
    in->bc_t = bb->t;
    in->bc_r = bb->r;
    in->bc_b = bb->b;
    /* whole numbers: kept as integers too when they fit, for cheap overlap tests */
    in->bi_ok = bb->l > -1e9 && bb->l < 1e9 && bb->t > -1e9 && bb->t < 1e9 && bb->r > -1e9 && bb->r < 1e9 &&
                bb->b > -1e9 && bb->b < 1e9;
    if (in->bi_ok) {
        in->bi_l = (int)bb->l;
        in->bi_t = (int)bb->t;
        in->bi_r = (int)bb->r;
        in->bi_b = (int)bb->b;
    }
    return 1;
}

/* is pixel (iu, iv) of the instance's mask sprite set? */
static int mask_bit(Instance *in, Sprite *s, int iu, int iv) {
    const uint8_t *m;
    int stride, fr;
    if (iu < 0 || iv < 0 || iu >= s->w || iv >= s->h) return 0;
    if (!s->nmasks || !sprite_masks(s)) {
        return iu >= s->bl && iu <= s->br && iv >= s->bt && iv <= s->bb;
    }
    fr = 0;
    if (s->nmasks > 1) {
        if (!dbl_floor_int(&in->image_index, &fr)) fr = (int)floor(in->image_index);
        fr %= s->nmasks;
        if (fr < 0) fr += s->nmasks;
    }
    stride = (s->w + 7) / 8;
    m = s->masks + (size_t)fr * stride * s->h;
    return (m[iv * stride + (iu >> 3)] >> (7 - (iu & 7))) & 1;
}
/* is the room point (px,py) inside the precise mask of instance? */
static int mask_at(Instance *in, Sprite *s, double px, double py) {
    double u, v;
    int iu, iv;
    if (in->image_xscale == 0 || in->image_yscale == 0) return 0;
    mask_uv(in->x, in->y, in->image_angle, in->image_xscale, in->image_yscale, s->ox, s->oy, px, py, &u, &v);
    iu = (int)floor(u);
    iv = (int)floor(v);
    return mask_bit(in, s, iu, iv);
}
/* The same for the centres of pixels, (x + 0.5, y + 0.5), of an instance that is not rotated,
 * scaled by a power of two and placed with few binary places: floor((x + 0.5 - in->x) / scale)
 * + origin in fixed point, exactly what the double code computes. */
typedef struct MaskGeo { int ok, kx, nx, ky, ny; int64_t ox, oy; } MaskGeo;
/* the integer mask walks (mask_geo, mask_aff) give exactly the double code's pixels, also with a
 * 387 (whose doubles round like these at 53 bits), and cost a third of it there too: the double
 * code was ~300 x87 instructions a pixel against a rotated vine (Flowey's gigavines) */
#ifndef UT_MASK_FIXED
#define UT_MASK_FIXED 1
#endif
static void mask_geo(Instance *in, MaskGeo *g) {
    int64_t fx, fy;
    g->ok = UT_MASK_FIXED && dzero(in->image_angle) && dpow2(in->image_xscale, &g->kx, &g->nx) &&
            dpow2(in->image_yscale, &g->ky, &g->ny) && dfix(in->x, &fx) && dfix(in->y, &fy);
    if (g->ok) { g->ox = FX_HALF - fx; g->oy = FX_HALF - fy; }
}
static inline int mask_at_px(Instance *in, Sprite *s, const MaskGeo *g, int x, int y) {
    int64_t u, v;
    if (!g->ok) return mask_at(in, s, x + 0.5, y + 0.5);
    u = (int64_t)x * FX_ONE + g->ox;
    v = (int64_t)y * FX_ONE + g->oy;
    if (g->nx) u = -u;
    if (g->ny) v = -v;
    u = g->kx >= 0 ? u >> g->kx : u * (1 << -g->kx);
    v = g->ky >= 0 ? v >> g->ky : v * (1 << -g->ky);
    return mask_bit(in, s, fx_floor(u) + s->ox, fx_floor(v) + s->oy);
}

/* mask_at_px at scale 1, unrotated, from exact positions (MaskGeo ok, kx = ky = 0, no mirroring): the mask's column
 * and row are the pixel's plus a constant (x * 2^24 + ox floors to x + floor(ox / 2^24)), the frame (mask_bit's) is
 * found once - the same bits without a 64-bit sum and a frame look-up for every pixel */
typedef struct { const uint8_t *m; int stride, w, h, bl, br, bt, bb, dx, dy; } MaskW;
static void maskw_init(Instance *in, Sprite *s, const MaskGeo *g, MaskW *w) {
    int fr = 0;
    w->dx = fx_floor(g->ox) + s->ox;
    w->dy = fx_floor(g->oy) + s->oy;
    w->w = s->w; w->h = s->h;
    w->bl = s->bl; w->br = s->br; w->bt = s->bt; w->bb = s->bb;
    w->stride = (s->w + 7) / 8;
    w->m = NULL;
    if (s->nmasks && sprite_masks(s)) {
        if (s->nmasks > 1) {
            if (!dbl_floor_int(&in->image_index, &fr)) fr = (int)floor(in->image_index);
            fr %= s->nmasks;
            if (fr < 0) fr += s->nmasks;
        }
        w->m = s->masks + (size_t)fr * w->stride * s->h;
    }
}
static inline int maskw_bit(const MaskW *w, int x, int y) {
    int iu = x + w->dx, iv = y + w->dy;
    if (iu < 0 || iv < 0 || iu >= w->w || iv >= w->h) return 0;
    if (!w->m) return iu >= w->bl && iu <= w->br && iv >= w->bt && iv <= w->bb;
    return (w->m[iv * w->stride + (iu >> 3)] >> (7 - (iu & 7))) & 1;
}
/* Any rotation and scale, for the pixel centres of a box of at least a few pixels: u and v
 * stepped in fixed point (maskaff.h), the double code for the rare pixel that cannot decide. */
static void mask_aff(Instance *in, Sprite *s, MaskAff *g, int l, int t, int r, int b) {
    int ix, iy;
    g->ok = 0;
    g->ru = g->rv = g->au = g->av = g->bu = g->bv = 0;
    if (!UT_MASK_FIXED || r - l > 512 || b - t > 512 || (r - l + 1) * (b - t + 1) < 8) return;
    if (!dfloor_i(in->x, &ix) || !dfloor_i(in->y, &iy)) return;
    mask_aff_setup(g, in->x, in->y, ix, iy, in->image_angle, in->image_xscale, in->image_yscale, s->ox, s->oy, l, t, r, b);
}
static inline int mask_aff_px(Instance *in, Sprite *s, int64_t u, int64_t v, int x, int y) {
    int iu, iv;
    if (!aff_floor(u, &iu) || !aff_floor(v, &iv)) return mask_at(in, s, x + 0.5, y + 0.5);
    return mask_bit(in, s, iu, iv);
}

/* mask_bit with the frame found once, when first needed (a collision runs no code between its pixels:
 * the instance's image_index and the sprite's masks stay the same) */
typedef struct { Instance *in; Sprite *s; const uint8_t *m; int stride, st; } MaskF;
static void maskf_find(MaskF *f) {
    Sprite *s = f->s;
    int fr = 0;
    f->st = 1;
    f->stride = (s->w + 7) / 8;
    f->m = NULL;
    if (s->nmasks && sprite_masks(s)) {
        if (s->nmasks > 1) {
            if (!dbl_floor_int(&f->in->image_index, &fr)) fr = (int)floor(f->in->image_index);
            fr %= s->nmasks;
            if (fr < 0) fr += s->nmasks;
        }
        f->m = s->masks + (size_t)fr * f->stride * s->h;
    }
}
static inline int maskf_bit(MaskF *f, int iu, int iv) {
    const Sprite *s = f->s;
    if (iu < 0 || iv < 0 || iu >= s->w || iv >= s->h) return 0;
    if (!f->st) maskf_find(f);
    if (!f->m) return iu >= s->bl && iu <= s->br && iv >= s->bt && iv <= s->bb;
    return (f->m[iv * f->stride + (iu >> 3)] >> (7 - (iu & 7))) & 1;
}
/* Narrows k0..k1 (the columns 0..n of a row) to a superset of those where the stepped u = ru + k au lies in
 * [lo, hi) (2^-48 units; lo and hi multiples of 2^32), with 32-bit divisions instead of 64-bit sums and tests
 * for every pixel.  With U, A the floors of ru, au in 2^-16 units, ru + k au lies in
 * [2^32 (U + k A), 2^32 (U + k A + n + 1)), so it needs P < k A < Q for P = lo / 2^32 - n - 1 - U,
 * Q = hi / 2^32 - U.  A rotated vine's box holds the heart's, the vine a narrow band of it. */
#define AFF_BIG ((int64_t)1 << 30)
static inline void aff_cols(int64_t ru, int64_t au, int64_t lo, int64_t hi, int n, int *k0, int *k1) {
    int64_t U = ru >> 32, A = au >> 32, P = (lo >> 32) - n - 1 - U, Q = (hi >> 32) - U;
    int32_t p, q, a, c0, c1;
    if (A == 0) {
        if (!(P < 0 && Q > 0)) *k1 = -1;
        return;
    }
    if (P <= -AFF_BIG || P >= AFF_BIG || Q <= -AFF_BIG || Q >= AFF_BIG || A <= -AFF_BIG || A >= AFF_BIG) return;
    p = (int32_t)P;
    q = (int32_t)Q;
    a = (int32_t)A;
    if (a < 0) {                                /* P < -k|A| < Q: -Q < k|A| < -P */
        int32_t t = -q;
        q = -p;
        p = t;
        a = -a;
    }
    c0 = p >= 0 ? p / a : -((-p + a - 1) / a);  /* k >= floor(p / a) */
    c1 = q >= 0 ? (q + a - 1) / a : -(-q / a);  /* k <= ceil(q / a) */
    if (c0 > *k0) *k0 = c0;
    if (c1 < *k1) *k1 = c1;
}

/* aff_cols for every row of a collision with one division in all: the divisor A is the same for every row,
 * so P / A and Q / A come from a multiplication by R = floor(2^30 / |A|), off by less than |P| / 2^30 < 1
 * (|P|, |Q| < 2^30), and one more column on each side keeps the band a superset (k > P / A > that - 1 - 1,
 * k < Q / A < that + 2).  A row whose U is too large for this uses aff_cols. */
#define AFF_B29 ((int64_t)1 << 29)
typedef struct { int ok, zero, neg; int32_t lc, hc, c0, c1, rinv; int64_t au, lo, hi; } BandC;
static inline void bandc_init(BandC *c, int64_t au, int64_t lo, int64_t hi, int n) {
    int64_t A = au >> 32, Lc = (lo >> 32) - n - 1, Hc = hi >> 32;
    c->au = au; c->lo = lo; c->hi = hi;
    c->ok = Lc > -AFF_B29 && Lc < AFF_B29 && Hc > -AFF_B29 && Hc < AFF_B29 && A > -AFF_BIG && A < AFF_BIG;
    if (!c->ok) return;
    c->lc = (int32_t)Lc;
    c->hc = (int32_t)Hc;
    c->zero = A == 0;
    c->neg = A < 0;
    if (c->neg) { c->c0 = -c->hc; c->c1 = -c->lc; A = -A; }      /* -Q < k|A| < -P: U - Hc, U - Lc */
    else { c->c0 = c->lc; c->c1 = c->hc; }                        /* P < kA < Q: Lc - U, Hc - U */
    c->rinv = c->zero ? 0 : (int32_t)((1u << 30) / (uint32_t)A);
}
static inline __attribute__((always_inline)) void bandc_row(const BandC *c, int64_t ru, int n, int *k0, int *k1) {
    int32_t U, p, q, c0, c1;
    if (!c->ok || ru >> 32 <= -AFF_B29 || ru >> 32 >= AFF_B29) { aff_cols(ru, c->au, c->lo, c->hi, n, k0, k1); return; }
    U = (int32_t)(ru >> 32);
    if (c->zero) {
        if (!(U > c->lc && U < c->hc)) *k1 = -1;
        return;
    }
    p = c->neg ? U + c->c0 : c->c0 - U;
    q = c->neg ? U + c->c1 : c->c1 - U;
    c0 = (int32_t)(((int64_t)p * c->rinv) >> 30) - 1;
    c1 = (int32_t)(((int64_t)q * c->rinv) >> 30) + 2;
    if (c0 > *k0) *k0 = c0;
    if (c1 < *k1) *k1 = c1;
}

/* u (and v) are affine in the pixel, so over the box (columns 0..n, rows 0..m) they lie between their values at its
 * corners: when all of them lie on one side of the bounds, no pixel passes the outside test (a heart near a vine,
 * inside its box but off its strip) */
static inline int aff_box_out(const MaskAff *f, int n, int m, int64_t ul, int64_t uh, int64_t vl, int64_t vh) {
    int64_t du = (int64_t)n * f->au, dv = (int64_t)n * f->av, eu = (int64_t)m * f->bu, ev = (int64_t)m * f->bv;
    int64_t umin = f->ru + (du < 0 ? du : 0) + (eu < 0 ? eu : 0), umax = f->ru + (du > 0 ? du : 0) + (eu > 0 ? eu : 0);
    int64_t vmin = f->rv + (dv < 0 ? dv : 0) + (ev < 0 ? ev : 0), vmax = f->rv + (dv > 0 ? dv : 0) + (ev > 0 ? ev : 0);
    return umax < ul || umin >= uh || vmax < vl || vmin >= vh;
}

static int is_precise(Instance *in, Sprite **sp) {
    int si = inst_mask_sprite(in);
    if (si < 0) return 0;
    *sp = &G.spr[si];
    return (*sp)->sep_masks == 1 && (*sp)->nmasks > 0;
}

/* Every pixel of an instance's box lies, at any angle, within R of its position: R is the mask's
 * corner offsets from the origin summed over both axes (no root needed) times the larger scale
 * rounded up, plus the box's rounding.  Instances further apart than their two R cannot collide,
 * and neither box has to be made for that (boxes are a cache, made when next asked for): a
 * bullet far from the heart costs a few integer operations instead of its rotated box, which
 * without a co-processor is ~20 library calls (the last Flowey fight: 72 spinning eye shots). */
static int32_t *reach0;           /* per sprite: 1 + the largest distance of a box corner from the origin */
static int reach(Instance *in, int64_t *out) {
    int si = inst_mask_sprite(in);
    int64_t s1, s2;
    uint64_t b1 = dbits(in->image_xscale) & ~(1ull << 63), b2 = dbits(in->image_yscale) & ~(1ull << 63);
    double ax, ay;
    static struct { int si; uint64_t b1, b2; int64_t r; } rc[4];
    static int rcn;
    int k;
    if (si < 0) return 0;
    for (k = 0; k < 4; k++)
        if (rc[k].si == si + 1 && rc[k].b1 == b1 && rc[k].b2 == b2) { *out = rc[k].r; return 1; }
    if (!reach0) reach0 = (int32_t *)xcalloc((size_t)G.nspr + 1, sizeof(int32_t));
    if (!reach0[si]) {
        const Sprite *s = &G.spr[si];
        int64_t ex, ey, e1, e2, d2, r = 0;
        e1 = s->bl - s->ox; if (e1 < 0) e1 = -e1;
        e2 = s->br + 1 - s->ox; if (e2 < 0) e2 = -e2;
        ex = e1 > e2 ? e1 : e2;
        e1 = s->bt - s->oy; if (e1 < 0) e1 = -e1;
        e2 = s->bb + 1 - s->oy; if (e2 < 0) e2 = -e2;
        ey = e1 > e2 ? e1 : e2;
        d2 = ex * ex + ey * ey;
        while (r * r < d2) r++;                 /* ceil(sqrt), once per sprite */
        reach0[si] = (int32_t)(r + 1);
    }
    /* |scale| * 2^16, rounded up */
    memcpy(&ax, &b1, 8);
    memcpy(&ay, &b2, 8);
    if (!dfix40(ax, &s1) || !dfix40(ay, &s2)) return 0;
    if (s2 > s1) s1 = s2;
    s1 = (s1 >> 24) + 1;
    *out = ((int64_t)reach0[si] * s1 >> 16) + 3;
    k = rcn++ & 3;
    rc[k].si = si + 1; rc[k].b1 = b1; rc[k].b2 = b2; rc[k].r = *out;
    return 1;
}
/* dfloor_i(*v): for 1 <= |v| < 2^20 - a place in a room - the whole part from the high word and the fraction's test
 * by 32-bit operations (on a 386 dfloor_i's 64-bit shifts were most of the work: a moving instance's whole position is
 * made again every step) */
static inline int dfloor_w(const double *v, int *out) {
    const uint32_t hi = DBL_HI(v), lo = DBL_LO(v);
    const unsigned e = ((hi >> 20) & 0x7FFu) - 1023u;
    if (e <= 19u) {
        const uint32_t m = (hi & 0xFFFFFu) | 0x100000u;
        const unsigned sh = 20u - e;                    /* 1 .. 20: the fraction's bits at the bottom of m */
        const uint32_t ip = m >> sh;
        const int frac = ((m << (32u - sh)) | lo) != 0;
        *out = (int32_t)hi < 0 ? -(int)ip - frac : (int)ip;
        return 1;
    }
    return dfloor_i(*v, out);
}
/* the whole position and the reach of an instance, kept with the instance: the reach while its
 * scales and mask are the same bits, the position while x and y are (the outside test and the
 * collision test of a step ask for the same ones); 0 when they cannot be made */
static int reach_at(Instance *in, int *x, int *y, int64_t *r) {
    uint64_t b1 = dbits(in->image_xscale), b2 = dbits(in->image_yscale), bx, by;
    int si = inst_mask_sprite(in);
    if (!(in->rq_rok && in->rq_xs == b1 && in->rq_ys == b2 && in->rq_si == si)) {
        in->rq_xs = b1; in->rq_ys = b2; in->rq_si = si;
        in->rq_rok = reach(in, &in->rq_r) ? 1 : -1;
    }
    if (in->rq_rok < 0) return 0;
    bx = dbits(in->x);
    by = dbits(in->y);
    if (!(in->rq_fok && in->rq_x == bx && in->rq_y == by)) {
        in->rq_x = bx; in->rq_y = by;
        in->rq_fok = dfloor_w(&in->x, &in->rq_fx) && dfloor_w(&in->y, &in->rq_fy) ? 1 : -1;
    }
    if (in->rq_fok < 0) return 0;
    *x = in->rq_fx;
    *y = in->rq_fy;
    *r = in->rq_r;
    return 1;
}
/* reach_at's numbers for natives.c (the fire helixes' far test against the heart, ~250 a step): the whole position and
 * the reach; the reach alone */
int inst_reach_at(Instance *in, int *x, int *y, int64_t *r) { return reach_at(in, x, y, r); }
int inst_reach_only(Instance *in, int64_t *r) {
    uint64_t b1 = dbits(in->image_xscale), b2 = dbits(in->image_yscale);
    int si = inst_mask_sprite(in);
    if (!(in->rq_rok && in->rq_xs == b1 && in->rq_ys == b2 && in->rq_si == si)) {
        in->rq_xs = b1; in->rq_ys = b2; in->rq_si = si;
        in->rq_rok = reach(in, &in->rq_r) ? 1 : -1;
    }
    if (in->rq_rok < 0) return 0;
    *r = in->rq_r;
    return 1;
}
/* the outside-room test without making the box: 1 when the box certainly lies within 0..w, 0..h,
 * -1 when it certainly lies wholly beyond an edge (spent bullets that fly on, invisible, far off),
 * 0 when the box has to decide */
int inst_room_side(Instance *in, int w, int h) {
    int64_t r;
    int x, y;
    if (!reach_at(in, &x, &y, &r)) return 0;
    if (x - r - 2 >= 0 && x + r + 2 <= w && y - r - 2 >= 0 && y + r + 2 <= h) return 1;
    if (x + r + 2 < 0 || x - r - 2 > w || y + r + 2 < 0 || y - r - 2 > h) return -1;
    return 0;
}
/* the box is cached and still right (inst_bbox_cached would not recompute it) */
static inline int bbox_valid_(const Instance *in) {
    int si = in->mask_index >= 0 ? in->mask_index : in->sprite_index;
    return in->bc_ok && in->bc_spr == si && dbl_same(&in->bc_x, &in->x) && dbl_same(&in->bc_y, &in->y) &&
           dbl_same(&in->bc_xs, &in->image_xscale) && dbl_same(&in->bc_ys, &in->image_yscale) &&
           dbl_same(&in->bc_ang, &in->image_angle);
}
int inst_bbox_valid(const Instance *in) { return bbox_valid_(in); }
/* the outside test's question for an instance (step.c): 0 if its box is cached and right, else inst_room_side - in one
 * call, the box's 32-bit compares where the reach is below 2^28 (a monster's dust: ~1000 moving particles a step) */
int inst_room_side_moved(Instance *in, int w, int h) {
    int64_t r;
    int x, y;
    if (bbox_valid_(in) || !reach_at(in, &x, &y, &r)) return 0;
    if (!((uint64_t)r >> 28)) {
        /* (x, y in [-2^30, 2^30): no 32-bit overflow) */
        const int32_t r2 = (int32_t)r + 2;
        if (x - r2 >= 0 && x + r2 <= w && y - r2 >= 0 && y + r2 <= h) return 1;
        if (x + r2 < 0 || x - r2 > w || y + r2 < 0 || y - r2 > h) return -1;
        return 0;
    }
    if (x - r - 2 >= 0 && x + r + 2 <= w && y - r - 2 >= 0 && y + r + 2 <= h) return 1;
    if (x + r + 2 < 0 || x - r - 2 > w || y + r + 2 < 0 || y - r - 2 > h) return -1;
    return 0;
}
/* worth asking only when a box would have to be made (cached boxes compare cheaper), and only in
 * the room it was made for (ffast.c sets it): elsewhere the test of the cached boxes costs more
 * than it saves (Waterfall: 1.4 ms a step) */
int g_reach_rejects, g_noreach;       /* -noreach (test) */
int inst_far_apart(Instance *a, Instance *b) {
    int64_t ra, rb, dx, dy;
    int xa, ya, xb, yb;
    if (!reach_at(a, &xa, &ya, &ra) || !reach_at(b, &xb, &yb, &rb)) return 0;
    if (!((uint64_t)ra >> 28) && !((uint64_t)rb >> 28)) {
        /* (the whole positions lie in [-2^30, 2^30): their differences fit 32 bits, and so do reaches below 2^28) */
        const int32_t d = (int32_t)ra + (int32_t)rb + 2, ex = xa - xb, ey = ya - yb;
        return (ex < 0 ? -ex : ex) > d || (ey < 0 ? -ey : ey) > d;
    }
    dx = (int64_t)xa - xb;
    dy = (int64_t)ya - yb;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    return dx > ra + rb + 2 || dy > ra + rb + 2;
}

/* (cbu, cbv... are set and read only when their walk is affine: gcc cannot see that through the inlining) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
int flite_hit(Instance *a, Instance *b);
extern int g_flite_col;
int collide_inst_inst(Instance *a, Instance *b) {
    BBox ba, bb;
    Sprite *sa = NULL, *sb = NULL;
    MaskGeo ga, gb;
    MaskAff fa, fb;
    int pa, pb, x, y, l, r, t, bt;
    if (__builtin_expect(g_flite_col, 0)) { int h = flite_hit(a, b); if (h >= 0) return h; }   /* (Lite's Flowey fight) */
    /* (far apart is exact: boxes, cached or not, cannot meet then) */
    if (g_reach_rejects && inst_far_apart(a, b)) {
#ifdef UT_SELFCHECK
        SELFCHECK(!inst_bbox(a, &ba) || !inst_bbox(b, &bb) || ba.l > bb.r || bb.l > ba.r || ba.t > bb.b || bb.t > ba.b, "far apart");
#endif
        return 0;
    }
    if (UT_FIXED_PATHS && inst_bbox_cached(a) && inst_bbox_cached(b) && a->bi_ok && b->bi_ok) {
        /* the boxes are whole numbers: compared and intersected as integers */
#ifdef UT_SELFCHECK
        SELFCHECK(inst_bbox(a, &ba) && inst_bbox(b, &bb), "inst box");
        SELFCHECK((a->bi_l > b->bi_r || b->bi_l > a->bi_r || a->bi_t > b->bi_b || b->bi_t > a->bi_b) ==
                  (ba.l > bb.r || bb.l > ba.r || ba.t > bb.b || bb.t > ba.b), "inst overlap");
        SELFCHECK((a->bi_l > b->bi_l ? a->bi_l : b->bi_l) == (int)(ba.l > bb.l ? ba.l : bb.l) &&
                  (a->bi_r < b->bi_r ? a->bi_r : b->bi_r) == (int)(ba.r < bb.r ? ba.r : bb.r) &&
                  (a->bi_t > b->bi_t ? a->bi_t : b->bi_t) == (int)(ba.t > bb.t ? ba.t : bb.t) &&
                  (a->bi_b < b->bi_b ? a->bi_b : b->bi_b) == (int)(ba.b < bb.b ? ba.b : bb.b), "inst intersection");
#endif
        if (a->bi_l > b->bi_r || b->bi_l > a->bi_r || a->bi_t > b->bi_b || b->bi_t > a->bi_b) return 0;
        pa = is_precise(a, &sa) || !dzero(a->image_angle);
        pb = is_precise(b, &sb) || !dzero(b->image_angle);
        if (!pa && !pb) return 1;
        l = a->bi_l > b->bi_l ? a->bi_l : b->bi_l;
        r = a->bi_r < b->bi_r ? a->bi_r : b->bi_r;
        t = a->bi_t > b->bi_t ? a->bi_t : b->bi_t;
        bt = a->bi_b < b->bi_b ? a->bi_b : b->bi_b;
    } else {
        if (!inst_bbox(a, &ba) || !inst_bbox(b, &bb)) return 0;
        if (ba.l > bb.r || bb.l > ba.r || ba.t > bb.b || bb.t > ba.b) return 0;
        pa = is_precise(a, &sa) || a->image_angle != 0;
        pb = is_precise(b, &sb) || b->image_angle != 0;
        if (!pa && !pb) return 1;
        l = (int)(ba.l > bb.l ? ba.l : bb.l);
        r = (int)(ba.r < bb.r ? ba.r : bb.r);
        t = (int)(ba.t > bb.t ? ba.t : bb.t);
        bt = (int)(ba.b < bb.b ? ba.b : bb.b);
    }
    if (!sa) sa = &G.spr[inst_mask_sprite(a)];
    if (!sb) sb = &G.spr[inst_mask_sprite(b)];
    ga.ok = gb.ok = 0;
    memset(&fa, 0, sizeof fa);
    memset(&fb, 0, sizeof fb);
    if (pa) { mask_geo(a, &ga); if (!ga.ok) mask_aff(a, sa, &fa, l, t, r, bt); }
    if (pb) { mask_geo(b, &gb); if (!gb.ok) mask_aff(b, sb, &fb, l, t, r, bt); }
    if ((!pa || (ga.ok && !ga.kx && !ga.ky && !ga.nx && !ga.ny)) && (!pb || (gb.ok && !gb.kx && !gb.ky && !gb.nx && !gb.ny))) {
        /* (the usual case: sprites at scale 1) */
        MaskW wa, wb;
        int hit = 0;
        if (pa) maskw_init(a, sa, &ga, &wa);
        if (pb) maskw_init(b, sb, &gb, &wb);
        for (y = t; y <= bt && !hit; y++)
            for (x = l; x <= r; x++) {
                if (pa && !maskw_bit(&wa, x, y)) continue;
                if (pb && !maskw_bit(&wb, x, y)) continue;
                hit = 1;
                break;
            }
#ifdef UT_SELFCHECK
        {
            int ref = 0;
            for (y = t; y <= bt && !ref; y++)
                for (x = l; x <= r && !ref; x++)
                    ref = (!pa || mask_at(a, sa, x + 0.5, y + 0.5)) && (!pb || mask_at(b, sb, x + 0.5, y + 0.5));
            SELFCHECK(ref == hit, "mask scale 1");
        }
#endif
        return hit;
    }
    {
    /* a stepped walk more than a pixel outside its sprite has no set pixel there (the double code's
     * u, v are within 2^-32 of the stepped ones, and mask_bit is 0 outside the sprite): a cheap test
     * before the full one.  A sprite without masks (mask_bit: its box) has none more than a pixel outside
     * its box either: Flowey's gigavine is a 514 x 37 picture whose box is a strip 346 x 7.  A rotated
     * vine's box holds the heart's box, the vine itself a band of it: each row's columns are narrowed to
     * that band first (aff_cols), and only those are walked. */
    const int64_t lo = -((int64_t)1 << 48), one = (int64_t)1 << 48;
    int64_t awl = (int64_t)(sa->w + 1) << 48, ahl = (int64_t)(sa->h + 1) << 48;
    int64_t bwl = (int64_t)(sb->w + 1) << 48, bhl = (int64_t)(sb->h + 1) << 48;
    int64_t aul = lo, auh = awl, avl = lo, avh = ahl, bul = lo, buh = bwl, bvl = lo, bvh = bhl;
    int qa = pa && fa.ok, qb = pb && fb.ok, n = r - l, k, hit = 0, none = 0;
    int wa1 = pa && !fa.ok && ga.ok && !ga.kx && !ga.ky && !ga.nx && !ga.ny;
    int wb1 = pb && !fb.ok && gb.ok && !gb.kx && !gb.ky && !gb.nx && !gb.ny;
    MaskW wa, wb;
    MaskF ma, mb;
    BandC cau, cav, cbu, cbv;
#ifdef UT_SELFCHECK
    MaskAff fa0 = fa, fb0 = fb;
    static int kk0[514], kk1[514];
#endif
    if (!sa->nmasks) {
        if ((sa->bl - 1) * one > aul) aul = (sa->bl - 1) * one;
        if ((sa->br + 2) * one < auh) auh = (sa->br + 2) * one;
        if ((sa->bt - 1) * one > avl) avl = (sa->bt - 1) * one;
        if ((sa->bb + 2) * one < avh) avh = (sa->bb + 2) * one;
    }
    if (!sb->nmasks) {
        if ((sb->bl - 1) * one > bul) bul = (sb->bl - 1) * one;
        if ((sb->br + 2) * one < buh) buh = (sb->br + 2) * one;
        if ((sb->bt - 1) * one > bvl) bvl = (sb->bt - 1) * one;
        if ((sb->bb + 2) * one < bvh) bvh = (sb->bb + 2) * one;
    }
    if (qa && (aul >= auh || avl >= avh || aff_box_out(&fa, n, bt - t, aul, auh, avl, avh))) none = 1;
    if (qb && (bul >= buh || bvl >= bvh || aff_box_out(&fb, n, bt - t, bul, buh, bvl, bvh))) none = 1;
#ifndef UT_SELFCHECK
    if (none) return 0;
#endif
    if (qa) { bandc_init(&cau, fa.au, aul, auh, n); bandc_init(&cav, fa.av, avl, avh, n); }
    if (qb) { bandc_init(&cbu, fb.au, bul, buh, n); bandc_init(&cbv, fb.av, bvl, bvh, n); }
    ma.in = a; ma.s = sa; ma.m = NULL; ma.stride = ma.st = 0;
    mb.in = b; mb.s = sb; mb.m = NULL; mb.stride = mb.st = 0;
    if (wa1) maskw_init(a, sa, &ga, &wa);
    if (wb1) maskw_init(b, sb, &gb, &wb);
    /* (the self-check build finds the band of every row, also after a hit) */
#ifdef UT_SELFCHECK
#define BAND_ALL 1
#else
#define BAND_ALL 0
#endif
    for (y = t; y <= bt && (BAND_ALL || !hit); y++) {
        int k0 = 0, k1 = n;
        int64_t ua, va, ub, vb;
        if (none) k1 = -1;
        else if (qa) {
            if (aul >= auh || avl >= avh) k1 = -1;
            else {
                bandc_row(&cau, fa.ru, n, &k0, &k1);
                if (k0 <= k1) bandc_row(&cav, fa.rv, n, &k0, &k1);
            }
        }
        if (qb && k0 <= k1) {
            if (bul >= buh || bvl >= bvh) k1 = -1;
            else {
                bandc_row(&cbu, fb.ru, n, &k0, &k1);
                if (k0 <= k1) bandc_row(&cbv, fb.rv, n, &k0, &k1);
            }
        }
#ifdef UT_SELFCHECK
        if (y - t < 514) { kk0[y - t] = k0; kk1[y - t] = k1; }
#endif
        if (k0 > k1 || hit) goto next_row2;
        ua = fa.ru + (int64_t)k0 * fa.au; va = fa.rv + (int64_t)k0 * fa.av;
        ub = fb.ru + (int64_t)k0 * fb.au; vb = fb.rv + (int64_t)k0 * fb.av;
        for (k = k0; k <= k1; k++, ua += fa.au, va += fa.av, ub += fb.au, vb += fb.av) {
            int iu, iv;
            x = l + k;
            if (qa && (ua < aul || ua >= auh || va < avl || va >= avh)) continue;
            if (qb && (ub < bul || ub >= buh || vb < bvl || vb >= bvh)) continue;
            if (pa && !(fa.ok ? (aff_floor(ua, &iu) && aff_floor(va, &iv) ? maskf_bit(&ma, iu, iv) : mask_at(a, sa, x + 0.5, y + 0.5))
                              : wa1 ? maskw_bit(&wa, x, y) : mask_at_px(a, sa, &ga, x, y))) continue;
            if (pb && !(fb.ok ? (aff_floor(ub, &iu) && aff_floor(vb, &iv) ? maskf_bit(&mb, iu, iv) : mask_at(b, sb, x + 0.5, y + 0.5))
                              : wb1 ? maskw_bit(&wb, x, y) : mask_at_px(b, sb, &gb, x, y))) continue;
            hit = 1;
            break;
        }
    next_row2:
        fa.ru += fa.bu; fa.rv += fa.bv;
        fb.ru += fb.bu; fb.rv += fb.bv;
    }
#undef BAND_ALL
#ifndef UT_SELFCHECK
    return hit;
#else
    /* the walk of every column, as before, without stopping at a hit: every pixel that is a hit lies in the
     * band found above, and its pixels that pass the outside tests within the box bounds */
    fa = fa0;
    fb = fb0;
    {
    int ref = 0;
    for (y = t; y <= bt; y++) {
        int64_t ua = fa.ru, va = fa.rv, ub = fb.ru, vb = fb.rv;
        /* a row where u or v stays on one side of the sprite all the way (they are linear in x) */
        if (qa) {
            int64_t u1 = ua + (int64_t)(r - l) * fa.au, v1 = va + (int64_t)(r - l) * fa.av;
            if ((ua < lo && u1 < lo) || (ua >= awl && u1 >= awl) || (va < lo && v1 < lo) || (va >= ahl && v1 >= ahl)) goto next_row;
        }
        if (qb) {
            int64_t u1 = ub + (int64_t)(r - l) * fb.au, v1 = vb + (int64_t)(r - l) * fb.av;
            if ((ub < lo && u1 < lo) || (ub >= bwl && u1 >= bwl) || (vb < lo && v1 < lo) || (vb >= bhl && v1 >= bhl)) goto next_row;
        }
        for (x = l; x <= r; x++, ua += fa.au, va += fa.av, ub += fb.au, vb += fb.av) {
            if (qa && (ua < lo || ua >= awl || va < lo || va >= ahl)) continue;
            if (qb && (ub < lo || ub >= bwl || vb < lo || vb >= bhl)) continue;
            if (pa && ga.ok) SELFCHECK(mask_at_px(a, sa, &ga, x, y) == mask_at(a, sa, x + 0.5, y + 0.5), "mask a");
            if (pb && gb.ok) SELFCHECK(mask_at_px(b, sb, &gb, x, y) == mask_at(b, sb, x + 0.5, y + 0.5), "mask b");
            if (pa && fa.ok) SELFCHECK(mask_aff_px(a, sa, ua, va, x, y) == mask_at(a, sa, x + 0.5, y + 0.5), "mask a stepped");
            if (pb && fb.ok) SELFCHECK(mask_aff_px(b, sb, ub, vb, x, y) == mask_at(b, sb, x + 0.5, y + 0.5), "mask b stepped");
            if (pa && !(fa.ok ? mask_aff_px(a, sa, ua, va, x, y) : mask_at_px(a, sa, &ga, x, y))) continue;
            if (pb && !(fb.ok ? mask_aff_px(b, sb, ub, vb, x, y) : mask_at_px(b, sb, &gb, x, y))) continue;
            if (y - t < 514) SELFCHECK(x - l >= kk0[y - t] && x - l <= kk1[y - t], "band holds the hits");
            if (qa) SELFCHECK(ua >= aul && ua < auh && va >= avl && va < avh, "box bounds a");
            if (qb) SELFCHECK(ub >= bul && ub < buh && vb >= bvl && vb < bvh, "box bounds b");
            ref = 1;
        }
    next_row:
        fa.ru += fa.bu; fa.rv += fa.bv;
        fb.ru += fb.bu; fb.rv += fb.bv;
    }
    SELFCHECK(ref == hit, "mask band");
    return hit;
    }
#endif
    }
}
#pragma GCC diagnostic pop

/* the point is inside a's box: is it a hit? */
int collide_inst_point_hit(Instance *a, double x, double y, int prec) {
    Sprite *s = NULL;
    if (!prec || !(is_precise(a, &s) || !dzero(a->image_angle))) return 1;
    if (!s) s = &G.spr[inst_mask_sprite(a)];
    return mask_at(a, s, floor(x) + 0.5, floor(y) + 0.5);
}
int collide_inst_point_p(Instance *a, double x, double y, int prec) {
    BBox ba;
    if (!inst_bbox(a, &ba)) return 0;
    /* GameMaker 1.4 (the HTML5 runner's compatibility mode): the box is [l, r + 1) x [t, b + 1) - a point on its right
     * or bottom edge line is outside */
    if (x < ba.l || x >= ba.r + 1 || y < ba.t || y >= ba.b + 1) return 0;
    return collide_inst_point_hit(a, x, y, prec);
}
int collide_inst_point(Instance *a, double x, double y) { return collide_inst_point_p(a, x, y, 1); }

/* the rectangle (x1 <= x2, y1 <= y2) overlaps a's box: is it a hit? */
int collide_inst_rect_hit(Instance *a, double x1, double y1, double x2, double y2, int prec) {
    BBox ba;
    Sprite *s = NULL;
    MaskAff fa;
    int l, r, t, b, x, y;
    if (!prec || !(is_precise(a, &s) || !dzero(a->image_angle))) return 1;
    if (!inst_bbox(a, &ba)) return 0;
    if (!s) s = &G.spr[inst_mask_sprite(a)];
    l = (int)(ba.l > floor(x1) ? ba.l : floor(x1));
    r = (int)(ba.r < floor(x2) ? ba.r : floor(x2));
    t = (int)(ba.t > floor(y1) ? ba.t : floor(y1));
    b = (int)(ba.b < floor(y2) ? ba.b : floor(y2));
    if (r < l || b < t) return 0;
    {
        /* (scale 1, unrotated, exact position: the mask's pixels by index, as in collide_inst_inst) */
        MaskGeo g;
        mask_geo(a, &g);
        if (g.ok && !g.kx && !g.ky && !g.nx && !g.ny) {
            MaskW w;
            int hit = 0;
            maskw_init(a, s, &g, &w);
            for (y = t; y <= b && !hit; y++)
                for (x = l; x <= r; x++) if (maskw_bit(&w, x, y)) { hit = 1; break; }
#ifdef UT_SELFCHECK
            {
                int ref = 0;
                for (y = t; y <= b && !ref; y++)
                    for (x = l; x <= r && !ref; x++) ref = mask_at(a, s, x + 0.5, y + 0.5);
                SELFCHECK(ref == hit, "mask scale 1 (rectangle)");
            }
#endif
            return hit;
        }
    }
    mask_aff(a, s, &fa, l, t, r, b);
    for (y = t; y <= b; y++) {
        int64_t ua = fa.ru, va = fa.rv;
        for (x = l; x <= r; x++, ua += fa.au, va += fa.av) {
            if (fa.ok) SELFCHECK(mask_aff_px(a, s, ua, va, x, y) == mask_at(a, s, x + 0.5, y + 0.5), "mask stepped (rectangle)");
            if (fa.ok ? mask_aff_px(a, s, ua, va, x, y) : mask_at(a, s, x + 0.5, y + 0.5)) return 1;
        }
        fa.ru += fa.bu; fa.rv += fa.bv;
    }
    return 0;
}
int collide_inst_rect_p(Instance *a, double x1, double y1, double x2, double y2, int prec) {
    BBox ba;
    Sprite *s = NULL;
    int l, r, t, b, x, y;
    if (x1 > x2) { double q = x1; x1 = x2; x2 = q; }
    if (y1 > y2) { double q = y1; y1 = y2; y2 = q; }
    if (!inst_bbox(a, &ba)) return 0;
    /* (as GameMaker 1.4: a rectangle that only touches the box's right or bottom edge misses - the room entrance markers
     * lie right against their doors, and a player standing on one was sent straight back) */
    if (ba.l > x2 || x1 >= ba.r + 1 || ba.t > y2 || y1 >= ba.b + 1) return 0;
    if (!prec || !(is_precise(a, &s) || a->image_angle != 0)) return 1;
    if (!s) s = &G.spr[inst_mask_sprite(a)];
    l = (int)(ba.l > floor(x1) ? ba.l : floor(x1));
    r = (int)(ba.r < floor(x2) ? ba.r : floor(x2));
    t = (int)(ba.t > floor(y1) ? ba.t : floor(y1));
    b = (int)(ba.b < floor(y2) ? ba.b : floor(y2));
    for (y = t; y <= b; y++)
        for (x = l; x <= r; x++)
            if (mask_at(a, s, x + 0.5, y + 0.5)) return 1;
    return 0;
}
int collide_inst_rect(Instance *a, double x1, double y1, double x2, double y2) {
    return collide_inst_rect_p(a, x1, y1, x2, y2, 1);
}

int collide_inst_circle_p(Instance *a, double cx, double cy, double rad, int prec) {
    BBox ba;
    Sprite *s = NULL;
    int l, r, t, b, x, y, precise;
    if (!inst_bbox(a, &ba)) return 0;
    if (ba.l > cx + rad || cx - rad > ba.r + 1 || ba.t > cy + rad || cy - rad > ba.b + 1) return 0;
    precise = prec && (is_precise(a, &s) || a->image_angle != 0);
    if (!precise) {
        /* closest point of box to circle centre */
        double qx = cx < ba.l ? ba.l : cx > ba.r + 1 ? ba.r + 1 : cx;
        double qy = cy < ba.t ? ba.t : cy > ba.b + 1 ? ba.b + 1 : cy;
        return (qx - cx) * (qx - cx) + (qy - cy) * (qy - cy) <= rad * rad;
    }
    if (!s) s = &G.spr[inst_mask_sprite(a)];
    l = (int)(ba.l > floor(cx - rad) ? ba.l : floor(cx - rad));
    r = (int)(ba.r < floor(cx + rad) ? ba.r : floor(cx + rad));
    t = (int)(ba.t > floor(cy - rad) ? ba.t : floor(cy - rad));
    b = (int)(ba.b < floor(cy + rad) ? ba.b : floor(cy + rad));
    {
        MaskGeo g;
        MaskW w;
        int fast;
        mask_geo(a, &g);
        fast = g.ok && !g.kx && !g.ky && !g.nx && !g.ny;   /* (scale 1: the mask's pixels by index) */
        if (fast) maskw_init(a, s, &g, &w);
        for (y = t; y <= b; y++)
            for (x = l; x <= r; x++) {
                double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
                if (dx * dx + dy * dy > rad * rad) continue;
                if (fast) {
                    SELFCHECK(maskw_bit(&w, x, y) == mask_at(a, s, x + 0.5, y + 0.5), "mask scale 1 (circle)");
                    if (maskw_bit(&w, x, y)) return 1;
                } else if (mask_at(a, s, x + 0.5, y + 0.5)) return 1;
            }
    }
    return 0;
}
int collide_inst_circle(Instance *a, double x, double y, double r) { return collide_inst_circle_p(a, x, y, r, 1); }

int collide_inst_line_p(Instance *a, double x1, double y1, double x2, double y2, int prec) {
    BBox ba;
    Sprite *s = NULL;
    double t0 = 0, t1 = 1, dx = x2 - x1, dy = y2 - y1;
    double p[4], q[4];
    int i, steps;
    if (!inst_bbox(a, &ba)) return 0;
    {
        /* GameMaker 1.4's own tests first (HTML5 runner Collision_Line, compatibility mode): the box [l, r + 1) x [t, b + 1);
         * the line's x range against it, then its ends moved onto x = l and x = r + 1 and their y against it */
        double ax = x1, ay = y1, bx = x2, by = y2, re = ba.r + 1, be = ba.b + 1;
        if ((x1 < x2 ? x1 : x2) >= re || (x1 > x2 ? x1 : x2) < ba.l || (y1 < y2 ? y1 : y2) >= be || (y1 > y2 ? y1 : y2) < ba.t) return 0;
        if (bx < ax) { double q0 = ax; ax = bx; bx = q0; q0 = ay; ay = by; by = q0; }
        if (ax < ba.l) { ay = ay + (ba.l - ax) * (by - ay) / (bx - ax); ax = ba.l; }
        if (bx > re) { by = by + (re - bx) * (by - ay) / (bx - ax); bx = re; }
        if (ay < ba.t && by < ba.t) return 0;
        if (ay >= be && by >= be) return 0;
    }
    p[0] = -dx; q[0] = x1 - ba.l;
    p[1] = dx;  q[1] = ba.r + 1 - x1;
    p[2] = -dy; q[2] = y1 - ba.t;
    p[3] = dy;  q[3] = ba.b + 1 - y1;
    for (i = 0; i < 4; i++) {
        if (p[i] == 0) {
            if (q[i] < 0) return 0;
        } else {
            double r = q[i] / p[i];
            if (p[i] < 0) { if (r > t1) return 0; if (r > t0) t0 = r; }
            else { if (r < t0) return 0; if (r < t1) t1 = r; }
        }
    }
    if (!prec || !(is_precise(a, &s) || a->image_angle != 0)) return 1;
    if (!s) s = &G.spr[inst_mask_sprite(a)];
    steps = (int)(sqrt(dx * dx + dy * dy) * (t1 - t0)) + 1;
    for (i = 0; i <= steps; i++) {
        double tt = t0 + (t1 - t0) * i / steps;
        double px = x1 + dx * tt, py = y1 + dy * tt;
        if (mask_at(a, s, floor(px) + 0.5, floor(py) + 0.5)) return 1;
    }
    return 0;
}
int collide_inst_line(Instance *a, double x1, double y1, double x2, double y2) {
    return collide_inst_line_p(a, x1, y1, x2, y2, 1);
}

/* ------------------------------------------------------------ Lite: a bullet against the heart
 * Lite's Flowey fight (floweyfast=lite, ffast.c sets g_flite_col): a collision test of anything with the heart
 * (obj_vsflowey_heart) is made here, with the same rule as the precise test - every pixel centre of the overlap,
 * both masks set - but in 16.16 fixed point with each bullet's turn and scale worked out once (cached per instance
 * while its angle, scales and mask stay), its box from the turned mask box, and a quick reject on the bullet's own
 * axes.  So a pixel at a mask's edge can come out the other way now and then; the vine attack's 28 vines aimed at the
 * heart cost ~15 ms of a 386DX-40's step the exact way.  Returns 1 hit, 0 none, -1 not handled (the usual test). */
int g_flite_col;
unsigned long g_flite_loops, g_flite_px, g_flite_miss, g_flite_calls;
typedef struct FlShape {
    Instance *in;
    int id, spr, prec, ok, tok, rect, reach_spr;
    uint64_t ka, kx, ky, kpx, kpy;
    int32_t ax, ay;              /* the position in 16.16 (kept while it stays: the vines do not move) */
    int32_t ca, sa;              /* cos and sin of the angle in 2^-24 (kept while the angle stays: a growing vine) */
    int32_t A, B, C, D;          /* local u = dX*A + dY*B + ox, v = dX*C + dY*D + oy (coefficients in 2^-24) */
    int32_t dl, dr, dt, db;      /* the turned mask box relative to the position, whole pixels, rounded outward */
    int bl, br, bt, bb;          /* the local box */
    int32_t reach;               /* whole pixels: every set pixel lies within this of the position (both axes) */
    uint64_t reach_kx, reach_ky;
} FlShape;
#define FL_NS 128
static FlShape *fl_sh;            /* [FL_NS], made at the first use (6.24: the fight's only - 19.5 KB an 8 MB PC keeps
                                   * for the rest of the game) */
static int fl_heart = -2;
/* v * 2^16 truncated toward zero, for |v| < 2^14, from the double's bits with 32-bit operations (a 64-bit shift by a
 * variable count is a library call on a 386); 0 = cannot */
/* (a double's bits read as two integer words: a 64-bit copy through the 387 - fld, fstp - costs ~80 clocks on a 386) */
#define FLB(p) (((uint64_t)DBL_HI(p) << 32) | DBL_LO(p))
static inline int fl_fx16p(const double *p, int32_t *out) {
    uint32_t hi = DBL_HI(p), lo = DBL_LO(p), mh, r;
    int e = (int)((hi >> 20) & 0x7FF), sh;
    if (e >= 1023 + 14) return 0;
    if (e < 1023 - 17) { *out = 0; return 1; }
    mh = (hi & 0xFFFFFu) | 0x100000u;
    sh = 1059 - e;
    r = sh >= 32 ? mh >> (sh - 32) : (mh << (32 - sh)) | (lo >> sh);
    *out = (hi >> 31) ? -(int32_t)r : (int32_t)r;
    return 1;
}
static inline int32_t fl_div(int64_t a, int32_t b) { return div64_32(a, b); }   /* (|a| <= 2^40, |b| >= 2^11: fits) */
/* per sprite: 1 its masks (every frame) are just its box filled (a rectangle mask, or none), -1 not, 0 not looked at */
static int8_t *fl_isrect;
static int fl_rect(Sprite *s, int spr) {
    int f, x, y, stride;
    if (!fl_isrect) fl_isrect = (int8_t *)xcalloc((size_t)G.nspr, 1);
    if (fl_isrect[spr]) return fl_isrect[spr] > 0;
    fl_isrect[spr] = 1;
    if (s->nmasks && sprite_masks(s)) {
        stride = (s->w + 7) / 8;
        for (f = 0; f < s->nmasks && fl_isrect[spr] > 0; f++) {
            const uint8_t *m = s->masks + (size_t)f * stride * s->h;
            for (y = 0; y < s->h && fl_isrect[spr] > 0; y++)
                for (x = 0; x < s->w; x++) {
                    int bit = (m[y * stride + (x >> 3)] >> (7 - (x & 7))) & 1;
                    if (bit != (x >= s->bl && x <= s->br && y >= s->bt && y <= s->bb)) { fl_isrect[spr] = -1; break; }
                }
        }
    }
    return fl_isrect[spr] > 0;
}
/* the heart's mask rows as bit sets (bit j: column j), per sprite frame (a sprite up to 32 wide, 64 tall, 8 frames) */
static uint32_t fl_hrows[8][64];
static int fl_hspr = -1, fl_hn;
static const uint32_t *fl_heart_rows(Sprite *s, int spr, int prec, int fr) {
    int f, x, y;
    if (s->w > 32 || s->h > 64) return NULL;
    if (fl_hspr != spr) {
        int stride = (s->w + 7) / 8, n = prec && s->nmasks && sprite_masks(s) ? s->nmasks : 1;
        if (n > 8) return NULL;
        memset(fl_hrows, 0, sizeof fl_hrows);
        for (f = 0; f < n; f++)
            for (y = 0; y < s->h; y++)
                for (x = 0; x < s->w; x++) {
                    int bit = prec && s->nmasks && s->masks ? (s->masks[(size_t)f * stride * s->h + y * stride + (x >> 3)] >> (7 - (x & 7))) & 1
                                                            : x >= s->bl && x <= s->br && y >= s->bt && y <= s->bb;
                    if (bit) fl_hrows[f][y] |= 1u << x;
                }
        fl_hspr = spr;
        fl_hn = n;
    }
    if (fl_hn == 1) fr = 0;
    if (fr < 0 || fr >= fl_hn) return NULL;
    return fl_hrows[fr];
}
static FlShape *fl_shape(Instance *in, int spr, FlShape *f) {
    uint64_t ka = FLB(&in->image_angle), kx = FLB(&in->image_xscale), ky = FLB(&in->image_yscale);
    Sprite *s;
    int32_t xs, ys;
    int k, same = f->in == in && f->id == in->id;
    g_flite_miss++;
    if (!same || !f->tok || f->ka != ka) {
        /* the angle's cos and sin (the precise test's: mask_cs) */
        double ca = 1, sa = 0;
        if (in->image_angle != 0) mask_cs(in->image_angle, &ca, &sa);
        f->ca = (int32_t)(ca * 16777216.0);
        f->sa = (int32_t)(sa * 16777216.0);
        f->tok = 1;
    }
    f->in = in; f->id = in->id; f->spr = spr; f->ka = ka; f->kx = kx; f->ky = ky; f->ok = 0;
    s = &G.spr[spr];
    if (!fl_fx16p(&in->image_xscale, &xs) || !fl_fx16p(&in->image_yscale, &ys)) return NULL;
    if (xs > -2048 && xs < 2048) return NULL;          /* (|scale| under 1/32: the usual test) */
    if (ys > -2048 && ys < 2048) return NULL;
    {
        Sprite *ps = NULL;
        f->prec = is_precise(in, &ps) || in->image_angle != 0;
    }
    f->rect = fl_rect(s, spr);
    /* u = (dX ca - dY sa) / xs + ox, v = (dX sa + dY ca) / ys + oy */
    f->A = fl_div((int64_t)f->ca << 16, xs);
    f->B = fl_div(-((int64_t)f->sa << 16), xs);
    f->C = fl_div((int64_t)f->sa << 16, ys);
    f->D = fl_div((int64_t)f->ca << 16, ys);
    f->bl = s->bl; f->br = s->br; f->bt = s->bt; f->bb = s->bb;
    {
        /* the local box's corners turned back into the room: X = dx ca + dy sa, Y = -dx sa + dy ca, dx = (u - ox) xs,
         * dy = (v - oy) ys (16.16) */
        int32_t cu[4], cv[4], mx0 = 0x7FFFFFFF, mx1 = -0x7FFFFFFF, my0 = 0x7FFFFFFF, my1 = -0x7FFFFFFF;
        cu[0] = s->bl; cv[0] = s->bt; cu[1] = s->br + 1; cv[1] = s->bt; cu[2] = s->br + 1; cv[2] = s->bb + 1; cu[3] = s->bl; cv[3] = s->bb + 1;
        for (k = 0; k < 4; k++) {
            int64_t dx = (int64_t)(cu[k] - s->ox) * xs, dy = (int64_t)(cv[k] - s->oy) * ys;
            int64_t X = (dx * f->ca + dy * f->sa) >> 24, Y = (dy * f->ca - dx * f->sa) >> 24;
            if (X < -(8000 << 16) || X > (8000 << 16) || Y < -(8000 << 16) || Y > (8000 << 16)) return NULL;
            if (X < mx0) mx0 = (int32_t)X;
            if (X > mx1) mx1 = (int32_t)X;
            if (Y < my0) my0 = (int32_t)Y;
            if (Y > my1) my1 = (int32_t)Y;
        }
        f->dl = (mx0 >> 16) - 1; f->dr = ((mx1 + 0xFFFF) >> 16) + 1;
        f->dt = (my0 >> 16) - 1; f->db = ((my1 + 0xFFFF) >> 16) + 1;
    }
    f->ok = 1;
    return f;
}
/* the reach of a sprite's box from its origin at scale 1 (both axes summed: any angle), whole pixels, per sprite */
static int32_t *fl_reach0;
static int32_t fl_reach_of(Sprite *s, int spr) {
    if (!fl_reach0) fl_reach0 = (int32_t *)xcalloc((size_t)G.nspr, sizeof(int32_t));
    if (!fl_reach0[spr]) {
        int a = abs(s->bl - s->ox), b2 = abs(s->br + 1 - s->ox), c = abs(s->bt - s->oy), d = abs(s->bb + 1 - s->oy);
        fl_reach0[spr] = (a > b2 ? a : b2) + (c > d ? c : d) + 2;
    }
    return fl_reach0[spr];
}
static inline int fl_bit(const uint8_t *m, int stride, int w, int h, int iu, int iv) {
    if ((unsigned)iu >= (unsigned)w || (unsigned)iv >= (unsigned)h) return 0;
    return (m[iv * stride + (iu >> 3)] >> (7 - (iu & 7))) & 1;
}
/* the heart as the tests see it, made again only when it moved, turned or changed its sprite or frame */
static struct {
    Instance *in;
    int id, ok, spb, hprec;
    uint64_t kx, ky, ki, ka, ksx, ksy;
    int32_t bx, by;
    int hl, hr, ht, hb, sw, sh, sox, soy;
    const uint32_t *hrows;
} fh;
static int fl_heart_now(Instance *b) {
    uint64_t kx = FLB(&b->x), ky = FLB(&b->y), ki = FLB(&b->image_index), ka = FLB(&b->image_angle);
    uint64_t ksx = FLB(&b->image_xscale), ksy = FLB(&b->image_yscale);
    int spb = inst_mask_sprite(b);
    Sprite *sb;
    if (fh.in == b && fh.id == b->id && fh.kx == kx && fh.ky == ky && fh.ki == ki && fh.ka == ka && fh.ksx == ksx &&
        fh.ksy == ksy && fh.spb == spb)
        return fh.ok;
    fh.in = b; fh.id = b->id; fh.kx = kx; fh.ky = ky; fh.ki = ki; fh.ka = ka; fh.ksx = ksx; fh.ksy = ksy; fh.spb = spb;
    fh.ok = 0;
    /* upright at scale 1 (bit patterns: no 387 compare) */
    if ((ka << 1) || ksx != 0x3FF0000000000000ull || ksy != 0x3FF0000000000000ull || spb < 0) return 0;
    sb = &G.spr[spb];
    if (!fl_fx16p(&b->x, &fh.bx) || !fl_fx16p(&b->y, &fh.by)) return 0;
    /* its box (as inst_bbox makes it for an upright one at scale 1: its mask box moved, whole pixels) */
    fh.hl = (fh.bx >> 16) - sb->ox + sb->bl; fh.hr = (fh.bx >> 16) - sb->ox + sb->br;
    fh.ht = (fh.by >> 16) - sb->oy + sb->bt; fh.hb = (fh.by >> 16) - sb->oy + sb->bb;
    if (fh.bx & 0xFFFF) fh.hr++;
    if (fh.by & 0xFFFF) fh.hb++;
    {
        Sprite *ps = NULL;
        int hfr = 0;
        fh.hprec = is_precise(b, &ps);
        if (sb->nmasks > 1) { hfr = (int)floor(b->image_index); hfr %= sb->nmasks; if (hfr < 0) hfr += sb->nmasks; }
        if (!(fh.hrows = fl_heart_rows(sb, spb, fh.hprec, hfr))) return 0;
    }
    fh.sw = sb->w; fh.sh = sb->h; fh.sox = sb->ox; fh.soy = sb->oy;
    fh.ok = 1;
    return 1;
}
int flite_hit(Instance *a, Instance *b) {
    Instance *t;
    Sprite *sa;
    FlShape *fa;
    int spa, l, r, tp, bt, y, fr = 0, stride = 0, nw, hl, hr, ht, hb;
    int32_t u0, v0, du, dv, bx, by;
    const uint8_t *m = NULL;
    if (fl_heart == -2) fl_heart = find_object("obj_vsflowey_heart");
    if (a->obj == fl_heart) { t = a; a = b; b = t; }
    if (b->obj != fl_heart || a->obj == fl_heart || fl_heart < 0) return -1;
    g_flite_calls++;
    if (!fl_heart_now(b)) return -1;
    if (!fl_sh && !(fl_sh = (FlShape *)calloc(FL_NS, sizeof(FlShape)))) return -1;   /* (no memory: the usual test) */
    hl = fh.hl; hr = fh.hr; ht = fh.ht; hb = fh.hb;
    spa = inst_mask_sprite(a);
    if (spa < 0) return 0;
    sa = &G.spr[spa];
    {
        /* (the slot by the instance's id: consecutive ids - a swarm of bullets - in different slots, and the same slots
         * whatever the heap's layout; 6.27 hashed the address, which the reduced picture's own allocations moved) */
        unsigned h = (unsigned)a->id & (FL_NS - 1);
        uint64_t ka = FLB(&a->image_angle), kx = FLB(&a->image_xscale), ky = FLB(&a->image_yscale);
        fa = &fl_sh[h];
        if (!(fa->in == a && fa->id == a->id && fa->spr == spa && fa->ka == ka && fa->kx == kx && fa->ky == ky)) {
            /* a new shape (a turning eye shot every step): first the cheap reject by the reach (no trig) */
            int32_t ax, ay, R;
            if (!fl_fx16p(&a->x, &ax) || !fl_fx16p(&a->y, &ay)) return -1;
            /* The angle changes even for a distant glove. Its conservative reach depends only on the sprite and scale. */
            if (!fa->reach || fa->reach_spr != spa || fa->reach_kx != kx || fa->reach_ky != ky) {
                int32_t xs, ys;
                if (!fl_fx16p(&a->image_xscale, &xs) || !fl_fx16p(&a->image_yscale, &ys)) return -1;
                if (xs < 0) xs = -xs;
                if (ys < 0) ys = -ys;
                if (ys > xs) xs = ys;
                fa->reach = (int32_t)(((int64_t)fl_reach_of(sa, spa) * xs + 0xFFFF) >> 16) + 1;
                fa->reach_spr = spa;
                fa->reach_kx = kx;
                fa->reach_ky = ky;
            }
            R = fa->reach;
            if ((ax >> 16) + R < hl || (ax >> 16) - R > hr || (ay >> 16) + R < ht || (ay >> 16) - R > hb) return 0;
            if (!fl_shape(a, spa, fa)) return -1;
            /* Reuse the position already converted for the reach test. */
            fa->ax = ax;
            fa->ay = ay;
            fa->kpx = FLB(&a->x);
            fa->kpy = FLB(&a->y);
        } else {
            uint64_t px = FLB(&a->x), py = FLB(&a->y);
            if (!fa->ok) return -1;
            if (fa->kpx != px || fa->kpy != py) {
                int32_t ax, ay;
                if (!fl_fx16p(&a->x, &ax) || !fl_fx16p(&a->y, &ay)) return -1;
                fa->ax = ax;
                fa->ay = ay;
                fa->kpx = px;
                fa->kpy = py;
            }
        }
    }
    /* the bullet's box against the heart's */
    l = (fa->ax >> 16) + fa->dl; r = (fa->ax >> 16) + fa->dr;
    tp = (fa->ay >> 16) + fa->dt; bt = (fa->ay >> 16) + fa->db;
    if (l < hl) l = hl;
    if (r > hr) r = hr;
    if (tp < ht) tp = ht;
    if (bt > hb) bt = hb;
    if (l > r || tp > bt) return 0;
    if (!fa->prec) return -1;   /* (an upright box: the usual test, its box exact) */
    nw = r - l + 1;
    if (nw > 31) return -1;
    if (!fa->rect) {
        if (!sa->nmasks || !sprite_masks(sa)) return -1;
        if (sa->nmasks > 1) { fr = (int)floor(a->image_index); fr %= sa->nmasks; if (fr < 0) fr += sa->nmasks; }
        stride = (sa->w + 7) / 8;
        m = sa->masks + (size_t)fr * stride * sa->h;
    }
    bx = fh.bx; by = fh.by;
    /* u, v of the first pixel centre (l + 1/2, tp + 1/2), in 16.16, and their steps per column (row steps by B, D) */
    {
        int64_t dX = ((int64_t)l << 16) + 0x8000 - fa->ax, dY = ((int64_t)tp << 16) + 0x8000 - fa->ay;
        u0 = (int32_t)((dX * fa->A + dY * fa->B) >> 24) + (sa->ox << 16);
        v0 = (int32_t)((dX * fa->C + dY * fa->D) >> 24) + (sa->oy << 16);
        du = (fa->A + 128) >> 8;
        dv = (fa->C + 128) >> 8;
    }
    {
        int32_t bu = (fa->B + 128) >> 8, bvv = (fa->D + 128) >> 8, nh = bt - tp + 1;
        int32_t cu[4], cv[4], lo = fa->bl << 16, hi = (fa->br + 1) << 16, vlo = fa->bt << 16, vhi = (fa->bb + 1) << 16;
        uint32_t su = (uint32_t)(hi - lo), sv = (uint32_t)(vhi - vlo), wmask = (1u << nw) - 1;
        int k, out, hu0, hv;
        /* a quick reject on the bullet's own axes: the overlap box's corners in (u, v) all on one side of the mask box */
        cu[0] = u0; cv[0] = v0;
        cu[1] = u0 + du * nw; cv[1] = v0 + dv * nw;
        cu[2] = u0 + bu * nh; cv[2] = v0 + bvv * nh;
        cu[3] = cu[1] + bu * nh; cv[3] = cv[1] + bvv * nh;
        for (out = 1, k = 0; k < 4; k++) if (cu[k] >= lo - 0x10000) out = 0;
        if (out) return 0;
        for (out = 1, k = 0; k < 4; k++) if (cu[k] < hi + 0x10000) out = 0;
        if (out) return 0;
        for (out = 1, k = 0; k < 4; k++) if (cv[k] >= vlo - 0x10000) out = 0;
        if (out) return 0;
        for (out = 1, k = 0; k < 4; k++) if (cv[k] < vhi + 0x10000) out = 0;
        if (out) return 0;
        g_flite_loops++;
        /* the heart's column of the overlap's first pixel, and its first row: floor(l + 1/2 - hx) + origin */
        hu0 = (int)((((int64_t)l << 16) + 0x8000 - bx) >> 16) + fh.sox;
        hv = (int)((((int64_t)tp << 16) + 0x8000 - by) >> 16) + fh.soy;
        for (y = tp; y <= bt; y++, hv++, u0 += bu, v0 += bvv) {
            /* this row of the heart, as bits from the overlap's first column */
            uint32_t hb_, bit;
            int32_t u = u0, v = v0;
            int i;
            if ((unsigned)hv >= (unsigned)fh.sh) continue;
            hb_ = fh.hrows[hv];
            if (hu0 >= 0) hb_ = hu0 < 32 ? hb_ >> hu0 : 0;
            else hb_ = -hu0 < 32 ? hb_ << -hu0 : 0;
            hb_ &= wmask;
            if (!hb_) continue;
            g_flite_px += nw;
            if (m) {
                for (i = 0, bit = 1; i < nw; i++, bit <<= 1, u += du, v += dv)
                    if ((hb_ & bit) && fl_bit(m, stride, sa->w, sa->h, u >> 16, v >> 16)) return 1;
            } else {
                /* a rectangle mask: inside its box, (u, v) in [bl, br + 1) x [bt, bb + 1) */
                for (i = 0, bit = 1; i < nw; i++, bit <<= 1, u += du, v += dv)
                    if ((hb_ & bit) && (uint32_t)(u - lo) < su && (uint32_t)(v - vlo) < sv) return 1;
            }
        }
    }
    return 0;
}

/* -litecmp (test): each Lite heart test against the exact one; the game takes the exact answer (so the run is the
 * exact game's) and the disagreements are counted and printed at the end */
int g_flite_cmp;
unsigned long g_flite_n, g_flite_fp, g_flite_fn, g_flite_hits;
int flite_cmp(Instance *a, Instance *b, int fh) {
    int ex;
    g_flite_col = 0;
    ex = collide_inst_inst(a, b);
    g_flite_col = 1;
    g_flite_n++;
    if (ex) g_flite_hits++;
    if (fh && !ex) { g_flite_fp++; if (g_flite_fp <= 10) printf("litecmp: extra hit %s at (%.2f,%.2f) ang %.1f xs %.3f, heart (%.2f,%.2f)\n", G.obj[a->obj == fl_heart ? b->obj : a->obj].name->s, a->x, a->y, a->image_angle, a->image_xscale, b->x, b->y); }
    if (!fh && ex) { g_flite_fn++; if (g_flite_fn <= 10) printf("litecmp: missed hit %s at (%.2f,%.2f) ang %.1f xs %.3f, heart (%.2f,%.2f)\n", G.obj[a->obj == fl_heart ? b->obj : a->obj].name->s, a->x, a->y, a->image_angle, a->image_xscale, b->x, b->y); }
    return ex;
}
