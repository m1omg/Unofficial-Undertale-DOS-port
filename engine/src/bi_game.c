/* instance, room, event, collision, motion and path builtins */
#include "bi.h"

int g_relative;

int collide_inst_point_p(Instance *a, double x, double y, int prec);
int collide_inst_point_hit(Instance *a, double x, double y, int prec);
int collide_inst_rect_hit(Instance *a, double x1, double y1, double x2, double y2, int prec);
int collide_inst_rect_p(Instance *a, double x1, double y1, double x2, double y2, int prec);
int collide_inst_circle_p(Instance *a, double cx, double cy, double rad, int prec);
int collide_inst_line_p(Instance *a, double x1, double y1, double x2, double y2, int prec);

/* ------------------------------------------------------------ instances */
BI(instance_create) {
    Instance *in = inst_create(AI(argc, a, 2), AN(argc, a, 0), AN(argc, a, 1), 0, 1, g_self);
    ret_real(ret, in ? in->id : -4);
}
BI(action_create_object) {
    double x = AN(argc, a, 1), y = AN(argc, a, 2);
    Instance *in;
    if (g_relative && g_self) { x += g_self->x; y += g_self->y; }
    in = inst_create(AI(argc, a, 0), x, y, 0, 1, g_self);
    ret_real(ret, in ? in->id : -4);
}
BI(instance_destroy) {
    UNUSED;
    if (argc > 0) {
        Instance **l;
        int n = inst_collect(AI(argc, a, 0), &l), i;
        for (i = 0; i < n; i++) inst_destroy(l[i], 1);
        if (l) inst_free_list(l);
    } else if (g_self) inst_destroy(g_self, 1);
}
BI(action_kill_object) { UNUSED; if (g_self) inst_destroy(g_self, 1); }
BI(instance_exists) {
    int t = AI(argc, a, 0);
    if (t == -1) ret_real(ret, g_self && !g_self->marked);
    else if (t == -2) ret_real(ret, g_other && !g_other->marked);
    else ret_real(ret, inst_resolve_first(t) != NULL);
}
BI(instance_number) { ret_real(ret, inst_number(AI(argc, a, 0))); }
BI(instance_find) {
    Instance **l;
    int n = inst_collect(AI(argc, a, 0), &l), k = AI(argc, a, 1);
    ret_real(ret, (k >= 0 && k < n) ? l[k]->id : -4);
    if (l) inst_free_list(l);
}
BI(instance_position) {
    Instance **l;
    double x = AN(argc, a, 0), y = AN(argc, a, 1);
    int n = inst_collect(AI(argc, a, 2), &l), i;
    ret_real(ret, -4);
    for (i = 0; i < n; i++)
        if (collide_inst_point(l[i], x, y)) { ret_real(ret, l[i]->id); break; }
    if (l) inst_free_list(l);
}
BI(instance_nearest) {
    Instance **l;
    double x = AN(argc, a, 0), y = AN(argc, a, 1), best = 1e30;
    int n = inst_collect(AI(argc, a, 2), &l), i;
    ret_real(ret, -4);
    for (i = 0; i < n; i++) {
        double d = (l[i]->x - x) * (l[i]->x - x) + (l[i]->y - y) * (l[i]->y - y);
        if (d < best) { best = d; ret_real(ret, l[i]->id); }
    }
    if (l) inst_free_list(l);
}
BI(instance_change) { UNUSED; if (g_self) inst_change(g_self, AI(argc, a, 0), AI(argc, a, 1)); }
BI(instance_activate_all) { UNUSED; inst_activate_all(); }
BI(instance_activate_object) { UNUSED; inst_activate_object(AI(argc, a, 0)); }
BI(instance_deactivate_all) { UNUSED; inst_deactivate_all(AI(argc, a, 0)); }
BI(instance_deactivate_object) { UNUSED; inst_deactivate_object(AI(argc, a, 0)); }
BI(object_get_name) {
    int o = AI(argc, a, 0);
    if (o >= 0 && o < G.nobj) { str_ref(G.obj[o].name); ret_str(ret, G.obj[o].name); }
    else ret_cstr(ret, "<undefined>");
}
BI(object_get_parent) { int o = AI(argc, a, 0); ret_real(ret, (o >= 0 && o < G.nobj) ? G.obj[o].parent : -1); }
BI(object_is_ancestor) { ret_real(ret, AI(argc, a, 0) != AI(argc, a, 1) && obj_is_a(AI(argc, a, 0), AI(argc, a, 1))); }

