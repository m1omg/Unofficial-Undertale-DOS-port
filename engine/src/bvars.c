/* Builtin variables */
#include "gm.h"
#include <time.h>

Instance *g_wr_still_inst;      /* (set by a writer handler, natives.c; vm.c: see BV_hspeed below) */
static const char *bv_names[] = {
#define BV(n) #n,
#include "bvars.def"
#undef BV
};

int bvar_lookup(const char *name) {
    int i;
    for (i = 0; i < BV_COUNT; i++)
        if (!strcmp(bv_names[i], name)) return i;
    return -1;
}

extern RValue *g_args;
extern int g_argc;
double g_score, g_lives = -1, g_health = 100;
int g_keyboard_key;
GMStr *g_keyboard_string;
char g_keyboard_lastchar[8];
int g_async_load = -1;

int bvar_is_array(int id) {
    switch (id) {
    case BV_alarm: case BV_argument:
    case BV_background_visible: case BV_background_foreground: case BV_background_index:
    case BV_background_x: case BV_background_y: case BV_background_width: case BV_background_height:
    case BV_background_htiled: case BV_background_vtiled: case BV_background_xscale:
    case BV_background_yscale: case BV_background_hspeed: case BV_background_vspeed:
    case BV_background_blend: case BV_background_alpha:
    case BV_view_visible: case BV_view_xview: case BV_view_yview: case BV_view_wview:
    case BV_view_hview: case BV_view_xport: case BV_view_yport: case BV_view_wport: case BV_view_hport:
    case BV_view_angle: case BV_view_hborder: case BV_view_vborder: case BV_view_hspeed:
    case BV_view_vspeed: case BV_view_object:
        return 1;
    }
    return 0;
}

/* Builtin variables that are nothing but a double in the instance: the interpreter reads and
 * writes these directly.  (Reading is plain for more of them than writing: hspeed, vspeed,
 * speed and direction update each other when set.) */
#include <stddef.h>
int bvar_field(int id, int write) {
    switch (id) {
#define F(n) case BV_##n: return (int)offsetof(Instance, n);
    F(x) F(y) F(xprevious) F(yprevious) F(xstart) F(ystart)
    F(friction) F(gravity) F(gravity_direction)
    F(image_index) F(image_speed) F(image_xscale) F(image_yscale) F(image_angle) F(image_alpha)
    F(depth) F(path_position) F(path_speed) F(path_scale) F(path_orientation)
#undef F
#define F(n) case BV_##n: return write ? 0 : (int)offsetof(Instance, n);
    F(hspeed) F(vspeed) F(path_positionprevious)
#undef F
    /* speed and direction may be waiting to be worked out (inst_speed): only plain where they never wait */
    case BV_speed: return 0;
    case BV_direction: return 0;
    }
    return 0;
}

static void get_time(struct tm *t) {
    time_t now = time(NULL);
    *t = *localtime(&now);
}

