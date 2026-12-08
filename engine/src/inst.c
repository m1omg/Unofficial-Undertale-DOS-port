/* Instances: creation/destruction, lookup, event dispatch */
#include "gm.h"
#include "fdsincos.h"

Instance *g_inst_first, *g_inst_last;
int g_inst_count;
int g_next_inst_id = 200000;
static uint32_t serial_ctr;

#define HBUCKETS 1024
static Instance *hash_tab[HBUCKETS];

static void hash_add(Instance *in) {
    int h = in->id & (HBUCKETS - 1);
    in->hnext = hash_tab[h];
    hash_tab[h] = in;
}
static void hash_del(Instance *in) {
    Instance **pp = &hash_tab[in->id & (HBUCKETS - 1)];
    while (*pp) {
        if (*pp == in) { *pp = in->hnext; return; }
        pp = &(*pp)->hnext;
    }
}
Instance *inst_by_id(int id) {
    Instance *in = hash_tab[id & (HBUCKETS - 1)];
    while (in) {
        if (in->id == id) return (in->marked || !in->active) ? NULL : in;
        in = in->hnext;
    }
    return NULL;
}
static Instance *inst_by_id_any(int id) {
    Instance *in = hash_tab[id & (HBUCKETS - 1)];
    while (in) {
        if (in->id == id && !in->marked) return in;
        in = in->hnext;
    }
    return NULL;
}

int obj_is_a(int obj, int anc) {
    int guard = 0;
    while (obj >= 0 && obj < G.nobj && guard++ < 64) {
        if (obj == anc) return 1;
        obj = G.obj[obj].parent;
    }
    return 0;
}

/* Objects with at least one instance ("live").  Rooms hold instances of a few dozen objects out
 * of thousands, so everything that used to walk object tables walks these lists instead:
 * g_live_pre, sorted by preorder number (the order instance lists are collected in), and one
 * list per kind of event a step runs, sorted by object index (the order events run in). */
int *g_live_pre;
int g_nlive;
LiveList g_live_ev[LC_COUNT];
void inst_init(void) {
    int k;
    g_live_pre = (int *)xmalloc(sizeof(int) * (G.nobj + 1));
    g_nlive = 0;
    for (k = 0; k < LC_COUNT; k++) {
        g_live_ev[k].obj = NULL;
        g_live_ev[k].n = 0;
    }
}
static inline int obj_has_slot(const Object *o, int slot) { return (o->evmask[slot >> 5] >> (slot & 31)) & 1; }
static int obj_has_event_kind(const Object *o, int k) {
    switch (k) {
    case LC_STEP_BEGIN: return obj_has_slot(o, EV_STEP_BEGIN);
    case LC_STEP: return obj_has_slot(o, EV_STEP);
    case LC_STEP_END: return obj_has_slot(o, EV_STEP_END);
    case LC_KEY: return o->nsub[SUB_KEY] > 0;
    case LC_KEY_PRESS: return o->nsub[SUB_KEY_PRESS] > 0;
    case LC_KEY_RELEASE: return o->nsub[SUB_KEY_RELEASE] > 0;
    case LC_OUTSIDE: return obj_has_slot(o, EV_OTHER(OTHER_OUTSIDE));
    default: return o->nsub[SUB_COLLISION] > 0;
    }
}
/* first position in g_live_pre whose preorder number is >= pre */
static int live_pre_lower(int pre) {
    int lo = 0, hi = g_nlive;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (G.obj[g_live_pre[mid]].pre < pre) lo = mid + 1; else hi = mid;
    }
    return lo;
}
static void live_add(int obj) {
    int i, k, pre = G.obj[obj].pre;
    for (i = g_nlive; i > 0 && G.obj[g_live_pre[i - 1]].pre > pre; i--) g_live_pre[i] = g_live_pre[i - 1];
    g_live_pre[i] = obj;
    g_nlive++;
    for (k = 0; k < LC_COUNT; k++) {
        LiveList *l = &g_live_ev[k];
        if (!obj_has_event_kind(&G.obj[obj], k)) continue;
        if (!(l->n & 31)) l->obj = (int *)xrealloc(l->obj, sizeof(int) * (l->n + 32));
        for (i = l->n; i > 0 && l->obj[i - 1] > obj; i--) l->obj[i] = l->obj[i - 1];
        l->obj[i] = obj;
        l->n++;
    }
}
static void live_del(int obj) {
    int i, k;
    for (i = 0; i < g_nlive && g_live_pre[i] != obj; i++) ;
    if (i == g_nlive) return;
    for (; i < g_nlive - 1; i++) g_live_pre[i] = g_live_pre[i + 1];
    g_nlive--;
    for (k = 0; k < LC_COUNT; k++) {
        LiveList *l = &g_live_ev[k];
        for (i = 0; i < l->n && l->obj[i] != obj; i++) ;
        if (i == l->n) continue;
        for (; i < l->n - 1; i++) l->obj[i] = l->obj[i + 1];
        l->n--;
    }
}

