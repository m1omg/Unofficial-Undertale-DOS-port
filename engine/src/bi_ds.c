/* ds_map (insertion ordered hash map), ds_list, json stubs */
#include "bi.h"

/* Entries are kept small, in fixed blocks (no copying when a map grows): the game builds maps
 * of tens of thousands of strings at startup.  A string that is an unmodified literal of the
 * game's code is not held in memory at all: the entry keeps its place in GAME.DAT (GMStr.src)
 * and the text is read back when it is asked for (code_literal). */
enum { MT_REAL, MT_STR, MT_ARR, MT_UNDEF, MT_LIT };   /* entry types; MT_LIT: string literal, src */
typedef union MVal { double r; GMStr *s; GMArray *a; uint32_t src; } MVal;
typedef struct MapEnt {
    MVal k, v;
    uint32_t meta;             /* key hash (24 bits) << 8 | key type << 5 | value type << 2 | live << 1 */
} MapEnt;
#define E_HASH(e) ((e)->meta >> 8)
#define E_KT(e) (((e)->meta >> 5) & 7)
#define E_VT(e) (((e)->meta >> 2) & 7)
#define E_LIVE(e) ((e)->meta & 2)
#define CHUNK 128
/* h: open addressing index of entry numbers + 1 (0 = free), 16-bit while they fit */
typedef struct DsMap { MapEnt **chunk; int n, nchunk; void *h; int hcap, wide; int live; int lazy_ci, lazy_g; } DsMap;
#define ENT(m, i) (&(m)->chunk[(i) / CHUNK][(i) % CHUNK])
#define H_GET(m, j) ((m)->wide ? ((uint32_t *)(m)->h)[j] : (uint32_t)((uint16_t *)(m)->h)[j])
static inline void h_set(DsMap *m, uint32_t j, uint32_t v) {
    if (m->wide) ((uint32_t *)m->h)[j] = v;
    else ((uint16_t *)m->h)[j] = (uint16_t)v;
}

static DsMap **maps;
static int nmaps;

