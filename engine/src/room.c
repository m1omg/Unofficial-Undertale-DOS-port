/* Rooms: entering/leaving, persistence, views */
#include "gm.h"

RunRoom R;
int g_room_goto = -1;
int g_view_current;
int g_game_end, g_game_restart;
static Instance g_dummy_global;   /* self for room creation code */

typedef struct SavedRoom {
    Instance **inst; int ninst;
    RTile *tiles; int ntiles;
    RunRoom state;
} SavedRoom;

static int tile_cmp(const void *a, const void *b) {
    const RTile *x = (const RTile *)a, *y = (const RTile *)b;
    if (x->depth > y->depth) return -1;
    if (x->depth < y->depth) return 1;
    return x->id < y->id ? -1 : (x->id > y->id);
}
extern uint32_t g_tile_epoch;
uint32_t g_room_serial;            /* goes up each time a room is entered (draw.c: lite_hold_draw) */
void room_sort_tiles(void) {
    g_tile_epoch++;
    if (R.ntiles > 1) qsort(R.tiles, R.ntiles, sizeof(RTile), tile_cmp);
}

static void load_room_settings(int r) {
    Room *rm = &G.room[r];
    RoomView views[8];
    RoomBg bgs[8];
    int i;
    game_read_into(views, rm->view_off, sizeof views);
    game_read_into(bgs, rm->view_off + sizeof views, sizeof bgs);
    R.index = r;
    R.w = rm->w;
    R.h = rm->h;
    R.speed = rm->speed;
    R.persistent = rm->persistent;
    R.bgcolor = rm->bgcolor;
    R.draw_bgcolor = rm->draw_bgcolor;
    R.views_enabled = rm->flags & 1;
    for (i = 0; i < 8; i++) {
        RoomBg *b = &bgs[i];
        RoomView *v = &views[i];
        R.bg[i].visible = b->enabled;
        R.bg[i].fg = b->fg;
        R.bg[i].index = b->bg;
        R.bg[i].x = b->x;
        R.bg[i].y = b->y;
        R.bg[i].htiled = b->htiled;
        R.bg[i].vtiled = b->vtiled;
        R.bg[i].hspeed = b->hspeed;
        R.bg[i].vspeed = b->vspeed;
        R.bg[i].stretch = b->stretch;
        R.bg[i].xscale = 1;
        R.bg[i].yscale = 1;
        R.bg[i].alpha = 1;
        R.bg[i].blend = 0xFFFFFF;
        R.view[i].visible = v->enabled;
        R.view[i].x = v->x;
        R.view[i].y = v->y;
        R.view[i].w = v->w;
        R.view[i].h = v->h;
        R.view[i].px = v->px;
        R.view[i].py = v->py;
        R.view[i].pw = v->pw;
        R.view[i].ph = v->ph;
        R.view[i].angle = 0;
        R.view[i].hborder = v->bx;
        R.view[i].vborder = v->by;
        R.view[i].hspeed = v->sx;
        R.view[i].vspeed = v->sy;
        R.view[i].obj = v->obj;
    }
}

static void all_event(int slot) {
    Instance **list;
    int n = inst_collect(-3, &list), i;
    for (i = 0; i < n; i++)
        if (!list[i]->marked && list[i]->active) event_perform(list[i], list[i], slot, 0);
    inst_free_list(list);
}

