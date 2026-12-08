/* One game step: event ordering follows GameMaker 1.4 */
#include "gm.h"
#include "prof.h"

uint32_t g_frame;
uint32_t g_spr_gen;
double g_current_time_ms;
int g_fps = 30;

static Instance **tmpbuf;
static int tmpcap;

void step_init(void) { }

/* Events of one kind run object by object in object index order, for the instances each object
 * has when its turn comes.  Only objects with instances and that kind of event are visited
 * (g_live_ev); a list can change while events run, so the next object is looked up again after
 * every one. */

/* snapshot of instances of exactly object o (not descendants) */
static int snap_obj(int o, Instance ***out, int base) {
    Instance *in;
    int n = 0;
    Object *ob = &G.obj[o];
    if (base + ob->count + 1 > tmpcap) {
        tmpcap = (base + ob->count + 1) * 2;
        tmpbuf = (Instance **)xrealloc(tmpbuf, sizeof(Instance *) * tmpcap);
    }
    for (in = ob->first; in; in = in->onext)
        if (!in->marked && in->active) tmpbuf[base + n++] = in;
    *out = tmpbuf + base;
    return n;
}

static void run_slot(int slot, const LiveList *live) {
    int pos = 0, o = -1;
    for (;;) {
        Instance **l;
        int n;
        Handler *h;
        pos = live_after(live, o, pos);
        if (pos >= live->n) break;
        o = live->obj[pos];
        n = snap_obj(o, &l, 0);
        if (!n) continue;
        /* copy since nested events may reuse the buffer */
        {
            Instance *local[64];
            Instance **lst = n <= 64 ? local : (Instance **)xmalloc(sizeof(Instance *) * n);
            memcpy(lst, l, sizeof(Instance *) * n);
            h = obj_handler(o, slot);
            if (__builtin_expect(g_vm_cold, 0)) vm_run_event_cold(h, o, lst, n);   /* the Flowey fight, -objprof (vm.c) */
            else vm_run_event(h, o, lst, n);
            if (lst != local) free(lst);
        }
    }
}

static int any_key_down(void) { return key_down(1); }
static int any_key_pressed(void) { return key_pressed(1); }
static int any_key_released(void) { return key_released(1); }

static void run_keys(int kind) {
    const LiveList *live = &g_live_ev[LC_KEY + kind];
    int j, e, pos = 0, o = -1;
    for (;;) {
        Object *ob;
        Instance **l, *local[64], **lst;
        int n;
        pos = live_after(live, o, pos);
        if (pos >= live->n) break;
        o = live->obj[pos];
        ob = &G.obj[o];
        n = snap_obj(o, &l, 0);
        if (!n) continue;
        lst = n <= 64 ? local : (Instance **)xmalloc(sizeof(Instance *) * n);
        memcpy(lst, l, sizeof(Instance *) * n);
        for (e = 0; e < ob->nsub[kind]; e++) {
            int key = ob->sub[kind][e].sub, fire;
            if (kind == 0) fire = key == 1 ? any_key_down() : key == 0 ? !any_key_down() : key_down(key);
            else if (kind == 1) fire = key == 1 ? any_key_pressed() : key == 0 ? 0 : key_pressed(key);
            else if (kind == 2) fire = key == 1 ? any_key_released() : key == 0 ? 0 : key_released(key);
            else fire = 0;
            if (!fire) continue;
            for (j = 0; j < n; j++) {
                Instance *in = lst[j];
                if (in->marked || !in->active || in->obj != o) continue;
                g_event_sub = key;
                event_perform_handler(in, in, &G.handlers[ob->sub[kind][e].h]);
            }
        }
        if (lst != local) free(lst);
    }
}