/* --------------------------------------------------------------- events */
BI(event_inherited) {
    Handler *h = NULL;
    int par;
    UNUSED;
    if (g_event_obj < 0 || g_event_obj >= G.nobj) return;
    par = G.obj[g_event_obj].parent;
    if (par < 0) return;
    if (g_event_slot >= 0) h = obj_handler(par, g_event_slot);
    else h = find_sub_handler(par, -1 - g_event_slot, g_event_sub);
    if (h) event_perform_handler(g_self, g_other, h);
}
static int slot_for(int type, int sub) {
    switch (type) {
    case 0: return EV_CREATE;
    case 1: return EV_DESTROY;
    case 2: return sub >= 0 && sub < 12 ? EV_ALARM0 + sub : -100;
    case 3: return sub == 0 ? EV_STEP : sub == 1 ? EV_STEP_BEGIN : EV_STEP_END;
    case 7: return sub >= 0 && sub <= 25 ? EV_OTHER0 + sub : -100;
    case 8: return sub == 64 ? EV_DRAW_GUI : EV_DRAW;
    case 4: return -5;
    case 5: return -1;
    case 9: return -2;
    case 10: return -3;
    case 6: return -4;
    }
    return -100;
}
BI(event_perform) {
    int s = slot_for(AI(argc, a, 0), AI(argc, a, 1));
    UNUSED;
    if (s == -100 || !g_self) return;
    if (s >= 0) {
        Handler *h = obj_handler(g_self->obj, s);
        if (h) event_perform_handler(g_self, g_other, h);
    } else {
        Handler *h = find_sub_handler(g_self->obj, -1 - s, AI(argc, a, 1));
        if (h) event_perform_handler(g_self, g_other, h);
    }
}
BI(event_perform_object) {
    int s = slot_for(AI(argc, a, 1), AI(argc, a, 2));
    UNUSED;
    if (s >= 0 && g_self) {
        Handler *h = obj_handler(AI(argc, a, 0), s);
        if (h) event_perform_handler(g_self, g_other, h);
    }
}
BI(event_user) {
    int n = AI(argc, a, 0);
    UNUSED;
    if (g_self && n >= 0 && n < 16) {
        Handler *h = obj_handler(g_self->obj, EV_OTHER(OTHER_USER0 + n));
        if (h) event_perform_handler(g_self, g_other, h);
    }
}
BI(script_execute) {
    int s = AI(argc, a, 0);
    if (s >= 0 && s < G.nscripts) vm_run(G.script_code[s], g_self, g_other, argc - 1, a + 1, ret);
    else ret_real(ret, 0);
}
BI(script_exists) { int s = AI(argc, a, 0); ret_real(ret, s >= 0 && s < G.nscripts); }
BI(script_get_name) {
    int s = AI(argc, a, 0);
    if (s >= 0 && s < G.nscripts) { str_ref(G.script_names[s]); ret_str(ret, G.script_names[s]); }
    else ret_cstr(ret, "");
}

/* ----------------------------------------------------------------- room */
BI(room_goto) { UNUSED; g_room_goto = AI(argc, a, 0); }
BI(room_goto_next) { int r = room_next_of(R.index); UNUSED; if (r >= 0) g_room_goto = r; }
BI(room_goto_previous) { int r = room_prev_of(R.index); UNUSED; if (r >= 0) g_room_goto = r; }
BI(action_previous_room) { int r = room_prev_of(R.index); UNUSED; if (r >= 0) g_room_goto = r; }
BI(action_next_room) { int r = room_next_of(R.index); UNUSED; if (r >= 0) g_room_goto = r; }
BI(room_next) { ret_real(ret, room_next_of(AI(argc, a, 0))); }
BI(room_previous) { ret_real(ret, room_prev_of(AI(argc, a, 0))); }
BI(room_restart) { UNUSED; g_room_goto = R.index; }
BI(room_set_persistent) { UNUSED; room_set_persistent(AI(argc, a, 0), AI(argc, a, 1)); }
BI(room_get_name) {
    int r = AI(argc, a, 0);
    if (r >= 0 && r < G.nroom) { str_ref(G.room[r].name); ret_str(ret, G.room[r].name); }
    else ret_cstr(ret, "");
}
BI(room_exists) { int r = AI(argc, a, 0); ret_real(ret, r >= 0 && r < G.nroom); }
BI(game_end) { UNUSED; g_game_end = 1; }
BI(game_restart) { UNUSED; g_game_restart = 1; }

