/* In-game settings of the port (F1): video mode, vsync, quality, sound, sample rate.
 * Drawn over the paused game with the game's own font.  Changes apply at once;
 * What was changed is kept for the next start (LAST.CFG, below); "Defaults" saves the settings as the defaults
 * (UNDERTAL.CFG, the file SETUP writes) or goes back to them. */
#include "gm.h"
#include "gfx.h"
#include "plat.h"
#include "setup.h"

extern int g_profile;              /* 0 = 486, 1 = Pentium < 100 MHz, 2 = Pentium (main.c) */
void apply_profile(int prof);
void refresh_profile(void);
void input_suppress_held(void);
static int dirty[16];              /* items changed in the menu this run: only those are saved */
void audio_pump(void);
void dump_frame_named(const char *name);
int g_menu_dump;                   /* debug: save every menu frame (-menutest with -dump) */

enum { M_VIDEO, M_VSYNC, M_QUALITY, M_SOUND, M_RATE, M_TEXT, M_FLOWEY, M_SNOW, M_STILL, M_TYPING, M_EFFECTS, M_MOTION, M_MORE,
       M_SAVE, M_BACK, M_N };
#define M_LAST_VALUE M_MOTION
/* two pages, the second for the options of slow PCs (all nine items of the first fit a 320x200 screen) */
static const int page_item[2][9] = {{M_VIDEO, M_VSYNC, M_QUALITY, M_SOUND, M_RATE, M_TEXT, M_MORE, M_SAVE, M_BACK},
                                    {M_FLOWEY, M_SNOW, M_STILL, M_TYPING, M_EFFECTS, M_MOTION, M_BACK}};
static const int page_n[2] = {9, 7};
extern int g_snow_simple, g_text_still, g_text_fast, g_lite, g_motion;
void pace_reset(void);
void lite_set(int on);
static const char *still_name[3] = {"Shaking", "Still in battles", "Still"};
static const char *typing_name[3] = {"Normal", "Fast", "Instant"};
enum { K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK };

static const char *quality_name[4] = {"386 (fastest)", "486", "486 full (rooms 2x)", "Pentium (all 640)"};   /* setup.h */
static const char *btext_name[3] = {"Low-res font", "Sharp 640x480", "Reduced"};   /* BT_FONT, BT_SHARP, BT_REDUCED */
/* (from EGA through VGA to SVGA, the user's order 2026-11-28) */
static const int video_order[8] = {VIDEO_EGA, VIDEO_13H, VIDEO_MODEY, VIDEO_VGA, VIDEO_VGA16, VIDEO_VESA200, VIDEO_SVGA320,
                                   VIDEO_SVGA640};
static const char *inject;         /* test keys: "down,right,esc" */
static int prev_down[8];
static const int menu_vk[8] = {38, 40, 37, 39, 13, 90, 27, 88};   /* up down left right enter z esc x */
static const int menu_key[8] = {K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_OK, K_BACK, K_BACK};

static const char *video_name(int v) {
    switch (v) {
    case VIDEO_VGA: return "VGA 320x240";
    case VIDEO_SVGA320: return "SVGA 320x240";
    case VIDEO_SVGA640: return "SVGA 640x480";
    case VIDEO_13H: return "VGA 320x200";
    case VIDEO_MODEY: return "VGA 320x200 paged";
    case VIDEO_VESA200: return "SVGA 320x200";
    case VIDEO_EGA: return "EGA 320x200";
    case VIDEO_VGA16: return "VGA 640x480 16-col";
    }
    return "window (fixed)";
}

static int font_named(const char *n) {
    int i;
    for (i = 0; i < G.nfont; i++)
        if (G.font[i].name && !strcmp(G.font[i].name->s, n)) return i;
    return -1;
}

static int next_key(void) {
    int i, k = K_NONE;
    if (inject) {
        static const char *names[] = {"up", "down", "left", "right", "enter", "esc"};
        static const int keys[] = {K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK};
        const char *e = strchr(inject, ',');
        size_t n = e ? (size_t)(e - inject) : strlen(inject);
        if (!n && !e) return K_BACK;              /* script done: close */
        for (i = 0; i < 6; i++)
            if (strlen(names[i]) == n && !strncmp(inject, names[i], n)) k = keys[i];
        inject = e ? e + 1 : inject + n;
        return k;
    }
    for (i = 0; i < 8; i++) {
        int d = plat_key(menu_vk[i]);
        if (d && !prev_down[i] && k == K_NONE) k = menu_key[i];
        prev_down[i] = d;
    }
    if (plat_menu_requested()) k = K_BACK;       /* F1 again */
    return k;
}

