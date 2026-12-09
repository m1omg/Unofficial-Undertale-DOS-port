/* Frame drawing: views, backgrounds, tiles and instances in depth order */
#include <stddef.h>
#include "copyrun.h"
#include "fixed.h"
#include "gm.h"
#include "gfx.h"
#include "prof.h"
#include "dr.h"

unsigned long g_st_tiles, g_st_bgs, g_st_tcache;
uint32_t g_tile_epoch;
unsigned long g_st_tcbuilds;      /* bumped whenever tiles/backgrounds change */
int g_tile_cache = 1;
static Instance **dl;
static int dlcap, dln;
static double fbscale;
static double view_l, view_t, view_r, view_b;

/* x sorts before y: exactly depth_cmp(x, y) < 0 (higher depth first, then creation order) */
static inline int dl_before(const Instance *x, const Instance *y) {
    return x->depth > y->depth || (!(x->depth < y->depth) && x->serial < y->serial);
}
/* the comparison is a total order, so this gives qsort's order - without a call per comparison:
 * insertion sort in runs of 16, then bottom-up merges */
static Instance **dltmp;
static int dltmpcap;
/* depth-sorted draw list on integer keys (dkey orders exactly like the double depth): the same
 * total order as dl_before, without a double comparison per step (a library call on 386s
 * without a co-processor).  Falls back to the double comparison if a depth is NaN. */
typedef struct { uint64_t key; uint32_t serial; Instance *in; } DlKey;
static DlKey *dlk, *dlk2;
static int dlkcap;
static inline int dk_before(const DlKey *x, const DlKey *y) {
    return x->key > y->key || (x->key == y->key && x->serial < y->serial);
}
static int sort_dl_keys(void) {
    int n = dln, i, j, w;
    DlKey *src, *dst;
    if (dlkcap < n) {
        dlkcap = n * 2;
        dlk = (DlKey *)xrealloc(dlk, sizeof(DlKey) * dlkcap);
        dlk2 = (DlKey *)xrealloc(dlk2, sizeof(DlKey) * dlkcap);
    }
    for (i = 0; i < n; i++) {
        if (dnan(dl[i]->depth)) return 0;
        dlk[i].key = dkey(dl[i]->depth);
        dlk[i].serial = dl[i]->serial;
        dlk[i].in = dl[i];
    }
    for (i = 0; i < n; i += 16) {
        int e = i + 16 < n ? i + 16 : n;
        for (j = i + 1; j < e; j++) {
            DlKey v = dlk[j];
            int k = j - 1;
            while (k >= i && dk_before(&v, &dlk[k])) { dlk[k + 1] = dlk[k]; k--; }
            dlk[k + 1] = v;
        }
    }
    src = dlk;
    dst = dlk2;
    for (w = 16; w < n; w *= 2) {
        for (i = 0; i < n; i += 2 * w) {
            int a = i, am = i + w < n ? i + w : n, b = am, bm = i + 2 * w < n ? i + 2 * w : n, o = i;
            while (a < am && b < bm) dst[o++] = dk_before(&src[b], &src[a]) ? src[b++] : src[a++];
            while (a < am) dst[o++] = src[a++];
            while (b < bm) dst[o++] = src[b++];
        }
        { DlKey *t = src; src = dst; dst = t; }
    }
    for (i = 0; i < n; i++) dl[i] = src[i].in;
    return 1;
}
/* build_list: the order of last frame's sorted list seed[0..dln) brought up to date by an insertion sort on the
 * integer keys (the instances whose depth changed move; the rest are passed in one comparison each).  0 (dl not
 * touched) for a NaN depth or when the moves pass 8 per instance (sort_dl then) */
static __attribute__((noinline)) int sort_dl_seeded(Instance *const *seed) {
    int n = dln, i, k, moves = 0;
    if (dlkcap < n) {
        dlkcap = n * 2;
        dlk = (DlKey *)xrealloc(dlk, sizeof(DlKey) * dlkcap);
        dlk2 = (DlKey *)xrealloc(dlk2, sizeof(DlKey) * dlkcap);
    }
    for (i = 0; i < n; i++) {
        Instance *in = seed[i];
        if (dnan(in->depth)) return 0;
        dlk[i].key = dkey(in->depth);
        dlk[i].serial = in->serial;
        dlk[i].in = in;
    }
    for (i = 1; i < n; i++) {
        DlKey v;
        if (!dk_before(&dlk[i], &dlk[i - 1])) continue;
        v = dlk[i];
        k = i - 1;
        do { dlk[k + 1] = dlk[k]; k--; moves++; } while (k >= 0 && dk_before(&v, &dlk[k]));
        dlk[k + 1] = v;
        if (moves > 8 * n) return 0;
    }
    for (i = 0; i < n; i++) dl[i] = dlk[i].in;
    return 1;
}
extern int g_geo_int;     /* gfx.c: the 387 is slow next to the CPU (a 386 / 486) */
static void sort_dl(void) {
    int n = dln, i, j, w;
    Instance **src = dl, **dst;
    /* (the 387 program where its 387 is slow, too: a double comparison a step cost the dust's ~960 particles ~9 ms a
     * frame on a 386DX-40) */
    if ((UT_FIXED_PATHS || g_geo_int) && sort_dl_keys()) return;
    for (i = 0; i < n; i += 16) {
        int e = i + 16 < n ? i + 16 : n;
        for (j = i + 1; j < e; j++) {
            Instance *v = dl[j];
            int k = j - 1;
            while (k >= i && dl_before(v, dl[k])) { dl[k + 1] = dl[k]; k--; }
            dl[k + 1] = v;
        }
    }
    if (n <= 16) return;
    if (dltmpcap < n) {
        dltmpcap = n * 2;
        dltmp = (Instance **)xrealloc(dltmp, sizeof(Instance *) * dltmpcap);
    }
    dst = dltmp;
    for (w = 16; w < n; w *= 2) {
        for (i = 0; i < n; i += 2 * w) {
            int a = i, am = i + w < n ? i + w : n, b = am, bm = i + 2 * w < n ? i + 2 * w : n, o = i;
            while (a < am && b < bm) dst[o++] = dl_before(src[b], src[a]) ? src[b++] : src[a++];
            while (a < am) dst[o++] = src[a++];
            while (b < bm) dst[o++] = src[b++];
        }
        { Instance **t = src; src = dst; dst = t; }
    }
    if (src != dl) memcpy(dl, src, sizeof(Instance *) * n);
}
static int depth_cmp(const void *a, const void *b) {
    const Instance *x = *(const Instance *const *)a, *y = *(const Instance *const *)b;
    if (x->depth > y->depth) return -1;
    if (x->depth < y->depth) return 1;
    return x->serial < y->serial ? -1 : (x->serial > y->serial);
}

/* The last Flowey fight (g_ffast_on, ffast.c) sorts its ~100 instances by bucket: a dozen depths
 * there, the instances of each in list order (creation order but for the persistent ones, which
 * come back at the end: a bucket out of creation order is sorted by insertion).  The same order as
 * sort_dl, for a third of the work.  0: more than 32 depths, or a NaN depth (sort_dl does it). */
extern int g_ffast_on;
static uint8_t *dlb;
static Instance **dlb_tmp;
static int dlb_cap;
static int sort_dl_buckets(void) {
    uint64_t key[32];
    int cnt[32], ord[32], start[32], nk = 0, last = -1, i, j, b;
    if (dlb_cap < dln) {
        dlb_cap = dlcap;
        dlb = (uint8_t *)xrealloc(dlb, (size_t)dlb_cap);
        dlb_tmp = (Instance **)xrealloc(dlb_tmp, sizeof(Instance *) * dlb_cap);
    }
    {
        /* the depth's bits -> its bucket, by a small table on the bits (the key is made once per depth) */
        uint64_t tb[64];
        int8_t tk[64];
        uint64_t lastb = 0;
        memset(tk, -1, sizeof tk);
        for (i = 0; i < dln; i++) {
            uint64_t b = dbits(dl[i]->depth);
            if (last < 0 || b != lastb) {
                unsigned h = ((unsigned)(b >> 32) ^ (unsigned)(b >> 45) ^ (unsigned)b) & 63;
                if (tk[h] >= 0 && tb[h] == b) last = tk[h];
                else {
                    double d = dl[i]->depth;
                    uint64_t k;
                    if (dnan(d)) return 0;
                    k = dkey(d);
                    for (j = 0; j < nk && key[j] != k; j++) ;
                    if (j == nk) {
                        if (nk == 32) return 0;
                        key[nk] = k;
                        cnt[nk++] = 0;
                    }
                    last = j;
                    tb[h] = b;
                    tk[h] = (int8_t)j;
                }
                lastb = b;
            }
            cnt[last]++;
            dlb[i] = (uint8_t)last;
        }
    }
    /* the buckets by depth, highest first */
    for (i = 0; i < nk; i++) {
        int v = i;
        for (j = i; j > 0 && key[ord[j - 1]] < key[v]; j--) ord[j] = ord[j - 1];
        ord[j] = v;
    }
    for (i = 0, j = 0; i < nk; i++) { start[ord[i]] = j; j += cnt[ord[i]]; }
    for (i = 0; i < dln; i++) dlb_tmp[start[dlb[i]]++] = dl[i];
    /* within a bucket: creation order (serial) */
    for (b = 0, j = 0; b < nk; b++) {
        int e = j + cnt[ord[b]];
        for (i = j + 1; i < e; i++) {
            Instance *v = dlb_tmp[i];
            int k = i - 1;
            if (dlb_tmp[k]->serial < v->serial) continue;
            while (k >= j && dlb_tmp[k]->serial > v->serial) { dlb_tmp[k + 1] = dlb_tmp[k]; k--; }
            dlb_tmp[k + 1] = v;
        }
        j = e;
    }
    memcpy(dl, dlb_tmp, sizeof(Instance *) * dln);
    return 1;
}
/* the fight (g_ffast_on): per event slot run by run_draw_event, the listed instances whose object
 * has that event (in list order), and the count of instance changes when they were gathered
 * (inst.c: a change can bring an object with other events: then the whole list is gone through) */
#define DL_NSLOT 5
static Instance **dl_sub[DL_NSLOT];
static int dl_subn[DL_NSLOT], dl_subcap;
static unsigned long dl_slots_chg;
static int dl_slot_index(int slot) {
    switch (slot) {
    case EV_PRE_DRAW: return 0;
    case EV_POST_DRAW: return 1;
    case EV_DRAW_GUI_BEGIN: return 2;
    case EV_DRAW_GUI: return 3;
    case EV_DRAW_GUI_END: return 4;
    }
    return -1;
}
extern int g_null_render;
extern uint8_t *g_flite_vis;
extern uint8_t *g_lite_plain;               /* (below: -lite's per-object rules) */
extern const uint32_t g_lite_ember_mask;
extern int g_lite_dust;
static void build_list(void) {
    Instance *in;
    dln = 0;
    if (dlcap < g_inst_count + 1) {
        dlcap = (g_inst_count + 1) * 2;
        dl = (Instance **)xrealloc(dl, sizeof(Instance *) * dlcap);
    }
    if (g_ffast_on) {
        static const int slots[DL_NSLOT] = {EV_PRE_DRAW, EV_POST_DRAW, EV_DRAW_GUI_BEGIN, EV_DRAW_GUI, EV_DRAW_GUI_END};
        if (__builtin_expect(g_flite_vis != NULL, 0) && g_null_render) {
            /* Lite's Flowey fight, a frame that is not drawn: only the instances with a draw event of some kind are
             * listed and sorted (the others draw nothing then: their default draw is left out on such frames) - the
             * ~70 eye shots or gloves no longer go through the sort every step.  The same order among those listed
             * (depth, then creation), kept while they are the same */
            static Instance **fl, **fs;
            static uint64_t *fd;
            static uint32_t *fr;
            static int fn = -1, fcap;
            const uint32_t dm = 1u << EV_DRAW | 1u << EV_PRE_DRAW | 1u << EV_POST_DRAW | 1u << EV_DRAW_GUI_BEGIN |
                                1u << EV_DRAW_GUI | 1u << EV_DRAW_GUI_END;
            int k, i, same = 1;
            for (in = g_inst_first; in; in = in->next)
                if (!in->marked && in->active && dln < dlcap && (unsigned)in->obj < (unsigned)G.nobj && (G.obj[in->obj].evmask[0] & dm)) {
                    if (same && (dln >= fn || fl[dln] != in || fr[dln] != in->serial || fd[dln] != dbits(in->depth))) same = 0;
                    dl[dln++] = in;
                }
            if (same && dln == fn) memcpy(dl, fs, sizeof(Instance *) * dln);
            else {
                if (fcap < dln + 1) {
                    fcap = dlcap;
                    fl = (Instance **)xrealloc(fl, sizeof(Instance *) * fcap);
                    fs = (Instance **)xrealloc(fs, sizeof(Instance *) * fcap);
                    fd = (uint64_t *)xrealloc(fd, sizeof(uint64_t) * fcap);
                    fr = (uint32_t *)xrealloc(fr, sizeof(uint32_t) * fcap);
                }
                for (i = 0; i < dln; i++) { fl[i] = dl[i]; fr[i] = dl[i]->serial; fd[i] = dbits(dl[i]->depth); }
                if (!sort_dl_buckets()) sort_dl();
                memcpy(fs, dl, sizeof(Instance *) * dln);
                fn = dln;
            }
            if (dl_subcap < dln) {
                dl_subcap = dlcap;
                for (k = 0; k < DL_NSLOT; k++) dl_sub[k] = (Instance **)xrealloc(dl_sub[k], sizeof(Instance *) * dl_subcap);
            }
            for (k = 0; k < DL_NSLOT; k++) dl_subn[k] = 0;
            for (i = 0; i < dln; i++) {
                uint32_t m = G.obj[dl[i]->obj].evmask[0];
                for (k = 0; k < DL_NSLOT; k++) if ((m >> slots[k]) & 1) dl_sub[k][dl_subn[k]++] = dl[i];
            }
            dl_slots_chg = g_st_inst_changes;
            return;
        }
        /* the same instances in the same order with the same depths as last frame: the same order
         * and the same per-slot lists as then (most frames between bursts of shots) */
        static Instance **pl, **ps;
        static uint64_t *pd;
        static uint32_t *pr;
        static int pn = -1, pcap;
        int k, i, same = 1;
        for (in = g_inst_first; in; in = in->next)
            if (!in->marked && in->active && dln < dlcap) {
                if (same && (dln >= pn || pl[dln] != in || pr[dln] != in->serial || pd[dln] != dbits(in->depth))) same = 0;
                dl[dln++] = in;
            }
        if (same && dln == pn && dl_slots_chg == g_st_inst_changes) {
            memcpy(dl, ps, sizeof(Instance *) * dln);
            return;
        }
        {
            if (same && dln == pn) memcpy(dl, ps, sizeof(Instance *) * dln);
            else {
                if (pcap < dln) {
                    pcap = dlcap;
                    pl = (Instance **)xrealloc(pl, sizeof(Instance *) * pcap);
                    ps = (Instance **)xrealloc(ps, sizeof(Instance *) * pcap);
                    pd = (uint64_t *)xrealloc(pd, sizeof(uint64_t) * pcap);
                    pr = (uint32_t *)xrealloc(pr, sizeof(uint32_t) * pcap);
                }
                for (i = 0; i < dln; i++) { pl[i] = dl[i]; pr[i] = dl[i]->serial; pd[i] = dbits(dl[i]->depth); }
                if (!sort_dl_buckets()) sort_dl();
                memcpy(ps, dl, sizeof(Instance *) * dln);
                pn = dln;
            }
        }
        if (dl_subcap < dln) {
            dl_subcap = dlcap;
            for (k = 0; k < DL_NSLOT; k++) dl_sub[k] = (Instance **)xrealloc(dl_sub[k], sizeof(Instance *) * dl_subcap);
        }
        for (k = 0; k < DL_NSLOT; k++) dl_subn[k] = 0;
        for (i = 0; i < dln; i++) {
            uint32_t m;
            in = dl[i];
            if ((unsigned)in->obj >= (unsigned)G.nobj) continue;
            m = G.obj[in->obj].evmask[0];
            if (!(m & (1u << EV_PRE_DRAW | 1u << EV_POST_DRAW | 1u << EV_DRAW_GUI_BEGIN | 1u << EV_DRAW_GUI | 1u << EV_DRAW_GUI_END))) continue;
            for (k = 0; k < DL_NSLOT; k++) if ((m >> slots[k]) & 1) dl_sub[k][dl_subn[k]++] = in;
        }
        dl_slots_chg = g_st_inst_changes;
        return;
    } else {
        /* The other rooms: mostly the same instances in the same (creation) order as last frame, and mostly with
         * the same depths.  Same depths too: last frame's order as it is.  Some depths changed (a walking
         * character): last frame's order, and an insertion sort on integer keys moves the ones that changed.
         * Without a NaN depth (depth, then creation order) is a total order, so any sort gives the one order
         * sort_dl gives; otherwise (or another set of instances, or too many moves) sort_dl itself.  The x87
         * program compared two doubles a step (Waterfall: 2.8 ms a frame on a 386DX-40 with 387). */
        static Instance **ql, **qs;
        static uint32_t *qr;
        static uint64_t *qd;
        static int qn = -1, qcap;
        int same = 1, sdep = 1, i;
        /* (-lite: the dust's particles left out but one in 2^g_lite_dust, Asgore's embers but one in eight - lite_plain_tab's
         * bits 16 and 32: no Draw event, so the game is the same; never sorted nor dispatched) */
        const uint32_t dmask = g_lite_plain ? (1u << g_lite_dust) - 1 : 0;
        for (in = g_inst_first; in; in = in->next)
            if (!in->marked && in->active && dln < dlcap) {
                if (g_lite_plain && (unsigned)in->obj < (unsigned)G.nobj && (g_lite_plain[in->obj] & 48) &&
                    ((uint32_t)in->id & (g_lite_plain[in->obj] & 16 ? dmask : g_lite_ember_mask)))
                    continue;
                if (same) {
                    if (dln >= qn || ql[dln] != in || qr[dln] != in->serial) same = 0;
                    else if (qd[dln] != dbits(in->depth)) sdep = 0;
                }
                dl[dln++] = in;
            }
        if (same && dln == qn) {
            if (sdep) memcpy(dl, qs, sizeof(Instance *) * dln);
            else {
                for (i = 0; i < dln; i++) qd[i] = dbits(dl[i]->depth);
                if (!sort_dl_seeded(qs)) goto full;
                memcpy(qs, dl, sizeof(Instance *) * dln);
            }
#ifdef UT_SELFCHECK
            {
                /* the order is the one sort_dl makes from this frame's list */
                Instance **t = (Instance **)xmalloc(sizeof(Instance *) * (dln + 1));
                int ok = 1;
                memcpy(t, dl, sizeof(Instance *) * dln);
                memcpy(dl, ql, sizeof(Instance *) * dln);
                sort_dl();
                for (i = 0; i < dln; i++) if (t[i] != dl[i]) ok = 0;
                SELFCHECK(ok, "draw order");
                free(t);
            }
#endif
            return;
        } else {
            if (qcap < dlcap) {
                qcap = dlcap;
                ql = (Instance **)xrealloc(ql, sizeof(Instance *) * qcap);
                qs = (Instance **)xrealloc(qs, sizeof(Instance *) * qcap);
                qr = (uint32_t *)xrealloc(qr, sizeof(uint32_t) * qcap);
                qd = (uint64_t *)xrealloc(qd, sizeof(uint64_t) * qcap);
            }
            for (i = 0; i < dln; i++) { ql[i] = dl[i]; qr[i] = dl[i]->serial; qd[i] = dbits(dl[i]->depth); }
            qn = dln;
        }
    full:
        {
            /* a list with new or gone instances: by depth buckets when there are at most 32 depths (a battle's
             * dust: ~960 particles of one depth; the same order, in one pass), else sort_dl; after a room's list
             * had more, buckets are tried again only 32 frames later */
            static int bk_room = -1;
            static uint32_t bk_fail;
#ifdef UT_SELFCHECK
            Instance **t0 = (Instance **)xmalloc(sizeof(Instance *) * (dln + 1));
            memcpy(t0, dl, sizeof(Instance *) * dln);
#endif
            if ((bk_room == R.index && g_frame - bk_fail <= 32) || !sort_dl_buckets()) {
                if (bk_room != R.index || g_frame - bk_fail > 32) { bk_room = R.index; bk_fail = g_frame; }
                sort_dl();
            }
#ifdef UT_SELFCHECK
            {
                /* the order is the one sort_dl makes from this frame's list */
                Instance **t1 = (Instance **)xmalloc(sizeof(Instance *) * (dln + 1));
                int ok = 1;
                memcpy(t1, dl, sizeof(Instance *) * dln);
                memcpy(dl, t0, sizeof(Instance *) * dln);
                sort_dl();
                for (i = 0; i < dln; i++) if (t1[i] != dl[i]) ok = 0;
                SELFCHECK(ok, "draw order (buckets)");
                free(t1);
            }
            free(t0);
#endif
        }
        memcpy(qs, dl, sizeof(Instance *) * dln);
    }
}