static void obj_list_add(Instance *in) {
    Object *o = &G.obj[in->obj];
    in->onext = NULL;
    in->oprev = o->last;
    if (o->last) o->last->onext = in; else o->first = in;
    o->last = in;
    if (!o->count++) live_add(in->obj);
}
static void obj_list_del(Instance *in) {
    Object *o = &G.obj[in->obj];
    if (in->oprev) in->oprev->onext = in->onext; else o->first = in->onext;
    if (in->onext) in->onext->oprev = in->oprev; else o->last = in->oprev;
    in->onext = in->oprev = NULL;
    if (!--o->count) live_del(in->obj);
}

Handler *obj_handler_find(const Object *o, int slot) {
    const uint32_t *e;
    int n;
    for (e = o->ev, n = o->nev; n; n--, e++)
        if ((int)(*e >> 24) == slot) return &G.handlers[*e & 0xFFFFFF];
    return NULL;
}
Handler *find_sub_handler(int obj, int kind, int sub) {
    const Object *o;
    const SubEv *l;
    int n, j;
    if (obj < 0 || obj >= G.nobj) return NULL;
    o = &G.obj[obj];
    l = o->sub[kind];
    n = o->nsub[kind];
    for (j = 0; j < n; j++) if (l[j].sub == sub) return &G.handlers[l[j].h];
    return NULL;
}

/* -objprof (test): time of each object's events (outermost call only), drawn and skipped frames apart */
int g_objprof;
static int op_depth;
/* [object][step / draw / other events][skipped frame], in plat_ticks_us units (small: 48 bytes an object,
 * the 8 MB machine must not page) */
