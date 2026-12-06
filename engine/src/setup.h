#ifndef SETUP_H
#define SETUP_H
/* the quality presets (UNDERTAL.CFG profile=, SETUP, F1; main.c's g_profile = PROFILE_* - 1), named for the PC each
 * suits - renamed 2026-11-19 (the user's choice: the old "Pentium 100+" runs well on a 486): FAST "386 (fastest)" (was
 * "486"), MEDIUM "486" (was "Pentium 60-90"), FULL "486 full (rooms 2x)" (was "Pentium 100+": 640x480 screens at
 * 640x480, the 320x240 rooms drawn at 320x240 and doubled), and the new FULL640 "Pentium (all 640x480)": every room
 * drawn at 640x480, nothing doubled */
enum { PROFILE_AUTO = 0, PROFILE_FAST = 1, PROFILE_MEDIUM = 2, PROFILE_FULL = 3, PROFILE_FULL640 = 4 };
typedef struct Settings {
    int video;     /* VIDEO_* */
    int vsync;     /* 0/1 */
    int profile;   /* PROFILE_* */
    int sound;     /* 1 = auto-detect, 0 = off */
    int rate;      /* 0 = automatic, else Hz */
    int btext;     /* battle text (gfx.h BT_*): 0 = low-res fonts, 1 = sharp 640x480 text, 2 = reduced glyphs */
    int hz200;     /* 70 or 60: refresh of the VGA 320x200 modes (60: letterboxed, square pixels) */
    int floweyfast; /* 0 exact, 1 fast, 2 lite, 3 plain (Lite with simpler attacks; 6.22's "low" is read as this), 4 386 (Plain cut further) */
    /* options for slow PCs, all off by default (they change the picture or the text's pace, not the game) */
    int snowlite;   /* the snow puzzle: 0 exact, 1 simplified dots, 2 a plain white cover (gfx.c prim_dots) */
    int stilltext;  /* shaking letters drawn still: 0 no, 1 in battles, 2 everywhere (natives.c) */
    int fasttext;   /* typing: 0 normal, 1 two letters a tick, 2 a page at once (natives.c writer_more) */
    int lite;       /* scenery effects: 0 full, 1 reduced (286 mode's scenery savings: draw.c, gfx.c, natives.c) */
    int motion;     /* frames left out on a slow PC: 0 classic (when behind), 1 even (1 of every N) */
} Settings;
void settings_default(Settings *s);
int settings_load(const char *path, Settings *s);
int settings_save(const char *path, const Settings *s);
/* LAST.CFG, beside UNDERTAL.CFG: the settings last used in the game (F1, F11), read over UNDERTAL.CFG's defaults;
 * saving the defaults (SETUP, F1's Defaults: Save these) or going back to them (F1) deletes it */
void settings_last_path(char *out, const char *cfgpath);
int settings_save_last(const char *path, const Settings *s);
void settings_recommend(int fam, int mhz, Settings *s);   /* SETUP: what suits a CPU family / MHz */
int settings_parse_video(const char *v);
int setup_menu(const char *cfgpath, Settings *s);
#endif