void bvar_get(Instance *in, int id, int idx, RValue *out) {
    int i = idx < 0 ? 0 : idx;
    int b8 = i & 7;
    BBox bb;
    struct tm tm;
    *out = rv_real(0);
/* a whole number: without an int -> double conversion where the integer shortcuts are used */
#define OUTI(v) do { if (UT_FIXED_PATHS) dbl_set_int(&out->r, (v)); else out->r = (v); } while (0)
    switch (id) {
    /* instance variables */
    case BV_x: if (in) out->r = in->x; return;
    case BV_y: if (in) out->r = in->y; return;
    case BV_xprevious: if (in) out->r = in->xprevious; return;
    case BV_yprevious: if (in) out->r = in->yprevious; return;
    case BV_xstart: if (in) out->r = in->xstart; return;
    case BV_ystart: if (in) out->r = in->ystart; return;
    /* (g_wr_still_inst: a writer whose wobbling text, shake 39-43, the still text option draws still - its Draw event,
     * run by the VM, reads its motion as 0 for the letters' offsets; everything it sets stays as it was, natives.c) */
    case BV_hspeed: if (in) out->r = in == g_wr_still_inst ? 0.0 : in->hspeed; return;
    case BV_vspeed: if (in) out->r = in == g_wr_still_inst ? 0.0 : in->vspeed; return;
    case BV_speed: if (in) out->r = *inst_speed(in); return;
    case BV_direction: if (in) out->r = *inst_direction(in); return;
    case BV_friction: if (in) out->r = in->friction; return;
    case BV_gravity: if (in) out->r = in->gravity; return;
    case BV_gravity_direction: if (in) out->r = in->gravity_direction; return;
    case BV_image_index: if (in) out->r = in->image_index; return;
    case BV_image_speed: if (in) out->r = in->image_speed; return;
    case BV_image_xscale: if (in) out->r = in->image_xscale; return;
    case BV_image_yscale: if (in) out->r = in->image_yscale; return;
    case BV_image_angle: if (in) out->r = in->image_angle; return;
    case BV_image_alpha: if (in) out->r = in->image_alpha; return;
    case BV_image_blend: if (in) OUTI(in->image_blend); return;
    case BV_image_number:
        if (in && in->sprite_index >= 0 && in->sprite_index < G.nspr) OUTI(G.spr[in->sprite_index].nframes);
        return;
    case BV_sprite_index: if (in) OUTI(in->sprite_index); else OUTI(-1); return;
    case BV_sprite_width:
        if (in && in->sprite_index >= 0 && in->sprite_index < G.nspr) {
            if (UT_FIXED_PATHS && done(in->image_xscale)) dbl_set_int(&out->r, G.spr[in->sprite_index].w);
            else out->r = G.spr[in->sprite_index].w * in->image_xscale;
        }
        return;
    case BV_sprite_height:
        if (in && in->sprite_index >= 0 && in->sprite_index < G.nspr) {
            if (UT_FIXED_PATHS && done(in->image_yscale)) dbl_set_int(&out->r, G.spr[in->sprite_index].h);
            else out->r = G.spr[in->sprite_index].h * in->image_yscale;
        }
        return;
    case BV_sprite_xoffset:
        if (in && in->sprite_index >= 0 && in->sprite_index < G.nspr) OUTI(G.spr[in->sprite_index].ox);
        return;
    case BV_sprite_yoffset:
        if (in && in->sprite_index >= 0 && in->sprite_index < G.nspr) OUTI(G.spr[in->sprite_index].oy);
        return;
    case BV_mask_index: if (in) OUTI(in->mask_index); return;
    case BV_depth: if (in) out->r = in->depth; return;
    case BV_visible: if (in) OUTI(in->visible); return;
    case BV_solid: if (in) OUTI(in->solid); return;
    case BV_persistent: if (in) OUTI(in->persistent); return;
    case BV_object_index: if (in) OUTI(in->obj); else OUTI(-1); return;
    case BV_id: if (in) OUTI(in->id); else OUTI(-4); return;
    case BV_alarm: if (in && i < 12) out->r = in->alarm[i]; else out->r = -1; return;
    case BV_bbox_left:
        if (in) { if (inst_bbox(in, &bb)) out->r = bb.l; else out->r = in->x; }
        return;
    case BV_bbox_right:
        if (in) { if (inst_bbox(in, &bb)) out->r = bb.r; else out->r = in->x; }
        return;
    case BV_bbox_top:
        if (in) { if (inst_bbox(in, &bb)) out->r = bb.t; else out->r = in->y; }
        return;
    case BV_bbox_bottom:
        if (in) { if (inst_bbox(in, &bb)) out->r = bb.b; else out->r = in->y; }
        return;
    case BV_path_index: if (in) OUTI(in->path_index); return;
    case BV_path_position: if (in) out->r = in->path_position; return;
    case BV_path_positionprevious: if (in) out->r = in->path_positionprevious; return;
    case BV_path_speed: if (in) out->r = in->path_speed; return;
    case BV_path_scale: if (in) out->r = in->path_scale; return;
    case BV_path_orientation: if (in) out->r = in->path_orientation; return;
    case BV_path_endaction: if (in) OUTI(in->path_endaction); return;
    /* room */
    case BV_room: OUTI(R.index); return;
    case BV_room_first: OUTI(G.nroomorder ? G.roomorder[0] : 0); return;
    case BV_room_last: OUTI(G.nroomorder ? G.roomorder[G.nroomorder - 1] : 0); return;
    case BV_room_width: OUTI(R.w); return;
    case BV_room_height: OUTI(R.h); return;
    case BV_room_speed: OUTI(R.speed); return;
    case BV_room_persistent: OUTI(R.persistent); return;
    case BV_room_caption: ret_str(out, str_newz("")); return;
    case BV_background_color: out->r = R.bgcolor; return;
    case BV_background_showcolor: OUTI(R.draw_bgcolor); return;
    case BV_background_visible: OUTI(R.bg[b8].visible); return;
    case BV_background_foreground: OUTI(R.bg[b8].fg); return;
    case BV_background_index: OUTI(R.bg[b8].index); return;
    case BV_background_x: out->r = R.bg[b8].x; return;
    case BV_background_y: out->r = R.bg[b8].y; return;
    case BV_background_width:
        OUTI((R.bg[b8].index >= 0 && R.bg[b8].index < G.nbg) ? G.bg[R.bg[b8].index].w : 0); return;
    case BV_background_height:
        OUTI((R.bg[b8].index >= 0 && R.bg[b8].index < G.nbg) ? G.bg[R.bg[b8].index].h : 0); return;
    case BV_background_htiled: OUTI(R.bg[b8].htiled); return;
    case BV_background_vtiled: OUTI(R.bg[b8].vtiled); return;
    case BV_background_xscale: out->r = R.bg[b8].xscale; return;
    case BV_background_yscale: out->r = R.bg[b8].yscale; return;
    case BV_background_hspeed: out->r = R.bg[b8].hspeed; return;
    case BV_background_vspeed: out->r = R.bg[b8].vspeed; return;
    case BV_background_blend: out->r = R.bg[b8].blend; return;
    case BV_background_alpha: out->r = R.bg[b8].alpha; return;
    case BV_view_enabled: OUTI(R.views_enabled); return;
    case BV_view_current: OUTI(g_view_current); return;
    case BV_view_visible: OUTI(R.view[b8].visible); return;
    case BV_view_xview: out->r = R.view[b8].x; return;
    case BV_view_yview: out->r = R.view[b8].y; return;
    case BV_view_wview: out->r = R.view[b8].w; return;
    case BV_view_hview: out->r = R.view[b8].h; return;
    case BV_view_xport: OUTI(R.view[b8].px); return;
    case BV_view_yport: OUTI(R.view[b8].py); return;
    case BV_view_wport: OUTI(R.view[b8].pw); return;
    case BV_view_hport: OUTI(R.view[b8].ph); return;
    case BV_view_angle: out->r = R.view[b8].angle; return;
    case BV_view_hborder: OUTI(R.view[b8].hborder); return;
    case BV_view_vborder: OUTI(R.view[b8].vborder); return;
    case BV_view_hspeed: OUTI(R.view[b8].hspeed); return;
    case BV_view_vspeed: OUTI(R.view[b8].vspeed); return;
    case BV_view_object: OUTI(R.view[b8].obj); return;
    /* time */
    case BV_current_time: out->r = floor(g_current_time_ms); return;
    case BV_current_year: get_time(&tm); OUTI(tm.tm_year + 1900); return;
    case BV_current_month: get_time(&tm); OUTI(tm.tm_mon + 1); return;
    case BV_current_day: get_time(&tm); OUTI(tm.tm_mday); return;
    case BV_current_weekday: get_time(&tm); OUTI(tm.tm_wday); return;
    case BV_current_hour: get_time(&tm); OUTI(tm.tm_hour); return;
    case BV_current_minute: get_time(&tm); OUTI(tm.tm_min); return;
    case BV_current_second: get_time(&tm); OUTI(tm.tm_sec); return;
    case BV_fps: OUTI(g_fps); return;
    case BV_fps_real: OUTI(g_fps); return;
    case BV_instance_count: OUTI(inst_number(-3)); return;
    case BV_delta_time: out->r = 1000000.0 / (R.speed > 0 ? R.speed : 30); return;
    /* input */
    case BV_keyboard_key: OUTI(g_keyboard_key); return;
    case BV_keyboard_lastkey: OUTI(g_last_key); return;
    case BV_keyboard_lastchar: ret_str(out, str_newz(g_keyboard_lastchar)); return;
    case BV_keyboard_string:
        if (g_keyboard_string) { str_ref(g_keyboard_string); ret_str(out, g_keyboard_string); }
        else ret_str(out, str_newz(""));
        return;
    case BV_mouse_x: case BV_mouse_y: case BV_mouse_button: case BV_mouse_lastbutton: return;
    /* system */
    case BV_os_type: out->r = 0; return;           /* os_windows */
    case BV_os_device: out->r = 0; return;
    case BV_os_browser: out->r = -1; return;
    case BV_os_version: OUTI(0x50001); return;
    case BV_working_directory: case BV_program_directory: case BV_temp_directory:
        ret_str(out, str_newz("")); return;
    case BV_argument_count: OUTI(g_argc); return;
    case BV_argument:
        if (i < g_argc) rv_copy(out, &g_args[i]);
        return;
    case BV_argument0: case BV_argument1: case BV_argument2: case BV_argument3: case BV_argument4:
    case BV_argument5: case BV_argument6: case BV_argument7: case BV_argument8: case BV_argument9:
    case BV_argument10: case BV_argument11: case BV_argument12: case BV_argument13:
    case BV_argument14: case BV_argument15: {
        int k = id - BV_argument0;
        if (k < g_argc) rv_copy(out, &g_args[k]);
        else *out = rv_undef();
        return;
    }
    case BV_application_surface: out->r = 0; return;
    case BV_async_load: OUTI(g_async_load); return;
    case BV_undefined: *out = rv_undef(); return;
    case BV_score: out->r = g_score; return;
    case BV_lives: out->r = g_lives; return;
    case BV_health: out->r = g_health; return;
    case BV_game_id: out->r = 0; return;
    case BV_debug_mode: out->r = 0; return;
    case BV_timeline_index: out->r = -1; return;
    case BV_event_type: out->r = 0; return;
    case BV_event_number: out->r = 0; return;
    case BV_event_object: OUTI(g_event_obj); return;
    case BV_browser_width: OUTI(G.win_w); return;
    case BV_browser_height: OUTI(G.win_h); return;
    default: return;
    }
}