static uint32_t (*op_tab)[3][2];
static uint32_t (*op_cnt)[3][2];
static int op_cls(int slot) { return slot >= EV_STEP_BEGIN && slot <= EV_STEP_END ? 0 : slot >= EV_DRAW && slot <= EV_DRAW_GUI_END ? 1 : 2; }
uint32_t plat_ticks_us(void);
/* vm.c vm_run_event: the events run for a list of instances at once (step events) */
int objprof_begin(void) { if (!g_objprof || op_depth) return 0; op_depth = 1; return 1; }
void objprof_end(int obj, int slot, uint32_t t0, int n) {
    extern int g_null_render;
    if (!op_tab) { op_tab = xcalloc((size_t)G.nobj, sizeof(*op_tab)); op_cnt = xcalloc((size_t)G.nobj, sizeof(*op_cnt)); }
    op_depth = 0;
    if ((unsigned)obj >= (unsigned)G.nobj) return;
    op_tab[obj][op_cls(slot)][g_null_render != 0] += plat_ticks_us() - t0;
    op_cnt[obj][op_cls(slot)][g_null_render != 0] += (uint32_t)n;
}
void objprof_reset(void) { if (op_tab) { memset(op_tab, 0, sizeof(*op_tab) * G.nobj); memset(op_cnt, 0, sizeof(*op_cnt) * G.nobj); } }
/* event_perform_handler under -objprof (out of line: the common path stays as it was) */
static __attribute__((noinline, cold)) void objprof_perform(Instance *in, Instance *other, Handler *h) {
    extern int g_null_render;
    int so = g_event_obj, ss = g_event_slot, su = g_event_sub, i;
    uint32_t t0;
    if (!op_tab) { op_tab = xcalloc((size_t)G.nobj, sizeof(*op_tab)); op_cnt = xcalloc((size_t)G.nobj, sizeof(*op_cnt)); }
    t0 = plat_ticks_us();
    op_depth = 1;
    g_event_obj = h->obj;
    g_event_slot = h->slot;
    g_event_sub = h->sub;
    for (i = 0; i < h->n; i++) vm_run(handler_code(h, i), in, other, 0, NULL, NULL);
    op_depth = 0;
    op_tab[in->obj][op_cls(h->slot)][g_null_render != 0] += plat_ticks_us() - t0;
    op_cnt[in->obj][op_cls(h->slot)][g_null_render != 0]++;
    g_event_obj = so;
    g_event_slot = ss;
    g_event_sub = su;
}
void event_perform_handler(Instance *in, Instance *other, Handler *h) {
    int so = g_event_obj, ss = g_event_slot, su = g_event_sub, i;
    if (!h) return;
    if (g_objprof && !op_depth) { objprof_perform(in, other, h); return; }
    g_event_obj = h->obj;
    g_event_slot = h->slot;
    g_event_sub = h->sub;
    for (i = 0; i < h->n; i++) vm_run(handler_code(h, i), in, other, 0, NULL, NULL);
    g_event_obj = so;
    g_event_slot = ss;
    g_event_sub = su;
}
/* the 45 dearest: ms per frame (all frames of the window; drawn and skipped frames counted apart; step
 * and other events run outside drawing count as drawn) */
void objprof_report(unsigned frames, unsigned drawn) {
    uint32_t tps = 0;
    int k, o, s, d;
    extern uint32_t plat_ticks_per_s(void);
    if (!op_tab || !frames) return;
    tps = plat_ticks_per_s();
    printf("object events, ms per frame over %u frames (%u drawn):\n", frames, drawn);
    for (k = 0; k < 45; k++) {
        uint32_t best = 0; int bo = -1, bs = 0, bd = 0;
        for (o = 0; o < G.nobj; o++) for (s = 0; s < 3; s++) for (d = 0; d < 2; d++)
            if (op_tab[o][s][d] > best) { best = op_tab[o][s][d]; bo = o; bs = s; bd = d; }
        if (bo < 0) break;
        {
            unsigned nf = bd ? frames - drawn : drawn;
            unsigned long us100 = (unsigned long)((uint64_t)best * 100000u / tps);   /* ms * 100 */
            static const char *cn[3] = {"step ", "draw ", "other"};
            printf("  %-32s %s %s %6lu.%02lu ms total, %4lu.%02lu ms per %s frame, %u calls\n", G.obj[bo].name->s, cn[bs],
                   bd ? "skipped" : "drawn  ", us100 / 100, us100 % 100,
                   nf ? us100 / nf / 100 : 0ul, nf ? us100 / nf % 100 : 0ul, bd ? "skipped" : "drawn", (unsigned)op_cnt[bo][bs][bd]);
        }
        op_tab[bo][bs][bd] = 0;
    }
}

void event_perform(Instance *in, Instance *other, int slot, int sub) {
    Handler *h;
    if (!in) return;
    if (slot >= 0) h = obj_handler(in->obj, slot);
    else h = find_sub_handler(in->obj, -1 - slot, sub);
    if (h) event_perform_handler(in, other, h);
}