extern int g_null_render;
extern uint8_t *g_flite_vis;       /* ffast.c: Lite's Flowey fight, per object: a body layer that only decorates */
static void run_draw_event_body(int slot);
static void run_draw_event(int slot) {
    PROF_PUSH(P_DRAWEV);
    run_draw_event_body(slot);
    PROF_POP();
}
/* the events (bits of evmask[0]) any object of the draw list has, worked out once a frame or after a change: a Draw
 * GUI, Pre / Post Draw slot that none has is not walked (Snowdin: 5 walks of ~150 instances a frame, ~1.8 ms on the
 * 386DX-40, for an event a few objects or none have) */
static uint32_t dl_evm;
static unsigned long dl_evm_chg = ~0ul;
static uint32_t dl_evm_frame = ~0u;
static int dl_evm_n = -1;
/* per rare draw slot (dl_slot_index: pre / post draw, the GUI ones) the instances of dl, in its order, whose object
 * has that event (made with dl_events' mask: one pass over dl instead of one a slot; an object changed in the frame
 * makes them again) */
static Instance **de_sub[DL_NSLOT];
static int de_subn[DL_NSLOT], de_cap;
static uint32_t dl_events(void) {
    if (dl_evm_frame != g_frame || dl_evm_chg != g_st_inst_changes || dl_evm_n != dln) {
        uint32_t m = 0, rare = (1u << EV_PRE_DRAW) | (1u << EV_POST_DRAW) | (1u << EV_DRAW_GUI_BEGIN) | (1u << EV_DRAW_GUI) |
                              (1u << EV_DRAW_GUI_END);
        int i, k;
        if (de_cap < dln) {
            de_cap = dlcap > dln ? dlcap : dln;
            for (k = 0; k < DL_NSLOT; k++) de_sub[k] = (Instance **)xrealloc(de_sub[k], sizeof(Instance *) * de_cap);
        }
        for (k = 0; k < DL_NSLOT; k++) de_subn[k] = 0;
        for (i = 0; i < dln; i++) {
            Instance *in = dl[i];
            uint32_t e;
            if ((unsigned)in->obj >= (unsigned)G.nobj) continue;
            e = G.obj[in->obj].evmask[0];
            m |= e;
            if (e & rare) {
                if ((e >> EV_PRE_DRAW) & 1) de_sub[0][de_subn[0]++] = in;
                if ((e >> EV_POST_DRAW) & 1) de_sub[1][de_subn[1]++] = in;
                if ((e >> EV_DRAW_GUI_BEGIN) & 1) de_sub[2][de_subn[2]++] = in;
                if ((e >> EV_DRAW_GUI) & 1) de_sub[3][de_subn[3]++] = in;
                if ((e >> EV_DRAW_GUI_END) & 1) de_sub[4][de_subn[4]++] = in;
            }
        }
        dl_evm = m;
        dl_evm_frame = g_frame;
        dl_evm_chg = g_st_inst_changes;
        dl_evm_n = dln;
    }
    return dl_evm;
}
static void run_draw_event_body(int slot) {
    int i, n = dln, k = g_ffast_on && dl_slots_chg == g_st_inst_changes ? dl_slot_index(slot) : -1;
    Instance **l = dl;
    /* the fight: only the listed instances that have this event */
    if (k >= 0) { l = dl_sub[k]; n = dl_subn[k]; }
    else if (slot < 32) {
        int j;
        if (!((dl_events() >> slot) & 1)) return;
        if ((j = dl_slot_index(slot)) >= 0) { l = de_sub[j]; n = de_subn[j]; }
    }
    for (i = 0; i < n; i++) {
        Instance *in = l[i];
        Handler *h;
        if (in->marked || !in->active || !in->visible) continue;
        /* Lite's Flowey fight: the body layers that only decorate do not run while they are not drawn (ffast.c) */
        if (g_flite_vis && g_null_render && g_flite_vis[in->obj]) continue;
        h = obj_handler(in->obj, slot);
        if (h) event_perform_handler(in, in, h);
    }
}

static void draw_instance_body(Instance *in);
Instance *g_draw_inst;      /* the instance whose Draw event runs (ffast.c: what a full-screen cover hides) */
/* ---- -lite (reduced scenery effects): the scenery's own motion, a few pictures a second.  The objects below only
 * decorate a room (glows, cogs, light strips, conveyor belts' moving stripes, drifting sparks, the fake water): each
 * instance's picture is made again only every `frames` game frames (255: once, while the view stands), and in between
 * its last one is kept (dr.c dr_reissue).  Their Draw events run every frame all the same, without drawing: the game's
 * state is identical to without -lite.  `alpha`: its sprites are drawn at that steady alpha (of 255).
 * `frames` 254: never drawn (its Draw event runs without drawing); 253: one instance in two drawn, those of even
 * instance id - the others' Draw events run without drawing.  (Round 8: Asriel's afterimages, obj_afterimage_asriel -
 * one made a frame, each a copy of his body fading over 23 frames, translucent: ~1.3 ms each on a 386 with a 387,
 * 30 ms a frame of asr255's 117; one in two: the trail as long, its copies two frames apart) */
uint8_t *g_lite_hold, *g_lite_alpha;        /* by object; NULL without -lite */
uint8_t *g_lite_plain;                      /* by object: its own sprite drawn upright and solid or not at all (below) */
int g_lite_dust = 2;                        /* -litedust N: with -lite, one dust particle in 2^N drawn (build_list); 0 all */
static uint8_t *s_lite_hold, *s_lite_alpha, *s_lite_plain;
/* of those, the ones drawn where they are in the room (draw_self, no view-relative position): their hold goes on while
 * the view scrolls (dr.c dr_hold_epoch, dr_reissue rehead).  Waterfall's river ripples: the fog room before Papyrus's
 * fight has 14 in view, redrawn with the fog over them every frame of its scrolling walk */
static const char *const lite_room_tab[] = {"obj_waterdivot_test"};
static uint8_t *s_lite_room;
static const struct { const char *name; uint8_t frames, alpha; } lite_hold_tab[] = {
    {"obj_core_glowbg", 255, 255}, {"obj_hotland_rededge", 255, 255}, {"obj_hotland_rededge_x", 255, 255},
    {"obj_bottomglower", 20, 0}, {"obj_cogsmall", 15, 0}, {"obj_backgrounder_core", 10, 0},
    {"obj_core_lightstrip", 30, 0}, {"obj_core_lightstrip_m", 30, 0}, {"obj_core_lightline_l", 30, 0},
    {"obj_core_lightline_m", 30, 0}, {"obj_core_lightline_r", 30, 0}, {"obj_core_glowtotem", 30, 0},
    {"obj_conveyorl", 10, 0}, {"obj_conveyorr", 10, 0}, {"obj_conveyoru", 10, 0}, {"obj_conveyord", 10, 0},
    {"obj_sideconveyorl", 10, 0}, {"obj_alphysconveyor", 10, 0}, {"obj_insidiousconveyor", 10, 0},
    {"obj_iceconveyorbelt", 10, 0},
    {"obj_waterdivot_test", 6, 0}, {"obj_bouncersteam", 6, 0}, {"obj_glowparticle_1", 6, 0}, {"obj_glowfly1", 6, 0},
    {"obj_cosmetic_glowstar", 10, 0}, {"obj_waterstar_bg", 10, 0},
    {"obj_foreground_waterfall", 254, 0}, {"obj_brightwaterfall", 15, 0}, {"obj_fakefalls", 15, 0}, {"obj_fakefalls_bg", 15, 0}, {"obj_dockanim", 15, 0},
    {"obj_fakewater", 15, 0}, {"obj_fakewaterl", 15, 0}, {"obj_fakewaterm", 15, 0}, {"obj_fakewaterr", 15, 0},
    {"obj_fakewateropenl", 15, 0}, {"obj_fakewateropenm", 15, 0}, {"obj_fakewateropenr", 15, 0},
    {"obj_fakewatershadowl", 15, 0}, {"obj_fakewatershadowm", 15, 0}, {"obj_fakewatershadowr", 15, 0},
    {"obj_elevatorgem", 15, 0}, {"obj_darktotem_anim", 15, 0}, {"obj_hearthflame", 6, 0},
    {"obj_kitchenforcefield", 15, 0}, {"obj_mttfountain", 10, 0}, {"obj_icecavewall", 15, 0},
    {"obj_afterimage_asriel", 253, 0},
};
/* What -lite does with an object's own sprite (gfx.c draw_sprite_inst), g_lite_plain's bits:
 *   1 steam upright & solid when alpha >= 0.5, else dropped
 *   2 rain splashes not drawn
 *   4 one rain drop in three drawn (by instance id)
 *   8 talking face portraits kept on subimage 0 (image_index still animates in state)
 *  16 a monster's dust: one particle in 2^g_lite_dust drawn (6.32: 2, one in four; -litedust N, 0 all), by instance
 *     id - ~960 a frame where a monster turns to dust, each a fill; the others are left out of the draw list
 *     (build_list); the particles move and exist as before (natives.c, spec 078: those of a run are not even made)
 *  32 Asgore's embers: one in eight drawn (6.33: one in two, 6.34: one in four), by instance id (g_lite_ember_mask),
 *     the others left out of the draw list (as 16; ~90 a frame of scaled translucent sparks, ~170 us each to draw on a
 *     386 with a 387, ~460 without; natives.c, spec 080: the others are not even made - their steps were ~290 us each
 *     without a 387; one in eight: asg100 -2.4 ms with a 387, -8.7 ms without) */
const uint32_t g_lite_ember_mask = 7;
static const struct { const char *name; uint8_t bits; } lite_plain_tab[] = {
    {"obj_bouncersteam", 1}, {"obj_steamplume2", 1}, {"obj_normalplink", 2}, {"obj_normaldrop", 4},
    {"obj_face_torieltalk", 8}, {"obj_face_floweytalk", 8}, {"obj_face_sans", 8}, {"obj_face_papyrus", 8},
    {"obj_face_undyne", 8}, {"obj_face_alphys", 8}, {"obj_face_asgore", 8}, {"obj_face_mettaton", 8},
    {"obj_face_asriel", 8}, {"obj_face_torglasses", 8}, {"obj_face_torielblink", 8},
    {"obj_torface", 8}, {"obj_floface", 8}, {"obj_whtpxlgrav", 16}, {"obj_orangeparticle", 32},
};
#define HOLD_N 128
static struct HoldEnt { Instance *in; int32_t id; uint32_t gen, epoch, frame0; int16_t op0, nops; } ho[HOLD_N];
static void lite_hold_init(void) {
    int i, k;
    enum { NH = sizeof lite_hold_tab / sizeof lite_hold_tab[0], NP = sizeof lite_plain_tab / sizeof lite_plain_tab[0] };
    if (s_lite_hold) return;
    s_lite_hold = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
    s_lite_alpha = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
    s_lite_plain = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
    s_lite_room = (uint8_t *)xcalloc((size_t)G.nobj + 1, 1);
    for (i = 0; i < G.nobj; i++) {
        const char *nm;
        if (!G.obj[i].name) continue;
        nm = G.obj[i].name->s;
        for (k = 0; k < (int)NH; k++)
            if (!strcmp(nm, lite_hold_tab[k].name)) { s_lite_hold[i] = lite_hold_tab[k].frames; s_lite_alpha[i] = lite_hold_tab[k].alpha; break; }
        for (k = 0; k < (int)NP; k++)
            if (!strcmp(nm, lite_plain_tab[k].name)) { s_lite_plain[i] = lite_plain_tab[k].bits; break; }
        for (k = 0; k < (int)(sizeof lite_room_tab / sizeof lite_room_tab[0]); k++)
            if (!strcmp(nm, lite_room_tab[k])) s_lite_room[i] = 1;
    }
}
void lite_set(int on) {
    extern int g_lite;
    extern void gfx_pfade_reset(void);
    g_lite = on != 0;
    if (g_lite) {
        lite_hold_init();
        g_lite_hold = s_lite_hold;
        g_lite_alpha = s_lite_alpha;
        g_lite_plain = s_lite_plain;
    } else {
        g_lite_hold = NULL;
        g_lite_alpha = NULL;
        g_lite_plain = NULL;
        gfx_pfade_reset();
    }
    memset(ho, 0, sizeof ho);
    dr_invalidate();
}
static int lite_hold_draw(Instance *in) {
    extern uint32_t g_room_serial;
    extern uint32_t dr_gen(void), dr_hold_epoch(int room);
    extern int dr_mark(void), dr_reissue(uint32_t gen, int op0, int nops, int doit, int rehead);
    extern void dr_truncate(int n);
    extern unsigned long g_st_hold[2];
    extern int g_null_render;
    static uint32_t serial = ~(uint32_t)0;
    struct HoldEnt *e = NULL;
    uint32_t gen, ep;
    int n0, p = g_lite_hold[in->obj], k, room = s_lite_room[in->obj];
    unsigned h;
    if (dr_rec != 1 || T.pix != g_screen.pix || g_null_render || !(ep = dr_hold_epoch(room))) return 0;
    gen = dr_gen();
    if (serial != g_room_serial) { memset(ho, 0, sizeof ho); serial = g_room_serial; }
    h = (unsigned)((uint32_t)in->id * 40503u >> 4) & (HOLD_N - 1);
    for (k = 0; k < 8; k++, h = (h + 1) & (HOLD_N - 1)) {
        if (ho[h].in == in && ho[h].id == in->id) { e = &ho[h]; break; }
        if (!ho[h].in || ho[h].gen + 1 < gen) { e = &ho[h]; e->in = NULL; break; }      /* (free, or not drawn last frame) */
    }
    if (!e) return 0;
    n0 = dr_mark();
    if (e->in && e->gen + 1 == gen && e->epoch == ep && (p == 255 || g_frame - e->frame0 < (uint32_t)p) && !e->nops) {
        if ((G.obj[in->obj].evmask[0] >> EV_DRAW) & 1) {
            g_null_render = 1;
            draw_instance_body(in);
            g_null_render = 0;
            if (dr_rec != 1) { e->in = NULL; return 1; }
            dr_truncate(n0);
        }
        e->gen = gen; e->op0 = (int16_t)n0;
        g_st_hold[0]++;
        return 1;
    }
    if (e->in && e->gen + 1 == gen && e->epoch == ep && (p == 255 || g_frame - e->frame0 < (uint32_t)p) &&
        dr_reissue(e->gen, e->op0, e->nops, 0, room)) {
        g_null_render = 1;
        draw_instance_body(in);
        g_null_render = 0;
        if (dr_rec == 1) {
            dr_truncate(n0);              /* (anything recorded all the same) */
            if (dr_reissue(e->gen, e->op0, e->nops, 1, room)) { e->gen = gen; e->op0 = (int16_t)n0; g_st_hold[0]++; return 1; }
        }
        e->in = NULL;                     /* (the frame was drawn at once meanwhile: nothing to keep) */
        return 1;
    }
    draw_instance_body(in);
    if (dr_rec == 1 && dr_mark() >= n0) {
        e->in = in; e->id = in->id; e->gen = gen; e->epoch = ep; e->frame0 = g_frame;
        e->op0 = (int16_t)n0; e->nops = (int16_t)(dr_mark() - n0);
        g_st_hold[1]++;
    } else e->in = NULL;
    return 1;
}
static void __attribute__((noinline)) draw_instance_lite(Instance *in) {
    if ((unsigned)in->obj < (unsigned)G.nobj && g_lite_hold[in->obj]) {
        const int p = g_lite_hold[in->obj];
        if (p == 254 || (p == 253 && (in->id & 1))) {
            extern int g_null_render;
            int nr = g_null_render;
            g_null_render = 1;
            draw_instance_body(in);
            g_null_render = nr;
            return;
        }
        if (p != 253 && lite_hold_draw(in)) return;
    }
    draw_instance_body(in);
}
static void draw_instance(Instance *in) {
    extern int g_pump_countdown;
    extern void audio_pump_mid(void);
    if (__builtin_expect(g_flite_vis != NULL, 0) && g_null_render && g_flite_vis[in->obj]) return;   /* (Lite: see above) */
    if (--g_pump_countdown < 0) audio_pump_mid();   /* main.c: feed the sound card in a slow frame */
    PROF_PUSH(P_INST);
    g_draw_inst = in;
    if (__builtin_expect(g_lite_hold != NULL, 0)) {
        extern int gfx_walls_obj(void);
        extern void gfx_walls_done(void);
        draw_instance_lite(in);
        if (in->obj == gfx_walls_obj()) gfx_walls_done();          /* (gfx.c: Asriel's walls every other frame) */
    } else draw_instance_body(in);
    g_draw_inst = NULL;
    PROF_POP();
}
/* an instance without a Draw event whose sprite gfx.c draws at once (gfx_quick_inst: a battle's moving sprites at scale
 * 1, the dust) - what draw_instance does for it, in its order: the sound card fed, the instance marked as the one drawn */