/* ---------------------------------------------------------- collisions */
static void collide_generic(RValue *ret, int obj, int notme, int (*test)(Instance *, void *), void *ctx) {
    Instance **l;
    int n = inst_collect(obj, &l), i;
    ret_real(ret, -4);
    for (i = 0; i < n; i++) {
        if (notme && l[i] == g_self) continue;
        if (test(l[i], ctx)) { ret_real(ret, l[i]->id); break; }
    }
    if (l) inst_free_list(l);
}
typedef struct { double v[4]; int prec; } CCtx;
static int t_circle(Instance *in, void *c) { CCtx *k = (CCtx *)c; return collide_inst_circle_p(in, k->v[0], k->v[1], k->v[2], k->prec); }
static int t_line(Instance *in, void *c) { CCtx *k = (CCtx *)c; return collide_inst_line_p(in, k->v[0], k->v[1], k->v[2], k->v[3], k->prec); }
/* Points and rectangles are tested against whole lists of instances (every wall of a room):
 * the bounding boxes, whole numbers, are compared as integers first and only instances whose
 * box is hit get the full test.  For a whole number n: x < n is floor(x) < n, x > n is ceil(x) > n. */
static int fits_int(double v) { return v > -1e9 && v < 1e9; }
BI(collision_point) {
    double x = AN(argc, a, 0), y = AN(argc, a, 1);
    int prec = AI(argc, a, 3), notme = AI(argc, a, 4), ints;
    int fx = 0, fy = 0, n, i;
    Instance **l;
    n = inst_collect(AI(argc, a, 2), &l);
    if (UT_FIXED_PATHS) ints = dbl_floor_int(&x, &fx) && dbl_floor_int(&y, &fy);
    else {
        ints = fits_int(x) && fits_int(y);
        if (ints) { fx = (int)floor(x); fy = (int)floor(y); }
    }
    ret_real(ret, -4);
    for (i = 0; i < n; i++) {
        Instance *in = l[i];
        if (notme && in == g_self) continue;
        if (!inst_bbox_cached(in)) continue;
#ifdef UT_SELFCHECK
        inst_bc_dbl(in);                /* (the checks below read the doubles) */
#endif
        if (ints && in->bi_ok) {
            /* (for whole l, r: x < l is floor(x) < l, x >= r + 1 is floor(x) > r - the box is [l, r + 1), as in
             * collide_inst_point_p; Gemini 4 Neon's review of 6.14 caught ceil here, wrong for x between r and r + 1) */
            SELFCHECK((fx < in->bi_l || fx > in->bi_r || fy < in->bi_t || fy > in->bi_b) ==
                      (x < in->bc_l || x >= in->bc_r + 1 || y < in->bc_t || y >= in->bc_b + 1), "collision_point box");
            if (fx < in->bi_l || fx > in->bi_r || fy < in->bi_t || fy > in->bi_b) continue;
            /* inside the box (the same test as in collide_inst_point_p, on whole numbers) */
            if (UT_FIXED_PATHS) {
                SELFCHECK(collide_inst_point_hit(in, x, y, prec) == collide_inst_point_p(in, x, y, prec), "collision_point");
                if (collide_inst_point_hit(in, x, y, prec)) { ret_real(ret, in->id); break; }
                continue;
            }
        } else {
            inst_bc_dbl(in);
            if (x < in->bc_l || x >= in->bc_r + 1 || y < in->bc_t || y >= in->bc_b + 1) continue;
        }
        if (collide_inst_point_p(in, x, y, prec)) { ret_real(ret, in->id); break; }
    }
    if (l) inst_free_list(l);
}
BI(collision_rectangle) {
    double x1 = AN(argc, a, 0), y1 = AN(argc, a, 1), x2 = AN(argc, a, 2), y2 = AN(argc, a, 3);
    int prec = AI(argc, a, 5), notme = AI(argc, a, 6), ints;
    int fx1 = 0, fy1 = 0, fx2 = 0, fy2 = 0, n, i;
    Instance **l;
    n = inst_collect(AI(argc, a, 4), &l);
    if (UT_FIXED_PATHS) {
        if (dbl_finite2(&x1, &x2) ? dbl_less_fin(&x2, &x1) : x1 > x2) { double q = x1; x1 = x2; x2 = q; }
        if (dbl_finite2(&y1, &y2) ? dbl_less_fin(&y2, &y1) : y1 > y2) { double q = y1; y1 = y2; y2 = q; }
        ints = dbl_floor_int(&x1, &fx1) && dbl_floor_int(&y1, &fy1) && dbl_floor_int(&x2, &fx2) && dbl_floor_int(&y2, &fy2);
    } else {
        if (x1 > x2) { double q = x1; x1 = x2; x2 = q; }
        if (y1 > y2) { double q = y1; y1 = y2; y2 = q; }
        ints = fits_int(x1) && fits_int(y1) && fits_int(x2) && fits_int(y2);
        if (ints) { fx1 = (int)floor(x1); fy1 = (int)floor(y1); fx2 = (int)floor(x2); fy2 = (int)floor(y2); }
    }
    ret_real(ret, -4);
    for (i = 0; i < n; i++) {
        Instance *in = l[i];
        if (notme && in == g_self) continue;
        if (!inst_bbox_cached(in)) continue;
#ifdef UT_SELFCHECK
        inst_bc_dbl(in);                /* (the checks below read the doubles) */
#endif
        if (ints && in->bi_ok) {
            /* (for whole l, r: l > x2 is l > floor(x2), x1 >= r + 1 is floor(x1) > r - the box is [l, r + 1), as in
             * collide_inst_rect_p; ceil(x1) here, as in 6.14, was wrong for x1 between r and r + 1) */
            SELFCHECK((in->bi_l > fx2 || fx1 > in->bi_r || in->bi_t > fy2 || fy1 > in->bi_b) ==
                      (in->bc_l > x2 || x1 >= in->bc_r + 1 || in->bc_t > y2 || y1 >= in->bc_b + 1), "collision_rectangle box");
            if (in->bi_l > fx2 || fx1 > in->bi_r || in->bi_t > fy2 || fy1 > in->bi_b) continue;
            /* the boxes overlap (the same test as in collide_inst_rect_p, on whole numbers) */
            if (UT_FIXED_PATHS) {
                SELFCHECK(collide_inst_rect_hit(in, x1, y1, x2, y2, prec) == collide_inst_rect_p(in, x1, y1, x2, y2, prec), "collision_rectangle");
                if (collide_inst_rect_hit(in, x1, y1, x2, y2, prec)) { ret_real(ret, in->id); break; }
                continue;
            }
        } else {
            inst_bc_dbl(in);
            if (in->bc_l > x2 || x1 >= in->bc_r + 1 || in->bc_t > y2 || y1 >= in->bc_b + 1) continue;
        }
        if (collide_inst_rect_p(in, x1, y1, x2, y2, prec)) { ret_real(ret, in->id); break; }
    }
    if (l) inst_free_list(l);
}
BI(collision_circle) {
    CCtx c;
    c.v[0] = AN(argc, a, 0); c.v[1] = AN(argc, a, 1); c.v[2] = AN(argc, a, 2); c.prec = AI(argc, a, 4);
    if (UT_FIXED_PATHS) {
        /* The square around the circle against the boxes, as whole numbers, before the real
         * test: the first thing collide_inst_circle_p does, once for all the instances.  (For a
         * whole number n: n > v is n > floor(v), v > n is ceil(v) > n.) */
        double xr = c.v[0] + c.v[2], xl = c.v[0] - c.v[2], yb = c.v[1] + c.v[2], yt = c.v[1] - c.v[2];
        int fxr, cxl, fyb, cyt, notme = AI(argc, a, 5), n, i;
        Instance **l;
        if (dbl_floor_int(&xr, &fxr) && dbl_ceil_int(&xl, &cxl) && dbl_floor_int(&yb, &fyb) && dbl_ceil_int(&yt, &cyt)) {
            n = inst_collect(AI(argc, a, 3), &l);
            ret_real(ret, -4);
            for (i = 0; i < n; i++) {
                Instance *in = l[i];
                if (notme && in == g_self) continue;
                if (inst_bbox_cached(in) && in->bi_ok) {
                    int away = in->bi_l > fxr || cxl > in->bi_r + 1 || in->bi_t > fyb || cyt > in->bi_b + 1;
                    SELFCHECK(!away || !collide_inst_circle_p(in, c.v[0], c.v[1], c.v[2], c.prec), "collision_circle box");
                    if (away) continue;
                }
                if (collide_inst_circle_p(in, c.v[0], c.v[1], c.v[2], c.prec)) { ret_real(ret, in->id); break; }
            }
            if (l) inst_free_list(l);
            return;
        }
    }
    collide_generic(ret, AI(argc, a, 3), AI(argc, a, 5), t_circle, &c);
}
BI(collision_line) {
    CCtx c;
    c.v[0] = AN(argc, a, 0); c.v[1] = AN(argc, a, 1); c.v[2] = AN(argc, a, 2); c.v[3] = AN(argc, a, 3);
    c.prec = AI(argc, a, 5);
    collide_generic(ret, AI(argc, a, 4), AI(argc, a, 6), t_line, &c);
}
/* place_meeting family (self moved to x,y) */
static int place_test(Instance *self, double x, double y, int obj, int free_mode, int *hit) {
    double ox = self->x, oy = self->y;
    Instance **l;
    int n, i, res = 0;
    self->x = x;
    self->y = y;
    n = inst_collect(obj, &l);
    for (i = 0; i < n; i++) {
        if (l[i] == self) continue;
        if (free_mode && !l[i]->solid) continue;
        if (collide_inst_inst(self, l[i])) { res = 1; if (hit) *hit = l[i]->id; break; }
    }
    if (l) inst_free_list(l);
    self->x = ox;
    self->y = oy;
    return res;
}
BI(place_meeting) { ret_real(ret, g_self ? place_test(g_self, AN(argc, a, 0), AN(argc, a, 1), AI(argc, a, 2), 0, NULL) : 0); }
BI(place_free) { ret_real(ret, g_self ? !place_test(g_self, AN(argc, a, 0), AN(argc, a, 1), -3, 1, NULL) : 1); }
BI(place_empty) { ret_real(ret, g_self ? !place_test(g_self, AN(argc, a, 0), AN(argc, a, 1), -3, 0, NULL) : 1); }
BI(instance_place) {
    int hit = -4;
    if (g_self) place_test(g_self, AN(argc, a, 0), AN(argc, a, 1), AI(argc, a, 2), 0, &hit);
    ret_real(ret, hit);
}