Instance *inst_create(int obj, double x, double y, int id, int do_create, Instance *creator) {
    Instance *in;
    Object *o;
    int i;
    if (obj < 0 || obj >= G.nobj) return NULL;
    o = &G.obj[obj];
    {   /* many instances in one frame (a monster's dust): the memory guard (main.c) every 32 */
        extern void mem_guard(void);
        static unsigned n_made;
        if (!(++n_made & 31)) mem_guard();
    }
    in = (Instance *)xcalloc(1, sizeof(Instance));
    varmap_init(&in->vars);
    in->id = id > 0 ? id : g_next_inst_id++;
    in->obj = obj;
    in->x = in->xprevious = in->xstart = x;
    in->y = in->yprevious = in->ystart = y;
    in->image_xscale = in->image_yscale = 1;
    in->image_alpha = 1;
    in->image_speed = 1;
    in->image_blend = 0xFFFFFF;
    in->gravity_direction = 270;
    in->sprite_index = o->sprite;
    in->mask_index = o->mask;
    in->visible = o->visible;
    in->solid = o->solid;
    in->persistent = o->persistent;
    in->depth = o->depth;
    in->active = 1;
    in->path_index = -1;
    in->path_scale = 1;
    in->path_endaction = 0;
    for (i = 0; i < 12; i++) in->alarm[i] = -1;
    in->serial = ++serial_ctr;
    in->prev = g_inst_last;
    if (g_inst_last) g_inst_last->next = in; else g_inst_first = in;
    g_inst_last = in;
    obj_list_add(in);
    hash_add(in);
    g_inst_count++;
    if (do_create) event_perform(in, creator ? creator : in, EV_CREATE, 0);
    return in;
}

void inst_destroy(Instance *in, int run_event) {
    if (!in || in->marked) return;
    if (run_event) event_perform(in, in, EV_DESTROY, 0);
    in->marked = 1;
}

/* free instances marked for destruction */
void inst_purge(void) {
    Instance *in = g_inst_first, *nx;
    while (in) {
        nx = in->next;
        if (in->marked) {
            if (in->prev) in->prev->next = in->next; else g_inst_first = in->next;
            if (in->next) in->next->prev = in->prev; else g_inst_last = in->prev;
            obj_list_del(in);
            hash_del(in);
            varmap_free(&in->vars);
            g_inst_count--;
            free(in);
        }
        in = nx;
    }
}

Instance *inst_resolve_first(int t) {
    if (t == -1) return g_self;
    if (t == -2) return g_other;
    if (t >= INST_ID_BASE) return inst_by_id(t);
    if (t == -3) {
        Instance *in;
        for (in = g_inst_first; in; in = in->next)
            if (!in->marked && in->active) return in;
        return NULL;
    }
    if (t >= 0 && t < G.nobj) {
        const Object *o = &G.obj[t];
        Instance *in;
        int k, post = o->post;
        if (o->pre == post) {           /* no child objects */
            for (in = o->first; in; in = in->onext)
                if (!in->marked && in->active) return in;
            return NULL;
        }
        for (k = live_pre_lower(o->pre); k < g_nlive; k++) {
            const Object *d = &G.obj[g_live_pre[k]];
            if (d->pre > post) break;
            for (in = d->first; in; in = in->onext)
                if (!in->marked && in->active) return in;
        }
    }
    return NULL;
}

/* small pool of reusable list buffers (avoids malloc per collision query / with).
 * The word before a buffer holds its pool slot (-1: plain malloc). */
#define LPOOL 24
static Instance **lp_buf[LPOOL];
static int lp_cap[LPOOL], lp_used[LPOOL];
static Instance **list_alloc(int n) {
    int i, best = -1;
    Instance **b;
    for (i = 0; i < LPOOL; i++)
        if (!lp_used[i] && lp_cap[i] >= n) { best = i; break; }
    if (best < 0)
        for (i = 0; i < LPOOL; i++)
            if (!lp_used[i]) {
                best = i;
                lp_cap[i] = n < 64 ? 64 : n * 2;
                b = lp_buf[i] ? lp_buf[i] - 1 : NULL;
                b = (Instance **)xrealloc(b, sizeof(Instance *) * (lp_cap[i] + 1));
                b[0] = (Instance *)(intptr_t)i;
                lp_buf[i] = b + 1;
                break;
            }
    if (best < 0) {
        b = (Instance **)xmalloc(sizeof(Instance *) * ((n ? n : 1) + 1));
        b[0] = (Instance *)(intptr_t)-1;
        return b + 1;
    }
    lp_used[best] = 1;
    return lp_buf[best];
}
Instance **inst_list_alloc(int n) { return list_alloc(n); }
void inst_free_list(Instance **l) {
    int i;
    if (!l) return;
    i = (int)(intptr_t)l[-1];
    if (i >= 0) lp_used[i] = 0;
    else free(l - 1);
}