static void enter_room(int r, int starting) {
    g_room_serial++;
    Room *rm = &G.room[r];
    int i;
    RoomTile *rtiles;
    RoomInst *rinst;
    load_room_settings(r);
    if (rm->saved) {
        SavedRoom *s = (SavedRoom *)rm->saved;
        int keep_index = r;
        R = s->state;
        R.index = keep_index;
        for (i = 0; i < s->ninst; i++) inst_attach(s->inst[i]);
        free(s->inst);
        free(R.tiles);
        R.tiles = s->tiles;
        R.ntiles = s->ntiles;
        R.captiles = s->ntiles;
        free(s);
        rm->saved = NULL;
        room_update_views();
        all_event(EV_OTHER(OTHER_ROOM_START));
        return;
    }
    /* tiles */
    free(R.tiles);
    R.ntiles = R.captiles = rm->ntile;
    R.tiles = (RTile *)xcalloc(R.ntiles + 1, sizeof(RTile));
    rtiles = (RoomTile *)game_read(rm->tile_off, sizeof(RoomTile) * rm->ntile);
    rinst = (RoomInst *)game_read(rm->inst_off, sizeof(RoomInst) * rm->ninst);
    for (i = 0; i < rm->ntile; i++) {
        const RoomTile *t = &rtiles[i];
        RTile *d = &R.tiles[i];
        d->x = t->x;
        d->y = t->y;
        d->bg = t->bg;
        d->sx = t->sx;
        d->sy = t->sy;
        d->w = t->w;
        d->h = t->h;
        d->depth = t->depth;
        d->id = t->id;
        d->scx = t->scx;
        d->scy = t->scy;
        d->color = t->color & 0xFFFFFF;
        d->alpha = ((t->color >> 24) & 0xFF) / 255.0;
        if (d->alpha == 0) d->alpha = 1;
        d->visible = 1;
    }
    free(rtiles);
    room_sort_tiles();
    /* instances: create all, then create events + creation code */
    {
        Instance **made = (Instance **)xmalloc(sizeof(Instance *) * (rm->ninst + 1));
        int nmade = 0;
        for (i = 0; i < rm->ninst; i++) {
            const RoomInst *ri = &rinst[i];
            Instance *in;
            if (inst_id_exists_any(ri->id)) { made[nmade++] = NULL; continue; }
            in = inst_create(ri->obj, ri->x, ri->y, ri->id, 0, NULL);
            if (in) {
                in->image_xscale = ri->sx;
                in->image_yscale = ri->sy;
                in->image_angle = ri->rot;
                in->image_blend = ri->color & 0xFFFFFF;
                {
                    int a = (ri->color >> 24) & 0xFF;
                    in->image_alpha = a ? a / 255.0 : 1.0;
                }
            }
            made[nmade++] = in;
        }
        for (i = 0; i < nmade; i++) {
            Instance *in = made[i];
            if ((i & 15) == 0) audio_pump();
            if (!in || in->marked) continue;
            if (rinst[i].precode >= 0) vm_run(rinst[i].precode, in, in, 0, NULL, NULL);
            event_perform(in, in, EV_CREATE, 0);
            if (!in->marked && rinst[i].code >= 0) vm_run(rinst[i].code, in, in, 0, NULL, NULL);
        }
        free(made);
    }
    free(rinst);
    if (starting) all_event(EV_OTHER(OTHER_GAME_START));
    if (rm->code >= 0) {
        memset(&g_dummy_global, 0, sizeof(g_dummy_global));
        varmap_init(&g_dummy_global.vars);
        g_dummy_global.id = -5;
        g_dummy_global.obj = 0;
        g_dummy_global.active = 1;
        vm_run(rm->code, &g_dummy_global, &g_dummy_global, 0, NULL, NULL);
        varmap_free(&g_dummy_global.vars);
    }
    room_update_views();
    all_event(EV_OTHER(OTHER_ROOM_START));
}

void room_start_game(void) {
    int first = G.nroomorder ? G.roomorder[0] : 0;
    enter_room(first, 1);
}

int g_room_log;
void room_switch(int r) {
    Instance *in, *nx;
    int cur = R.index;
    if (r < 0 || r >= G.nroom) return;
    if (g_room_log) fprintf(stderr, "[room] frame %u: %s -> %s\n", (unsigned)g_frame, G.room[cur].name->s, G.room[r].name->s);
    all_event(EV_OTHER(OTHER_ROOM_END));
    if (R.persistent && cur >= 0 && cur < G.nroom) {
        SavedRoom *s = (SavedRoom *)xcalloc(1, sizeof(SavedRoom));
        int n = 0;
        for (in = g_inst_first; in; in = in->next)
            if (!in->persistent && !in->marked) n++;
        s->inst = (Instance **)xmalloc(sizeof(Instance *) * (n + 1));
        for (in = g_inst_first; in; in = nx) {
            nx = in->next;
            if (!in->persistent && !in->marked) {
                inst_detach(in);
                s->inst[s->ninst++] = in;
            }
        }
        s->tiles = R.tiles;
        s->ntiles = R.ntiles;
        R.tiles = NULL;
        R.ntiles = R.captiles = 0;
        s->state = R;
        s->state.tiles = NULL;
        G.room[cur].saved = s;
    } else {
        for (in = g_inst_first; in; in = in->next)
            if (!in->persistent) in->marked = 1;
    }
    inst_purge();
    enter_room(r, 0);
}

void room_set_persistent(int r, int p) {
    if (r >= 0 && r < G.nroom) {
        G.room[r].persistent = p;
        if (r == R.index) R.persistent = p;
    }
}

int room_next_of(int r) {
    int i;
    for (i = 0; i < G.nroomorder - 1; i++)
        if (G.roomorder[i] == r) return G.roomorder[i + 1];
    return -1;
}
int room_prev_of(int r) {
    int i;
    for (i = 1; i < G.nroomorder; i++)
        if (G.roomorder[i] == r) return G.roomorder[i - 1];
    return -1;
}

/* a view following an instance, when the view, its borders and the instance are whole numbers
 * (they nearly always are): the arithmetic of room_update_views on integers, counted in halves
 * because of w / 2.  0: not all whole numbers. */