/* keys already held when the menu opens must not act in it */
static void seed_keys(void) {
    int i;
    for (i = 0; i < 8; i++) prev_down[i] = plat_key(menu_vk[i]);
    plat_menu_requested();
}

static void value_text(int item, char *out) {
    switch (item) {
    case M_VIDEO: strcpy(out, video_name(plat_video_chosen())); break;   /* (in a battle with sharp text: not its 640x480) */
    case M_VSYNC: strcpy(out, g_plat.vsync ? "On" : "Off"); break;
    case M_QUALITY: strcpy(out, quality_name[g_profile]); break;
    case M_SOUND: strcpy(out, plat_sound_active() ? "On" : g_plat.nosound ? "Off" : "No card found"); break;
    case M_RATE: sprintf(out, "%d Hz", g_plat.rate); break;
    case M_TEXT: strcpy(out, btext_name[g_battle_text >= 0 && g_battle_text < 3 ? g_battle_text : 0]); break;
    case M_FLOWEY: strcpy(out, g_flowey_fast == 4 ? "386" : g_flowey_fast == 3 ? "Plain" : g_flowey_fast == 2 ? "Lite" : g_flowey_fast ? "Fast" : "Exact"); break;
    case M_SNOW: strcpy(out, g_snow_simple == 1 ? "Simple" : g_snow_simple == 2 ? "Plain" : "Exact"); break;
    case M_STILL: strcpy(out, still_name[g_text_still >= 0 && g_text_still < 3 ? g_text_still : 0]); break;
    case M_TYPING: strcpy(out, typing_name[g_text_fast >= 0 && g_text_fast < 3 ? g_text_fast : 0]); break;
    case M_EFFECTS: strcpy(out, g_lite ? "Reduced" : "Full"); break;
    case M_MOTION: strcpy(out, g_motion ? "Even steps" : "As before"); break;
    default: out[0] = 0;
    }
}