static uint32_t key_hash(const RValue *k) {
    uint32_t h;
    if (k->type == VT_STR) {
        int i;
        h = 2166136261u;
        for (i = 0; i < k->s->len; i++) h = (h ^ (uint8_t)k->s->s[i]) * 16777619u;
    } else {
        double d = rv_num(k);
        uint32_t w[2];
        if (d == 0) d = 0;
        memcpy(w, &d, 8);
        h = (w[0] * 2654435761u) ^ (w[1] * 40503u);
    }
    return (h ^ (h >> 24)) & 0xFFFFFF;
}
/* entry value -> RValue with its own reference */
static void mval_get(const MVal *v, int type, RValue *out) {
    out->r = 0;
    out->type = VT_REAL;
    switch (type) {
    case MT_LIT: out->s = code_literal(v->src); out->type = VT_STR; break;
    case MT_STR: out->s = v->s; out->type = VT_STR; str_ref(out->s); break;
    case MT_ARR: out->a = v->a; out->type = VT_ARR; out->a->ref++; break;
    case MT_UNDEF: out->r = v->r; out->type = VT_UNDEF; break;
    default: out->r = v->r; break;
    }
}
static uint32_t mval_set(MVal *v, const RValue *in) {
    if (in->type == VT_STR) {
        if (in->s->src) { v->src = in->s->src; return MT_LIT; }
        v->s = in->s;
        str_ref(in->s);
        return MT_STR;
    }
    if (in->type == VT_ARR) {
        v->a = in->a;
        in->a->ref++;
        return MT_ARR;
    }
    v->r = in->r;
    return in->type == VT_REAL ? MT_REAL : MT_UNDEF;
}
static void mval_release(MVal *v, int type) {
    if (type == MT_STR) str_unref(v->s);
    else if (type == MT_ARR) arr_unref(v->a);
}
/* is the key of entry e (hash already equal) the key *k? */
static int key_eq(const MapEnt *e, const RValue *k) {
    int kt = E_KT(e), ks = k->type == VT_STR, es = kt == MT_STR || kt == MT_LIT;
    if (ks || es) {
        GMStr *s;
        int eq;
        if (!ks || !es) return 0;
        if (kt == MT_STR) return e->k.s->len == k->s->len && !memcmp(e->k.s->s, k->s->s, k->s->len);
        if (k->s->src == e->k.src) return 1;
        s = code_literal(e->k.src);
        eq = s->len == k->s->len && !memcmp(s->s, k->s->s, s->len);
        str_unref(s);
        return eq;
    }
    return (kt == MT_REAL ? e->k.r : 0) == rv_num(k);
}
static void rehash(DsMap *m, int cap) {
    int i;
    free(m->h);
    m->hcap = cap;
    m->wide = m->n >= 65534;
    m->h = xcalloc(cap, m->wide ? 4 : 2);
    for (i = 0; i < m->n; i++) {
        const MapEnt *e = ENT(m, i);
        uint32_t j;
        if (!E_LIVE(e)) continue;
        j = E_HASH(e) & (cap - 1);
        while (H_GET(m, j)) j = (j + 1) & (cap - 1);
        h_set(m, j, i + 1);
    }
}
static int map_find(DsMap *m, const RValue *k) {
    uint32_t j, hash, i;
    if (!m->hcap) return -1;
    hash = key_hash(k);
    j = hash & (m->hcap - 1);
    while ((i = H_GET(m, j)) != 0) {
        const MapEnt *e = ENT(m, i - 1);
        if (E_LIVE(e) && E_HASH(e) == hash && key_eq(e, k)) return (int)i - 1;
        j = (j + 1) & (m->hcap - 1);
    }
    return -1;
}
static void map_insert(DsMap *m, const RValue *k, const RValue *v) {
    uint32_t j, kt, vt, hash;
    MapEnt *e;
    if (m->n == m->nchunk * CHUNK) {
        m->chunk = (MapEnt **)xrealloc(m->chunk, sizeof(MapEnt *) * (m->nchunk + 1));
        m->chunk[m->nchunk++] = (MapEnt *)xmalloc(sizeof(MapEnt) * CHUNK);
    }
    if (m->hcap >= (1 << 24)) fatal("ds_map too large");
    if ((m->n + 1) * 4 > m->hcap * 3) rehash(m, m->hcap ? m->hcap * 2 : 32);
    else if (!m->wide && m->n >= 65534) rehash(m, m->hcap);
    e = ENT(m, m->n);
    kt = mval_set(&e->k, k);
    vt = mval_set(&e->v, v);
    hash = key_hash(k);
    e->meta = hash << 8 | kt << 5 | vt << 2 | 2;
    j = hash & (m->hcap - 1);
    while (H_GET(m, j)) j = (j + 1) & (m->hcap - 1);
    h_set(m, j, m->n + 1);
    m->n++;
    m->live++;
}
static void map_set_value(MapEnt *e, const RValue *v) {
    MVal old = e->v;
    int ot = E_VT(e);
    uint32_t vt = mval_set(&e->v, v);
    e->meta = (e->meta & ~(7u << 2)) | vt << 2;
    mval_release(&old, ot);
}
/* A map whose entries are made only when it is first used (lazy_ci: its script's code + 1; natives3.c): the game makes
 * the Japanese text table at startup (16,455 entries, ~390 KB on an 8 MB PC, seconds of a 386's start) and reads it
 * only when its language is Japanese.  On its first use - any map call with its id - the script runs as it would have
 * at startup (its ds_map_create gives this map back; the global it sets is put back as it was), then the call goes on. */