/* --------------------------------------------------------------- motion */
BI(action_move) {
    const char *dirs = AS(argc, a, 0);
    static const int dirmap[9] = {225, 270, 315, 180, -1, 0, 135, 90, 45};
    int cand[9], n = 0, i;
    UNUSED;
    if (!g_self) return;
    for (i = 0; i < 9 && dirs[i]; i++)
        if (dirs[i] == '1') cand[n++] = i;
    if (!n) return;
    i = cand[(int)gm_random(n) % n];
    if (dirmap[i] < 0) inst_set_speed(g_self, 0);
    else {
        *inst_direction(g_self) = dirmap[i];
        inst_set_speed(g_self, g_relative ? g_self->speed_ + AN(argc, a, 1) : AN(argc, a, 1));
        inst_set_direction(g_self, dirmap[i]);
    }
}
BI(motion_set) { UNUSED; if (g_self) { *inst_direction(g_self) = AN(argc, a, 0); inst_set_speed(g_self, AN(argc, a, 1)); inst_set_direction(g_self, AN(argc, a, 0)); } }
BI(action_set_motion) {
    UNUSED;
    if (!g_self) return;
    if (g_relative) {
        double r = AN(argc, a, 0) * M_PI / 180.0, sp = AN(argc, a, 1);
        inst_set_hspeed(g_self, g_self->hspeed + sp * cos(r));
        inst_set_vspeed(g_self, g_self->vspeed - sp * sin(r));
    } else {
        *inst_direction(g_self) = AN(argc, a, 0);
        inst_set_speed(g_self, AN(argc, a, 1));
        inst_set_direction(g_self, AN(argc, a, 0));
    }
}
BI(action_move_point) {
    double x = AN(argc, a, 0), y = AN(argc, a, 1);
    UNUSED;
    if (!g_self) return;
    if (g_relative) { x += g_self->x; y += g_self->y; }
    *inst_direction(g_self) = atan2(-(y - g_self->y), x - g_self->x) * 180.0 / M_PI;
    if (g_self->direction_ < 0) g_self->direction_ += 360;
    inst_set_speed(g_self, AN(argc, a, 2));
}
BI(move_towards_point) {
    double x = AN(argc, a, 0), y = AN(argc, a, 1);
    UNUSED;
    if (!g_self) return;
    *inst_direction(g_self) = atan2(-(y - g_self->y), x - g_self->x) * 180.0 / M_PI;
    if (g_self->direction_ < 0) g_self->direction_ += 360;
    inst_set_speed(g_self, AN(argc, a, 2));
}
BI(action_move_to) {
    double x = AN(argc, a, 0), y = AN(argc, a, 1);
    UNUSED;
    if (!g_self) return;
    if (g_relative) { x += g_self->x; y += g_self->y; }
    g_self->x = x;
    g_self->y = y;
}
BI(action_set_alarm) {
    int n = AI(argc, a, 1);
    double v = AN(argc, a, 0);
    UNUSED;
    if (!g_self || n < 0 || n >= 12) return;
    g_self->alarm[n] = g_relative ? g_self->alarm[n] + v : v;
    if (g_self->alarm[n] > 0) g_self->alarm_mask |= 1 << n;
}
BI(action_set_friction) { UNUSED; if (g_self) g_self->friction = g_relative ? g_self->friction + AN(argc, a, 0) : AN(argc, a, 0); }
BI(action_set_gravity) {
    UNUSED;
    if (!g_self) return;
    g_self->gravity_direction = AN(argc, a, 0);
    g_self->gravity = g_relative ? g_self->gravity + AN(argc, a, 1) : AN(argc, a, 1);
}
BI(action_set_hspeed) { UNUSED; if (g_self) inst_set_hspeed(g_self, g_relative ? g_self->hspeed + AN(argc, a, 0) : AN(argc, a, 0)); }
BI(action_set_vspeed) { UNUSED; if (g_self) inst_set_vspeed(g_self, g_relative ? g_self->vspeed + AN(argc, a, 0) : AN(argc, a, 0)); }
BI(action_set_relative) { UNUSED; g_relative = AI(argc, a, 0); }
BI(move_snap) {
    double h = AN(argc, a, 0), v = AN(argc, a, 1);
    UNUSED;
    if (!g_self) return;
    if (h > 0) g_self->x = floor(g_self->x / h + 0.5) * h;
    if (v > 0) g_self->y = floor(g_self->y / v + 0.5) * v;
}
BI(move_wrap) {
    int hor = AI(argc, a, 0), ver = AI(argc, a, 1);
    double m = AN(argc, a, 2);
    UNUSED;
    if (!g_self) return;
    if (hor) {
        if (g_self->x < -m) g_self->x += R.w + 2 * m;
        else if (g_self->x > R.w + m) g_self->x -= R.w + 2 * m;
    }
    if (ver) {
        if (g_self->y < -m) g_self->y += R.h + 2 * m;
        else if (g_self->y > R.h + m) g_self->y -= R.h + 2 * m;
    }
}
static double bbox_dist_point(Instance *in, double x, double y) {
    BBox b;
    double dx = 0, dy = 0;
    if (!inst_bbox(in, &b)) return sqrt((in->x - x) * (in->x - x) + (in->y - y) * (in->y - y));
    if (x < b.l) dx = b.l - x; else if (x > b.r) dx = x - b.r;
    if (y < b.t) dy = b.t - y; else if (y > b.b) dy = y - b.b;
    return sqrt(dx * dx + dy * dy);
}
BI(distance_to_point) { ret_real(ret, g_self ? bbox_dist_point(g_self, AN(argc, a, 0), AN(argc, a, 1)) : 0); }
BI(distance_to_object) {
    Instance **l;
    int n = inst_collect(AI(argc, a, 0), &l), i;
    double best = 1000000;
    BBox s, o;
    if (!g_self) { ret_real(ret, 0); if (l) inst_free_list(l); return; }
    for (i = 0; i < n; i++) {
        double dx = 0, dy = 0, d;
        if (l[i] == g_self) continue;
        if (!inst_bbox(g_self, &s)) { s.l = s.r = g_self->x; s.t = s.b = g_self->y; }
        if (!inst_bbox(l[i], &o)) { o.l = o.r = l[i]->x; o.t = o.b = l[i]->y; }
        if (o.l > s.r) dx = o.l - s.r; else if (s.l > o.r) dx = s.l - o.r;
        if (o.t > s.b) dy = o.t - s.b; else if (s.t > o.b) dy = s.t - o.b;
        d = sqrt(dx * dx + dy * dy);
        if (d < best) best = d;
    }
    if (l) inst_free_list(l);
    ret_real(ret, best);
}