extern int g_text_fast;      /* natives.c writer_more */
static inline __attribute__((always_inline)) void do_alarms(void) {
    Instance *in, *last = g_inst_last;
    for (in = g_inst_first; in; in = in->next) {
        int i;
        if (in->alarm_mask && !in->marked && in->active) {
            for (i = 0; i < 12; i++) {
                int n, fire;
                if (!(in->alarm_mask & (1 << i))) continue;
                if (UT_FIXED_PATHS && dbl_get_int(&in->alarm[i], &n)) {
                    /* a whole number of steps (the usual case): counted down as an integer */
#ifdef UT_SELFCHECK
                    {
                        double w = in->alarm[i];
                        int wfire = 0, wclear = 0;
                        if (w > 0) { w -= 1; wfire = w <= 0; } else wclear = 1;
                        SELFCHECK(wclear == (n <= 0) && (wclear || wfire == (n == 1)) && (wclear || wfire || w == n - 1), "alarm");
                    }
#endif
                    if (n <= 0) { in->alarm_mask &= ~(1 << i); continue; }
                    fire = n == 1;
                    if (!fire) dbl_set_int(&in->alarm[i], n - 1);
                } else if (in->alarm[i] > 0) {
                    in->alarm[i] -= 1;
                    fire = in->alarm[i] <= 0;
                } else { in->alarm_mask &= ~(1 << i); continue; }
                if (fire) {
                    in->alarm[i] = -1;
                    in->alarm_mask &= ~(1 << i);
                    event_perform(in, in, EV_ALARM0 + i, 0);
                    if (in->marked) break;
                    if (i == 0 && g_text_fast) { extern void writer_more(Instance *in); writer_more(in); if (in->marked) break; }
                }
            }
        }
        if (in == last) break;
    }
}

void path_update(Instance *in);


/* The gravity's step where its direction is straight up or down (a monster's dust: 90, ~960 particles; sin is exactly
 * +-1, cos a tiny number): gy = gravity * +-1 is +-gravity, and hspeed + gravity * cos is hspeed itself where that
 * product is below half a unit of hspeed's last place - told from the top 21 bits of the two factors, a bound above the
 * product.  The same values as the two products and the sum (no FPU: three library calls less a particle); 0: not so. */
static inline int grav_quick(Instance *in, double gc, double gs) {
    const uint32_t ch = DBL_HI(&gc), gh = DBL_HI(&in->gravity), hh = DBL_HI(&in->hspeed);
    const int ec = (int)((ch >> 20) & 0x7FF), eg = (int)((gh >> 20) & 0x7FF), eh = (int)((hh >> 20) & 0x7FF);
    double gy;
    int sh;
    if ((DBL_HI(&gs) & 0x7FFFFFFFu) != 0x3FF00000u || DBL_LO(&gs)) return 0;           /* sin: +-1 */
    if (!ec || ec == 0x7FF || !eg || eg == 0x7FF || !eh || eh == 0x7FF) return 0;    /* normal numbers only */
    /* |gravity * cos| < (mg + 1)(mc + 1) 2^(eg + ec - 2 * 1023 - 40); half hspeed's last place is 2^(eh - 1023 - 53) */
    sh = eh - eg - ec + 1023 - 13;
    if (sh < 42) {
        uint64_t m = (uint64_t)((gh & 0xFFFFFu) | 0x100000u) + 1, mc = (uint64_t)((ch & 0xFFFFFu) | 0x100000u) + 1;
        if (sh < 0 || m * mc >= (uint64_t)1 << sh) return 0;
    }
    gy = in->gravity;
    if ((int32_t)DBL_HI(&gs) < 0) ((DBits *)&gy)->w[1] ^= 0x80000000u;                  /* gravity * -1 */
#ifdef UT_SELFCHECK
    {
        double wx = in->hspeed + in->gravity * gc, wy = in->gravity * gs;
        SELFCHECK(dbl_same(&wx, &in->hspeed) && dbl_same(&wy, &gy), "gravity up/down");
    }
#endif
    inst_set_hv(in, in->hspeed, in->vspeed - gy);
    return 1;
}