int ds_lazy_fill = -1;              /* the map being filled: ds_map_create_c gives it once */
int g_lazy_vm;                      /* natives3.c: the script is run by the VM (filling a map) */
void vm_run(int ci, Instance *self, Instance *other, int argc, RValue *args, RValue *result);
extern RValue *g_globals;
static void map_fill_lazy(DsMap *m, int id) {
    int ci = m->lazy_ci - 1, gs = m->lazy_g;
    RValue saved = g_globals[gs], res = rv_real(0);
    m->lazy_ci = 0;
    if (getenv("UT_LAZYLOG")) fprintf(stderr, "[lazy] map %d filled at frame %u\n", id, (unsigned)g_frame);
    rv_addref(&saved);
    ds_lazy_fill = id;
    g_lazy_vm = 1;
    vm_run(ci, g_self, g_other, 0, NULL, &res);
    g_lazy_vm = 0;
    ds_lazy_fill = -1;
    rv_release(&res);
    {
        /* (the global as it was: its value and type - its spare word stays, as the VM's stores keep it) */
        RValue cur = g_globals[gs];
        rv_set(&g_globals[gs], &saved);
        rv_release(&cur);
    }
}
/* (test, UT_MAPSUM=N: at frame N each map's size and a sum of its keys and values, after using it) */
static DsMap *getmap(int id);
void ds_map_sums(void) {
    int i, k;
    for (i = 0; i < nmaps; i++) {
        DsMap *m = getmap(i);
        uint32_t h = 2166136261u;
        if (!m) continue;
        for (k = 0; k < m->n; k++) {
            const MapEnt *e = ENT(m, k);
            RValue a, b;
            if (!E_LIVE(e)) continue;
            mval_get(&e->k, E_KT(e), &a);
            mval_get(&e->v, E_VT(e), &b);
            if (a.type == VT_STR) { int j; for (j = 0; j < a.s->len; j++) h = (h ^ (uint8_t)a.s->s[j]) * 16777619u; }
            else h = (h ^ (uint32_t)RV_LO(&a) ^ RV_HI(&a)) * 16777619u;
            if (b.type == VT_STR) { int j; for (j = 0; j < b.s->len; j++) h = (h ^ (uint8_t)b.s->s[j]) * 16777619u; }
            else h = (h ^ (uint32_t)RV_LO(&b) ^ RV_HI(&b)) * 16777619u;
            h = (h ^ (uint32_t)k) * 16777619u;
            rv_release(&a); rv_release(&b);
        }
        fprintf(stderr, "map %d: %d entries (%d live) sum %08X\n", i, m->n, m->live, (unsigned)h);
    }
}
void ds_map_set_lazy(int id, int ci, int gslot) {
    if (id >= 0 && id < nmaps && maps[id]) { maps[id]->lazy_ci = ci + 1; maps[id]->lazy_g = gslot; }
}
static DsMap *getmap(int id) {
    DsMap *m = (id >= 0 && id < nmaps) ? maps[id] : NULL;
    if (m && m->lazy_ci) map_fill_lazy(m, id);
    return m;
}
static void map_clear(DsMap *m) {
    int i;
    for (i = 0; i < m->n; i++) {
        MapEnt *e = ENT(m, i);
        if (E_LIVE(e)) { mval_release(&e->k, E_KT(e)); mval_release(&e->v, E_VT(e)); }
    }
    m->n = 0;
    m->live = 0;
    if (m->hcap) rehash(m, m->hcap);
}

int ds_map_create_c(void) {
    int i;
    if (ds_lazy_fill >= 0) { i = ds_lazy_fill; ds_lazy_fill = -1; return i; }
    for (i = 0; i < nmaps; i++) if (!maps[i]) break;
    if (i == nmaps) {
        nmaps++;
        maps = (DsMap **)xrealloc(maps, sizeof(DsMap *) * nmaps);
    }
    maps[i] = (DsMap *)xcalloc(1, sizeof(DsMap));
    return i;
}
BI(ds_map_create) { UNUSED; ret_real(ret, ds_map_create_c()); }
BI(ds_map_destroy) {
    DsMap *m = getmap(AI(argc, a, 0));
    int i;
    UNUSED;
    if (!m) return;
    map_clear(m);
    for (i = 0; i < m->nchunk; i++) free(m->chunk[i]);
    free(m->chunk);
    free(m->h);
    free(m);
    maps[AI(argc, a, 0)] = NULL;
}
BI(ds_map_clear) { DsMap *m = getmap(AI(argc, a, 0)); UNUSED; if (m) map_clear(m); }
BI(ds_map_exists) { DsMap *m = getmap(AI(argc, a, 0)); ret_real(ret, m && argc > 1 && map_find(m, &a[1]) >= 0); }
BI(ds_map_size) { DsMap *m = getmap(AI(argc, a, 0)); ret_real(ret, m ? m->live : 0); }
BI(ds_map_add) {
    DsMap *m = getmap(AI(argc, a, 0));
    if (!m || argc < 3) { ret_real(ret, 0); return; }
    if (map_find(m, &a[1]) >= 0) { ret_real(ret, 0); return; }
    map_insert(m, &a[1], &a[2]);
    ret_real(ret, 1);
}
BI(ds_map_set) {
    DsMap *m = getmap(AI(argc, a, 0));
    int i;
    UNUSED;
    if (!m || argc < 3) return;
    i = map_find(m, &a[1]);
    if (i >= 0) map_set_value(ENT(m, i), &a[2]);
    else map_insert(m, &a[1], &a[2]);
}
BI(ds_map_set_post) {
    DsMap *m = getmap(AI(argc, a, 0));
    int i;
    if (!m || argc < 3) return;
    i = map_find(m, &a[1]);
    if (i >= 0) map_set_value(ENT(m, i), &a[2]);
    else map_insert(m, &a[1], &a[2]);
    rv_copy(ret, &a[2]);
}
BI(ds_map_delete) {
    DsMap *m = getmap(AI(argc, a, 0));
    MapEnt *e;
    int i;
    UNUSED;
    if (!m || argc < 2) return;
    i = map_find(m, &a[1]);
    if (i < 0) return;
    e = ENT(m, i);
    mval_release(&e->k, E_KT(e));
    mval_release(&e->v, E_VT(e));
    e->meta &= ~2u;
    m->live--;
    rehash(m, m->hcap);
}
BI(ds_map_find_value) {
    DsMap *m = getmap(AI(argc, a, 0));
    int i;
    if (!m || argc < 2) { *ret = rv_undef(); return; }
    i = map_find(m, &a[1]);
    if (i < 0) *ret = rv_undef();
    else mval_get(&ENT(m, i)->v, E_VT(ENT(m, i)), ret);
}
BI(ds_map_find_first) {
    DsMap *m = getmap(AI(argc, a, 0));
    int i;
    *ret = rv_undef();
    if (!m) return;
    for (i = 0; i < m->n; i++)
        if (E_LIVE(ENT(m, i))) { mval_get(&ENT(m, i)->k, E_KT(ENT(m, i)), ret); return; }
}
BI(ds_map_find_next) {
    DsMap *m = getmap(AI(argc, a, 0));
    int i;
    *ret = rv_undef();
    if (!m || argc < 2) return;
    i = map_find(m, &a[1]);
    if (i < 0) return;
    for (i++; i < m->n; i++)
        if (E_LIVE(ENT(m, i))) { mval_get(&ENT(m, i)->k, E_KT(ENT(m, i)), ret); return; }
}
BI(ds_exists) {
    int id = AI(argc, a, 0), type = AI(argc, a, 1);
    ret_real(ret, type == 1 && getmap(id) != NULL);
}