int gfx_quick_inst(const Instance *in);
int gfx_quick_inst_asked(const Instance *in);        /* (the same without dr_rec and the scale, angle, alpha tests) */
static inline int quick_inst(Instance *in) {
    extern int g_pump_countdown;
    extern void audio_pump_mid(void);
    extern int dr_rec;
    /* (the frame drawn at once, scale exactly 1, unturned, alpha 1 first: most instances that are not drawn so - turned or
     * scaled bullets, or any in a frame dr.c records - stop there) */
    if (dr_rec || DBL_HI(&in->image_xscale) != 0x3FF00000u || DBL_LO(&in->image_xscale) ||
        DBL_HI(&in->image_yscale) != 0x3FF00000u || DBL_LO(&in->image_yscale) ||
        ((DBL_HI(&in->image_angle) << 1) | DBL_LO(&in->image_angle)) || DBL_HI(&in->image_alpha) != 0x3FF00000u ||
        DBL_LO(&in->image_alpha) || (unsigned)in->obj >= (unsigned)G.nobj || ((G.obj[in->obj].evmask[0] >> EV_DRAW) & 1) ||
        (g_lite_hold && g_lite_hold[in->obj]) || (g_lite_plain && (g_lite_plain[in->obj] & 15)))
        return 0;
    PROF_PUSH(P_INST);
    g_draw_inst = in;
    if (!gfx_quick_inst_asked(in)) {
        g_draw_inst = NULL;
        PROF_POP();
        return 0;
    }
    g_draw_inst = NULL;
    PROF_POP();
    if (--g_pump_countdown < 0) audio_pump_mid();     /* (the sound card's feed: no picture, no game state) */
    return 1;
}
static void draw_instance_body(Instance *in) {
    Handler *h = obj_handler(in->obj, EV_DRAW);
    extern int g_nskip_on, g_null_render;
    if (h && g_nskip_on && g_null_render) vm_nskip_prepare(h);     /* (vm.c: skipped frames of the Flowey fight) */
    if (h) event_perform_handler(in, in, h);
    else if (in->sprite_index >= 0) draw_sprite_inst(in);
}

static void draw_room_bg_body(int i);
static void draw_room_bg(int i) {
    PROF_PUSH(P_BG);
    draw_room_bg_body(i);
    PROF_POP();
}
static void draw_room_bg_body(int i) {
    int bi = R.bg[i].index;
    Background *b;
    double xs, ys, w, h, x0, y0, x, y;
    if (bi < 0 || bi >= G.nbg) return;
    b = &G.bg[bi];
    if (b->w <= 0 || b->h <= 0) return;
    xs = R.bg[i].xscale;
    ys = R.bg[i].yscale;
    if (R.bg[i].stretch) { xs = (double)R.w / b->w; ys = (double)R.h / b->h; }
    w = b->w * xs;
    h = b->h * ys;
    if (w <= 0 || h <= 0) return;
    x0 = R.bg[i].x;
    y0 = R.bg[i].y;
    {
        /* -lite: a background lies at a multiple of 16 pixels so parallax / scrolling skies move in steps */
        extern int g_lite;
        if (g_lite) {
            int qx, qy;
            if (dfloor_i(x0, &qx) && qx > -1000000 && qx < 1000000) x0 = (double)((qx >= 0 ? qx : qx - 15) / 16 * 16);
            if (dfloor_i(y0, &qy) && qy > -1000000 && qy < 1000000) y0 = (double)((qy >= 0 ? qy : qy - 15) / 16 * 16);
        }
    }
    if (R.bg[i].htiled) { x0 = fmod(x0, w); if (x0 > view_l) x0 -= w; while (x0 + w < view_l) x0 += w; }
    if (R.bg[i].vtiled) { y0 = fmod(y0, h); if (y0 > view_t) y0 -= h; while (y0 + h < view_t) y0 += h; }
    for (y = y0; y < view_b; y += h) {
        for (x = x0; x < view_r; x += w) {
            draw_background_general(bi, 0, 0, b->w, b->h, x, y, xs, ys, R.bg[i].blend, R.bg[i].alpha);
            g_st_bgs++;
            if (!R.bg[i].htiled) break;
        }
        if (!R.bg[i].vtiled) break;
    }
}

/* Per-tile integers: the depth key, and the tile's box when its position is whole and it is
 * unscaled (rebuilt whenever the tiles change).  With whole-number view bounds the culling test
 * below then needs no double comparisons; the answers are the same. */
typedef struct { uint64_t key; int box, x0, y0, x1, y1; } TileI;
static TileI *ti;
static int ti_n = -1, ti_cap, ti_room = -2, ti_nan;
static uint32_t ti_epoch;
static const RTile *ti_ptr;
static void tiles_int(void) {
    int i;
    if (ti_ptr == R.tiles && ti_n == R.ntiles && ti_epoch == g_tile_epoch && ti_room == R.index) return;
    if (ti_cap < R.ntiles) {
        ti_cap = R.ntiles + 64;
        ti = (TileI *)xrealloc(ti, sizeof(TileI) * ti_cap);
    }
    ti_nan = 0;
    for (i = 0; i < R.ntiles; i++) {
        const RTile *t = &R.tiles[i];
        TileI *q = &ti[i];
        if (dnan(t->depth)) ti_nan = 1;
        q->key = dkey(t->depth);
        q->box = done(t->scx) && done(t->scy) && dint(t->x, &q->x0) && dint(t->y, &q->y0);
        if (q->box) { q->x1 = q->x0 + t->w; q->y1 = q->y0 + t->h; }
    }
    ti_ptr = R.tiles;
    ti_n = R.ntiles;
    ti_epoch = g_tile_epoch;
    ti_room = R.index;
}
static uint64_t vb_bits[4] = {1, 1, 1, 1};
static int vb_ok, vb[4];
static inline int view_ints(void) {
    uint64_t a = dbits(view_l), b = dbits(view_t), c = dbits(view_r), d = dbits(view_b);
    if (a != vb_bits[0] || b != vb_bits[1] || c != vb_bits[2] || d != vb_bits[3]) {
        vb_bits[0] = a; vb_bits[1] = b; vb_bits[2] = c; vb_bits[3] = d;
        vb_ok = dint(view_l, &vb[0]) && dint(view_t, &vb[1]) && dint(view_r, &vb[2]) && dint(view_b, &vb[3]);
    }
    return vb_ok;
}
/* tile j before instance in: R.tiles[j].depth >= in->depth (live: Draw events may change both) */
static inline int tile_first(int j, const Instance *in) {
    if (!UT_FIXED_PATHS) return R.tiles[j].depth >= in->depth;
    tiles_int();
    if (ti_nan || dnan(in->depth)) return R.tiles[j].depth >= in->depth;
    return ti[j].key >= dkey(in->depth);
}

/* The instances from i on that are not drawn, while tile j stays behind them: the index past them.  The loops below
 * ask tile_first(j, dl[i]) and then whether dl[i] is drawn for each of them; nothing runs in between, so this makes the
 * same answers with the tile's depth looked up once and the depths compared as keys (dkey: >= on the doubles exactly,
 * -0 = +0; a NaN on either side: the loop's own way).  Snowdin's town: ~300 invisible walls a frame, each a 387 compare,
 * a multiply and the reloads (draw_layers 1.9% of a 386's frame). */
static int skip_hidden(int i, int j) {
    double td = R.tiles[j].depth;
    uint64_t tk;
    if (dnan(td)) return i;
    tk = dkey(td);
    for (; i < dln; i++) {
        const Instance *in = dl[i];
        if (!in->marked && in->active && in->visible) break;       /* drawn: the loop's */
        if (dnan(in->depth) || tk >= dkey(in->depth)) break;       /* the tile first (or a NaN): the loop's */
    }
    return i;
}

/* culled tiles return before the profiler is entered: Snowdin's town walks ~280 tiles a frame
 * to draw ~26, and timing each one made -prof report mostly its own cost */
static void draw_tile(RTile *t) {
    if (!t->visible) return;
    if (UT_FIXED_PATHS) tiles_int();
    if (UT_FIXED_PATHS && t >= R.tiles && t < R.tiles + R.ntiles && ti[t - R.tiles].box && view_ints()) {
        const TileI *q = &ti[t - R.tiles];
        if (q->x0 > vb[2] || q->y0 > vb[3] || q->x1 < vb[0] || q->y1 < vb[1]) return;
    } else {
        double w = t->w * t->scx, h = t->h * t->scy;
        if (t->x > view_r || t->y > view_b || t->x + w < view_l || t->y + h < view_t) return;
    }
    PROF_PUSH(P_TILE);
    g_st_tiles++;
    draw_background_tile(t);
    PROF_POP();
}

/* ---------------------------------------------------- background cache
 * Deep tile layers (behind every visible instance) are pre-rendered around the view.
 * mode 0: backgrounds + bg colour + tiles, copied opaquely (backgrounds static)
 * mode 1: tiles only (0 = transparent), backgrounds drawn live underneath (parallax rooms)
 */
static uint8_t *tc_pix;
static size_t tc_cap;
static int tc_w, tc_h, tc_x, tc_y, tc_room = -1, tc_ntiles = -1, tc_mode = -1;
size_t gfx_budget_bytes(void);
/* margin of the cached area around the view: a quarter-screen-plus on each side normally, less
 * when memory is short (a 320x240 view then caches 448x336, 150 KB instead of 300 KB; it is
 * rebuilt more often while scrolling, and shows the same pixels) */
static int tc_margin_x(void) { return gfx_budget_bytes() < 3u * 1024 * 1024 ? 128 : 320; }
static int tc_margin_y(void) { return gfx_budget_bytes() < 3u * 1024 * 1024 ? 96 : 240; }
static uint32_t tc_srow[481];
static uint16_t *tc_runs;
static uint32_t tc_runcap;

/* the first index from x on where p[] is not 0 (w if none) / is 0 (w if none): 4 bytes a step while a word is all 0 /
 * holds no 0 byte ((v - 0x01010101) & ~v & 0x80808080 is nonzero exactly when v has a 0 byte), then bytes.  The
 * byte loops cost a 386 ~10 clocks a byte: ~75 ms for each rebuild of Snowdin's tile cache (448 x 336) */
static inline int next_set(const uint8_t *p, int x, int w) {
    uint32_t v;
    while (x + 4 <= w && (memcpy(&v, p + x, 4), v == 0)) x += 4;
    while (x < w && !p[x]) x++;
    return x;
}
static inline int next_clear(const uint8_t *p, int x, int w) {
    uint32_t v;
    while (x + 4 <= w && (memcpy(&v, p + x, 4), !((v - 0x01010101u) & ~v & 0x80808080u))) x += 4;
    while (x < w && p[x]) x++;
    return x;
}
/* dr.c's covers: 8x8 blocks of a layer image whose 64 pixels are all opaque, as bit rows of 32-bit words (bit bx of
 * row by; a 386 has no 64-bit shifts).  Made from the layer's runs (opaque spans of each row): a block is opaque when
 * each of its 8 rows has one run over all of its 8 columns. */
#define BLK_N 4                     /* words a row: layers up to 1024 wide */
static void blk_from_runs(const uint32_t *srow, const uint16_t *runs, int w, int h, uint32_t (*out)[BLK_N], int maxrows,
                          int *nrows) {
    int by, y, k, nbr = h >> 3, nbx = w >> 3;
    if (nbr > maxrows) nbr = maxrows;
    if (nbx > 32 * BLK_N) nbx = 32 * BLK_N;
    for (by = 0; by < nbr; by++) {
        uint32_t acc[BLK_N];
        for (k = 0; k < BLK_N; k++) acc[k] = ~0u;
        for (y = 0; y < 8; y++) {
            uint32_t row[BLK_N] = {0, 0, 0, 0}, kk = srow[by * 8 + y], k1 = srow[by * 8 + y + 1];
            for (; kk < k1; kk++) {
                int a = runs[2 * kk], e = a + runs[2 * kk + 1], ba = (a + 7) >> 3, bb = e >> 3;
                if (bb > nbx) bb = nbx;
                /* (blocks [ba, bb) a word at a time: a bit loop cost a 386 ~10 clocks a block, ~6 ms a cache) */
                while (ba < bb) {
                    int wi = ba >> 5, lo = ba & 31, hi = bb - (wi << 5) > 32 ? 32 : bb - (wi << 5);
                    row[wi] |= (hi == 32 ? ~0u : ((1u << hi) - 1)) & ~((1u << lo) - 1);
                    ba = (wi << 5) + hi;
                }
            }
            for (k = 0; k < BLK_N; k++) acc[k] &= row[k];
        }
        for (k = 0; k < BLK_N; k++) out[by][k] = acc[k];
    }
    *nrows = nbr;
}
/* bits [q, q + 32) of a block row (q may be negative: bits below 0 are 0) */
static inline uint32_t blk_bits32(const uint32_t *row, int q) {
    int i, s;
    uint32_t lo, hi;
    if (q <= -32 || q >= 32 * BLK_N) return 0;
    if (q < 0) return row[0] << -q;
    i = q >> 5;
    s = q & 31;
    lo = row[i];
    hi = i + 1 < BLK_N ? row[i + 1] : 0;
    return s ? (lo >> s) | (hi << (32 - s)) : lo;
}
/* the frame cells (rows of 40 bits; frame row = target row + trow) painted whole by a layer copy: target pixel (c, t)
 * shows layer pixel (c + ox, t + oy), the copy covers target columns [c0, c1) and rows [t0, t1).  A cell counts when
 * every block it overlaps (one or two each way) is opaque. */