/* park: the Lite / Plain Flowey fight leaves its parked eye shots where they are (natives.c, spec 070) */
static inline __attribute__((always_inline)) void do_motion_(const int park) {
    Instance *in;
    for (in = g_inst_first; in; in = in->next) {
        if (in->marked || !in->active) continue;
        if (park && inst_parked(in)) continue;
        /* nothing to do (walls, markers: most of a room's instances): no path and friction, gravity, hspeed, vspeed all
         * +-0 - the tests below on their bits at once (dbl_nonzero: -0 is 0), without their branches (rig profile: the
         * pass was 2.1% of a Snowdin frame for its ~330 instances) */
        if (in->path_index < 0 &&
            !((DBL_LO(&in->friction) | DBL_LO(&in->gravity) | DBL_LO(&in->hspeed) | DBL_LO(&in->vspeed)) |
              ((DBL_HI(&in->friction) | DBL_HI(&in->gravity) | DBL_HI(&in->hspeed) | DBL_HI(&in->vspeed)) << 1)))
            continue;
        if (dbl_nonzero(&in->friction) && dbl_nonzero(inst_speed(in))) {
            double s = in->speed_;
            SELFCHECK(dbl_gt0(&s) == (s > 0), "friction");
            if (dbl_gt0(&s)) { s -= in->friction; SELFCHECK(dbl_lt0(&s) == (s < 0), "friction"); if (dbl_lt0(&s)) s = 0; }
            else { s += in->friction; SELFCHECK(dbl_gt0(&s) == (s > 0), "friction"); if (dbl_gt0(&s)) s = 0; }
            inst_set_speed(in, s);
        }
        if (dbl_nonzero(&in->gravity)) {
            /* the cosine and the sine of the gravity's direction: nearly always the same direction
             * (down) for everything that falls, while the strength often differs per instance
             * (dust particles) - so only the direction is remembered; gravity * cos(r) is the
             * same product as before (cos returns a rounded double, see NOTES) */
            static double gd, gc, gs;
            static int gd_ok;
            double gx, gy;
            if (!gd_ok || !dbl_same(&gd, &in->gravity_direction)) {
                double r = in->gravity_direction * M_PI / 180.0;
                gc = cos(r);
                gs = sin(r);
                gd = in->gravity_direction;
                gd_ok = 1;
            }
            if (!(UT_FIXED_PATHS && grav_quick(in, gc, gs))) {
                gx = in->gravity * gc;
                gy = in->gravity * gs;
                inst_set_hv(in, in->hspeed + gx, in->vspeed - gy);
            }
        }
        if (in->path_index >= 0) path_update(in);
        if (dbl_nonzero(&in->hspeed)) in->x += in->hspeed;
        if (dbl_nonzero(&in->vspeed)) in->y += in->vspeed;
    }
}
static void do_motion(void) {
    if (g_park_obj >= 0) do_motion_(1);
    else do_motion_(0);
}

int inst_room_side(Instance *in, int w, int h);       /* collide.c */
/* natives.c: the parked eye shots (gm.h inst_parked_out), and the events that change nothing */
int noop_class(const Handler *h);
int noop_now(Instance *in, int cls);
int noop_all(int cls);
extern int g_noop_inv;
extern int g_geo_int;                                  /* gfx.c: the 387 is slow next to the CPU (a 386 / 486) */
extern int g_ffast_on;
int inst_far_apart(Instance *a, Instance *b);
int inst_bbox_valid(const Instance *in);
int inst_room_side_moved(Instance *in, int w, int h);  /* collide.c: inst_bbox_valid(in) ? 0 : inst_room_side(in, w, h) */
int flite_hit(Instance *a, Instance *b);               /* collide.c: Lite's Flowey fight, anything against the heart */
extern int g_flite_col, g_flite_cmp;
int flite_cmp(Instance *a, Instance *b, int fh);
extern int g_reach_rejects;
/* fight: 1 in the last Flowey fight (g_ffast_on) or with its reach tests (g_reach_rejects); the other rooms take
 * the copy made with fight 0, which has none of the fight's tests */