static int def_act;                /* the Defaults item: 0 save these, 1 go back to them */
static const char *def_name[2] = {"Save these", "Go back to them"};
static void draw_menu(int page, int sel, const char *msg) {
    static const char *label[M_N] = {"Video", "Vsync", "Quality", "Sound", "Sample rate", "Battle text",
                                     "Flowey fight", "Snow puzzle", "Shaky text", "Typing", "Scenery effects", "Motion", "Slow PC options", "Defaults",
                                     "Back to game"};
    int W = g_screen.w, H = g_screen.h, sc = W >= 640 ? 2 : 1, i;
    int f = font_named(sc == 2 ? "fnt_main" : "fnt_maintext");
    int of = g_draw_font, oha = g_halign, ova = g_valign;
    Target ot = T;
    double lh, lw = 0, vw = 0, pad = 8 * sc, bw, bh, x0, y0, y;
    char v[64];
    const char *hint = page ? "Esc: back" : "F1 / Esc: back to the game";
    int nb = page_n[0];         /* (the box keeps the first page's size) */
    if (f < 0) f = 0;
    T = g_screen;
    g_draw_font = f;
    g_halign = 0;
    g_valign = 0;
    gfx_push_identity();
    lh = text_height("Ay") + 2 * sc;
    if (H < 240) { lh -= 2; pad = 6 * sc; }     /* a 320x200 mode: the box (9 items) fits in 200 rows */
    for (i = 0; i < M_N; i++) {
        double w = text_width(label[i]);
        if (w > lw) lw = w;
    }
    for (i = 0; i <= M_LAST_VALUE; i++) {
        double w;
        value_text(i, v);
        w = text_width(v) + text_width("<  >");
        if (w > vw) vw = w;
    }
    if (text_width("SVGA 640x480") + text_width("<  >") > vw) vw = text_width("SVGA 640x480") + text_width("<  >");
    for (i = 0; i < 2; i++)
        if (text_width(def_name[i]) + text_width("<  >") > vw) vw = text_width(def_name[i]) + text_width("<  >");
    bw = lw + 12 * sc + vw + 2 * pad;
    if (text_width(hint) + 2 * pad > bw) bw = text_width(hint) + 2 * pad;
    if (msg[0] && text_width(msg) + 2 * pad > bw) bw = text_width(msg) + 2 * pad;
    if (bw > W - 4) bw = W - 4;
    bh = (nb + 5) * lh + 2 * pad;
    x0 = (int)((W - bw) / 2);
    y0 = (int)((H - bh) / 2);
    prim_rect(x0, y0, x0 + bw, y0 + bh, 0x000000, 1.0, 0);
    for (i = 0; i < sc * 2; i++) prim_rect(x0 + i, y0 + i, x0 + bw - i, y0 + bh - i, 0xFFFFFF, 1.0, 1);
    y = y0 + pad;
    draw_text_raw(x0 + pad, y, page ? "SLOW PC OPTIONS" : "PORT SETTINGS", 1, 1, 0, 0xFFFFFF, 1.0);
    y += lh * 1.5;
    for (i = 0; i < page_n[page]; i++) {
        int it = page_item[page][i];
        uint32_t col = i == sel ? 0x00FFFF : 0xFFFFFF;   /* yellow / white (BGR) */
        if (it > M_LAST_VALUE && i && page_item[page][i - 1] <= M_LAST_VALUE) y += lh * 0.5;
        draw_text_raw(x0 + pad, y, page && it == M_BACK ? "Back" : label[it], 1, 1, 0, col, 1.0);
        if (it <= M_LAST_VALUE || it == M_SAVE) {
            char t[80];
            if (it == M_SAVE) strcpy(v, def_name[def_act]);
            else value_text(it, v);
            if (i == sel) sprintf(t, "< %s >", v);
            else sprintf(t, "  %s", v);
            draw_text_raw(x0 + pad + lw + 12 * sc, y, t, 1, 1, 0, col, 1.0);
        }
        y += lh;
    }
    if (page) y += (page_n[0] - page_n[1]) * lh;   /* (the message and the hint where the first page has them) */
    y += lh * 0.5;
    if (msg[0]) draw_text_raw(x0 + pad, y, msg, 1, 1, 0, 0x00FFFF, 1.0);
    y += lh;
    draw_text_raw(x0 + pad, y, hint, 1, 1, 0, 0x808080, 1.0);
    gfx_pop_transform();
    gfx_flush();
    g_draw_font = of;
    g_halign = oha;
    g_valign = ova;
    T = ot;
}