static void blk_cover(const uint32_t (*blk)[BLK_N], int nbr, int ox, int oy, int c0, int c1, int t0, int t1, int trow,
                      uint64_t *out) {
    int R, q = ox >> 3, two = (ox & 7) != 0, ca = (c0 + 7) >> 3, cb = c1 >> 3;
    uint32_t lim0, lim1;
    if (cb > 40) cb = 40;
    if (cb <= ca) return;
    /* cells [ca, cb) as two words: 0..31, 32..39 */
    lim0 = ca >= 32 ? 0 : (cb >= 32 ? ~0u : ((1u << cb) - 1)) & ~((1u << ca) - 1);
    lim1 = cb <= 32 ? 0 : (((1u << (cb - 32)) - 1) & ~(ca > 32 ? ((1u << (ca - 32)) - 1) : 0));
    {
        /* each block row's 40 cells worked out once (a cell row reads two block rows) */
        uint32_t w0[64], w1[64];
        int done[64], k;
        for (k = 0; k < 64; k++) done[k] = 0;
        for (R = (trow + t0 + 7) >> 3; R < (trow + t1) >> 3 && R < 30; R++) {
            int ly = R * 8 - trow + oy, by0 = ly >> 3, by1 = (ly + 7) >> 3, bb[2], j;
            uint32_t m0 = lim0, m1 = lim1;
            if (by0 < 0 || by1 >= nbr || by1 >= 64) continue;
            bb[0] = by0; bb[1] = by1;
            for (j = 0; j < 2; j++) {
                int by = bb[j];
                if (!done[by]) {
                    w0[by] = blk_bits32(blk[by], q);
                    w1[by] = blk_bits32(blk[by], q + 32);
                    if (two) { w0[by] &= blk_bits32(blk[by], q + 1); w1[by] &= blk_bits32(blk[by], q + 33); }
                    done[by] = 1;
                }
                m0 &= w0[by];
                m1 &= w1[by];
            }
            if (m0 | m1) out[R] |= (uint64_t)m0 | ((uint64_t)m1 << 32);
        }
    }
}
static uint32_t tc_blk[61][BLK_N];
static int tc_dith;                 /* the cache was drawn with dithering (its pixels depend on where it lies) */
static int tc_nbr;
static void tc_build_spans(void) {
    int y, x;
    uint32_t k = 0;
    for (y = 0; y < tc_h; y++) {
        const uint8_t *p = tc_pix + y * tc_w;
        tc_srow[y] = k;
        x = 0;
        while (x < tc_w) {
            int st;
            x = next_set(p, x, tc_w);
            if (x >= tc_w) break;
            st = x;
            x = next_clear(p, x, tc_w);
            if (k >= tc_runcap) {
                tc_runcap = tc_runcap ? tc_runcap * 2 : 4096;
                tc_runs = (uint16_t *)xrealloc(tc_runs, sizeof(uint16_t) * 2 * tc_runcap);
            }
            tc_runs[2 * k] = (uint16_t)st;
            tc_runs[2 * k + 1] = (uint16_t)(x - st);
            k++;
        }
    }
    tc_srow[tc_h] = k;
    blk_from_runs(tc_srow, tc_runs, tc_w, tc_h, tc_blk, 61, &tc_nbr);
}
static uint32_t tc_epoch, tc_bepoch;
static int tc_rebuilds, tc_disabled_room = -1;
static uint32_t tc_window_start, last_bepoch, bepoch_changes, bepoch_frame;
uint32_t g_bg_epoch;

/* does a visible, opaque background cover the whole view? (then fills/clears underneath are invisible) */
static int bg_covers_view(void) {
    int i;
    for (i = 0; i < 8; i++) {
        int bi = R.bg[i].index;
        Background *b;
        Gfx *g;
        if (!R.bg[i].visible || R.bg[i].fg || bi < 0 || bi >= G.nbg) continue;
        b = &G.bg[bi];
        if (b->gfx < 0 || R.bg[i].alpha < 0.99 || (R.bg[i].blend & 0xFFFFFF) != 0xFFFFFF) continue;
        g = &G.gfx[b->gfx];
        gfx_pixels(b->gfx);
        if (!(g->flags & 2) || g->tx || g->ty || g->w != b->w || g->h != b->h) continue;
        if (R.bg[i].stretch) return 1;
        if ((R.bg[i].htiled || (R.bg[i].x <= view_l && R.bg[i].x + b->w * R.bg[i].xscale >= view_r)) &&
            (R.bg[i].vtiled || (R.bg[i].y <= view_t && R.bg[i].y + b->h * R.bg[i].yscale >= view_b)))
            return 1;
    }
    return 0;
}

static int bg_static(void) {
    int i;
    for (i = 0; i < 8; i++)
        if (R.bg[i].visible && !R.bg[i].fg && (R.bg[i].hspeed != 0 || R.bg[i].vspeed != 0)) return 0;
    return 1;
}

/* the view's part of the tile cache to the target (target columns [0, w), rows [0, h)), within dr.c's clip */
enum { DRC_TC, DRC_FG, DRC_RB };
typedef struct { int vx, vy, w, h, mode; } TcArg;
/* one target row of the copy: target columns [c0, c1) */
static inline __attribute__((always_inline)) void tc_row(const TcArg *a, int r, int c0, int c1);
static void tc_copy(const TcArg *a) {
    { extern int g_lcell_on; extern void lcell_full(void); if (g_lcell_on && T.pix == g_screen.pix) lcell_full(); }
    int r, r0 = 0, r1 = a->h, c0 = 0, c1 = a->w;
    if (gc_mask) {
        /* (dr.c) the changed cells of each cell row: its runs found once, each run's rows (up to 8) together */
        int ra[20], rb[20], nr, k, cr, cr1 = (r1 - 1 + gc_mrow) >> 3;
        for (cr = (r0 + gc_mrow) >> 3; cr <= cr1 && cr < 30; cr++) {
            int ya = cr * 8 - gc_mrow, yb = ya + 8;
            if (cr < 0 || !gc_mask[cr]) continue;
            if (ya < r0) ya = r0;
            if (yb > r1) yb = r1;
            if (ya >= yb) continue;
            nr = cells_runs(gc_mask[cr], ra, rb);
            for (k = 0; k < nr; k++) {
                int xa = ra[k] * 8 > c0 ? ra[k] * 8 : c0, xb = rb[k] * 8 < c1 ? rb[k] * 8 : c1;
                if (xa >= xb) continue;
                if (a->mode == 1 && xb - xa <= 16)
                    /* a narrow piece: the cache's opaque pixels one by one - the runs are its nonzero pixels, so the
                     * same bytes without the search for them */
                    copy_nz_rows(T.pix + ya * T.w + xa, T.w, tc_pix + (a->vy - tc_y + ya) * tc_w + (a->vx - tc_x) + xa, tc_w,
                                 xb - xa, yb - ya);
                else for (r = ya; r < yb; r++) tc_row(a, r, xa, xb);
            }
        }
        return;
    }
    if (gc_on) {
        if (r0 < gc_y0) r0 = gc_y0;
        if (r1 > gc_y1) r1 = gc_y1;
        if (c0 < gc_x0) c0 = gc_x0;
        if (c1 > gc_x1) c1 = gc_x1;
        if (c0 >= c1) return;
        if (a->mode == 1 && c1 - c0 <= 8 && r1 > r0) {
            /* (dr.c: the columns a sideways scroll uncovered, every row) */
            copy_nz_rows(T.pix + r0 * T.w + c0, T.w, tc_pix + (a->vy - tc_y + r0) * tc_w + (a->vx - tc_x) + c0, tc_w,
                         c1 - c0, r1 - r0);
            return;
        }
    }
    for (r = r0; r < r1; r++) tc_row(a, r, c0, c1);
}
static inline __attribute__((always_inline)) void tc_row(const TcArg *a, int r, int c0, int c1) {
    {
        int cy = a->vy - tc_y + r, sa = a->vx - tc_x + c0, sb = a->vx - tc_x + c1;
        const uint8_t *src = tc_pix + cy * tc_w;
        uint8_t *dst = T.pix + r * T.w - (a->vx - tc_x);
        if (a->mode == 0) copy_run(dst + sa, src + sa, sb - sa);
        else {
            uint32_t kk = tc_srow[cy], k1 = tc_srow[cy + 1];
            /* the cache is wider than the view: skip to the first run ending right of sa */
            if (k1 - kk > 4 && (int)tc_runs[2 * kk] + (int)tc_runs[2 * kk + 1] <= sa) {
                uint32_t lo = kk, hi = k1;
                while (lo < hi) {
                    uint32_t mid = (lo + hi) >> 1;
                    if ((int)tc_runs[2 * mid] + (int)tc_runs[2 * mid + 1] <= sa) lo = mid + 1;
                    else hi = mid;
                }
                kk = lo;
            }
            for (; kk < k1; kk++) {
                int x0 = tc_runs[2 * kk], x1;
                if (x0 >= sb) break;
                x1 = x0 + tc_runs[2 * kk + 1];
                if (x0 < sa) x0 = sa;
                if (x1 > sb) x1 = sb;
                if (x1 > x0) copy_run(dst + x0, src + x0, x1 - x0);
            }
        }
    }
}
static int tile_cache_prepare_body(int ncache, int vx, int vy, int vw, int vh, int *mode_out);
static int tile_cache_prepare(int ncache, int vx, int vy, int vw, int vh, int *mode_out) {
    int r;
    PROF_PUSH(P_TCACHE);
    r = tile_cache_prepare_body(ncache, vx, vy, vw, vh, mode_out);
    PROF_POP();
    return r;
}
/* ---- the tile cache moved instead of drawn again (a 386 at 8 MB: a rebuild of Snowdin's 448 x 336 cache and its two
 * foreground layers was a 150-300 ms frame every ~64 pixels of a walk).  The cache's pixels are the room's tiles,
 * where they lie in the room: when no pixel depends on where the cache is (no dithered blend: tc_dith) and every tile
 * draws the same pixels whatever part of it is drawn (unrotated, power-of-two scales, exact values: the retained
 * frame's test), the image is moved by whole 8-pixel blocks (a linear move, as the frame's: the pixels that come in are
 * those uncovered), the uncovered strips cleared and their tiles drawn within them, and the runs of each row moved with
 * it (the uncovered columns and rows found anew): the same image, runs and blocks as a rebuild at the new place. */
int g_tc_slide = 1;                  /* -notcslide: rebuilt as before */
unsigned long g_st_tcslides;
static int tcx_room = -1, tcx_n = -1, tcx_ok;
static uint32_t tcx_epoch;
static int tc_tiles_exact(int ncache) {
    int i;
    if (tcx_room == R.index && tcx_epoch == g_tile_epoch && tcx_n == ncache) return tcx_ok;
    tcx_room = R.index; tcx_epoch = g_tile_epoch; tcx_n = ncache; tcx_ok = 1;
    tiles_int();
    for (i = 0; i < ncache && tcx_ok; i++) {
        const RTile *t = &R.tiles[i];
        int k1, n1, k2, n2;
        int64_t f;
        if (!t->visible || ti[i].box) continue;      /* (unit scales, whole-number place: tiles_int's integer box) */
        if (!dpow2(t->scx, &k1, &n1) || !dpow2(t->scy, &k2, &n2) || k1 < -2 || k1 > 2 || k2 < -2 || k2 > 2 ||
            !dfix(t->x, &f) || !dfix(t->y, &f))
            tcx_ok = 0;
    }
    return tcx_ok;
}
/* runs of an image's rows [y0, y1) within columns [a, b) appended at k (next_set / next_clear: the runs a scan of
 * the whole row gives there; a run reaching a is joined to the run before it when that one ends at a) */