#undef OUTI
extern uint32_t g_bg_epoch;
void bvar_set(Instance *in, int id, int idx, const RValue *v) {
    int i = idx < 0 ? 0 : idx;
    int b8 = i & 7;
    double d = rv_num(v);
    if ((id >= BV_background_color && id <= BV_background_alpha)) g_bg_epoch++;
    switch (id) {
    case BV_x: if (in) in->x = d; return;
    case BV_y: if (in) in->y = d; return;
    case BV_xprevious: if (in) in->xprevious = d; return;
    case BV_yprevious: if (in) in->yprevious = d; return;
    case BV_xstart: if (in) in->xstart = d; return;
    case BV_ystart: if (in) in->ystart = d; return;
    case BV_hspeed: if (in) inst_set_hspeed(in, d); return;
    case BV_vspeed: if (in) inst_set_vspeed(in, d); return;
    case BV_speed: if (in) inst_set_speed(in, d); return;
    case BV_direction: if (in) inst_set_direction(in, d); return;
    case BV_friction: if (in) in->friction = d; return;
    case BV_gravity: if (in) in->gravity = d; return;
    case BV_gravity_direction: if (in) in->gravity_direction = d; return;
    case BV_image_index: if (in) in->image_index = d; return;
    case BV_image_speed: if (in) in->image_speed = d; return;
    case BV_image_xscale: if (in) in->image_xscale = d; return;
    case BV_image_yscale: if (in) in->image_yscale = d; return;
    case BV_image_angle: if (in) in->image_angle = d; return;
    case BV_image_alpha: if (in) in->image_alpha = d; return;
    case BV_image_blend: if (in) in->image_blend = dbl_trunc(&d); return;
    case BV_sprite_index: if (in) in->sprite_index = dbl_trunc(&d); return;
    case BV_mask_index: if (in) in->mask_index = dbl_trunc(&d); return;
    case BV_depth: if (in) inst_set_depth(in, d); return;
    case BV_visible: if (in) in->visible = dbl_gt_half(&d); return;
    case BV_solid: if (in) in->solid = dbl_gt_half(&d); return;
    case BV_persistent: if (in) in->persistent = dbl_gt_half(&d); return;
    case BV_alarm:
        if (in && i < 12) {
            in->alarm[i] = d;
            if (dbl_gt0(&d)) in->alarm_mask |= 1 << i;
        }
        return;
    case BV_path_position: if (in) in->path_position = d; return;
    case BV_path_speed: if (in) in->path_speed = d; return;
    case BV_path_scale: if (in) in->path_scale = d; return;
    case BV_path_orientation: if (in) in->path_orientation = d; return;
    case BV_path_endaction: if (in) in->path_endaction = dbl_trunc(&d); return;
    case BV_room: g_room_goto = dbl_trunc(&d); return;
    case BV_room_width: R.w = dbl_trunc(&d); return;
    case BV_room_height: R.h = dbl_trunc(&d); return;
    case BV_room_speed: R.speed = dbl_trunc(&d); return;
    case BV_room_persistent: R.persistent = dbl_gt_half(&d); room_set_persistent(R.index, R.persistent); return;
    case BV_background_color: R.bgcolor = (uint32_t)d; return;
    case BV_background_showcolor: R.draw_bgcolor = dbl_gt_half(&d); return;
    case BV_background_visible: R.bg[b8].visible = dbl_gt_half(&d); return;
    case BV_background_foreground: R.bg[b8].fg = dbl_gt_half(&d); return;
    case BV_background_index: R.bg[b8].index = dbl_trunc(&d); return;
    case BV_background_x: R.bg[b8].x = d; return;
    case BV_background_y: R.bg[b8].y = d; return;
    case BV_background_htiled: R.bg[b8].htiled = dbl_gt_half(&d); return;
    case BV_background_vtiled: R.bg[b8].vtiled = dbl_gt_half(&d); return;
    case BV_background_xscale: R.bg[b8].xscale = d; return;
    case BV_background_yscale: R.bg[b8].yscale = d; return;
    case BV_background_hspeed: R.bg[b8].hspeed = d; return;
    case BV_background_vspeed: R.bg[b8].vspeed = d; return;
    case BV_background_blend: R.bg[b8].blend = (uint32_t)d; return;
    case BV_background_alpha: R.bg[b8].alpha = d; return;
    case BV_view_enabled: R.views_enabled = dbl_gt_half(&d); return;
    case BV_view_visible: R.view[b8].visible = dbl_gt_half(&d); return;
    case BV_view_xview: R.view[b8].x = d; return;
    case BV_view_yview: R.view[b8].y = d; return;
    case BV_view_wview: R.view[b8].w = d; return;
    case BV_view_hview: R.view[b8].h = d; return;
    case BV_view_xport: R.view[b8].px = dbl_trunc(&d); return;
    case BV_view_yport: R.view[b8].py = dbl_trunc(&d); return;
    case BV_view_wport: R.view[b8].pw = dbl_trunc(&d); return;
    case BV_view_hport: R.view[b8].ph = dbl_trunc(&d); return;
    case BV_view_angle: R.view[b8].angle = d; return;
    case BV_view_hborder: R.view[b8].hborder = dbl_trunc(&d); return;
    case BV_view_vborder: R.view[b8].vborder = dbl_trunc(&d); return;
    case BV_view_hspeed: R.view[b8].hspeed = dbl_trunc(&d); return;
    case BV_view_vspeed: R.view[b8].vspeed = dbl_trunc(&d); return;
    case BV_view_object: R.view[b8].obj = dbl_trunc(&d); return;
    case BV_argument: if (i < g_argc) rv_assign(&g_args[i], v); return;
    case BV_argument0: case BV_argument1: case BV_argument2: case BV_argument3: case BV_argument4:
    case BV_argument5: case BV_argument6: case BV_argument7: case BV_argument8: case BV_argument9:
    case BV_argument10: case BV_argument11: case BV_argument12: case BV_argument13:
    case BV_argument14: case BV_argument15: {
        int k = id - BV_argument0;
        if (k < g_argc) rv_assign(&g_args[k], v);
        return;
    }
    case BV_keyboard_key: g_keyboard_key = dbl_trunc(&d); return;
    case BV_keyboard_lastkey: g_last_key = dbl_trunc(&d); return;
    case BV_keyboard_string:
        if (g_keyboard_string) str_unref(g_keyboard_string);
        g_keyboard_string = rv_tostr(v);
        return;
    case BV_score: g_score = d; return;
    case BV_lives: g_lives = d; return;
    case BV_health: g_health = d; return;
    default: return;
    }
}