static inline __attribute__((always_inline)) void do_outside_(const int fight) {
    const LiveList *live = &g_live_ev[LC_OUTSIDE];
    int j, slot = EV_OTHER(OTHER_OUTSIDE), pos = 0, o = -1;
    /* in battles too: their bullets move, so their boxes would be made again every step (the True
     * Lab's butterfly swarm).  In the x87 program only for rotated ones without collision events: there
     * an upright box costs less than the test, and a box that the collisions need anyway gains nothing. */
    static int battle_room = -2;
    int reach_bat;
    if (battle_room == -2) {
        battle_room = -1;
        for (j = 0; j < G.nroom; j++) if (!strcmp(G.room[j].name->s, "room_battle")) { battle_room = j; break; }
    }
    reach_bat = !g_reach_rejects && R.index == battle_room;
    g_noop_inv = -1;
    for (;;) {
        Instance **l, *local[64], **lst;
        int n, rr, ncls, park;
        Handler *h;
        pos = live_after(live, o, pos);
        if (pos >= live->n) break;
        o = live->obj[pos];
        /* the reach test for this object's instances: 1 all of them, 2 the rotated ones, 0 none.  (The 387 program where
         * its 387 is slow, g_geo_int, as the no-FPU one: the integer test spares the box - the monster dust's ~960
         * particles made one each a frame, ~9% of a 386DX-40's frame) */
        rr = g_reach_rejects ? 1 : !reach_bat ? 0 : (UT_FIXED_PATHS || g_geo_int) ? 1 : G.obj[o].nsub[SUB_COLLISION] ? 0 : 2;
        h = obj_handler(o, slot);
        n = snap_obj(o, &l, 0);
        if (!n) continue;
        /* the fight drawn the fast way: an event that would change nothing is not tested for (natives.c, spec 069) */
        ncls = fight && g_ffast_on ? noop_class(h) : 0;
        park = fight && o == g_park_obj;
        lst = n <= 64 ? local : (Instance **)xmalloc(sizeof(Instance *) * n);
        memcpy(lst, l, sizeof(Instance *) * n);
        for (j = 0; j < n; j++) {
            Instance *in = lst[j];
            BBox bb;
            int out, side;
            if (in->marked || !in->active) continue;
            if (fight && ((park && inst_parked_out(in)) || (ncls && noop_now(in, ncls)))) continue;
            /* well inside the room or far outside: no box needed (moving rotated bullets made one
             * every frame) */
            /* (the Flowey fight: always the reach test, its reach is cached per instance; battles: the
             * True Lab rule above) */
            side = fight && g_reach_rejects ? inst_room_side(in, R.w, R.h)
                 : !rr || (rr == 2 && dzero(in->image_angle)) ? 0 : inst_room_side_moved(in, R.w, R.h);
            if (side) {
                SELFCHECK(!inst_bbox(in, &bb) || (side < 0) == (bb.r < 0 || bb.l > R.w || bb.b < 0 || bb.t > R.h), "room side");
                if (side < 0) { event_perform_handler(in, in, h); g_noop_inv = -1; }
                continue;
            }
            if ((UT_FIXED_PATHS || g_geo_int) && inst_bbox_cached(in) && in->bi_ok) {
                out = in->bi_r < 0 || in->bi_l > R.w || in->bi_b < 0 || in->bi_t > R.h;
                SELFCHECK(inst_bbox(in, &bb) && out == (bb.r < 0 || bb.l > R.w || bb.b < 0 || bb.t > R.h), "outside");
            }
            else if (inst_bbox(in, &bb)) out = bb.r < 0 || bb.l > R.w || bb.b < 0 || bb.t > R.h;
            else out = in->x < 0 || in->x > R.w || in->y < 0 || in->y > R.h;
            if (out) { event_perform_handler(in, in, h); g_noop_inv = -1; }
        }
        if (lst != local) free(lst);
    }
}

static void do_outside(void) {
    if (g_ffast_on || g_reach_rejects) do_outside_(1);
    else do_outside_(0);
}