static uint32_t runs_scan(const uint8_t *pix, int w, int y, int a, int b, uint16_t **runs, uint32_t *cap, uint32_t k,
                          uint32_t rowstart) {
    const uint8_t *p = pix + (size_t)y * w;
    int x = a;
    while (x < b) {
        int st;
        x = next_set(p, x, b);
        if (x >= b) break;
        st = x;
        x = next_clear(p, x, b);
        if (k > rowstart && st == a && (int)(*runs)[2 * (k - 1)] + (int)(*runs)[2 * (k - 1) + 1] == a) {
            (*runs)[2 * (k - 1) + 1] = (uint16_t)((*runs)[2 * (k - 1) + 1] + (x - st));
            continue;
        }
        if (k >= *cap) {
            *cap = *cap ? *cap * 2 : 4096;
            *runs = (uint16_t *)xrealloc(*runs, sizeof(uint16_t) * 2 * *cap);
        }
        (*runs)[2 * k] = (uint16_t)st;
        (*runs)[2 * k + 1] = (uint16_t)(x - st);
        k++;
    }
    return k;
}
/* the runs after the image moved by (dx, dy) (new pixel (x, y) is old pixel (x + dx, y + dy)): srow / runs replaced */
static uint16_t *rs_tmp;
static uint32_t rs_cap;
static void runs_slide(const uint8_t *pix, int w, int h, int dx, int dy, uint32_t *srow, uint16_t **runs, uint32_t *runcap) {
    uint32_t k = 0;
    int y;
    static uint32_t *osrow;
    static int ocap;
    uint16_t *old = *runs;
    if (ocap < h + 1) { ocap = h + 1; osrow = (uint32_t *)xrealloc(osrow, sizeof(uint32_t) * (size_t)ocap); }
    memcpy(osrow, srow, sizeof(uint32_t) * (size_t)(h + 1));
    for (y = 0; y < h; y++) {
        int oy = y + dy;
        uint32_t start = k;
        srow[y] = k;
        if (oy < 0 || oy >= h) { k = runs_scan(pix, w, y, 0, w, &rs_tmp, &rs_cap, k, start); continue; }
        if (dx < 0) k = runs_scan(pix, w, y, 0, -dx, &rs_tmp, &rs_cap, k, start);   /* (the uncovered columns first) */
        {
            uint32_t kk = osrow[oy], k1 = osrow[oy + 1];
            for (; kk < k1; kk++) {
                int a = (int)old[2 * kk] - dx, e = a + (int)old[2 * kk + 1];
                if (a < 0) a = 0;
                if (e > w) e = w;
                if (e <= a) continue;
                if (k > start && (int)rs_tmp[2 * (k - 1)] + (int)rs_tmp[2 * (k - 1) + 1] == a) {
                    rs_tmp[2 * (k - 1) + 1] = (uint16_t)(rs_tmp[2 * (k - 1) + 1] + (e - a));
                    continue;
                }
                if (k >= rs_cap) {
                    rs_cap = rs_cap ? rs_cap * 2 : 4096;
                    rs_tmp = (uint16_t *)xrealloc(rs_tmp, sizeof(uint16_t) * 2 * rs_cap);
                }
                rs_tmp[2 * k] = (uint16_t)a;
                rs_tmp[2 * k + 1] = (uint16_t)(e - a);
                k++;
            }
        }
        if (dx > 0) k = runs_scan(pix, w, y, w - dx, w, &rs_tmp, &rs_cap, k, start);
    }
    srow[h] = k;
    /* (the new list becomes the layer's; its old array is kept for the next move) */
    {
        uint16_t *t = *runs;
        uint32_t c = *runcap;
        *runs = rs_tmp; *runcap = rs_cap;
        rs_tmp = t; rs_cap = c;
    }
}
/* cache rectangle [x0, x1) x [y0, y1) cleared and drawn as a rebuild draws it there (mode 0: its background colour) */
static void tc_draw_rect(int x0, int y0, int x1, int y1, int ncache, int mode) {
    Target save = T;
    double sx = g_xs, sy = g_ys, ox = g_xo, oy = g_yo;
    double svl = view_l, svt = view_t, svr = view_r, svb = view_b;
    int r, i;
    if (x0 >= x1 || y0 >= y1) return;
    gfx_flush();
    for (r = y0; r < y1; r++) memset(tc_pix + (size_t)r * tc_w + x0, mode == 0 ? rgb_index(0, 0, 0) : 0, (size_t)(x1 - x0));
    T.pix = tc_pix;
    T.w = tc_w;
    T.h = tc_h;
    gfx_set_transform(1, 1, -tc_x, -tc_y);
    view_l = tc_x + x0; view_t = tc_y + y0; view_r = tc_x + x1; view_b = tc_y + y1;
    gc_x0 = x0; gc_x1 = x1; gc_y0 = y0; gc_y1 = y1;
    gc_on = 1;
    if (mode == 0 && R.draw_bgcolor) prim_rect(tc_x, tc_y, tc_x + tc_w, tc_y + tc_h, R.bgcolor, 1, 0);
    tiles_int();
    {
        /* (tiles whose integer box misses the rectangle skipped first: draw_tile's test is in doubles in the x87
         * build, ~200 clocks a tile on a 386 for each of Snowdin's 1376 cached tiles; the same tiles are drawn) */
        int rx0 = tc_x + x0, ry0 = tc_y + y0, rx1 = tc_x + x1, ry1 = tc_y + y1;
        for (i = 0; i < ncache; i++) {
            const TileI *q = &ti[i];
            if (q->box && (q->x0 > rx1 || q->y0 > ry1 || q->x1 < rx0 || q->y1 < ry0)) continue;
            draw_tile(&R.tiles[i]);
        }
    }
    gfx_flush();
    gc_on = 0;
    T = save;
    gfx_set_transform(sx, sy, ox, oy);
    view_l = svl; view_t = svt; view_r = svr; view_b = svb;
}
static int tc_slide(int ncache, int vx, int vy, int vw, int vh, int mode) {
    int w = tc_w, h = tc_h, nx, ny, dx, dy, c, i;
    unsigned long d0;
    extern unsigned long g_dith_spans;
    extern int gfx_pending(void);
    if (!g_tc_slide || !tc_pix || tc_dith || !tc_tiles_exact(ncache)) return 0;
    if (mode == 0)
        for (i = 0; i < 8; i++) if (R.bg[i].visible && !R.bg[i].fg) return 0;   /* (only the colour under the tiles) */
    /* the rebuild's place, then the move by whole blocks nearest to it that still holds the view */
    nx = vx - (w - vw) / 2; ny = vy - (h - vh) / 2;
    if (nx + w > R.w) nx = R.w - w;
    if (ny + h > R.h) ny = R.h - h;
    if (nx > vx) nx = vx;
    if (ny > vy) ny = vy;
    {
        int ddx = nx - tc_x, ddy = ny - tc_y, cx[2], cy[2], best = -1, bd = 1 << 30, a, b;
        cx[0] = ddx & ~7; cx[1] = cx[0] + 8;          /* (floor and ceiling to a multiple of 8) */
        cy[0] = ddy & ~7; cy[1] = cy[0] + 8;
        for (a = 0; a < 2; a++)
            for (b = 0; b < 2; b++) {
                int px = tc_x + cx[a], py = tc_y + cy[b], dd;
                if (vx < px || vy < py || vx + vw > px + w || vy + vh > py + h) continue;
                dd = abs(cx[a] - ddx) + abs(cy[b] - ddy);
                if (dd < bd) { bd = dd; best = a * 2 + b; }
            }
        if (best < 0) return 0;
        dx = cx[best >> 1]; dy = cy[best & 1];
    }
    if ((!dx && !dy) || abs(dx) > w / 2 || abs(dy) > h / 2) return 0;
    g_st_tcslides++;
    {
        /* new pixel i = old pixel i + d */
        ptrdiff_t dd = (ptrdiff_t)dy * w + dx;
        size_t N = (size_t)w * h;
        if (dd > 0) memmove(tc_pix, tc_pix + dd, N - (size_t)dd);
        else memmove(tc_pix - dd, tc_pix, N - (size_t)(-dd));
    }
    tc_x += dx;
    tc_y += dy;
    d0 = g_dith_spans;
    /* the uncovered columns (every row), then the uncovered rows (the other columns) */
    c = dx > 0 ? w - dx : 0;
    if (dx) tc_draw_rect(c, 0, c + abs(dx), h, ncache, mode);
    if (dy) tc_draw_rect(dx > 0 ? 0 : -dx, dy > 0 ? h - dy : 0, dx > 0 ? w - dx : w, dy > 0 ? h : -dy, ncache, mode);
    if (g_dith_spans != d0 || gfx_pending()) tc_dith = 1;   /* (drawn where it now lies; later moves rebuild) */
    if (mode == 1) {
        runs_slide(tc_pix, w, h, dx, dy, tc_srow, &tc_runs, &tc_runcap);
        blk_from_runs(tc_srow, tc_runs, tc_w, tc_h, tc_blk, 61, &tc_nbr);
    }
    if (getenv("UT_TCCHECK")) {
        /* (test) the moved cache against one drawn whole at the same place: pixels, runs, blocks */
        size_t N = (size_t)w * h;
        uint8_t *sv = (uint8_t *)xmalloc(N);
        uint32_t *ss = (uint32_t *)xmalloc(sizeof(uint32_t) * (size_t)(h + 1)), nr = tc_srow[h], k;
        uint16_t *sr = (uint16_t *)xmalloc(sizeof(uint16_t) * 2 * (nr + 1));
        static uint32_t sb[61][BLK_N];
        int y, bad = 0;
        memcpy(sv, tc_pix, N);
        memcpy(ss, tc_srow, sizeof(uint32_t) * (size_t)(h + 1));
        memcpy(sr, tc_runs, sizeof(uint16_t) * 2 * nr);
        memcpy(sb, tc_blk, sizeof sb);
        tc_draw_rect(0, 0, w, h, ncache, mode);
        if (mode == 1) tc_build_spans();
        if (memcmp(sv, tc_pix, N)) { bad |= 1; for (k = 0; k < N && sv[k] == tc_pix[k]; k++) ; fprintf(stderr, "[tccheck] frame %u: pixel %u (%u,%u) differs: moved %d whole %d\n", (unsigned)g_frame, (unsigned)k, (unsigned)(k % w), (unsigned)(k / w), sv[k], tc_pix[k]); }
        if (mode == 1) {
            if (memcmp(ss, tc_srow, sizeof(uint32_t) * (size_t)(h + 1))) {
                bad |= 2;
                for (y = 0; y <= h && ss[y] == tc_srow[y]; y++) ;
                fprintf(stderr, "[tccheck] frame %u: runs differ from row %d\n", (unsigned)g_frame, y);
            } else if (memcmp(sr, tc_runs, sizeof(uint16_t) * 2 * nr)) { bad |= 4; fprintf(stderr, "[tccheck] frame %u: run values differ\n", (unsigned)g_frame); }
            if (memcmp(sb, tc_blk, sizeof sb)) { bad |= 8; fprintf(stderr, "[tccheck] frame %u: blocks differ\n", (unsigned)g_frame); }
        }
        fprintf(stderr, "[tccheck] frame %u: slide %d,%d to %d,%d mode %d: %s\n", (unsigned)g_frame, dx, dy, tc_x, tc_y, mode, bad ? "DIFFERENT" : "same");
        free(sv); free(ss); free(sr);
    }
    return 1;
}
static int tc_bgmoves(int room, int set) {
    static uint8_t *bits;
    static int n;
    if (room < 0) return 0;
    if (n < G.nroom) { int k = n; n = G.nroom; bits = (uint8_t *)xrealloc(bits, (size_t)(n + 7) / 8); for (; k < n; k++) bits[k >> 3] &= (uint8_t)~(1 << (k & 7)); }
    if (room >= n) return 0;
    if (set > 0) bits[room >> 3] |= (uint8_t)(1 << (room & 7));
    return (bits[room >> 3] >> (room & 7)) & 1;
}
static int tile_cache_prepare_body(int ncache, int vx, int vy, int vw, int vh, int *mode_out) {
    int need = 0, i, mode;
    if (!g_tile_cache || R.index == tc_disabled_room) return 0;
    /* backgrounds that move (by speed or by code every frame) force tile-only mode */
    if (g_bg_epoch != last_bepoch) {
        last_bepoch = g_bg_epoch;
        if (g_frame != bepoch_frame) bepoch_changes++;
        bepoch_frame = g_frame;
    }
    mode = (!bg_static() || bepoch_changes > 1 || tc_room != R.index) ? 1 : 0;
    if (tc_room != R.index) bepoch_changes = 0, mode = tc_bgmoves(R.index, -1) ? 1 : 0;
    /* (a room whose backgrounds were seen moving is cached tile-only from its start the next time: Snowdin's town
     * moves its background every frame, and each rebuild with the background in it cost a 386 at 8 MB ~150 ms) */
    if (mode == 1 && bepoch_changes > 1) tc_bgmoves(R.index, 1);
    if (tc_room != R.index || tc_epoch != g_tile_epoch || tc_ntiles != ncache || tc_mode != mode) need = 1;
    if (mode == 0 && tc_bepoch != g_bg_epoch) need = 1;
    if (vx < tc_x || vy < tc_y || vx + vw > tc_x + tc_w || vy + vh > tc_y + tc_h) need = 1;
    if (need) {
        Target save = T;
        double sx = g_xs, sy = g_ys, ox = g_xo, oy = g_yo;
        double svl = view_l, svt = view_t, svr = view_r, svb = view_b;
        extern unsigned long g_st_tcbuilds;
        {
            /* where the cache would go.  A view reaching past the room's right or bottom edge (the
             * first frame of room_end_beach / room_end_metta) cannot be covered by an area clamped
             * to the room: the copy below used to read past the cache then (heap garbage on screen).
             * Draw such a frame the normal way. */
            int w2 = vw + tc_margin_x() > 640 ? 640 : vw + tc_margin_x();
            int h2 = vh + tc_margin_y() > 480 ? 480 : vh + tc_margin_y();
            int x2 = vx - (w2 - vw) / 2, y2 = vy - (h2 - vh) / 2;
            if (x2 + w2 > R.w) x2 = R.w - w2;
            if (y2 + h2 > R.h) y2 = R.h - h2;
            if (x2 > vx) x2 = vx;
            if (y2 > vy) y2 = vy;
            if (vx < x2 || vy < y2 || vx + vw > x2 + w2 || vy + vh > y2 + h2) return 0;
            /* (only the place changed, the size the same: moved) */
            if (tc_room == R.index && tc_epoch == g_tile_epoch && tc_ntiles == ncache && tc_mode == mode &&
                (mode != 0 || tc_bepoch == g_bg_epoch) && w2 == tc_w && h2 == tc_h &&
                tc_slide(ncache, vx, vy, vw, vh, mode))
                goto placed;
            if (getenv("UT_TCCHECK")) fprintf(stderr, "[tccheck] frame %u: rebuilt (room %d/%d epoch %u/%u n %d/%d mode %d/%d size %dx%d/%dx%d dith %d exact %d view %d,%d cache %d,%d)\n", (unsigned)g_frame, tc_room, R.index, (unsigned)tc_epoch, (unsigned)g_tile_epoch, tc_ntiles, ncache, tc_mode, mode, w2, h2, tc_w, tc_h, tc_dith, tc_room == R.index ? tc_tiles_exact(ncache) : -1, vx, vy, tc_x, tc_y);
        }
        g_st_tcbuilds++;
        if (tc_room != R.index) {
            /* (a new room: the graphics of all its tiles read now - a tile set first needed when the cache moves
             * cost a 386 without a disk cache ~40 ms in the middle of a walk: the read, unpacking, spans) */
            int k, b;
            for (k = 0; k < R.ntiles; k++)
                if (R.tiles[k].visible && (b = R.tiles[k].bg) >= 0 && b < G.nbg && G.bg[b].gfx >= 0 &&
                    (k == 0 || R.tiles[k - 1].bg != b))
                    gfx_pixels(G.bg[b].gfx);
        }
        if (g_frame - tc_window_start > 30) { tc_window_start = g_frame; tc_rebuilds = 0; }
        if (++tc_rebuilds > 8) {
            dbg("[tcache] disabled in room %s", G.room[R.index].name->s);
            tc_disabled_room = R.index;
            return 0;
        }
        tc_w = vw + tc_margin_x();
        tc_h = vh + tc_margin_y();
        if (tc_w > 640) tc_w = 640;
        if (tc_h > 480) tc_h = 480;
        if (tc_cap < (size_t)tc_w * tc_h) {
            tc_pix = (uint8_t *)xrealloc(tc_pix, (size_t)tc_w * tc_h);
            tc_cap = (size_t)tc_w * tc_h;
        }
        tc_x = vx - (tc_w - vw) / 2;
        tc_y = vy - (tc_h - vh) / 2;
        if (tc_x + tc_w > R.w) tc_x = R.w - tc_w;
        if (tc_y + tc_h > R.h) tc_y = R.h - tc_h;
        if (tc_x > vx) tc_x = vx;
        if (tc_y > vy) tc_y = vy;
        T.pix = tc_pix;
        T.w = tc_w;
        T.h = tc_h;
        gfx_set_transform(1, 1, -tc_x, -tc_y);
        view_l = tc_x; view_t = tc_y; view_r = tc_x + tc_w; view_b = tc_y + tc_h;
        if (mode == 0) {
            memset(tc_pix, rgb_index(0, 0, 0), (size_t)tc_w * tc_h);
            if (R.draw_bgcolor) prim_rect(view_l, view_t, view_r, view_b, R.bgcolor, 1, 0);
            for (i = 0; i < 8; i++)
                if (R.bg[i].visible && !R.bg[i].fg) draw_room_bg(i);
        } else {
            memset(tc_pix, 0, (size_t)tc_w * tc_h);
        }
        {
            extern unsigned long g_dith_spans;
            unsigned long d0 = g_dith_spans;
            extern int gfx_pending(void);
            for (i = 0; i < ncache; i++) draw_tile(&R.tiles[i]);
            /* (a blend still pending is applied to the cache later, dithered or not: counted as dithered) */
            tc_dith = g_dith_spans != d0 || gfx_pending();
        }
        if (mode == 1) tc_build_spans();
        T = save;
        gfx_set_transform(sx, sy, ox, oy);
        view_l = svl; view_t = svt; view_r = svr; view_b = svb;
        tc_room = R.index;
        tc_epoch = g_tile_epoch;
        tc_bepoch = g_bg_epoch;
        tc_ntiles = ncache;
        tc_mode = mode;
    }
placed:
    gfx_flush();
    {
        int w = vw < T.w ? vw : T.w;
        TcArg a;
        if (mode == 1) {
            if (R.draw_bgcolor && !bg_covers_view()) prim_rect(view_l, view_t, view_r, view_b, R.bgcolor, 1, 0);
            for (i = 0; i < 8; i++)
                if (R.bg[i].visible && !R.bg[i].fg) draw_room_bg(i);
        }
        a.vx = vx; a.vy = vy; a.w = w; a.h = vh < T.h ? vh : T.h; a.mode = mode;
        if (dr_rec && T.pix == g_screen.pix) {
            /* (dr.c) the cache's pixels are the room's tiles (and backgrounds): what they are, not where the cache is
             * (only its dither phase) */
            int key[8];
            key[0] = tc_room; key[1] = (int)tc_epoch; key[2] = mode == 0 ? (int)tc_bepoch : 0; key[3] = tc_ntiles;
            key[4] = tc_mode; key[5] = tc_dith ? (tc_x & 3) : 0; key[6] = tc_dith ? (tc_y & 3) : 0; key[7] = w;
            dr_op_comp(DRC_TC, key, sizeof key, &a, sizeof a, 0, 0, a.w, a.h);
        } else tc_copy(&a);
    }
    *mode_out = mode;
    g_st_tcache++;
    return 1;
}

/* ---- foreground tile layers.  Tiles in front of some instance are drawn live, interleaved with
 * the instances.  Tiles of one depth always come back to back (an instance cannot fall between two
 * tiles of equal depth), so a group's composite over a transparent area is built once and copied
 * like the mode-1 tile cache.  Only groups whose every tile is a plain copy (unscaled, untinted,
 * opaque alpha) qualify: their composite then holds exactly the pixels the group would write. */
#define NFG 4
typedef struct {
    int used, room, j0, j1, x, y, w, h, tcx, tcy, tcw, tch;
    uint32_t epoch, lru, runcap, fr;   /* fr: g_frame + 1 of the last frame it was copied in */
    const RTile *tiles;
    uint8_t *pix;
    uint32_t *srow;
    uint16_t *runs;
    uint32_t (*blk)[BLK_N];         /* dr.c's covers (blk_from_runs) */
    int nbr;
} FgLayer;
static FgLayer fg[NFG];
/* dr.c, at a room change: the tile cache and the foreground layers give their memory back (an 8 MB PC needs it for
 * the next room's caches - a battle has no tiles - and they are made again when a room draws them) */
static uint32_t fg_gen;            /* (below: bumped when a foreground layer is made or let go) */
static uint32_t fg_gen_frame;      /* the frame it last changed */
void draw_room_free(void) {
    int i;
    fg_gen++;
    fg_gen_frame = g_frame;
    free(tc_pix); tc_pix = NULL; tc_cap = 0; tc_room = -1;
    free(tc_runs); tc_runs = NULL; tc_runcap = 0;
    for (i = 0; i < NFG; i++) {
        free(fg[i].pix); free(fg[i].srow); free(fg[i].runs); free(fg[i].blk);
        memset(&fg[i], 0, sizeof fg[i]);
    }
}
typedef struct { int li, vx, vy, ra, rb, sa, sb, pad; } FgArg;
/* layer a->li's rows [ra, rb) x layer columns [sa, sb) to the target (within dr.c's clip) */
static inline __attribute__((always_inline)) void fg_row(const FgLayer *L, const FgArg *a, int r, int sa, int sb, const int skip);
static void fg_copy(const FgArg *a) {
    { extern int g_lcell_on; extern void lcell_full(void); if (g_lcell_on && T.pix == g_screen.pix) lcell_full(); }
    const FgLayer *L = &fg[a->li];
    int r, ra = a->ra, rb = a->rb, sa = a->sa, sb = a->sb;
    PROF_PUSH(P_TCACHE);
    if (gc_mask) {
        /* (dr.c) the changed cells of each cell row, each run's rows together, as tc_copy (target column c is layer
         * column c - off) */
        int rr[20], re[20], nr, k, cr, cr1 = (rb - 1 + gc_mrow) >> 3, off = L->x - a->vx;
        for (cr = (ra + gc_mrow) >> 3; cr <= cr1 && cr < 30; cr++) {
            int ya = cr * 8 - gc_mrow, yb = ya + 8;
            if (cr < 0 || !gc_mask[cr]) continue;
            if (ya < ra) ya = ra;
            if (yb > rb) yb = rb;
            if (ya >= yb) continue;
            nr = cells_runs(gc_mask[cr], rr, re);
            for (k = 0; k < nr; k++) {
                int xa = rr[k] * 8 - off, xb = re[k] * 8 - off;
                if (xa < sa) xa = sa;
                if (xb > sb) xb = sb;
                if (xa >= xb) continue;
                if (xb - xa <= 16)
                    /* (narrow: the layer's nonzero pixels one by one, as tc_copy) */
                    copy_nz_rows(T.pix + ya * T.w + off + xa, T.w, L->pix + (size_t)(a->vy + ya - L->y) * L->w + xa, L->w,
                                 xb - xa, yb - ya);
                else for (r = ya; r < yb; r++) fg_row(L, a, r, xa, xb, 1);
            }
        }
        PROF_POP();
        return;
    }
    if (gc_on) {
        /* target column c shows layer column c - (L->x - vx) */
        int off = L->x - a->vx;
        if (ra < gc_y0) ra = gc_y0;
        if (rb > gc_y1) rb = gc_y1;
        if (sa < gc_x0 - off) sa = gc_x0 - off;
        if (sb > gc_x1 - off) sb = gc_x1 - off;
        if (sb > sa && sb - sa <= 8 && rb > ra) {
            /* (dr.c: the columns a sideways scroll uncovered, every row - fg_row would walk each row's runs from its
             * start) */
            copy_nz_rows(T.pix + ra * T.w + off + sa, T.w, L->pix + (size_t)(a->vy + ra - L->y) * L->w + sa, L->w,
                         sb - sa, rb - ra);
            PROF_POP();
            return;
        }
    }
    /* (a clipped copy may start right of a row's first runs: they are skipped by halves; the whole view's copy walks
     * them, the cheaper loop there - Core: 3 layers x 240 rows a frame) */
    if (gc_on) for (r = ra; r < rb && sa < sb; r++) fg_row(L, a, r, sa, sb, 1);
    else for (r = ra; r < rb && sa < sb; r++) fg_row(L, a, r, sa, sb, 0);
    PROF_POP();
}
/* target row r of layer L's copy, layer columns [sa, sb) */
static inline __attribute__((always_inline)) void fg_row(const FgLayer *L, const FgArg *a, int r, int sa, int sb, const int skip) {
    int ly = a->vy + r - L->y;
    const uint8_t *src = L->pix + (size_t)ly * L->w;
    uint8_t *dst = T.pix + r * T.w + (L->x - a->vx);
    uint32_t kk = L->srow[ly], k1 = L->srow[ly + 1];
    if (skip && k1 - kk > 4 && (int)L->runs[2 * kk] + (int)L->runs[2 * kk + 1] <= sa) {
        /* (a piece right of the row's first runs: the first run ending right of sa found by halves) */
        uint32_t lo = kk, hi = k1;
        while (lo < hi) {
            uint32_t mid = (lo + hi) >> 1;
            if ((int)L->runs[2 * mid] + (int)L->runs[2 * mid + 1] <= sa) lo = mid + 1;
            else hi = mid;
        }
        kk = lo;
    }
    for (; kk < k1; kk++) {
        int x0 = L->runs[2 * kk], x1;
        if (x0 >= sb) break;
        x1 = x0 + L->runs[2 * kk + 1];
        if (x0 < sa) x0 = sa;
        if (x1 > sb) x1 = sb;
        if (x1 > x0) copy_run(dst + x0, src + x0, x1 - x0);
    }
}
static uint32_t fg_clock, fg_window, fg_builds;
static int fg_disabled_room = -1;
unsigned long g_st_fgbuilds, g_st_fgdraws;
extern int g_alphablend;
static void fg_spans(FgLayer *L) {
    int y, x;
    uint32_t k = 0;
    L->srow = (uint32_t *)xrealloc(L->srow, sizeof(uint32_t) * (L->h + 1));
    for (y = 0; y < L->h; y++) {
        const uint8_t *p = L->pix + (size_t)y * L->w;
        L->srow[y] = k;
        x = 0;
        while (x < L->w) {
            int st;
            x = next_set(p, x, L->w);
            if (x >= L->w) break;
            st = x;
            x = next_clear(p, x, L->w);
            if (k >= L->runcap) {
                L->runcap = L->runcap ? L->runcap * 2 : 1024;
                L->runs = (uint16_t *)xrealloc(L->runs, sizeof(uint16_t) * 2 * L->runcap);
            }
            L->runs[2 * k] = (uint16_t)st;
            L->runs[2 * k + 1] = (uint16_t)(x - st);
            k++;
        }
    }
    L->srow[L->h] = k;
    L->blk = (uint32_t (*)[BLK_N])xrealloc(L->blk, sizeof(uint32_t) * BLK_N * (size_t)(L->h / 8 + 1));
    blk_from_runs(L->srow, L->runs, L->w, L->h, L->blk, L->h / 8 + 1, &L->nbr);
}
/* groups fg_group declined for what their tiles are (a scaled / tinted / translucent tile, fewer than 4 in the area):
 * the same answer until a tile changes (every change bumps g_tile_epoch), so it is not worked out again every frame */