static void set_half(double *p, int n2) {       /* *p = n2 / 2 */
    if (!(n2 & 1)) { dbl_set_int(p, n2 / 2); return; }
    ((DBits *)p)->w[0] = 0;
    ((DBits *)p)->w[1] = int_dhi(n2) - 0x00100000u;
}
static int view_follow_int(int i, Instance *in) {
    int w, h, x0, y0, ix, iy, l, t;
    int hb = R.view[i].hborder, vb = R.view[i].vborder, hs = R.view[i].hspeed, vs = R.view[i].vspeed;
    const int lim = 1 << 17;
    if (!dbl_get_int(&R.view[i].w, &w) || !dbl_get_int(&R.view[i].h, &h) || !dbl_get_int(&R.view[i].x, &x0) ||
        !dbl_get_int(&R.view[i].y, &y0) || !dbl_get_int(&in->x, &ix) || !dbl_get_int(&in->y, &iy)) return 0;
#define SMALL(v) ((unsigned)((v) + lim) < 2u * lim)
    if (!SMALL(w) || !SMALL(h) || !SMALL(x0) || !SMALL(y0) || !SMALL(ix) || !SMALL(iy) || !SMALL(hb) || !SMALL(vb) ||
        !SMALL(hs) || !SMALL(vs) || !SMALL(R.w) || !SMALL(R.h)) return 0;
#undef SMALL
    /* l, t: twice the new position */
    l = 2 * x0;
    t = 2 * y0;
    if (2 * hb >= w) l = 2 * ix - w;
    else if (ix - hb < x0) l = 2 * (ix - hb);
    else if (ix + hb > x0 + w) l = 2 * (ix + hb - w);
    if (2 * vb >= h) t = 2 * iy - h;
    else if (iy - vb < y0) t = 2 * (iy - vb);
    else if (iy + vb > y0 + h) t = 2 * (iy + vb - h);
    if (l + 2 * w > 2 * R.w) l = 2 * (R.w - w);
    if (l < 0) l = 0;
    if (t + 2 * h > 2 * R.h) t = 2 * (R.h - h);
    if (t < 0) t = 0;
    if (hs >= 0) {
        if (l < 2 * (x0 - hs)) l = 2 * (x0 - hs);
        if (l > 2 * (x0 + hs)) l = 2 * (x0 + hs);
    }
    if (vs >= 0) {
        if (t < 2 * (y0 - vs)) t = 2 * (y0 - vs);
        if (t > 2 * (y0 + vs)) t = 2 * (y0 + vs);
    }
    set_half(&R.view[i].x, l);
    set_half(&R.view[i].y, t);
    return 1;
}
static void view_follow_fp(int i, Instance *in);
void room_update_views(void) {
    int i;
    if (!R.views_enabled) return;
    for (i = 0; i < 8; i++) {
        Instance *in;
        if (!R.view[i].visible || R.view[i].obj < 0) continue;
        in = inst_resolve_first(R.view[i].obj);
        if (!in) continue;
#ifdef UT_SELFCHECK
        {
            double x0 = R.view[i].x, y0 = R.view[i].y, xf, yf;
            view_follow_fp(i, in);
            xf = R.view[i].x;
            yf = R.view[i].y;
            R.view[i].x = x0;
            R.view[i].y = y0;
            if (view_follow_int(i, in)) SELFCHECK(dbl_same(&xf, &R.view[i].x) && dbl_same(&yf, &R.view[i].y), "view");
            R.view[i].x = x0;
            R.view[i].y = y0;
        }
#endif
        if (UT_FIXED_PATHS && view_follow_int(i, in)) continue;
        view_follow_fp(i, in);
    }
}
static void view_follow_fp(int i, Instance *in) {
    {
        double l, t, w, h, ix, iy;
        w = R.view[i].w;
        h = R.view[i].h;
        l = R.view[i].x;
        t = R.view[i].y;
        ix = in->x;
        iy = in->y;
        if (2 * R.view[i].hborder >= w) l = ix - w / 2;
        else if (ix - R.view[i].hborder < l) l = ix - R.view[i].hborder;
        else if (ix + R.view[i].hborder > l + w) l = ix + R.view[i].hborder - w;
        if (2 * R.view[i].vborder >= h) t = iy - h / 2;
        else if (iy - R.view[i].vborder < t) t = iy - R.view[i].vborder;
        else if (iy + R.view[i].vborder > t + h) t = iy + R.view[i].vborder - h;
        if (l + w > R.w) l = R.w - w;
        if (l < 0) l = 0;
        if (t + h > R.h) t = R.h - h;
        if (t < 0) t = 0;
        if (R.view[i].hspeed >= 0) {
            if (l < R.view[i].x - R.view[i].hspeed) l = R.view[i].x - R.view[i].hspeed;
            if (l > R.view[i].x + R.view[i].hspeed) l = R.view[i].x + R.view[i].hspeed;
        }
        if (R.view[i].vspeed >= 0) {
            if (t < R.view[i].y - R.view[i].vspeed) t = R.view[i].y - R.view[i].vspeed;
            if (t > R.view[i].y + R.view[i].vspeed) t = R.view[i].y + R.view[i].vspeed;
        }
        R.view[i].x = l;
        R.view[i].y = t;
    }
}