static inline __attribute__((always_inline)) void do_collisions_(const int fight) {
    const LiveList *live = &g_live_ev[LC_COLLISION];
    int j, e, pos = 0, o = -1;
    g_noop_inv = -1;
    for (;;) {
        Object *ob;
        Instance **l, **lst;
        int n;
        pos = live_after(live, o, pos);
        if (pos >= live->n) break;
        o = live->obj[pos];
        ob = &G.obj[o];
        n = snap_obj(o, &l, 0);
        if (!n) continue;
        lst = (Instance **)xmalloc(sizeof(Instance *) * n);
        memcpy(lst, l, sizeof(Instance *) * n);
        for (e = 0; e < ob->nsub[SUB_COLLISION]; e++) {
            int target = ob->sub[SUB_COLLISION][e].sub;
            Handler *h = &G.handlers[ob->sub[SUB_COLLISION][e].h];
            Instance **others;
            int no, k, ncls = 0, all = -1;      /* all: the event changes nothing for any instance now (-1: not asked) */
            no = inst_collect(target, &others);
            if (fight && g_ffast_on && no && (ncls = noop_class(h)) != 0) {
                /* (spec 069: only where no instance it is tested against is solid - a solid pair moves back first) */
                for (k = 0; k < no; k++) if (others[k]->solid) { ncls = 0; break; }
            }
            for (j = 0; j < n && no; j++) {
                Instance *a = lst[j];
                int have_a = 0;
                if (a->marked || !a->active) continue;
                if (fight) {
                    if (inst_parked(a)) continue;
                    if (ncls && !a->solid) {
                        if (all < 0) all = noop_all(ncls);
                        if (all || noop_now(a, ncls)) continue;
                    }
                }
                for (k = 0; k < no; k++) {
                    Instance *b = others[k];
                    if (b == a || b->marked || !b->active) continue;
                    /* Lite's Flowey fight: anything against the heart by the cheaper test (collide.c flite_hit) */
                    if (fight && g_flite_col) {
                        int fh = flite_hit(a, b);
                        if (__builtin_expect(g_flite_cmp, 0) && fh >= 0) fh = flite_cmp(a, b, fh);  /* (test) */
                        if (fh == 0) continue;
                        if (fh > 0) goto hit;
                    }
                    /* far apart (a few integer operations): no boxes need making for "no" */
                    if (fight && g_reach_rejects && inst_far_apart(a, b)) continue;
                    /* nothing runs between two tests, so a's box is checked once per event;
                     * boxes that do not overlap (whole numbers, compared as integers where they
                     * fit) need no further test */
                    if (!have_a) {
                        if (!inst_bbox_cached(a)) break;
                        have_a = 1;
                    }
                    if (!inst_bbox_cached(b)) continue;
                    if (a->bi_ok && b->bi_ok) {
                        if (a->bi_l > b->bi_r || b->bi_l > a->bi_r || a->bi_t > b->bi_b || b->bi_t > a->bi_b) continue;
                    } else {
                        inst_bc_dbl(a);
                        inst_bc_dbl(b);
                        if (a->bc_l > b->bc_r || b->bc_l > a->bc_r || a->bc_t > b->bc_b || b->bc_t > a->bc_b) continue;
                    }
                    if (!collide_inst_inst(a, b)) continue;
                hit:
                    if (a->solid || b->solid) {
                        /* either solid: BOTH back where they were, path positions too, before the event (GameMaker's
                         * HandleCollision - the HTML5 runner's Events.js; GM8's the same, OpenGMK).  Only a moved back
                         * before: a solid trigger with the event (obj_sansbyetrigger after the Papyrus scene) kept the
                         * player inside it, so its event started Sans's dialogue again every step - the text piled up
                         * and the game seemed to freeze */
                        a->x = a->xprevious;
                        a->y = a->yprevious;
                        a->path_position = a->path_positionprevious;
                        b->x = b->xprevious;
                        b->y = b->yprevious;
                        b->path_position = b->path_positionprevious;
                    }
                    g_event_sub = target;
                    event_perform_handler(a, b, h);
                    all = -1;
                    g_noop_inv = -1;
                    have_a = 0;
                    if (a->marked) break;
                }
            }
            if (others) inst_free_list(others);
        }
        free(lst);
    }
}

static void do_collisions(void) {
    if (g_ffast_on || g_reach_rejects) do_collisions_(1);
    else do_collisions_(0);
}

/* fixed: the integer paths (UT_FIXED_PATHS; the x87 build too in the last Flowey fight: a hundred instances there) */
static inline __attribute__((always_inline)) void do_animation_(const int fixed, const int park) {
    Instance *in;
    for (in = g_inst_first; in; in = in->next) {
        int nf, fl, spd;
        Handler *h;
        if (in->marked || !in->active) continue;
        if (park && inst_parked(in)) continue;          /* (natives.c, spec 070) */
        if (in->sprite_index < 0 || in->sprite_index >= G.nspr) continue;
        /* a one-frame sprite at frame +0 and speed 1 (walls, markers: most of a room's instances) goes 0 -> 1 -> 0 and
         * ends its animation: with no event for that, nothing changes (the fixed path below writes the same +0).  The
         * sprite's frame count and the object's event bit asked once per (sprite, object, sprite generation): kept in
         * the instance (the two table lookups were most of this pass's 2.9% of a Snowdin frame on the 386) */
        if (fixed && !DBL_LO(&in->image_index) && !DBL_HI(&in->image_index) && !DBL_LO(&in->image_speed) &&
            DBL_HI(&in->image_speed) == 0x3FF00000u) {
            if (in->an_spr1 != in->sprite_index + 1 || in->an_obj != in->obj || in->an_gen != g_spr_gen) {
                in->an_spr1 = in->sprite_index + 1;
                in->an_obj = in->obj;
                in->an_gen = g_spr_gen;
                in->an_one = G.spr[in->sprite_index].nframes == 1 &&
                    ((unsigned)in->obj >= (unsigned)G.nobj ||
                     !((G.obj[in->obj].evmask[EV_OTHER(OTHER_ANIM_END) >> 5] >> (EV_OTHER(OTHER_ANIM_END) & 31)) & 1));
            }
            if (in->an_one) continue;
        }
        nf = G.spr[in->sprite_index].nframes;
        if (fixed && dbl_get_int(&in->image_index, &fl) && dbl_get_int(&in->image_speed, &spd) && nf < (1 << 20)) {
            /* whole numbers (a one-frame sprite at the default speed 1 goes 0 -> 1 -> 0 every
             * step): the same sums on integers */
#ifdef UT_SELFCHECK
            double w = in->image_index + in->image_speed;
            int wev = 0;
            if (nf > 0) {
                if (w >= nf) { w -= nf; wev = 1; }
                else if (w < 0) { w += nf; wev = 1; }
            }
#endif
            fl += spd;
            if (nf > 0 && (fl >= nf || fl < 0)) {
                dbl_set_int(&in->image_index, fl >= nf ? fl - nf : fl + nf);
                SELFCHECK(wev && dbl_same(&w, &in->image_index), "animation end");
                h = obj_handler(in->obj, EV_OTHER(OTHER_ANIM_END));
                if (h) event_perform_handler(in, in, h);
            } else {
                if (spd) dbl_set_int(&in->image_index, fl);
                SELFCHECK(!wev && dbl_same(&w, &in->image_index), "animation");
            }
            continue;
        }
        if (fixed) {
            /* "index >= nf" and "index < 0" are questions about floor(index) */
#ifdef UT_SELFCHECK
            double w = in->image_index + in->image_speed;
#endif
            dbl_acc(&in->image_index, &in->image_speed);
            if (!dbl_floor_int(&in->image_index, &fl)) fl = in->image_index >= nf ? nf : in->image_index < 0 ? -1 : 0;
            SELFCHECK(dbl_same(&w, &in->image_index) && (nf <= 0 || ((fl >= nf) == (w >= nf) && (fl < 0) == (w < 0))), "animation index");
        } else {
            in->image_index += in->image_speed;
            fl = in->image_index >= nf ? nf : in->image_index < 0 ? -1 : 0;
        }
        if (nf > 0) {
            /* a one-frame sprite "ends" every step: few objects have an event for it */
            if (fl >= nf) {
                in->image_index -= nf;
                h = obj_handler(in->obj, EV_OTHER(OTHER_ANIM_END));
                if (h) event_perform_handler(in, in, h);
            } else if (fl < 0) {
                in->image_index += nf;
                h = obj_handler(in->obj, EV_OTHER(OTHER_ANIM_END));
                if (h) event_perform_handler(in, in, h);
            }
        }
    }
}