static uint8_t *fgd_bits;
/* groups the layers' memory had no room for (drawn live), while no layer is made or let go (fg_gen) - their tiles
 * are then not looked through again every frame (Snowdin's town at 8 MB: ~300 tiles, ~2.9 ms a frame on a 386) */
static uint8_t *fgm_bits;
static int fgm_cap, fgm_n = -1;
static uint32_t fgm_gen = ~0u;
/* was group j turned down in the last frame too (a few groups at a time: a room has tens of depth groups)? */
static int rej_j[8], rej_n;
static uint32_t rej_f[8];
static int fgm_again(int j) {
    int k, again = 0;
    for (k = 0; k < rej_n; k++)
        if (rej_j[k] == j) {
            again = rej_f[k] + 1 == g_frame;
            rej_f[k] = g_frame;
            return again;
        }
    k = rej_n < 8 ? rej_n++ : (int)(g_frame & 7);
    rej_j[k] = j;
    rej_f[k] = g_frame;
    return 0;
}
static void fgm_reset(void) {
    int nb = (R.ntiles >> 3) + 1;
    if (fgm_cap < nb) { fgm_bits = (uint8_t *)xrealloc(fgm_bits, (size_t)nb); fgm_cap = nb; }
    memset(fgm_bits, 0, (size_t)nb);
    fgm_gen = fg_gen;
    fgm_n = R.ntiles;
}
static int fgd_cap, fgd_room = -1, fgd_n = -1, fgd_ax, fgd_ay, fgd_aw, fgd_ah, fgd_ab;
static const RTile *fgd_tiles;
static uint32_t fgd_epoch;
static int fgd_bits_fresh;
static int fgd_declined(int j, int ax, int ay, int aw, int ah) {
    if (fgd_room != R.index || fgd_epoch != g_tile_epoch || fgd_tiles != R.tiles || fgd_n != R.ntiles || fgd_ax != ax ||
        fgd_ay != ay || fgd_aw != aw || fgd_ah != ah || fgd_ab != g_alphablend) {
        int nb = (R.ntiles >> 3) + 1;
        if (fgd_cap < nb) {
            fgd_bits = (uint8_t *)xrealloc(fgd_bits, (size_t)nb);
            fgd_cap = nb;
        }
        memset(fgd_bits, 0, (size_t)nb);
        fgd_bits_fresh = 1;
        fgd_room = R.index; fgd_epoch = g_tile_epoch; fgd_tiles = R.tiles; fgd_n = R.ntiles;
        fgd_ax = ax; fgd_ay = ay; fgd_aw = aw; fgd_ah = ah; fgd_ab = g_alphablend;
    }
    return (fgd_bits[j >> 3] >> (j & 7)) & 1;
}
/* the layers' memory on a small PC (8 MB): 150 KB, up to 300 KB while that leaves the free memory well above the
 * memory guard's (main.c) - Snowdin's town has groups of ~90 and ~150 KB, and one drawn tile by tile costs a 386 ~5 ms
 * a frame.  (Which layers are kept changes only how fast a frame is drawn, never what.) */
static size_t fg_low_cap(size_t total) {
    extern size_t mem_shortfall(size_t need);
    static int fixed = -1;                     /* (test) UT_FGCAP150: always 150 KB (a PC short of memory) */
    if (fixed < 0) fixed = getenv("UT_FGCAP150") != NULL;
    if (!fixed && total > 150 * 1024 && total <= 300 * 1024 && !mem_shortfall(total - 150 * 1024 + 64 * 1024)) return 300 * 1024;
    return 150 * 1024;
}
/* ---- a layer of another area moved instead of made again (the tile cache's area moves with the walk, the layers with
 * it): the group's layer for an area of the same size whose rectangle for the new area (the build's: the tiles' extent
 * there, a pixel to spare, cut to the area) has the same size is moved by whole pixels - its tiles are plain copies
 * (fg_group takes no others) at exact places - the uncovered strips drawn anew within them, its runs moved (runs_slide)
 * and its blocks made from them: the image, runs and blocks a build at the new place gives. */
unsigned long g_st_fgslides;
static void fg_draw_rect(FgLayer *L, int j, int je, int x0, int y0, int x1, int y1) {
    Target save = T;
    double sx = g_xs, sy = g_ys, ox = g_xo, oy = g_yo;
    double svl = view_l, svt = view_t, svr = view_r, svb = view_b;
    int r, i;
    if (x0 >= x1 || y0 >= y1) return;
    gfx_flush();
    for (r = y0; r < y1; r++) memset(L->pix + (size_t)r * L->w + x0, 0, (size_t)(x1 - x0));
    T.pix = L->pix;
    T.w = L->w;
    T.h = L->h;
    gfx_set_transform(1, 1, -L->x, -L->y);
    view_l = L->x + x0; view_t = L->y + y0; view_r = L->x + x1; view_b = L->y + y1;
    gc_x0 = x0; gc_x1 = x1; gc_y0 = y0; gc_y1 = y1;
    gc_on = 1;
    tiles_int();
    {
        int rx0 = L->x + x0, ry0 = L->y + y0, rx1 = L->x + x1, ry1 = L->y + y1;
        for (i = j; i < je; i++) {
            const TileI *q = &ti[i];
            if (q->box && (q->x0 > rx1 || q->y0 > ry1 || q->x1 < rx0 || q->y1 < ry0)) continue;
            draw_tile(&R.tiles[i]);
        }
    }
    gfx_flush();
    gc_on = 0;
    T = save;
    gfx_set_transform(sx, sy, ox, oy);
    view_l = svl; view_t = svt; view_r = svr; view_b = svb;
}
/* the runs of an image of nw x nh that holds, at (ox, oy) of its own pixels, the old image's [0, ow) x [0, oh) (old
 * rows' runs osrow / oruns): moved runs where the old image lies, rows and columns outside it scanned (runs_scan
 * joins a run that reaches a column to the one ending there) */
static void runs_place(const uint8_t *pix, int nw, int nh, const uint32_t *osrow, const uint16_t *oruns, int ox, int oy,
                       int ow, int oh, uint32_t *srow, uint16_t **runs, uint32_t *runcap) {
    uint32_t k = 0;
    int y, c0 = ox < 0 ? 0 : ox, c1 = ox + ow > nw ? nw : ox + ow;
    for (y = 0; y < nh; y++) {
        int yo = y - oy;
        uint32_t start = k;
        srow[y] = k;
        if (yo < 0 || yo >= oh || c0 >= c1) { k = runs_scan(pix, nw, y, 0, nw, runs, runcap, k, start); continue; }
        k = runs_scan(pix, nw, y, 0, c0, runs, runcap, k, start);
        {
            uint32_t kk = osrow[yo], k1 = osrow[yo + 1];
            for (; kk < k1; kk++) {
                int a = (int)oruns[2 * kk] + ox, e = a + (int)oruns[2 * kk + 1];
                if (a < c0) a = c0;
                if (e > c1) e = c1;
                if (e <= a) continue;
                if (k > start && (int)(*runs)[2 * (k - 1)] + (int)(*runs)[2 * (k - 1) + 1] == a) {
                    (*runs)[2 * (k - 1) + 1] = (uint16_t)((*runs)[2 * (k - 1) + 1] + (e - a));
                    continue;
                }
                if (k >= *runcap) {
                    *runcap = *runcap ? *runcap * 2 : 4096;
                    *runs = (uint16_t *)xrealloc(*runs, sizeof(uint16_t) * 2 * *runcap);
                }
                (*runs)[2 * k] = (uint16_t)a;
                (*runs)[2 * k + 1] = (uint16_t)(e - a);
                k++;
            }
        }
        k = runs_scan(pix, nw, y, c1, nw, runs, runcap, k, start);
    }
    srow[nh] = k;
}
static FgLayer *fg_slide(int j, int je, int ax, int ay, int aw, int ah, double x0, double y0, double x1, double y1) {
    int i, nx, ny, nw, nh, ix0, iy0, ix1, iy1;
    FgLayer *S = NULL;
    extern int g_tc_slide;
    if (!g_tc_slide) return NULL;
    for (i = 0; i < NFG; i++)
        if (fg[i].used && fg[i].j0 == j && fg[i].j1 == je && fg[i].room == R.index && fg[i].epoch == g_tile_epoch &&
            fg[i].tiles == R.tiles && fg[i].blk && fg[i].srow && fg[i].pix) {
            if (!S || fg[i].lru > S->lru) S = &fg[i];
        }
    if (!S) return NULL;
    if (dr_rec && S->fr == g_frame + 1) return NULL;       /* (dr.c copies it later this frame as it is) */
    /* the build's rectangle for this area */
    nx = (int)floor(x0) - 1;
    ny = (int)floor(y0) - 1;
    if (nx < ax) nx = ax;
    if (ny < ay) ny = ay;
    nw = (int)ceil(x1) + 1 - nx;
    nh = (int)ceil(y1) + 1 - ny;
    if (nx + nw > ax + aw) nw = ax + aw - nx;
    if (ny + nh > ay + ah) nh = ay + ah - ny;
    if (nw <= 0 || nh <= 0) return NULL;
    /* where the old image overlaps the new one (room pixels) */
    ix0 = nx > S->x ? nx : S->x; ix1 = nx + nw < S->x + S->w ? nx + nw : S->x + S->w;
    iy0 = ny > S->y ? ny : S->y; iy1 = ny + nh < S->y + S->h ? ny + nh : S->y + S->h;
    if (ix1 - ix0 < 8 || iy1 - iy0 < 8) return NULL;
    if ((size_t)nw * nh > (size_t)S->w * S->h) {
        /* (a bigger image: the layers' memory as the build asks it) */
        size_t tot = 0, cap;
        for (i = 0; i < NFG; i++) if (fg[i].used) tot += (size_t)fg[i].w * fg[i].h;
        tot = tot - (size_t)S->w * S->h + (size_t)nw * nh;
        cap = gfx_budget_bytes() < 3u * 1024 * 1024 ? fg_low_cap(tot) : 600 * 1024;
        if (tot > cap) return NULL;
    }
    for (i = j; i < je; i++) {
        /* (plain copies at exact places: whatever part of a tile is drawn, the same pixels) */
        int64_t f;
        if (R.tiles[i].visible && (!dfix(R.tiles[i].x, &f) || !dfix(R.tiles[i].y, &f))) return NULL;
    }
    {
        int ox = S->x - nx, oy = S->y - ny, ow = S->w, oh = S->h, y, c0, c1, r0, r1;
        uint8_t *np = (uint8_t *)xmalloc((size_t)nw * nh);
        uint32_t *nsrow = (uint32_t *)xmalloc(sizeof(uint32_t) * (size_t)(nh + 1));
        /* the old image's part, the rest 0 */
        c0 = ix0 - nx; c1 = ix1 - nx; r0 = iy0 - ny; r1 = iy1 - ny;
        for (y = 0; y < nh; y++) {
            uint8_t *d = np + (size_t)y * nw;
            if (y < r0 || y >= r1) { memset(d, 0, (size_t)nw); continue; }
            if (c0 > 0) memset(d, 0, (size_t)c0);
            memcpy(d + c0, S->pix + (size_t)(y - oy) * ow + (c0 - ox), (size_t)(c1 - c0));
            if (c1 < nw) memset(d + c1, 0, (size_t)(nw - c1));
        }
        free(S->pix);
        S->pix = np;
        S->x = nx; S->y = ny; S->w = nw; S->h = nh;
        /* the rest drawn: the rows above and below the old image, then its left and right of it (fg_draw_rect clears
         * again: the same 0s) */
        fg_draw_rect(S, j, je, 0, 0, nw, r0);
        fg_draw_rect(S, j, je, 0, r1, nw, nh);
        fg_draw_rect(S, j, je, 0, r0, c0, r1);
        fg_draw_rect(S, j, je, c1, r0, nw, r1);
        runs_place(S->pix, nw, nh, S->srow, S->runs, ox, oy, ow, oh, nsrow, &rs_tmp, &rs_cap);
        free(S->srow);
        S->srow = nsrow;
        {
            uint16_t *t = S->runs;
            uint32_t c = S->runcap;
            S->runs = rs_tmp; S->runcap = rs_cap;
            rs_tmp = t; rs_cap = c;
        }
        S->blk = (uint32_t (*)[BLK_N])xrealloc(S->blk, sizeof(uint32_t) * BLK_N * (size_t)(nh / 8 + 1));
        blk_from_runs(S->srow, S->runs, S->w, S->h, S->blk, S->h / 8 + 1, &S->nbr);
    }
    S->tcx = ax; S->tcy = ay; S->tcw = aw; S->tch = ah;
    fg_gen++;
    fg_gen_frame = g_frame;
    g_st_fgslides++;
    if (getenv("UT_TCCHECK")) {
        /* (test) against a build at the new place */
        size_t N = (size_t)S->w * S->h;
        uint8_t *sv = (uint8_t *)xmalloc(N);
        uint32_t *ss = (uint32_t *)xmalloc(sizeof(uint32_t) * (size_t)(S->h + 1)), nr = S->srow[S->h];
        uint16_t *sr = (uint16_t *)xmalloc(sizeof(uint16_t) * 2 * (nr + 1));
        uint32_t (*sb)[BLK_N] = (uint32_t (*)[BLK_N])xmalloc(sizeof(uint32_t) * BLK_N * (size_t)(S->h / 8 + 1));
        int bad = 0;
        memcpy(sv, S->pix, N);
        memcpy(ss, S->srow, sizeof(uint32_t) * (size_t)(S->h + 1));
        memcpy(sr, S->runs, sizeof(uint16_t) * 2 * nr);
        memcpy(sb, S->blk, sizeof(uint32_t) * BLK_N * (size_t)(S->h / 8 + 1));
        fg_draw_rect(S, j, je, 0, 0, S->w, S->h);
        fg_spans(S);
        if (memcmp(sv, S->pix, N)) bad |= 1;
        if (memcmp(ss, S->srow, sizeof(uint32_t) * (size_t)(S->h + 1))) bad |= 2;
        else if (memcmp(sr, S->runs, sizeof(uint16_t) * 2 * nr)) bad |= 4;
        if (memcmp(sb, S->blk, sizeof(uint32_t) * BLK_N * (size_t)(S->h / 8 + 1))) bad |= 8;
        fprintf(stderr, "[fgcheck] frame %u: group %d moved to %d,%d (%dx%d): %s %d\n", (unsigned)g_frame, j, S->x, S->y, S->w, S->h, bad ? "DIFFERENT" : "same", bad);
        free(sv); free(ss); free(sr); free(sb);
    }
    return S;
}
/* draws tiles [j, end of their depth group) from a layer if one is (or can be) made for the area (ax, ay, aw, ah)
 * (the tile cache's, or fg_area's); returns the index after the group, or j when the group should be drawn tile by
 * tile */