/* minimal ds_list */
typedef struct DsList { RValue *v; int n, cap; } DsList;
static DsList **lists;
static int nlists;
static DsList *getlist(int id) { return (id >= 0 && id < nlists) ? lists[id] : NULL; }
BI(ds_list_create) {
    int i;
    UNUSED;
    for (i = 0; i < nlists; i++) if (!lists[i]) break;
    if (i == nlists) { nlists++; lists = (DsList **)xrealloc(lists, sizeof(DsList *) * nlists); }
    lists[i] = (DsList *)xcalloc(1, sizeof(DsList));
    ret_real(ret, i);
}
BI(ds_list_destroy) {
    DsList *l = getlist(AI(argc, a, 0));
    int i;
    UNUSED;
    if (!l) return;
    for (i = 0; i < l->n; i++) rv_release(&l->v[i]);
    free(l->v);
    free(l);
    lists[AI(argc, a, 0)] = NULL;
}
BI(ds_list_add) {
    DsList *l = getlist(AI(argc, a, 0));
    int i;
    UNUSED;
    if (!l) return;
    for (i = 1; i < argc; i++) {
        if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 8; l->v = (RValue *)xrealloc(l->v, sizeof(RValue) * l->cap); }
        rv_copy(&l->v[l->n++], &a[i]);
    }
}
BI(ds_list_size) { DsList *l = getlist(AI(argc, a, 0)); ret_real(ret, l ? l->n : 0); }
BI(ds_list_find_value) {
    DsList *l = getlist(AI(argc, a, 0));
    int i = AI(argc, a, 1);
    if (l && i >= 0 && i < l->n) rv_copy(ret, &l->v[i]);
    else *ret = rv_undef();
}
BI(ds_list_clear) {
    DsList *l = getlist(AI(argc, a, 0));
    int i;
    UNUSED;
    if (!l) return;
    for (i = 0; i < l->n; i++) rv_release(&l->v[i]);
    l->n = 0;
}

BI(json_decode) { UNUSED; ret_real(ret, -1); }
BI(json_encode) { UNUSED; ret_cstr(ret, "{}"); }

const BiEntry bi_ds[] = {
    REG(ds_map_create), REG(ds_map_destroy), REG(ds_map_clear), REG(ds_map_exists), REG(ds_map_size),
    REG(ds_map_add), REG(ds_map_set), {"ds_map_replace", f_ds_map_set}, REG(ds_map_set_post), REG(ds_map_delete),
    REG(ds_map_find_value), REG(ds_map_find_first), REG(ds_map_find_next), REG(ds_exists),
    REG(ds_list_create), REG(ds_list_destroy), REG(ds_list_add), REG(ds_list_size), REG(ds_list_find_value),
    REG(ds_list_clear), REG(json_decode), REG(json_encode),
    {NULL, NULL}
};