static void change(int item, int dir, char *msg) {
    msg[0] = 0;
    dirty[item] = 1;
    switch (item) {
    case M_VIDEO: {
        int cur = plat_video_chosen(), i, k = 0, n = 0, avail[8];
        for (i = 0; i < 8; i++)
            if (plat_video_available(video_order[i])) avail[n++] = video_order[i];
        if (cur == VIDEO_AUTO || n < 2) {
            strcpy(msg, cur == VIDEO_AUTO ? "Fixed in this version" : cur == VIDEO_EGA ? "Only EGA on this video card" :
                                                                       "Only VGA on this video card");
            break;
        }
        for (i = 0; i < n; i++)
            if (avail[i] == cur) k = i;
        k = (k + n + dir) % n;
        {
            int ok;
            { extern void plat_sharp_forget(void); plat_sharp_forget(); }
            ok = plat_set_video(avail[k]);
            if (!ok) strcpy(msg, "Mode not available - VGA used");
            if (inject) printf("[menu] video %d -> %d (%d modes listed): %s, now %d\n", cur, avail[k], n,
                               ok ? "ok" : "FAILED", plat_video_mode());
        }
        refresh_profile();          /* 320-wide screens draw everything at 320x240 */
        if (!msg[0] && plat_output_width() == 640)
            strcpy(msg, g_profile <= 1 ? "320x240 picture, doubled" : g_profile == 2 ? "Rooms 320x240 doubled, battles 640" :
                                         "All drawn at 640x480");
        break;
    }
    case M_VSYNC: {
        int want = !g_plat.vsync;
        plat_set_vsync(want);
        if (want && !g_plat.vsync) strcpy(msg, "No vsync signal on this card");
        break;
    }
    case M_QUALITY:
        apply_profile((g_profile + 4 + dir) % 4);
        /* what is drawn at 640x480 and what is doubled, said openly */
        if (g_profile >= 2 && plat_output_width() == 320) strcpy(msg, "Needs a 640x480 video mode");
        else if (g_profile == 2) strcpy(msg, "640x480 battles; rooms 320x240, doubled");
        else if (g_profile == 3) strcpy(msg, "All drawn at 640x480 (the heaviest)");
        else if (plat_output_width() == 640) strcpy(msg, "Drawn at 320x240, shown doubled");
        break;
    case M_SOUND: {
        int want = !plat_sound_active();   /* off (or not found: probe again) -> on, on -> off */
        if (plat_set_sound(want) != want) strcpy(msg, "No sound card found");
        break;
    }
    case M_RATE: {
        /* 8000 / 11025 / 16000 / 22050 Hz, in turn (a rate set some other way: the next one up) */
        static const int rr[4] = {8000, 11025, 16000, 22050};
        int i = 0;
        while (i < 3 && rr[i] < g_plat.rate) i++;
        if (rr[i] != g_plat.rate && dir < 0) i = (i + 1) % 4;
        plat_set_rate(rr[(i + 4 + (dir < 0 ? -1 : 1)) % 4]);
        if (g_plat.rate < 11025) strcpy(msg, "8000 Hz: the least CPU time, duller sound");
        break;
    }
    case M_TEXT: {
        /* battles at 320x240: their text in fonts made for 320x240, redrawn at 640x480, or reduced (gfx.c) */
        extern int plat_sharp_possible(void);
        /* (three of them: 6.22 and 6.23 went on to a fourth, read past the names - garbage or a crash in the menu) */
        gfx_set_battle_text((g_battle_text + 3 + dir) % 3);
        if (g_battle_text == BT_SHARP && !plat_sharp_possible()) strcpy(msg, "Needs SVGA 640x480");
        else if (g_battle_text == BT_SHARP) strcpy(msg, "Battle text at 640x480 (slower)");
        else if (g_battle_text == BT_FONT) strcpy(msg, "Battle text in small-screen fonts");
        else strcpy(msg, "Battle text reduced from 640x480");
        break;
    }
    case M_FLOWEY:
        /* the last Flowey fight: reduced picture (ffast.c) or the exact one */
        /* (Exact, Fast, Lite, Plain, 386: each faster than the one before and with what it has; -1, automatic, counts as
         * Fast.  No screen size named: the fight is drawn the same on a 320x200 screen) */
        g_flowey_fast = ((g_flowey_fast < 0 ? 1 : g_flowey_fast) + 5 + dir) % 5;
        strcpy(msg, g_flowey_fast == 4 ? "Plain, and cheaper glove turning" :
                    g_flowey_fast == 3 ? "Lite, simpler attacks, body kept" :
                    g_flowey_fast == 2 ? "Fast, and the body drawn less often" : g_flowey_fast ? "Simpler picture, faster" :
                                         "Exact picture (slow on a 386)");
        break;
    case M_SNOW:
        /* the snow puzzle's dots (gfx.c el_dot); the retained frame draws them again from the next frame on */
        g_snow_simple = (g_snow_simple + 3 + dir) % 3;   /* (6.24: three, not four) */
        strcpy(msg, g_snow_simple == 1 ? "Simple dots, faster" : g_snow_simple == 2 ? "Plain white cover, fastest" : "Exact dots (slow on a 386)");
        break;
    case M_STILL:
        g_text_still = (g_text_still + 3 + dir) % 3;   /* (6.24: three - a fourth showed "Shaking" and was still in battles) */
        strcpy(msg, g_text_still == 0 ? "Letters shake as made" : g_text_still == 1 ? "Still in battles only" : "Still everywhere");
        break;
    case M_TYPING:
        g_text_fast = (g_text_fast + 3 + dir) % 3;   /* (6.24: three - a fourth showed "Normal" and typed a page at once) */
        strcpy(msg, g_text_fast == 0 ? "Typing as made" : g_text_fast == 1 ? "Two letters at a time" : "A page at once");
        break;
    case M_EFFECTS:
        lite_set(!g_lite);
        strcpy(msg, g_lite ? "Simpler scenery and fades (faster)" : "Full scenery effects");
        break;
    case M_MOTION:
        g_motion = !g_motion;
        pace_reset();
        strcpy(msg, g_motion ? "Every Nth frame: the same steps" : "Frames left out when behind");
        break;
    }
}

/* The settings: UNDERTAL.CFG holds the defaults (SETUP, Defaults: Save these), LAST.CFG the ones last used in the game -
 * written by itself when the menu closes after a change, or F11 changes vsync - and read over the defaults at the next
 * start (main.c).  Defaults: Go back to them puts the defaults back at once and deletes LAST.CFG. */