/* ---------------------------------------------------------------- paths */
static void path_build(Path *p) {
    int i, n = p->npts, k;
    int cap;
    if (p->px) return;
    cap = n * (1 << (p->precision > 8 ? 8 : p->precision)) * 2 + 8;
    p->px = (double *)xmalloc(sizeof(double) * cap);
    p->py = (double *)xmalloc(sizeof(double) * cap);
    p->ps = (double *)xmalloc(sizeof(double) * cap);
    p->dist = (double *)xmalloc(sizeof(double) * cap);
    p->n = 0;
#define ADDPT(X, Y, S) do { p->px[p->n] = (X); p->py[p->n] = (Y); p->ps[p->n] = (S); p->n++; } while (0)
    if (n == 0) { ADDPT(0, 0, 100); }
    else if (!p->smooth || n < 3) {
        for (i = 0; i < n; i++) ADDPT(p->pts[i].x, p->pts[i].y, p->pts[i].speed);
        if (p->closed && n > 1) ADDPT(p->pts[0].x, p->pts[0].y, p->pts[0].speed);
    } else {
        int steps = 1 << (p->precision > 8 ? 8 : (p->precision < 1 ? 1 : p->precision));
        int segs = p->closed ? n : n - 2;
        if (!p->closed) ADDPT(p->pts[0].x, p->pts[0].y, p->pts[0].speed);
        for (i = 0; i < segs; i++) {
            PathPt *a0 = &p->pts[i % n], *a1 = &p->pts[(i + 1) % n], *a2 = &p->pts[(i + 2) % n];
            double sx = (a0->x + a1->x) / 2, sy = (a0->y + a1->y) / 2, ss = (a0->speed + a1->speed) / 2;
            double ex = (a1->x + a2->x) / 2, ey = (a1->y + a2->y) / 2, es = (a1->speed + a2->speed) / 2;
            if (!p->closed && i == 0) { sx = a0->x; sy = a0->y; ss = a0->speed; }
            if (!p->closed && i == segs - 1) { ex = a2->x; ey = a2->y; es = a2->speed; }
            for (k = (i == 0 && !p->closed) ? 1 : 0; k <= steps; k++) {
                double t = (double)k / steps, u = 1 - t;
                if (p->n >= cap - 1) break;
                ADDPT(u * u * sx + 2 * u * t * a1->x + t * t * ex, u * u * sy + 2 * u * t * a1->y + t * t * ey,
                      u * u * ss + 2 * u * t * a1->speed + t * t * es);
            }
        }
    }
#undef ADDPT
    p->dist[0] = 0;
    for (i = 1; i < p->n; i++) {
        double dx = p->px[i] - p->px[i - 1], dy = p->py[i] - p->py[i - 1];
        p->dist[i] = p->dist[i - 1] + sqrt(dx * dx + dy * dy);
    }
    p->length = p->dist[p->n - 1];
}
static void path_point(Path *p, double pos, double *x, double *y, double *s) {
    double d;
    int i;
    path_build(p);
    if (p->n == 1 || p->length <= 0) { *x = p->px[0]; *y = p->py[0]; *s = p->ps[0]; return; }
    if (pos < 0) pos = 0;
    if (pos > 1) pos = 1;
    d = pos * p->length;
    i = 1;
    while (i < p->n - 1 && p->dist[i] < d) i++;
    {
        double seg = p->dist[i] - p->dist[i - 1], t = seg > 0 ? (d - p->dist[i - 1]) / seg : 0;
        *x = p->px[i - 1] + (p->px[i] - p->px[i - 1]) * t;
        *y = p->py[i - 1] + (p->py[i] - p->py[i - 1]) * t;
        *s = p->ps[i - 1] + (p->ps[i] - p->ps[i - 1]) * t;
    }
}
static void path_place(Instance *in) {
    Path *p = &G.path[in->path_index];
    double x, y, s, x0, y0, s0, r = in->path_orientation * M_PI / 180.0;
    path_point(p, in->path_position, &x, &y, &s);
    path_point(p, 0, &x0, &y0, &s0);
    x = (x - x0) * in->path_scale;
    y = (y - y0) * in->path_scale;
    in->x = in->path_xstart + x * cos(r) + y * sin(r);
    in->y = in->path_ystart - x * sin(r) + y * cos(r);
}
void path_update(Instance *in) {
    Path *p;
    double x, y, s;
    if (in->path_index < 0 || in->path_index >= G.npath) return;
    p = &G.path[in->path_index];
    path_build(p);
    if (p->length <= 0) return;
    path_point(p, in->path_position, &x, &y, &s);
    in->path_position += in->path_speed * (s / 100.0) / (p->length * in->path_scale);
    if (in->path_position >= 1 || in->path_position < 0) {
        int end = in->path_endaction;
        int fwd = in->path_position >= 1;
        switch (end) {
        case 0:
            in->path_position = fwd ? 1 : 0;
            path_place(in);
            in->path_index = -1;
            event_perform(in, in, EV_OTHER(OTHER_PATH_END), 0);
            return;
        case 1:
            in->path_position = fwd ? in->path_position - 1 : in->path_position + 1;
            break;
        case 2: {
            double ex, ey, es, sx, sy, ss;
            path_point(p, 1, &ex, &ey, &es);
            path_point(p, 0, &sx, &sy, &ss);
            if (fwd) { in->path_xstart += (ex - sx) * in->path_scale; in->path_ystart += (ey - sy) * in->path_scale; in->path_position -= 1; }
            else { in->path_xstart -= (ex - sx) * in->path_scale; in->path_ystart -= (ey - sy) * in->path_scale; in->path_position += 1; }
            break;
        }
        case 3:
            in->path_position = fwd ? 2 - in->path_position : -in->path_position;
            in->path_speed = -in->path_speed;
            break;
        }
        event_perform(in, in, EV_OTHER(OTHER_PATH_END), 0);
    }
    if (in->path_index >= 0) path_place(in);
}
BI(path_start) {
    int pi = AI(argc, a, 0);
    UNUSED;
    if (!g_self || pi < 0 || pi >= G.npath) return;
    g_self->path_index = pi;
    g_self->path_speed = AN(argc, a, 1);
    g_self->path_endaction = AI(argc, a, 2);
    g_self->path_position = 0;
    g_self->path_scale = 1;
    g_self->path_orientation = 0;
    if (AI(argc, a, 3)) {
        double x, y, s;
        path_point(&G.path[pi], 0, &x, &y, &s);
        g_self->path_xstart = x;
        g_self->path_ystart = y;
        g_self->x = x;
        g_self->y = y;
    } else {
        g_self->path_xstart = g_self->x;
        g_self->path_ystart = g_self->y;
    }
    if (g_self->path_speed < 0) g_self->path_position = 1;
}
BI(path_end) { UNUSED; if (g_self) g_self->path_index = -1; }
BI(path_get_length) {
    int pi = AI(argc, a, 0);
    if (pi < 0 || pi >= G.npath) { ret_real(ret, 0); return; }
    path_build(&G.path[pi]);
    ret_real(ret, G.path[pi].length);
}