static int fg_group(int j, int vx, int vy, int vw, int vh, int ax, int ay, int aw, int ah) {
    const RTile *t0 = &R.tiles[j];
    int i, je, best = -1, inarea = 0;
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    FgLayer *L = NULL;
    if (R.index == fg_disabled_room) return j;
    for (i = 0; i < NFG; i++)
        if (fg[i].used && fg[i].j0 == j && fg[i].room == R.index && fg[i].epoch == g_tile_epoch && fg[i].tiles == R.tiles &&
            fg[i].tcx == ax && fg[i].tcy == ay && fg[i].tcw == aw && fg[i].tch == ah && fg[i].j1 <= R.ntiles) {
            L = &fg[i];
            break;
        }
    if (!L) {
        if (fgd_declined(j, ax, ay, aw, ah)) return j;
        /* (fgd_declined's reset - another room, area, tile set - holds for these too) */
        if (fgm_gen != fg_gen || fgm_n != R.ntiles || fgd_bits_fresh) { fgm_reset(); fgd_bits_fresh = 0; }
        if ((fgm_bits[j >> 3] >> (j & 7)) & 1) { if (getenv("UT_FGDBG") && getenv("UT_FGDBG")[0] == '2') fprintf(stderr, "fg %u: group %d memo\n", (unsigned)g_frame, j); return j; }
        /* the group, whether all of it qualifies, and its extent inside the area (tiles at unit scale on whole
         * pixels - tiles_int's boxes - in integers, opaque ones by the alpha's bits: the x87 sums for each of a
         * group's ~700 tiles cost a 386 ~10 ms whenever the area moved) */
        {
            int bx0 = 1 << 30, by0 = 1 << 30, bx1 = -(1 << 30), by1 = -(1 << 30), any = 0;
            tiles_int();
            for (je = j; je < R.ntiles && R.tiles[je].depth == t0->depth; je++) {
                const RTile *t = &R.tiles[je];
                int a256;
                if (!t->visible) continue;
                if ((t->color & 0xFFFFFF) != 0xFFFFFF || (!ti[je].box && (t->scx != 1 || t->scy != 1))) {
                    fgd_bits[j >> 3] |= (uint8_t)(1 << (j & 7));
                    return j;
                }
                if (DBL_HI(&t->alpha) != 0x3FF00000u || DBL_LO(&t->alpha)) {
                    a256 = (int)(t->alpha * 256 + 0.5);
                    if (t->alpha <= 1.0 / 64) continue;            /* draws nothing either way */
                    if (!(a256 >= 252 || !g_alphablend)) { fgd_bits[j >> 3] |= (uint8_t)(1 << (j & 7)); return j; }
                }
                if (ti[je].box) {
                    const TileI *q = &ti[je];
                    if (q->x0 >= ax + aw || q->y0 >= ay + ah || q->x1 <= ax || q->y1 <= ay) continue;
                    inarea++;
                    any = 1;
                    if (q->x0 < bx0) bx0 = q->x0;
                    if (q->y0 < by0) by0 = q->y0;
                    if (q->x1 > bx1) bx1 = q->x1;
                    if (q->y1 > by1) by1 = q->y1;
                    continue;
                }
                if (t->x >= ax + aw || t->y >= ay + ah || t->x + t->w <= ax || t->y + t->h <= ay) continue;
                inarea++;
                if (t->x < x0) x0 = t->x;
                if (t->y < y0) y0 = t->y;
                if (t->x + t->w > x1) x1 = t->x + t->w;
                if (t->y + t->h > y1) y1 = t->y + t->h;
            }
            if (any) {
                if (bx0 < x0) x0 = bx0;
                if (by0 < y0) y0 = by0;
                if (bx1 > x1) x1 = bx1;
                if (by1 > y1) y1 = by1;
            }
        }
        if (inarea < 4) { fgd_bits[j >> 3] |= (uint8_t)(1 << (j & 7)); return j; }   /* not worth a layer */
        if ((L = fg_slide(j, je, ax, ay, aw, ah, x0, y0, x1, y1)) != NULL) goto have_layer;
        {
            /* keep all layers under ~600 KB: a slow PC's memory is better spent on graphics */
            size_t tot = 0, want = (size_t)(ceil(x1) - floor(x0) + 2) * (size_t)(ceil(y1) - floor(y0) + 2);
            for (i = 0; i < NFG; i++) if (fg[i].used) tot += (size_t)fg[i].w * fg[i].h;
            size_t cap = gfx_budget_bytes() < 3u * 1024 * 1024 ? fg_low_cap(tot + want) : 600 * 1024;
            if (want > 640 * 480) want = 640 * 480;
            if (tot + want > cap) {
                /* other areas' layers go first, least recently used first, as far as needed (the area moves with the
                 * tile cache: those of the last area or two take the memory); else the least recently used slot's
                 * memory if that makes room; else draw live */
                int lr = -1;
                size_t other = 0;
                for (i = 0; i < NFG; i++)
                    if (fg[i].used && !(dr_rec && fg[i].fr == g_frame + 1) &&
                        !(fg[i].tcx == ax && fg[i].tcy == ay && fg[i].tcw == aw && fg[i].tch == ah))
                        other += (size_t)fg[i].w * fg[i].h;
                if (tot - other + want <= cap)
                    while (tot + want > cap) {
                        int k = -1;
                        for (i = 0; i < NFG; i++)
                            if (fg[i].used && !(dr_rec && fg[i].fr == g_frame + 1) &&
                                !(fg[i].tcx == ax && fg[i].tcy == ay && fg[i].tcw == aw && fg[i].tch == ah) &&
                                (k < 0 || fg[i].lru < fg[k].lru)) k = i;
                        if (k < 0) break;
                        tot -= (size_t)fg[k].w * fg[k].h;
                        fg[k].used = 0;
                        fg_gen++;
                        fg_gen_frame = g_frame;
                    }
                if (tot + want <= cap) goto fits;
                for (i = 0; i < NFG; i++) if (fg[i].used && (lr < 0 || fg[i].lru < fg[lr].lru)) lr = i;
                if (lr < 0 || tot - (size_t)fg[lr].w * fg[lr].h + want > cap ||
                    (dr_rec && fg[lr].fr == g_frame + 1)) {   /* (dr.c draws that one later this frame: kept) */
                    /* (remembered when it was so in the last frame too: right after the area changed, which old
                     * layer is the least recently used one changes from one frame to the next - the group may get one
                     * then) */
                    if (fgm_again(j) && !getenv("UT_FGNOMEMO")) fgm_bits[j >> 3] |= (uint8_t)(1 << (j & 7));
                    if (getenv("UT_FGDBG")) fprintf(stderr, "fg %u: group %d rejected (lr %d fr %u tot %u want %u cap %u) memo %d\n", (unsigned)g_frame, j, lr, lr >= 0 ? (unsigned)fg[lr].fr : 0, (unsigned)tot, (unsigned)want, (unsigned)cap, g_frame - fg_gen_frame >= 2);
                    return j;
                }
                fg[lr].used = 0;
                fg_gen++;
                fg_gen_frame = g_frame;
            }
        fits:;
        }
        if (g_frame - fg_window > 30) { fg_window = g_frame; fg_builds = 0; }
        if (++fg_builds > 8) {
            dbg("[fgtiles] disabled in room %s", G.room[R.index].name->s);
            fg_disabled_room = R.index;
            return j;
        }
        for (i = 0; i < NFG; i++) {
            if (dr_rec && fg[i].used && fg[i].fr == g_frame + 1) continue;   /* (dr.c draws it later this frame) */
            if (!fg[i].used || best < 0 || fg[i].lru < fg[best].lru) {
                best = i;
                if (!fg[i].used) break;
            }
        }
        if (best < 0) return j;
        L = &fg[best];
        if (getenv("UT_FGDBG")) fprintf(stderr, "fg %u: group %d built in slot %d (was used %d j0 %d)\n", (unsigned)g_frame, j, best, L->used, L->j0);
        L->used = 1;
        fg_gen++;
        fg_gen_frame = g_frame;
        L->room = R.index;
        L->j0 = j;
        L->j1 = je;
        L->epoch = g_tile_epoch;
        L->tiles = R.tiles;
        L->tcx = ax; L->tcy = ay; L->tcw = aw; L->tch = ah;
        /* integer area around the tiles (one pixel of slack), inside the area */
        L->x = (int)floor(x0) - 1;
        L->y = (int)floor(y0) - 1;
        if (L->x < ax) L->x = ax;
        if (L->y < ay) L->y = ay;
        L->w = (int)ceil(x1) + 1 - L->x;
        L->h = (int)ceil(y1) + 1 - L->y;
        if (L->x + L->w > ax + aw) L->w = ax + aw - L->x;
        if (L->y + L->h > ay + ah) L->h = ay + ah - L->y;
        L->pix = (uint8_t *)xrealloc(L->pix, (size_t)L->w * L->h);
        memset(L->pix, 0, (size_t)L->w * L->h);
        {
            Target save = T;
            double sx = g_xs, sy = g_ys, ox = g_xo, oy = g_yo;
            double svl = view_l, svt = view_t, svr = view_r, svb = view_b;
            T.pix = L->pix;
            T.w = L->w;
            T.h = L->h;
            gfx_set_transform(1, 1, -L->x, -L->y);
            view_l = L->x; view_t = L->y; view_r = L->x + L->w; view_b = L->y + L->h;
            for (i = j; i < je; i++) draw_tile(&R.tiles[i]);
            T = save;
            gfx_set_transform(sx, sy, ox, oy);
            view_l = svl; view_t = svt; view_r = svr; view_b = svb;
        }
        fg_spans(L);
        g_st_fgbuilds++;
    }
have_layer:
    L->lru = ++fg_clock;
    L->fr = g_frame + 1;
    g_st_fgdraws++;
    gfx_flush();
    {
        /* screen row r shows room row vy + r; screen column c shows room column vx + c */
        FgArg a;
        a.li = (int)(L - fg); a.vx = vx; a.vy = vy;
        a.ra = L->y - vy; a.rb = L->y + L->h - vy;
        a.sa = vx - L->x; a.sb = a.sa + vw;
        if (a.ra < 0) a.ra = 0;
        if (a.rb > vh) a.rb = vh;
        if (a.rb > T.h) a.rb = T.h;
        if (a.sa < 0) a.sa = 0;
        if (a.sb > L->w) a.sb = L->w;
        if (dr_rec && T.pix == g_screen.pix) {
            /* (what the layer's pixels are: its tiles.  Not where its image lies: the area always holds the view, so a
             * layer built again around another area shows the same pixels in view) */
            int key[5];
            key[0] = L->room; key[1] = L->j0; key[2] = L->j1; key[3] = (int)L->epoch; key[4] = (int)(intptr_t)L->tiles;
            if (a.sa < a.sb && a.ra < a.rb)
                dr_op_comp(DRC_FG, key, sizeof key, &a, sizeof a, L->x - vx + a.sa, a.ra, L->x - vx + a.sb, a.rb);
        } else fg_copy(&a);
    }
    return L->j1;
}

/* ---- the backgrounds' picture of a room without a tile cache (draw_layers below).  Hotland's rooms draw bg_hotlandrock
 * (40 x 40, tiled) every frame: 48 blits.  When one visible background covers the room with opaque pixels (tiled both
 * ways) and every visible one is a plain copy at a whole-number position (alpha 1, untinted, unscaled, not stretched,
 * not moving), the picture does not depend on the view or on what was there before: it is drawn once into a
 * room-sized image, with the same calls, and the view's part copied each frame.  Built only while the backgrounds
 * stayed as they were since the last frame (every change of one bumps g_bg_epoch). */
static uint8_t *rb_pix;
static size_t rb_cap;
static int rb_room = -1, rb_w, rb_h, rb_seen_room = -1;
static uint32_t rb_bepoch, rb_seen;
static int whole20(double v) { return fabs(v) < 1048576.0 && v == floor(v); }
static int rb_cacheable(void) {
    int i, cover = 0;
    for (i = 0; i < 8; i++) {
        int bi = R.bg[i].index;
        Background *b;
        if (!R.bg[i].visible || R.bg[i].fg || bi < 0 || bi >= G.nbg) continue;
        b = &G.bg[bi];
        if (b->w <= 0 || b->h <= 0 || b->gfx < 0) continue;      /* draws nothing either way */
        if (R.bg[i].stretch || R.bg[i].hspeed != 0 || R.bg[i].vspeed != 0 || (R.bg[i].blend & 0xFFFFFF) != 0xFFFFFF) return 0;
        if (dbits(R.bg[i].xscale) != dbits(1.0) || dbits(R.bg[i].yscale) != dbits(1.0) || dbits(R.bg[i].alpha) != dbits(1.0))
            return 0;
        if (!whole20(R.bg[i].x) || !whole20(R.bg[i].y)) return 0;
        if (R.bg[i].htiled && R.bg[i].vtiled) {
            const Gfx *g = &G.gfx[b->gfx];
            if ((g->flags & 2) && !g->tx && !g->ty && g->w == b->w && g->h == b->h) cover = 1;
        }
    }
    return cover;
}
typedef struct { int vx, vy; } RbArg;
static void rb_copy(const RbArg *a) {
    { extern int g_lcell_on; extern void lcell_full(void); if (g_lcell_on && T.pix == g_screen.pix) lcell_full(); }
    int r, r0 = 0, r1 = T.h, c0 = 0, c1 = T.w;
    if (gc_mask) {
        int ra[20], rb2[20], nr = 0, k, lastcr = -1;
        PROF_PUSH(P_BG);
        for (r = r0; r < r1; r++) {
            int cr = (r + gc_mrow) >> 3;
            if (cr != lastcr) { lastcr = cr; nr = cr >= 0 && cr < 30 && gc_mask[cr] ? cells_runs(gc_mask[cr], ra, rb2) : 0; }
            for (k = 0; k < nr; k++) {
                int xa = ra[k] * 8, xb = rb2[k] * 8 < c1 ? rb2[k] * 8 : c1;
                if (xa < xb) copy_run(T.pix + r * T.w + xa, rb_pix + (size_t)(a->vy + r) * R.w + a->vx + xa, xb - xa);
            }
        }
        PROF_POP();
        return;
    }
    if (gc_on) { r0 = gc_y0; r1 = gc_y1; c0 = gc_x0; c1 = gc_x1; }
    PROF_PUSH(P_BG);
    for (r = r0; r < r1; r++) copy_run(T.pix + r * T.w + c0, rb_pix + (size_t)(a->vy + r) * R.w + a->vx + c0, c1 - c0);
    PROF_POP();
}
/* dr.c: a recorded layer copy, drawn again (after what is pending, as when it was recorded: each copy followed a
 * gfx_flush) */
void dr_comp_draw(int which, const void *arg) {
    gfx_flush();
    if (which == DRC_TC) tc_copy((const TcArg *)arg);
    else if (which == DRC_FG) fg_copy((const FgArg *)arg);
    else if (which == DRC_RB) rb_copy((const RbArg *)arg);
}
/* dr.c: the cells a recorded layer copy paints whole (the target: tw x th, its row 0 is frame row trow) */
static void cover_box(int c1, int t0, int t1, int trow, uint64_t *out) {
    int R, cb = c1 >> 3;
    uint64_t m = cb >= 64 ? ~0ull : ((1ull << cb) - 1);
    for (R = (trow + t0 + 7) >> 3; R < (trow + t1) >> 3 && R < 30; R++) out[R] |= m;
}
void dr_comp_cover(int which, const void *arg, int trow, int tw, int th, uint64_t *out) {
    if (which == DRC_TC) {
        const TcArg *a = (const TcArg *)arg;
        if (a->mode == 0) cover_box(a->w < tw ? a->w : tw, 0, a->h < th ? a->h : th, trow, out);   /* an opaque copy */
        else blk_cover((const uint32_t (*)[BLK_N])tc_blk, tc_nbr, a->vx - tc_x, a->vy - tc_y, 0, a->w, 0, a->h, trow, out);
    } else if (which == DRC_FG) {
        const FgArg *a = (const FgArg *)arg;
        const FgLayer *L = &fg[a->li];
        int ox = a->vx - L->x, oy = a->vy - L->y;
        if (L->blk) blk_cover((const uint32_t (*)[BLK_N])L->blk, L->nbr, ox, oy, a->sa - ox, a->sb - ox, a->ra, a->rb, trow, out);
    } else if (which == DRC_RB) cover_box(tw, 0, th, trow, out);
}
/* 1 when the view's background picture has been copied to the frame; 0: draw it as usual */
static int rb_draw(void) {
    int stable = rb_seen_room == R.index && rb_seen == g_bg_epoch, r, vx = (int)view_l, vy = (int)view_t;
    rb_seen_room = R.index;
    rb_seen = g_bg_epoch;
    if (!(rb_room == R.index && rb_bepoch == g_bg_epoch && rb_w == R.w && rb_h == R.h)) {
        size_t need = (size_t)R.w * R.h;
        if (rb_pix && rb_room != R.index) {
            /* another room: the image goes back to malloc (graphics take the memory) until one is made here */
            free(rb_pix);
            rb_pix = NULL;
            rb_cap = 0;
            rb_room = -1;
        }
        if (!stable || need > (gfx_budget_bytes() < 3u * 1024 * 1024 ? 80u * 1024 : 320u * 1024) || !rb_cacheable()) return 0;
        if (rb_cap < need) {
            rb_pix = (uint8_t *)xrealloc(rb_pix, need);
            rb_cap = need;
        }
        gfx_flush();
        memset(rb_pix, 0, need);
        {
            Target save = T;
            double sx = g_xs, sy = g_ys, ox = g_xo, oy = g_yo;
            double svl = view_l, svt = view_t, svr = view_r, svb = view_b;
            int i;
            T.pix = rb_pix;
            T.w = R.w;
            T.h = R.h;
            gfx_set_transform(1, 1, 0, 0);
            view_l = 0; view_t = 0; view_r = R.w; view_b = R.h;
            if (R.draw_bgcolor && !bg_covers_view()) prim_rect(view_l, view_t, view_r, view_b, R.bgcolor, 1, 0);
            for (i = 0; i < 8; i++)
                if (R.bg[i].visible && !R.bg[i].fg) draw_room_bg(i);
            gfx_flush();
            T = save;
            gfx_set_transform(sx, sy, ox, oy);
            view_l = svl; view_t = svt; view_r = svr; view_b = svb;
        }
        rb_room = R.index;
        rb_bepoch = g_bg_epoch;
        rb_w = R.w;
        rb_h = R.h;
    }
    gfx_flush();
    {
        RbArg a;
        a.vx = vx; a.vy = vy;
        if (dr_rec && T.pix == g_screen.pix) {
            int key[4];
            key[0] = rb_room; key[1] = (int)rb_bepoch; key[2] = rb_w; key[3] = rb_h;
            dr_op_comp(DRC_RB, key, sizeof key, &a, sizeof a, 0, 0, T.w, T.h);
        } else rb_copy(&a);
    }
    (void)r;
    return 1;
}