int inst_collect(int t, Instance ***out) {
    Instance **l;
    int n = 0, cap;
    *out = NULL;
    if (t >= INST_ID_BASE) {
        Instance *in = inst_by_id(t);
        if (!in) return 0;
        l = list_alloc(1);
        l[0] = in;
        *out = l;
        return 1;
    }
    if (t == -1 || t == -2) {
        Instance *in = t == -1 ? g_self : g_other;
        if (!in || in->marked) return 0;
        l = list_alloc(1);
        l[0] = in;
        *out = l;
        return 1;
    }
    if (t == -3) {
        Instance *in;
        cap = g_inst_count + 1;
        l = list_alloc(cap);
        for (in = g_inst_first; in; in = in->next)
            if (!in->marked && in->active) l[n++] = in;
        *out = l;
        return n;
    }
    if (t >= 0 && t < G.nobj) {
        const Object *o = &G.obj[t];
        Instance *in;
        int k, k0, post = o->post;
        if (o->pre == post) {           /* no child objects */
            if (!o->count) return 0;
            l = list_alloc(o->count);
            for (in = o->first; in; in = in->onext)
                if (!in->marked && in->active) l[n++] = in;
        } else {
            k0 = live_pre_lower(o->pre);
            cap = 0;
            for (k = k0; k < g_nlive && G.obj[g_live_pre[k]].pre <= post; k++) cap += G.obj[g_live_pre[k]].count;
            if (!cap) return 0;
            l = list_alloc(cap);
            for (k = k0; k < g_nlive; k++) {
                const Object *d = &G.obj[g_live_pre[k]];
                if (d->pre > post) break;
                for (in = d->first; in && n < cap; in = in->onext)
                    if (!in->marked && in->active) l[n++] = in;
            }
        }
        if (!n) { inst_free_list(l); return 0; }
        *out = l;
        return n;
    }
    return 0;
}

int inst_number(int obj) {
    int n = 0, k, post;
    Instance *in;
    if (obj == -3) {
        for (in = g_inst_first; in; in = in->next)
            if (!in->marked && in->active) n++;
        return n;
    }
    if (obj < 0 || obj >= G.nobj) return 0;
    post = G.obj[obj].post;
    for (k = live_pre_lower(G.obj[obj].pre); k < g_nlive; k++) {
        const Object *d = &G.obj[g_live_pre[k]];
        if (d->pre > post) break;
        for (in = d->first; in; in = in->onext)
            if (!in->marked && in->active) n++;
    }
    return n;
}

unsigned long g_st_inst_changes;        /* draw.c: a change can bring an object with other events */
void inst_change(Instance *in, int obj, int perf) {
    Object *o;
    if (!in || obj < 0 || obj >= G.nobj) return;
    g_st_inst_changes++;
    if (perf) event_perform(in, in, EV_DESTROY, 0);
    obj_list_del(in);
    in->obj = obj;
    obj_list_add(in);
    o = &G.obj[obj];
    in->sprite_index = o->sprite;
    in->mask_index = o->mask;
    in->visible = o->visible;
    in->solid = o->solid;
    in->persistent = o->persistent;
    in->depth = o->depth;
    if (perf) event_perform(in, in, EV_CREATE, 0);
}

void inst_set_depth(Instance *in, double d) { in->depth = d; }

void inst_deactivate_all(int notme) {
    Instance *in;
    for (in = g_inst_first; in; in = in->next)
        if (!(notme && in == g_self)) in->active = 0;
}
void inst_activate_all(void) {
    Instance *in;
    for (in = g_inst_first; in; in = in->next) in->active = 1;
}
void inst_activate_object(int obj) {
    Instance *in;
    if (obj >= INST_ID_BASE) {
        Instance *x = hash_tab[obj & (HBUCKETS - 1)];
        while (x) { if (x->id == obj) x->active = 1; x = x->hnext; }
        return;
    }
    for (in = g_inst_first; in; in = in->next)
        if (obj == -3 || obj_is_a(in->obj, obj)) in->active = 1;
}
void inst_deactivate_object(int obj) {
    Instance *in;
    if (obj >= INST_ID_BASE) {
        Instance *x = inst_by_id_any(obj);
        if (x) x->active = 0;
        return;
    }
    for (in = g_inst_first; in; in = in->next)
        if (obj == -3 || obj_is_a(in->obj, obj)) in->active = 0;
}