static void do_animation(void) {
    /* (the integer path in the 387 program too where its 387 is slow, g_geo_int: the same sums - whole numbers exactly,
     * the rest through the same double add - with a test on bits instead of two 387 compares an instance) */
    extern int g_geo_int;
    if (g_park_obj >= 0) do_animation_(1, 1);       /* (the fight: g_ffast_on) */
    else if (UT_FIXED_PATHS || g_ffast_on || g_geo_int) do_animation_(1, 0);
    else do_animation_(0, 0);
}

static void do_bg_scroll(void) {
    int i;
    for (i = 0; i < 8; i++) {
        dbl_acc(&R.bg[i].x, &R.bg[i].hspeed);
        dbl_acc(&R.bg[i].y, &R.bg[i].vspeed);
    }
}

void game_step(void) {
    Instance *in;
    for (in = g_inst_first; in; in = in->next) {
        dbl_copy(&in->xprevious, &in->x);
        dbl_copy(&in->yprevious, &in->y);
        dbl_copy(&in->path_positionprevious, &in->path_position);
    }
    PROF_PUSH(P_SEV);
    run_slot(EV_STEP_BEGIN, &g_live_ev[LC_STEP_BEGIN]);
    do_alarms();
    run_keys(0);
    run_keys(1);
    run_keys(2);
    run_slot(EV_STEP, &g_live_ev[LC_STEP]);
    PROF_POP();
    PROF_PUSH(P_SMOT);
    do_motion();
    PROF_POP();
    PROF_PUSH(P_SOUT);
    do_outside();
    PROF_POP();
    PROF_PUSH(P_SCOL);
    do_collisions();
    PROF_POP();
    PROF_PUSH(P_SEV);
    run_slot(EV_STEP_END, &g_live_ev[LC_STEP_END]);
    PROF_POP();
    do_bg_scroll();
    room_update_views();
}

void game_post_draw(void) {
    do_animation();
    g_frame++;
    {
        /* (test) UT_MAPSUM=N: every map's entries summed at frame N (a lazy map made first) */
        static int sumf = -2;
        if (sumf == -2) { const char *e = getenv("UT_MAPSUM"); sumf = e ? atoi(e) : -1; }
        if (sumf >= 0 && g_frame == (uint32_t)sumf) { extern void ds_map_sums(void); ds_map_sums(); }
    }
}