int g_vsync_keyed;                 /* plat_dos.c: F11 changed vsync (main.c calls options_vsync_keyed) */
static void cfg_paths(char *cfg, char *last) {
    sprintf(cfg, "%sUNDERTAL.CFG", g_data_dir);
    settings_last_path(last, cfg);
}
/* the settings now: the files' (the defaults, then the last used) and what was changed in the menu this run - what
 * the files say (e.g. "auto") kept for everything not changed */
static void settings_now(Settings *st) {
    char cfg[300], last[300];
    cfg_paths(cfg, last);
    settings_default(st);
    settings_load(cfg, st);
    settings_load(last, st);
    if (dirty[M_VIDEO] && plat_video_mode() != VIDEO_AUTO) st->video = plat_video_mode();
    if (dirty[M_VSYNC]) st->vsync = g_plat.vsync;
    if (dirty[M_QUALITY]) st->profile = g_profile + 1;      /* PROFILE_FAST .. PROFILE_FULL640 */
    if (dirty[M_SOUND]) st->sound = !g_plat.nosound;
    if (dirty[M_RATE]) st->rate = g_plat.rate;
    if (dirty[M_TEXT]) st->btext = g_battle_text;
    if (dirty[M_FLOWEY]) st->floweyfast = g_flowey_fast < 0 ? 1 : g_flowey_fast;
    if (dirty[M_SNOW]) st->snowlite = g_snow_simple;
    if (dirty[M_STILL]) st->stilltext = g_text_still;
    if (dirty[M_TYPING]) st->fasttext = g_text_fast;
    if (dirty[M_EFFECTS]) st->lite = g_lite;
    if (dirty[M_MOTION]) st->motion = g_motion;
}
static int any_dirty(void) {
    int i;
    for (i = 0; i < M_N; i++) if (dirty[i]) return 1;
    return 0;
}
/* the menu closed (or F11): what was changed, kept in LAST.CFG */
static void remember(void) {
    Settings st;
    char cfg[300], last[300];
    if (!any_dirty()) return;
    cfg_paths(cfg, last);
    settings_now(&st);
    settings_save_last(last, &st);
}
void options_vsync_keyed(void) {
    dirty[M_VSYNC] = 1;
    remember();
}
static void save_default(char *msg) {
    Settings st;
    char cfg[300], last[300];
    cfg_paths(cfg, last);
    settings_now(&st);
    st.vsync = g_plat.vsync;
    if (!settings_save(cfg, &st)) { strcpy(msg, "Cannot write UNDERTAL.CFG"); return; }
    remove(last);
    memset(dirty, 0, sizeof dirty);
    strcpy(msg, "Saved as default");
}
/* the defaults back, at once (as far as they can be: an automatic video mode is chosen at the start) */
static void reset_default(char *msg) {
    extern void plat_cpu_info(int *family, int *mhz);
    extern int plat_sharp_possible(void);
    Settings st;
    char cfg[300], last[300];
    int fam, mhz, prof, rate, later = 0;
    cfg_paths(cfg, last);
    settings_default(&st);
    settings_load(cfg, &st);
    if (st.video == VIDEO_AUTO) later = plat_video_mode() != VIDEO_AUTO;
    else if (st.video != plat_video_chosen() && plat_video_mode() != VIDEO_AUTO && plat_video_available(st.video)) {
        extern void plat_sharp_forget(void);
        plat_sharp_forget();
        if (!plat_set_video(st.video)) later = 1;
    }
    if (st.vsync != g_plat.vsync) plat_set_vsync(st.vsync);
    plat_cpu_info(&fam, &mhz);
    prof = st.profile == PROFILE_AUTO ? (fam <= 4 ? 0 : (mhz && mhz < 100) ? 1 : 2) : st.profile - 1;
    if (prof != g_profile) apply_profile(prof);
    refresh_profile();
    if (st.sound != plat_sound_active()) plat_set_sound(st.sound);
    rate = st.rate ? st.rate : g_profile == 0 ? 11025 : 22050;
    if (rate != g_plat.rate) plat_set_rate(rate);
    if (st.btext != g_battle_text && (st.btext != BT_SHARP || plat_sharp_possible())) gfx_set_battle_text(st.btext);
    g_flowey_fast = st.floweyfast;
    g_snow_simple = st.snowlite;
    g_text_still = st.stilltext;
    g_text_fast = st.fasttext;
    if (st.lite != g_lite) lite_set(st.lite);
    if (st.motion != g_motion) { g_motion = st.motion; pace_reset(); }
    remove(last);
    memset(dirty, 0, sizeof dirty);
    strcpy(msg, later ? "Defaults back (video: at the next start)" : "Back to the defaults");
}