/* motion helpers */
static void upd_from_hv_fp(Instance *in) {
    in->speed_ = sqrt(in->hspeed * in->hspeed + in->vspeed * in->vspeed);
    if (in->hspeed != 0 || in->vspeed != 0) {
        double d = atan2(-in->vspeed, in->hspeed) * 180.0 / M_PI;
        if (d < 0) d += 360;
        in->direction_ = d;
    }
}
/* Movement along an axis (one of hspeed, vspeed is 0: most movement) needs no root and no
 * arctangent: the speed is the magnitude of the other one (the root of a square is exact), the
 * direction one of six constants.  The constants are what the general code computes for them:
 * taken from it at the first use.  axis_dir[sign of vspeed * 2 + (hspeed < 0)] for vspeed = +-0,
 * axis_dir[4 + (vspeed < 0)] for hspeed = +-0. */
static double axis_dir[6];
static int axis_dir_ok;
static void axis_dir_init(void) {
    static const double hv[6][2] = { {1, 0.0}, {-1, 0.0}, {1, -0.0}, {-1, -0.0}, {0.0, 1}, {0.0, -1} };
    Instance t;
    int i;
    for (i = 0; i < 6; i++) {
        t.hspeed = hv[i][0];
        t.vspeed = hv[i][1];
        t.direction_ = 0;
        upd_from_hv_fp(&t);
        axis_dir[i] = t.direction_;
    }
    axis_dir_ok = 1;
}
static void upd_from_hv_any(Instance *in);
static void upd_from_hv(Instance *in) {
#ifdef UT_SELFCHECK
    Instance t;
    t.hspeed = in->hspeed;
    t.vspeed = in->vspeed;
    t.direction_ = in->direction_;
    upd_from_hv_fp(&t);
    upd_from_hv_any(in);
    SELFCHECK(dbl_same(&t.speed_, &in->speed_) && dbl_same(&t.direction_, &in->direction_), "speed/direction from hspeed/vspeed");
#else
    upd_from_hv_any(in);
#endif
}
static void upd_from_hv_any(Instance *in) {
    if (UT_FIXED_PATHS) {
        uint32_t hh = DBL_HI(&in->hspeed), vh = DBL_HI(&in->vspeed);
        int hz = !((hh << 1) | DBL_LO(&in->hspeed)), vz = !((vh << 1) | DBL_LO(&in->vspeed));
        if (hz && vz) { in->speed_ = 0; return; }
        if (hz || vz) {
            const double *o = hz ? &in->vspeed : &in->hspeed;
            /* exponent well inside the range: the square neither overflows nor underflows */
            if (((DBL_HI(o) >> 20) & 0x7FF) - 523u <= 1000u) {
                if (!axis_dir_ok) axis_dir_init();
                ((DBits *)&in->speed_)->w[0] = DBL_LO(o);
                ((DBits *)&in->speed_)->w[1] = DBL_HI(o) & 0x7FFFFFFF;
                dbl_copy(&in->direction_, &axis_dir[hz ? 4 + (vh >> 31) : (vh >> 31) * 2 + (hh >> 31)]);
                return;
            }
        }
    }
    upd_from_hv_fp(in);
}
/* speed_, direction_ -> hspeed, vspeed (both pairs are up to date here) */
extern int g_ffast_on;          /* ffast.c: this frame is the last Flowey fight's with the reduced picture */
/* the cosine and sine of a whole number of degrees 0..359, as fd_sincos gives them for direction * M_PI / 180.0 (a pure
 * function of the direction: kept once made) - things that turn by whole degrees and back (a waving text's writer: two
 * turns a letter) find them here */