const BiEntry bi_game[] = {
    REG(instance_create), REG(action_create_object), REG(instance_destroy), REG(action_kill_object),
    REG(instance_exists), REG(instance_number), REG(instance_find), REG(instance_position), REG(instance_nearest),
    REG(instance_change), REG(instance_activate_all), REG(instance_activate_object), REG(instance_deactivate_all),
    REG(instance_deactivate_object), REG(object_get_name), REG(object_get_parent), REG(object_is_ancestor),
    REG(event_inherited), REG(event_perform), REG(event_perform_object), REG(event_user), REG(script_execute),
    REG(script_exists), REG(script_get_name),
    REG(room_goto), REG(room_goto_next), REG(room_goto_previous), REG(action_previous_room), REG(action_next_room),
    REG(room_next), REG(room_previous), REG(room_restart), REG(room_set_persistent), REG(room_get_name),
    REG(room_exists), REG(game_end), REG(game_restart),
    REG(collision_point), REG(collision_rectangle), REG(collision_circle), REG(collision_line),
    REG(place_meeting), REG(place_free), REG(place_empty), REG(instance_place),
    REG(action_move), REG(motion_set), REG(action_set_motion), REG(action_move_point), REG(move_towards_point),
    REG(action_move_to), REG(action_set_alarm), REG(action_set_friction), REG(action_set_gravity),
    REG(action_set_hspeed), REG(action_set_vspeed), REG(action_set_relative), REG(move_snap), REG(move_wrap),
    REG(distance_to_point), REG(distance_to_object),
    REG(path_start), REG(path_end), REG(path_get_length),
    {NULL, NULL}
};