extern int g_null_render;
/* the Flowey fight's vine attack (ffast.c): what was held back while the body was drawn */
static void ffast_post(void) {
    extern int ffast_post_ontop(const Instance *in);
    Instance **p;
    int k, n = ffast_post_take(&p);
    ffast_post_begin();
    for (k = 0; k < n; k++)
        if (!p[k]->marked && p[k]->active && p[k]->visible && !ffast_post_ontop(p[k])) draw_instance(p[k]);
    ffast_post_end();                                 /* (the lines, then the layers in front of them back on top) */
    for (k = 0; k < n; k++)                           /* (Plain: the flytrap and the blasts, on top - ffast.c) */
        if (!p[k]->marked && p[k]->active && p[k]->visible && ffast_post_ontop(p[k])) draw_instance(p[k]);
}
static void draw_layers(void) {
    int i, j;
    if (g_null_render) {
        /* skipped frame: only the Draw events run (in depth order) for their game-logic side effects
         * (the last Flowey fight, g_ffast_on: an instance without one would only draw its sprite,
         * nothing on a skipped frame: its 25 eye shots are passed over) */
        for (i = 0; i < dln; i++) {
            Instance *in = dl[i];
            if (!in->marked && in->active && in->visible &&
                (!g_ffast_on || ((unsigned)in->obj < (unsigned)G.nobj && ((G.obj[in->obj].evmask[0] >> EV_DRAW) & 1))))
                draw_instance(in);
        }
        return;
    }

    /* fast path: unscaled, pixel-aligned view covering the whole screen -> cache static layers */
    if (g_xs == 1 && g_ys == 1 && g_xo == floor(g_xo) && g_yo == floor(g_yo) && g_screen.pix == T.pix &&
        (int)(view_r - view_l) == T.w && (int)(view_b - view_t) == T.h && R.w >= T.w && R.h >= T.h) {
        double dmax = -1e30;
        int k, ncache, mode;
        for (k = 0; k < dln; k++)
            if (!dl[k]->marked && dl[k]->active && dl[k]->visible) { dmax = dl[k]->depth; break; }
        if (UT_FIXED_PATHS) tiles_int();
        {
            /* the tiles deeper than the deepest instance: last frame's count while the tiles (pointer, count,
             * epoch, room: every change of a tile bumps the epoch) and that depth's bits are the same; else a pass
             * over the tiles (tundra_town: ~2700, a 387 comparison each, 3.7 ms a frame on the 386DX-40) */
            static const RTile *nc_ptr;
            static int nc_n = -1, nc_room = -2, nc_val;
            static uint32_t nc_epoch;
            static uint64_t nc_dmax;
            uint64_t db = dbits(dmax);
            if (nc_ptr == R.tiles && nc_n == R.ntiles && nc_epoch == g_tile_epoch && nc_room == R.index && nc_dmax == db)
                ncache = nc_val;
            else {
                if (!UT_FIXED_PATHS || ti_nan || dnan(dmax))
                    for (ncache = 0; ncache < R.ntiles && R.tiles[ncache].depth > dmax; ncache++) ;
                else {
                    uint64_t km = dkey(dmax);
                    for (ncache = 0; ncache < R.ntiles && ti[ncache].key > km; ncache++) ;
                }
                nc_ptr = R.tiles; nc_n = R.ntiles; nc_epoch = g_tile_epoch; nc_room = R.index; nc_dmax = db; nc_val = ncache;
            }
        }
        if (ncache > 8 && tile_cache_prepare(ncache, (int)view_l, (int)view_t, T.w, T.h, &mode)) {
            int jg = -1;   /* start of the current depth group, so a group is offered once */
            j = ncache;
            i = 0;
            while (i < dln || j < R.ntiles) {
                if (j < R.ntiles && (i >= dln || tile_first(j, dl[i]))) {
                    if (jg < 0 || R.tiles[j].depth != R.tiles[jg].depth) {
                        int jn;
                        jg = j;
                        jn = fg_group(j, (int)view_l, (int)view_t, T.w, T.h, tc_x, tc_y, tc_w, tc_h);
                        if (jn != j) { j = jn; continue; }
                    }
                    draw_tile(&R.tiles[j]);
                    j++;
                } else {
                    Instance *in = dl[i++];
                    if (!in->marked && in->active && in->visible) draw_instance(in);
                    else if (j < R.ntiles) i = skip_hidden(i, j);
                }
            }
            for (i = 0; i < 8; i++)
                if (R.bg[i].visible && R.bg[i].fg) draw_room_bg(i);
            return;
        }
        /* No tile cache: an instance is as deep as the tiles (Hotland's and the Core's rock backgrounds, drawn behind
         * every tile; 100-290 tiles a frame drawn one by one).  In a room no bigger than one layer area (640 x 480) the
         * room is the area, so the layers of the tile groups in front (fg_group) never move; built only while the
         * tiles stayed as they were since the last frame (a room that shifts a layer every frame keeps drawing it
         * live).  The order and the pixels are those of the loop below. */
        if (!g_ffast_active && g_tile_cache && R.w <= 640 && R.h <= 480 && (int)view_l >= 0 && (int)view_t >= 0 &&
            (int)view_l + T.w <= R.w && (int)view_t + T.h <= R.h) {
            static int fa_room = -1;
            static uint32_t fa_epoch;
            int jg = -1, stable = fa_room == R.index && fa_epoch == g_tile_epoch;
            fa_room = R.index;
            fa_epoch = g_tile_epoch;
            if (!rb_draw()) {
                if (R.draw_bgcolor && !bg_covers_view()) prim_rect(view_l, view_t, view_r, view_b, R.bgcolor, 1, 0);
                for (i = 0; i < 8; i++)
                    if (R.bg[i].visible && !R.bg[i].fg) draw_room_bg(i);
            }
            i = 0;
            j = 0;
            while (i < dln || j < R.ntiles) {
                if (j < R.ntiles && (i >= dln || tile_first(j, dl[i]))) {
                    if (stable && (jg < 0 || R.tiles[j].depth != R.tiles[jg].depth)) {
                        int jn;
                        jg = j;
                        jn = fg_group(j, (int)view_l, (int)view_t, T.w, T.h, 0, 0, R.w, R.h);
                        if (jn != j) { j = jn; continue; }
                    }
                    draw_tile(&R.tiles[j]);
                    j++;
                } else {
                    Instance *in = dl[i++];
                    if (!in->marked && in->active && in->visible) draw_instance(in);
                    else if (j < R.ntiles) i = skip_hidden(i, j);
                }
            }
            for (i = 0; i < 8; i++)
                if (R.bg[i].visible && R.bg[i].fg) draw_room_bg(i);
            return;
        }
    }
    if (R.draw_bgcolor && !bg_covers_view()) prim_rect(view_l, view_t, view_r, view_b, R.bgcolor, 1, 0);
    for (i = 0; i < 8; i++)
        if (R.bg[i].visible && !R.bg[i].fg) draw_room_bg(i);
    i = 0;
    j = 0;
    if (g_ffast_active) ffast_bg_begin(dl, dln);     /* the Flowey fight's body drawn every few frames (ffast.c) */
    while (i < dln || j < R.ntiles) {
        if (j < R.ntiles && (i >= dln || tile_first(j, dl[i]))) {
            if (g_ffast_active) { ffast_bg_barrier(); if (ffast_post_due()) ffast_post(); }
            draw_tile(&R.tiles[j]);
            j++;
        } else {
            Instance *in = dl[i++];
            if (!in->marked && in->active && in->visible) {
                int bg = g_ffast_active ? ffast_bg_before(in) : 0;
                if (bg != 2 && g_ffast_active && ffast_post_due()) ffast_post();   /* (the run has just ended) */
                if (bg == 1) {
                    g_null_render = 1;
                    draw_instance(in);
                    g_null_render = 0;
                } else if (bg == 2) ;                                 /* a vine: drawn after the body */
                else if (bg == 3) {
                    g_ffast_capture = 1;                              /* a vine's warning: its lines after the body */
                    draw_instance(in);
                    g_ffast_capture = 0;
                } else if (!quick_inst(in)) draw_instance(in);
            } else if (j < R.ntiles) i = skip_hidden(i, j);
        }
    }
    if (g_ffast_active) { ffast_bg_barrier(); if (ffast_post_due()) ffast_post(); }
    for (i = 0; i < 8; i++)
        if (R.bg[i].visible && R.bg[i].fg) draw_room_bg(i);
}

static void set_gui_transform(void) { gfx_set_transform(fbscale, fbscale, 0, w200_yoff()); }

int g_lowres_room;
int g_lores_all;   /* render every room at 320x240 (slow machines) */
int g_pic_want, g_pic_xo, g_pic_yo, g_pic_ok;   /* the scroll hint for plat_dos.c (game_draw) */
int g_show_bbox;
static void debug_bboxes(void) {
    Instance *in;
    for (in = g_inst_first; in; in = in->next) {
        BBox b;
        if (in->marked || !in->active || !inst_bbox(in, &b)) continue;
        prim_rect(b.l, b.t, b.r, b.b, in->solid ? 0x0000FF : 0x00FF00, 1, 1);
    }
}

static void game_draw_body(void);
void game_draw(void) {
    PROF_PUSH(P_DRAWMISC);
    game_draw_body();
    g_flowey_half_draw = 0;    /* the F1 menu draws at full height between game frames */
    PROF_POP();
}
static void game_draw_body(void) {
    int lowres = 0, v, native_lo;
    {
        /* (natives.c / vm.c: a still writer's motion read as 0 lasts for its own Draw event only - put back here too) */
        extern Instance *g_wr_still_inst;
        extern void vm_still_motion(int on);
        if (g_wr_still_inst) { g_wr_still_inst = NULL; vm_still_motion(0); }
    }
    int ww = G.win_w > 0 ? G.win_w : 640;
    if (!g_hires_all && R.views_enabled) {
        for (v = 0; v < 8; v++)
            if (R.view[v].visible && R.view[v].w > 0) {
                if ((double)R.view[v].pw / R.view[v].w >= 1.99) lowres = 1;
                break;
            }
    }
    native_lo = lowres;       /* a 320x240 room (its views are scaled 2x): nothing is lost at 320 */
    if (g_lores_all) lowres = 1;
    {
        /* "486 full" (rooms at 320x240, the rest at 640x480) with the Flowey fight's reduced picture chosen (Fast or
         * Lite, floweyfast=on|lite|low): the fight is drawn at 320x240 too and doubled, as the rooms are - the reduced
         * picture is made for 320x240, and a Pentium 100 drew the exact fight at 640x480 at ~5 frames a second (rig,
         * 2026-11-28).  "Pentium (all 640x480)" and floweyfast=off keep the exact fight. */
        extern int g_flowey_fast;
        extern int ffast_fight_room(void);
        if (!lowres && !g_hires_all && g_flowey_fast > 0 && ffast_fight_room()) lowres = 1;
    }
    g_lowres_room = lowres;
    {
        /* sharp text: a 640x480 room drawn at 320x240 keeps its text for a 640x480 screen (not in
         * the Flowey fight's reduced picture, ffast.c: there the screen stays 320x240) */
        extern int g_sharp_text, g_thin_text;
        extern int plat_sharp_possible(void);
        int ff = ffast_frame(lowres, native_lo);
        if (!g_null_render) gfx_sharp_begin(g_sharp_text && !g_thin_text && lowres && !native_lo && !ff && plat_sharp_possible());
    }
    gfx_select_screen(lowres ? 320 : 640, lowres ? 240 : 480);
    w200_begin(lowres, native_lo, gfx_sharp_frame());   /* 320x200 modes: may cut the screen target to the rows shown */
    fbscale = (double)g_screen.w / ww;
    dr_frame_begin();                                   /* dr.c: the frame recorded, drawn at its end */
    {
        /* skip the clear when the room's background colour fill will cover the whole screen */
        int covered = 0;
        if (R.draw_bgcolor) {
            if (!R.views_enabled) covered = 1;
            else
                for (v = 0; v < 8; v++)
                    if (R.view[v].visible && R.view[v].px <= 0 && R.view[v].py <= 0 && R.view[v].pw >= ww &&
                        R.view[v].ph >= (G.win_h > 0 ? G.win_h : 480)) covered = 1;
        }
        if (!covered && !g_null_render) {
            if (dr_rec) dr_op_fill(rgb_index(0, 0, 0));
            else {
                PROF_PUSH(P_CLEAR);
                memset(g_screen.pix, rgb_index(0, 0, 0), (size_t)g_screen.w * g_screen.h);
                PROF_POP();
            }
        }
    }
    PROF_PUSH(P_LIST);
    build_list();
    PROF_POP();
    set_gui_transform();
    run_draw_event(EV_PRE_DRAW);
    if (R.views_enabled) {
        for (v = 0; v < 8; v++) {
            double s, sy;
            if (!R.view[v].visible || R.view[v].w <= 0 || R.view[v].h <= 0) continue;
            s = (double)R.view[v].pw / R.view[v].w * fbscale;
            sy = (double)R.view[v].ph / R.view[v].h * fbscale;
            if (__builtin_expect(g_flite_vis != NULL, 0) && g_ffast_active && R.view[v].x >= -8 && R.view[v].x <= 8 &&
                R.view[v].y >= -8 && R.view[v].y <= 8)
                /* Lite's Flowey fight: the view's shake after a hit (obj_vsflowey_shaker, a few pixels for a few steps) is
                 * not drawn - the whole screen would be sent again each time (the game is the same: only the picture) */
                gfx_set_transform(s, sy, R.view[v].px * fbscale, R.view[v].py * fbscale + w200_yoff());
            else
            gfx_set_transform(s, sy, R.view[v].px * fbscale - R.view[v].x * s,
                              R.view[v].py * fbscale - R.view[v].y * sy + w200_yoff());
            view_l = R.view[v].x;
            view_t = R.view[v].y;
            view_r = R.view[v].x + R.view[v].w;
            view_b = R.view[v].y + R.view[v].h;
            if (w200_cut()) {
                /* only the rows of the cut target are drawn (a 1:1 view: rows are room units) */
                view_t = R.view[v].y - w200_yoff();
                view_b = view_t + g_screen.h;
            }
            g_view_current = v;
            dr_view();
            draw_layers();
            if (g_show_bbox) debug_bboxes();
        }
    } else {
        gfx_set_transform(fbscale, fbscale, 0, 0);
        view_l = 0;
        view_t = 0;
        view_r = ww;
        view_b = G.win_h > 0 ? G.win_h : 480;
        if (view_r < R.w) view_r = R.w;
        if (view_b < R.h) view_b = R.h;
        g_view_current = 0;
        draw_layers();
    }
    if (g_pic_want) {
        /* where room point (0,0) of the first view lands on the frame (a hint for plat_dos.c's scrolling mode Y:
         * how far the picture moved; only used to guess, the screen copy still compares every row) */
        g_pic_ok = 0;
        if (R.views_enabled)
            for (v = 0; v < 8; v++)
                if (R.view[v].visible && R.view[v].w > 0 && R.view[v].h > 0) {
                    double s = (double)R.view[v].pw / R.view[v].w * fbscale;
                    double ox = R.view[v].px * fbscale - R.view[v].x * s, oy = R.view[v].py * fbscale - R.view[v].y * s;
                    if (ox > -1e6 && ox < 1e6 && oy > -1e6 && oy < 1e6) {
                        g_pic_xo = (int)floor(ox);
                        g_pic_yo = (int)floor(oy);
                        g_pic_ok = 1;
                    }
                    break;
                }
    }
    set_gui_transform();
    run_draw_event(EV_POST_DRAW);
    run_draw_event(EV_DRAW_GUI_BEGIN);
    run_draw_event(EV_DRAW_GUI);
    run_draw_event(EV_DRAW_GUI_END);
    g_view_current = 0;
    gfx_flush();
    {
        /* (the last still writer's motion back to the plain reads: natives.c) */
        extern Instance *g_wr_still_inst;
        extern void vm_still_motion(int on);
        if (g_wr_still_inst) { g_wr_still_inst = NULL; vm_still_motion(0); }
    }
    dr_frame_end();
    if (!g_null_render) { extern void ffast_lcell_end(void); ffast_lcell_end(); }
    w200_end_draw();
    /* leave a sane transform for code that draws outside the draw events */
    if (R.views_enabled && R.view[0].visible && R.view[0].w > 0) {
        double s = (double)R.view[0].pw / R.view[0].w * fbscale;
        gfx_set_transform(s, s, R.view[0].px * fbscale - R.view[0].x * s, R.view[0].py * fbscale - R.view[0].y * s);
    }
    if (!g_null_render) gfx_frame_tick();
}