static struct { double s, c; uint8_t ok; } deg_trig[360];
static inline void dir_sincos(const double *dir, double *sn, double *cs) {
    int d;
    if (dbl_get_int(dir, &d) && (unsigned)d < 360u) {
        if (!deg_trig[d].ok) {
            fd_sincos(*dir * M_PI / 180.0, &deg_trig[d].s, &deg_trig[d].c);
            deg_trig[d].ok = 1;
        }
        *sn = deg_trig[d].s;
        *cs = deg_trig[d].c;
        return;
    }
    fd_sincos(*dir * M_PI / 180.0, sn, cs);
}
static void upd_from_sd(Instance *in) {
    if (UT_FIXED_PATHS && !dbl_nonzero(&in->speed_) && (DBL_HI(&in->direction_) & 0x7FF00000u) < 0x7FD00000u) {
        /* speed 0 (in any direction that is a finite angle in radians too): both components are 0 */
        in->hspeed = 0;
        in->vspeed = 0;
        return;
    }
    if (UT_FIXED_PATHS || __builtin_expect(g_ffast_on, 0)) {
        /* The cosine and sine of the direction: a thing that moves keeps its direction for many
         * steps, so each instance keeps the pair of its last one (rooms have hundreds of things
         * flying in as many directions).  In the x87 build only in the last Flowey fight (ffast.c):
         * its cos and sin are fdlibm's polynomials, thousands of clocks on a real 387, and the fight's
         * 73 accelerating eye shots set their speed every step (17 ms of a 386DX-40's step) */
        if (!in->trig_ok || !dbl_same(&in->trig_dir, &in->direction_)) {
            dir_sincos(&in->direction_, &in->trig_sin, &in->trig_cos);   /* (6.24: the library's cos and sin, one reduction) */
            dbl_copy(&in->trig_dir, &in->direction_);
            in->trig_ok = 1;
        }
        in->hspeed = in->speed_ * in->trig_cos;
        in->vspeed = -in->speed_ * in->trig_sin;
        /* fabs(v) < 1e-10 (3DDB7CDF D9D7BDBB) on the bits */
#define TINY(v) ((DBL_HI(&(v)) & 0x7FFFFFFF) < 0x3DDB7CDFu || ((DBL_HI(&(v)) & 0x7FFFFFFF) == 0x3DDB7CDFu && DBL_LO(&(v)) < 0xD9D7BDBBu))
        SELFCHECK(TINY(in->hspeed) == (fabs(in->hspeed) < 1e-10) && TINY(in->vspeed) == (fabs(in->vspeed) < 1e-10), "tiny speed");
#ifdef UT_SELFCHECK
        { double r2 = in->direction_ * M_PI / 180.0, c2 = cos(r2), s2 = sin(r2); SELFCHECK(dbl_same(&c2, &in->trig_cos) && dbl_same(&s2, &in->trig_sin), "direction memo"); }
#endif
        if (TINY(in->hspeed)) in->hspeed = 0;
        if (TINY(in->vspeed)) in->vspeed = 0;
#undef TINY
        return;
    }
    {
        /* (6.24: cos and sin from one argument reduction, fdsincos.h - the library's bits; ~40 us a turn on a 386DX-40
         * with a 387: battle bullets that turn every step) */
        double cs, sn;
        dir_sincos(&in->direction_, &sn, &cs);
        in->hspeed = in->speed_ * cs;
        in->vspeed = -in->speed_ * sn;
    }
    if (fabs(in->hspeed) < 1e-10) in->hspeed = 0;
    if (fabs(in->vspeed) < 1e-10) in->vspeed = 0;
}
void inst_sync_sd(Instance *in) {
    if (in->sd_stale) {
        in->sd_stale = 0;
        upd_from_hv(in);
        SELFCHECK(dbl_same(&in->chk_speed, &in->speed_) && dbl_same(&in->chk_direction, &in->direction_), "lazy speed/direction");
    }
}
void inst_set_hv(Instance *in, double h, double v) {
    if (1) {
        /* Lazily: only the last pair set before speed or direction is read counts, with one
         * exception: 0, 0 leaves the direction as the pair before it made it, so that pair is
         * worked out first. */
        if (in->sd_stale && !dbl_nonzero(&h) && !dbl_nonzero(&v)) inst_sync_sd(in);
#ifdef UT_SELFCHECK
        {
            /* what following at once gives, to compare with when they do follow */
            Instance t;
            t.hspeed = h;
            t.vspeed = v;
            t.direction_ = in->sd_stale ? in->chk_direction : in->direction_;
            upd_from_hv_fp(&t);
            in->chk_speed = t.speed_;
            in->chk_direction = t.direction_;
        }
#endif
        in->hspeed = h;
        in->vspeed = v;
        in->sd_stale = 1;
        return;
    }
    in->hspeed = h;
    in->vspeed = v;
    upd_from_hv(in);
}
void inst_set_hspeed(Instance *in, double v) { inst_set_hv(in, v, in->vspeed); }
void inst_set_vspeed(Instance *in, double v) { inst_set_hv(in, in->hspeed, v); }
void inst_set_speed(Instance *in, double v) { *inst_speed(in) = v; upd_from_sd(in); }
/* a direction as the builtin keeps it: fmod(v, 360), 360 added below 0 */
static double dir_norm(double v) {
    /* 0 <= v < 360 (360 is 40768000 00000000) is left as it is by the lines below */
    if (!(UT_FIXED_PATHS && DBL_HI(&v) < 0x40768000u)) {
        int64_t f;
        int n;
        if (UT_FIXED_PATHS && dbl_get_int(&v, &n) && n > -(1 << 30) && n < (1 << 30) && n) {
            /* a whole number (a text's waving letters turn the writer by 10-30 degrees a letter, twice: fmod was ~a
             * thousand instructions of soft float a time): the same remainder, 360 added below 0 - whole numbers */
            int r = n % 360;
            double res;
            if (r < 0) r += 360;
            res = r ? int_dbl(r) : (DBL_HI(&v) >> 31 ? -0.0 : 0.0);
#ifdef UT_SELFCHECK
            { double w = fmod(v, 360.0); if (w < 0) w += 360; SELFCHECK(dbl_same(&w, &res), "direction mod 360"); }
#endif
            v = res;
        } else if (UT_FIXED_PATHS && dfix(v, &f) && f) {
            /* a multiple of 2^-12 below 2^24: the same on v * 2^24 (fmod is exact; so is the sum, a multiple of 2^-24
             * below 360) */
            const int64_t m = (int64_t)360 << 24;
            int64_t r = f % m;
#ifdef UT_SELFCHECK
            double w = fmod(v, 360.0);
            if (w < 0) w += 360;
#endif
            if (r < 0) r += m;
            v = r ? fx_to_d(r) : (DBL_HI(&v) >> 31 ? -0.0 : 0.0);
            SELFCHECK(dbl_same(&w, &v), "direction mod 360 (fixed)");
        } else {
            v = fmod(v, 360.0);
            if (v < 0) v += 360;
        }
    }
    return v;
}
void inst_set_direction(Instance *in, double v) {
    *inst_direction(in) = dir_norm(v);
    upd_from_sd(in);
}
/* inst_set_direction without hspeed and vspeed made: only where nothing reads them before the next inst_set_direction
 * (or another call that makes them) - a writer turned by a letter's angle and straight back, its motion not read in
 * between (natives.c) */
void inst_set_direction_only(Instance *in, double v) { *inst_direction(in) = dir_norm(v); }

/* detach/attach (used for persistent room storage) */
void inst_detach(Instance *in) {
    if (in->prev) in->prev->next = in->next; else g_inst_first = in->next;
    if (in->next) in->next->prev = in->prev; else g_inst_last = in->prev;
    in->next = in->prev = NULL;
    obj_list_del(in);
    hash_del(in);
    g_inst_count--;
}
void inst_attach(Instance *in) {
    in->next = NULL;
    in->prev = g_inst_last;
    if (g_inst_last) g_inst_last->next = in; else g_inst_first = in;
    g_inst_last = in;
    obj_list_add(in);
    hash_add(in);
    g_inst_count++;
}
int inst_id_exists_any(int id) { return inst_by_id_any(id) != NULL; }