int g_menu_hold_ms;   /* debug (-menuhold): close the menu by itself after this long */
/* runs until closed; the caller resets its frame timing afterwards */
void options_menu(const char *test_keys) {
    uint32_t t_open = plat_time_ms();
    int W = g_screen.w, H = g_screen.h, sel = 0, done = 0, n = 0, page = 0;
    uint8_t *saved = (uint8_t *)xmalloc((size_t)W * H), *pix = g_screen.pix, *m200 = NULL;
    char msg[80] = "";
    memcpy(saved, pix, (size_t)W * H);
    { extern int gfx_pfade_active(void); if (gfx_pfade_active()) plat_set_palette(G.pal); }
    w200_glyph_mode(0);      /* nor are its glyphs moved for a squashed 320x200 picture */
    gfx_sharp_begin(0);      /* the last frame's sharp text is not drawn over the menu */
    inject = test_keys;
    seed_keys();
    def_act = 0;
    while (!done) {
        uint32_t t0 = plat_time_ms();
        int k;
        plat_poll();
        if (plat_quit_requested()) break;
        k = next_key();
        {
            int np = page_n[page], it = page_item[page][sel];
            if (k == K_UP) sel = (sel + np - 1) % np, msg[0] = 0;
            else if (k == K_DOWN) sel = (sel + 1) % np, msg[0] = 0;
            else if ((k == K_LEFT || k == K_RIGHT) && it <= M_LAST_VALUE) change(it, k == K_LEFT ? -1 : 1, msg);
            else if ((k == K_LEFT || k == K_RIGHT) && it == M_SAVE) def_act = !def_act, msg[0] = 0;
            else if (k == K_OK) {
                if (it <= M_LAST_VALUE) change(it, 1, msg);
                else if (it == M_MORE) { page = 1; sel = 0; msg[0] = 0; }
                else if (it == M_SAVE) { if (def_act) reset_default(msg); else save_default(msg); }
                else if (page) { page = 0; sel = 6; msg[0] = 0; }      /* (back to "Slow PC options") */
                else done = 1;
            } else if (k == K_BACK) {
                if (page) { page = 0; sel = 6; msg[0] = 0; }
                else done = 1;
            }
        }
        if (g_menu_hold_ms && plat_time_ms() - t_open >= (uint32_t)g_menu_hold_ms) { done = 1; g_menu_hold_ms = 0; }
        /* the frame keeps its size; the platform scales it if the screen mode changed */
        g_screen.pix = pix;
        g_screen.w = W;
        g_screen.h = H;
        memcpy(pix, saved, (size_t)W * H);
        if (!done) {
            /* a 320x200 mode: the menu over the 200 rows the screen shows of the paused frame */
            int on200 = g_w200 && W == 320 && H == 240 && w200_active();
            if (on200) {
                if (!m200) m200 = (uint8_t *)xmalloc(320 * 200);
                w200_compose(m200);
                g_screen.pix = m200;
                g_screen.h = 200;
            }
            draw_menu(page, sel, msg);
            if (!g_plat.headless) plat_present(g_screen.pix, g_screen.w, g_screen.h, 0);
            if (g_menu_dump) {
                char nm[16];
                sprintf(nm, "M%03d", n);
                dump_frame_named(nm);
            }
            g_screen.pix = pix;
            g_screen.h = H;
        }
        n++;
        audio_pump();
        while (!inject && plat_time_ms() - t0 < 30) {
            audio_pump();
            plat_idle();
        }
    }
    memcpy(pix, saved, (size_t)W * H);
    { extern int gfx_pfade_active(void); extern const uint8_t *gfx_pal_now(void); if (gfx_pfade_active()) plat_set_palette(gfx_pal_now()); }
    free(saved);
    free(m200);
    remember();              /* (what was changed: kept for the next start, LAST.CFG) */
    input_suppress_held();   /* the key that closed the menu must not reach the game */
    plat_menu_requested();
}
