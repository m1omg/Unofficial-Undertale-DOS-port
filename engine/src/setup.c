/* Settings file (UNDERTAL.CFG) and the text-mode SETUP menu (UNDERTAL.EXE -setup) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "plat.h"
#include "setup.h"
#include "datacheck.h"

void settings_default(Settings *s) {
    s->video = VIDEO_AUTO;
    s->vsync = 0;
    s->profile = PROFILE_AUTO;
    s->sound = 1;
    s->rate = 0;
    s->btext = 0;
    s->hz200 = 70;
    s->floweyfast = 1;
    s->snowlite = 0;
    s->stilltext = 0;
    s->fasttext = 0;
    s->lite = 0;
    s->motion = 0;
}

static const char *video_key[] = {"auto", "vga", "svga640", "svga320", "320x200", "13h", "modey", "vesa200", "ega", "vga16"};
static const char *profile_key[] = {"auto", "fast", "medium", "full", "full640"};   /* (setup.h PROFILE_*) */
static const char *btext_key[] = {"font", "sharp", "reduced"};   /* gfx.h BT_FONT, BT_SHARP, BT_REDUCED */

static void trim(char *s) {
    char *e, *b = s;
    while (*b && isspace((unsigned char)*b)) b++;
    memmove(s, b, strlen(b) + 1);
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
}
static void lower(char *s) {
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}
static int yes(const char *v) { return !strcmp(v, "1") || !strcmp(v, "on") || !strcmp(v, "yes") || !strcmp(v, "true"); }

int settings_parse_video(const char *v) {
    if (!strcmp(v, "auto")) return VIDEO_AUTO;
    if (!strcmp(v, "vga") || !strcmp(v, "modex") || !strcmp(v, "x")) return VIDEO_VGA;
    if (!strcmp(v, "svga") || !strcmp(v, "svga640") || !strcmp(v, "640") || !strcmp(v, "vesa")) return VIDEO_SVGA640;
    if (!strcmp(v, "svga320") || !strcmp(v, "svgalo") || !strcmp(v, "lowsvga") || !strcmp(v, "320")) return VIDEO_SVGA320;
    if (!strcmp(v, "320x200") || !strcmp(v, "200") || !strcmp(v, "vga200")) return VIDEO_V200;
    if (!strcmp(v, "13h") || !strcmp(v, "mode13h") || !strcmp(v, "mode13")) return VIDEO_13H;
    if (!strcmp(v, "modey") || !strcmp(v, "y") || !strcmp(v, "13hflip")) return VIDEO_MODEY;
    if (!strcmp(v, "vesa200") || !strcmp(v, "svga200") || !strcmp(v, "svga320x200")) return VIDEO_VESA200;
    if (!strcmp(v, "ega") || !strcmp(v, "0dh") || !strcmp(v, "mode0dh") || !strcmp(v, "ega320") || !strcmp(v, "ega16"))
        return VIDEO_EGA;
    if (!strcmp(v, "vga16") || !strcmp(v, "12h") || !strcmp(v, "mode12h") || !strcmp(v, "vga640x16")) return VIDEO_VGA16;
    return -1;
}

int settings_load(const char *path, Settings *s) {
    char line[200];
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        char *eq, *key, *val, *c = strpbrk(line, ";#");
        if (c) *c = 0;
        eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        key = line;
        val = eq + 1;
        trim(key);
        trim(val);
        lower(key);
        lower(val);
        if (!strcmp(key, "video")) {
            int v = settings_parse_video(val);
            if (v >= 0) s->video = v;
        } else if (!strcmp(key, "vsync")) s->vsync = yes(val);
        else if (!strcmp(key, "profile") || !strcmp(key, "quality")) {
            int i;
            for (i = 0; i < 5; i++)
                if (!strcmp(val, profile_key[i])) s->profile = i;
            /* the presets' CPU names, and the old keys with their old meaning (a file saying 486 keeps the fastest) */
            if (!strcmp(val, "386") || !strcmp(val, "486")) s->profile = PROFILE_FAST;
            if (!strcmp(val, "p75")) s->profile = PROFILE_MEDIUM;
            if (!strcmp(val, "pentium") || !strcmp(val, "486full")) s->profile = PROFILE_FULL;
            if (!strcmp(val, "pentium640")) s->profile = PROFILE_FULL640;
        } else if (!strcmp(key, "sound")) s->sound = strcmp(val, "off") && strcmp(val, "0") && strcmp(val, "no");
        else if (!strcmp(key, "rate")) {
            int r = atoi(val);
            s->rate = (r >= 8000 && r <= 44100) ? r : 0;
        } else if (!strcmp(key, "battletext")) {
            /* (the old key sharptext= is no longer read: every saved file has it, set or not) */
            int i;
            for (i = 0; i < 3; i++)
                if (!strcmp(val, btext_key[i])) s->btext = i;
        } else if (!strcmp(key, "hz200")) s->hz200 = atoi(val) == 60 ? 60 : 70;
        else if (!strcmp(key, "floweyfast"))   /* (low: 6.22's Low, gone in 6.23 - Plain took its place) */
            s->floweyfast = !strcmp(val, "386") ? 4 : !strcmp(val, "plain") || !strcmp(val, "low") ? 3 : !strcmp(val, "lite") ? 2 : yes(val);
        else if (!strcmp(key, "snow")) s->snowlite = !strcmp(val, "simple") ? 1 : !strcmp(val, "plain") ? 2 : 0;
        else if (!strcmp(key, "stilltext")) s->stilltext = !strcmp(val, "battles") ? 1 : !strcmp(val, "all") ? 2 : 0;
        else if (!strcmp(key, "typing")) s->fasttext = !strcmp(val, "fast") ? 1 : !strcmp(val, "instant") ? 2 : 0;
        else if (!strcmp(key, "effects")) s->lite = !strcmp(val, "reduced") ? 1 : 0;
        else if (!strcmp(key, "motion")) s->motion = !strcmp(val, "even");
    }
    fclose(f);
    return 1;
}

/* What suits a PC (SETUP's "Use the settings recommended for this PC"; nothing is chosen by itself): a 386, or a 486
 * below 50 MHz, the 386 quality and the slow-PC options (simple snow - the user's pick: plain is only ~3 ms faster -,
 * still battle text, fast typing, the Lite Flowey fight - the 386 level on a 386 -, reduced scenery effects); a faster 486 the simple snow; a Pentium the
 * exact game (Automatic quality). */
void settings_recommend(int fam, int mhz, Settings *s) {
    settings_default(s);
    if (fam <= 3 || (fam == 4 && mhz && mhz < 50)) {
        s->profile = PROFILE_FAST; s->snowlite = 1; s->stilltext = 1; s->fasttext = 1; s->floweyfast = 2; s->lite = 1;
        if (fam <= 3) s->floweyfast = 4;    /* (a 386 the 386 Flowey fight - 6.23-6.24: Plain -, a slow 486 Lite) */
    }
    else if (fam == 4) { s->profile = PROFILE_FAST; s->snowlite = 1; }
}

void settings_last_path(char *out, const char *cfgpath) {
    const char *b = cfgpath, *p;
    for (p = cfgpath; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') b = p + 1;
    sprintf(out, "%.*sLAST.CFG", (int)(b - cfgpath), cfgpath);
}
static int save_as(const char *path, const Settings *s, int last) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    if (last) {
        fprintf(f, "; UNDERTALE for DOS - the settings last used in the game (F1 menu, F11), read over UNDERTAL.CFG's defaults.\n");
        fprintf(f, "; Deleted when the defaults are saved (SETUP, F1 -> Defaults: Save these) or gone back to (F1 -> Defaults).\n");
    } else
        fprintf(f, "; UNDERTALE for DOS settings - written by SETUP, safe to edit by hand\n");
    fprintf(f, "; video   = auto | vga | svga320 | svga640 | 320x200 | 13h | modey | vesa200 | ega | vga16\n");
    fprintf(f, "; vsync   = off | on          (also F11 in the game)\n");
    fprintf(f, "; profile = auto | fast (386) | medium (486) | full (486 full: 640x480 screens, rooms doubled) | full640\n");
    fprintf(f, ";           (full640: Pentium, every room at 640x480; the old names 486 / p75 / pentium = fast / medium / full)\n");
    fprintf(f, "; sound   = auto | off\n");
    fprintf(f, "; rate    = auto | 8000 | 11025 | 16000 | 22050\n");
    fprintf(f, "; battletext = font | sharp | reduced   (battles at 320x240: a font made for it, text at 640x480, or reduced)\n");
    fprintf(f, "; hz200   = 70 | 60          (VGA 320x200: 60 = letterboxed, square pixels)\n");
    fprintf(f, "; floweyfast = off | on | lite | plain | 386   (each faster: lite, the body kept; plain, simpler attacks; 386, cheaper gloves)\n");
    fprintf(f, "; snow    = exact | simple | plain   (the snow puzzle: simple dots, or a plain white cover - faster)\n");
    fprintf(f, "; stilltext = off | battles | all   (shaking letters drawn still)\n");
    fprintf(f, "; typing  = normal | fast | instant  (fast: two letters at a time; instant: a whole page at once)\n");
    fprintf(f, "; effects = full | reduced   (simpler scenery motion, glows, lava and fades for slow PCs)\n");
    fprintf(f, "; motion  = classic | even   (frames a slow PC leaves out: when it is behind, or every Nth drawn)\n");
    fprintf(f, "video=%s\n", video_key[s->video]);
    fprintf(f, "vsync=%s\n", s->vsync ? "on" : "off");
    fprintf(f, "profile=%s\n", profile_key[s->profile]);
    fprintf(f, "sound=%s\n", s->sound ? "auto" : "off");
    if (s->rate) fprintf(f, "rate=%d\n", s->rate);
    else fprintf(f, "rate=auto\n");
    fprintf(f, "battletext=%s\n", btext_key[s->btext >= 0 && s->btext < 3 ? s->btext : 0]);
    fprintf(f, "hz200=%d\n", s->hz200);
    fprintf(f, "floweyfast=%s\n", s->floweyfast == 4 ? "386" : s->floweyfast == 3 ? "plain" : s->floweyfast == 2 ? "lite" : s->floweyfast ? "on" : "off");
    fprintf(f, "snow=%s\n", s->snowlite == 1 ? "simple" : s->snowlite == 2 ? "plain" : "exact");
    fprintf(f, "stilltext=%s\n", s->stilltext == 1 ? "battles" : s->stilltext == 2 ? "all" : "off");
    fprintf(f, "typing=%s\n", s->fasttext == 1 ? "fast" : s->fasttext == 2 ? "instant" : "normal");
    fprintf(f, "effects=%s\n", s->lite ? "reduced" : "full");
    fprintf(f, "motion=%s\n", s->motion ? "even" : "classic");
    fclose(f);
    return 1;
}
int settings_save(const char *path, const Settings *s) { return save_as(path, s, 0); }
int settings_save_last(const char *path, const Settings *s) { return save_as(path, s, 1); }

#ifdef __DJGPP__
#include <conio.h>

extern void plat_cpu_info(int *family, int *mhz);
extern int plat_vesa_has(int w, int h);

enum { A_BG = 0x17, A_TITLE = 0x3F, A_SEL = 0x70, A_DIM = 0x18, A_WARN = 0x1E, A_HELP = 0x1B };

static void put_at(int x, int y, int attr, const char *s) {
    gotoxy(x, y);
    textattr(attr);
    cputs(s);
}
static void fill_line(int y, int attr) {
    char b[81];
    memset(b, ' ', 80);
    b[80] = 0;
    gotoxy(1, y);
    textattr(attr);
    cputs(b);
}

static void dump_screen(const char *var) {   /* test hook: save the text screen (char + attribute pairs) */
    static char scr[80 * 25 * 2];
    FILE *df;
    if (!getenv(var)) return;
    df = fopen(getenv(var), "wb");
    gettext(1, 1, 80, 25, scr);
    if (df) { fwrite(scr, 1, sizeof scr, df); fclose(df); }
}

/* test hook: UT_SETUP_KEYS gives the keys (a letter each: u d l r = arrows, e = Enter, x = Esc, else itself) */
static int key(void) {
    static const char *next;
    if (!next) next = getenv("UT_SETUP_KEYS") ? getenv("UT_SETUP_KEYS") : "";
    if (*next) {
        static int pending;
        int c;
        if (pending) { c = pending; pending = 0; return c; }
        c = *next++;
        switch (c) {
        case 'u': pending = 72; return 0;
        case 'd': pending = 80; return 0;
        case 'l': pending = 75; return 0;
        case 'r': pending = 77; return 0;
        case 'e': return 13;
        case 'x': return 27;
        default: return c;
        }
    }
    return getch();
}

/* "Check the game files": the five data files against the verified set (datacheck.c) */
static int check_progress(int file, uint32_t done, uint32_t total, void *ctx) {
    int *last = ctx, pct = (int)((done / 1024) * 100 / (total / 1024 ? total / 1024 : 1));
    if (pct != *last) {
        char b[40];
        *last = pct;
        sprintf(b, "checking... %3d%%      ", pct);
        put_at(20, 7 + 2 * file, A_BG, b);
    }
    if (kbhit()) {
        int k = getch();
        if (k == 0) getch();
        else if (k == 27) return 1;
    }
    return 0;
}

static void check_files(char *status) {
    extern char g_data_dir[256];
    char b[100];
    int k, bad = 0, stopped = 0;
    textattr(A_BG);
    clrscr();
    fill_line(1, A_TITLE);
    put_at(3, 1, A_TITLE, "UNDERTALE for DOS  -  Check the game files");
    put_at(3, 3, A_BG, "The five data files are read and compared with the ones the installer made");
    put_at(3, 4, A_BG, "(about 160 MB: a few minutes on a 386).  Esc stops the check.");
    for (k = 0; k < DC_NFILES; k++) put_at(5, 7 + 2 * k, A_BG, g_dataref[k].name);
    fill_line(25, A_SEL);
    put_at(2, 25, A_SEL, "Esc: stop the check");
    for (k = 0; k < DC_NFILES; k++) {
        int last = -1, r = stopped ? DC_CANCEL : datacheck_file(g_data_dir, k, check_progress, &last);
        if (r == DC_CANCEL) stopped = 1;
        else if (r != DC_OK) bad++;
        sprintf(b, "%-11s %-45s", datacheck_word(r), datacheck_why(r));
        put_at(20, 7 + 2 * k, r == DC_OK ? A_BG : A_WARN, b);
    }
    if (stopped) sprintf(status, "The check was stopped.");
    else if (!bad) sprintf(status, "All five game files are as installed.");
    else sprintf(status, "%d of the five game files %s not as installed: copy %s again.", bad, bad == 1 ? "is" : "are",
                 bad == 1 ? "it" : "them");
    put_at(5, 19, stopped || bad ? A_WARN : A_BG, status);
    if (bad) put_at(5, 20, A_BG, "Copy from the folder the installer made, or run the installer again there.");
    fill_line(25, A_SEL);
    put_at(2, 25, A_SEL, "Any key: back to the menu");
    dump_screen("UT_SETUP_DUMPCHECK");
    if (key() == 0) key();
}

/* returns 1 = play, 0 = back to DOS */
int setup_menu(const char *cfgpath, Settings *s) {
    static const char *video_name[] = {"Automatic", "VGA 320x240 (mode X)", "SVGA 640x480 (VESA)", "SVGA 320x240 (VESA)",
                                       "320x200 (best for the card)", "VGA 320x200 (mode 13h)", "VGA 320x200 paged (mode Y)",
                                       "SVGA 320x200 (VESA)", "EGA 320x200, 16 colours",
                                       "VGA 640x480, 16 colours"};
    /* (the automatic choices first, then from EGA through VGA to SVGA - as the F1 menu, the user's order 2026-11-28) */
    static const int video_order[] = {VIDEO_AUTO, VIDEO_V200, VIDEO_EGA, VIDEO_13H, VIDEO_MODEY, VIDEO_VGA, VIDEO_VGA16,
                                      VIDEO_VESA200, VIDEO_SVGA320, VIDEO_SVGA640};
    const int nvideo = 10;
    static const char *profile_name[] = {"Automatic", "386 (fastest)", "486", "486 full (rooms 2x)", "Pentium (all 640x480)"};
    static const int rates[] = {0, 8000, 11025, 16000, 22050};   /* (NRATES) */
    enum { NRATES = 5 };
    char buf[100], status[100] = "", rec_text[120];
    int fam, mhz, has640, has320, has200, sel = 0, i, done = -1;
    Settings orig = *s;
    const int nitems = 16;
    enum { I_REC = 11, I_CHECK, I_PLAY, I_SAVE, I_QUIT };
    static const char *snow_name[] = {"Exact", "Simple dots (faster)", "Plain cover (fastest)"};
    Settings rec;
    static const char *still_name[] = {"Shaking (as made)", "Still in battles", "Still everywhere"};
    static const char *typing_name[] = {"Normal", "Fast (2 letters at a time)", "Instant (a page at once)"};
    static const char *motion_name[] = {"As before", "Even steps (fewer)"};
    plat_cpu_info(&fam, &mhz);
    settings_recommend(fam, mhz, &rec);
    {
        static const char *sn[] = {"exact snow", "simple snow", "plain snow"},
                          *st[] = {"shaky text", "still battles", "still text"},
                          *ty[] = {"normal typing", "fast typing", "instant typing"};
        sprintf(rec_text, "Rec: %s, %s, %s, %s%s%s.", rec.profile == PROFILE_FAST ? "386" :
                rec.profile == PROFILE_MEDIUM ? "486" : "auto", sn[rec.snowlite], st[rec.stilltext], ty[rec.fasttext],
                rec.floweyfast == 4 ? ", 386 Flowey" : rec.floweyfast == 3 ? ", plain Flowey" : rec.floweyfast == 2 ? ", lite Flowey" : "",
                rec.lite ? ", reduced" : "");
    }
    has640 = plat_vesa_has(640, 480);
    has320 = plat_vesa_has(320, 240);
    has200 = plat_vesa_has(320, 200);
    _setcursortype(_NOCURSOR);
    _wscroll = 0;   /* writing the bottom-right cell must not scroll the screen */
    while (done < 0) {
        int vi = 0, ri = 0, k;
        const char *help = "";
        for (i = 0; i < nvideo; i++)
            if (video_order[i] == s->video) vi = i;
        for (i = 0; i < NRATES; i++)
            if (rates[i] == s->rate) ri = i;
        textattr(A_BG);
        clrscr();
        fill_line(1, A_TITLE);
        put_at(3, 1, A_TITLE, "UNDERTALE for DOS  -  Setup");
        if (mhz) sprintf(buf, "This PC: CPU family %d (%s), about %d MHz", fam, fam <= 4 ? "486" : "Pentium or newer", mhz);
        else sprintf(buf, "This PC: CPU family %d (%s)", fam, fam <= 4 ? "486" : "Pentium or newer");
        put_at(3, 3, A_BG, buf);
        sprintf(buf, "VESA SVGA modes: 640x480x256 %s, 320x240x256 %s, 320x200x256 %s", has640 ? "yes" : "NO",
                has320 ? "yes" : "NO", has200 ? "yes" : "NO");
        put_at(3, 4, A_BG, buf);

        for (i = 0; i < nitems; i++) {
            int y = 6 + i + (i >= 11 ? 1 : 0), attr = (i == sel) ? A_SEL : A_BG;
            const char *label = "", *value = NULL;
            char vb[60];
            switch (i) {
            case 0: label = "Video mode"; value = video_name[s->video]; break;
            case 1: label = "Vsync"; value = s->vsync ? "On" : "Off"; break;
            case 2: label = "Quality"; value = profile_name[s->profile]; break;
            case 3: label = "Sound"; value = s->sound ? "Sound Blaster (auto-detect)" : "Off"; break;
            case 4:
                label = "Sample rate";
                if (s->rate) sprintf(vb, "%d Hz", s->rate);
                else strcpy(vb, "Automatic");
                value = vb;
                break;
            case 5: label = "320x200 VGA"; value = s->hz200 == 60 ? "60 Hz, letterboxed" : "70 Hz, full height"; break;   /* (EGA too) */
            case 6: label = "Snow puzzle"; value = snow_name[s->snowlite >= 0 && s->snowlite < 3 ? s->snowlite : 0]; break;
            case 7: label = "Shaky text"; value = still_name[s->stilltext >= 0 && s->stilltext < 3 ? s->stilltext : 0]; break;
            case 8: label = "Typing"; value = typing_name[s->fasttext >= 0 && s->fasttext < 3 ? s->fasttext : 0]; break;
            case 9: label = "Scenery effects"; value = s->lite ? "Reduced (faster)" : "Full"; break;
            case 10: label = "Motion"; value = motion_name[s->motion ? 1 : 0]; break;
            case I_REC: label = "Use the settings recommended for this PC"; break;
            case I_CHECK: label = "Check the game files"; break;
            case I_PLAY: label = "Save and start the game"; break;
            case I_SAVE: label = "Save and exit to DOS"; break;
            case I_QUIT: label = "Exit without saving"; break;
            }
            if (value) sprintf(buf, "  %-15s < %-28s >  ", label, value);
            else sprintf(buf, "  %-49s  ", label);
            put_at(5, y, attr, buf);
        }
        switch (sel) {
        case 0:
            switch (s->video) {
            case VIDEO_AUTO: help = "SVGA 640x480 for full quality; 486/P75: VESA 320x240, else 320x200."; break;
            case VIDEO_VGA: help = "Standard VGA, works on every VGA card. 320x240."; break;
            case VIDEO_SVGA320: help = has320 ? "VESA 320x240: same picture as VGA, simpler/faster copy." :
                                                "Not offered by this card's VESA BIOS - VGA will be used."; break;
            case VIDEO_SVGA640: help = has640 ? "VESA 640x480: sharp text and battles. 4x the bytes per frame." :
                                                "Not offered by this card - VGA will be used. (Try UNIVBE.)"; break;
            case VIDEO_V200: help = "320x200, 12-17% fewer bytes a frame: 13h, or a paged mode with vsync."; break;
            case VIDEO_13H: help = "Mode 13h: the cheapest copy, every VGA. Shows 200 of the 240 rows."; break;
            case VIDEO_MODEY: help = "Unchained 13h: two pages, tear-free with vsync; 4 plane passes."; break;
            case VIDEO_VESA200: help = has200 ? "VESA 320x200: linear copy and page flipping with vsync." :
                                                "Not offered by this card's VESA BIOS - mode 13h will be used."; break;
            case VIDEO_EGA: help = "Mode 0Dh: the 16 EGA colours, shaded with dot patterns. Two pages."; break;
            case VIDEO_VGA16: help = "Mode 12h: 640x480 in the 16 colours (Quality decides what is drawn at 640)."; break;
            }
            break;
        case 1: help = s->vsync ? "No tearing (page flipping). Can cost speed on slow PCs." :
                                  "Fastest. Scrolling may tear. F11 toggles vsync in the game."; break;
        case 2: {
            /* what the quality changes in the chosen video mode: a 320-wide one draws everything at 320 (refresh_profile),
             * so there only the transparency differs; automatic: both said */
            int w = s->video == VIDEO_SVGA640 || s->video == VIDEO_VGA16 ? 640 : s->video == VIDEO_AUTO ? 0 : 320;
            switch (s->profile) {
            case PROFILE_AUTO: help = "From the CPU: 386/486 -> 386, Pentium below 100 MHz -> 486, else 486 full."; break;
            case PROFILE_FAST: help = w == 640 ? "Dithered transparency (fastest). Drawn at 320x240, shown doubled." :
                                      w ? "Dithered transparency (fastest)." :
                                          "Dithered transparency (fastest). 640x480 modes: drawn at 320, doubled."; break;
            case PROFILE_MEDIUM: help = w == 640 ? "Real transparency. Drawn at 320x240, shown doubled." :
                                        w ? "Real transparency." : "Real transparency. 640x480 modes: drawn at 320, doubled."; break;
            case PROFILE_FULL: help = w == 640 ? "Battles and menus at 640x480; rooms at 320x240, doubled." :
                                      w ? "Needs a 640x480 video mode." :
                                          "640x480 modes: battles and menus at 640, rooms at 320 doubled."; break;
            case PROFILE_FULL640: help = w == 640 ? "All at 640x480, rooms too, as the PC original. Heaviest." :
                                         w ? "Needs a 640x480 video mode." :
                                             "640x480 modes: all at 640, rooms too, as the PC original. Heaviest."; break;
            }
            break;
        }
        case 3: help = "Uses the BLASTER variable, else probes port 220h. SB16 = stereo."; break;
        case 4: help = "Lower rates save CPU time. Automatic: 11025 Hz with 386 quality, else 22050."; break;
        case 5: help = s->hz200 == 60 ? "60 Hz: square pixels, black bands above and below the picture." :
                                         "70 Hz: the 200 lines fill the screen (a little taller than 320x240)."; break;
        case 6: help = s->snowlite == 1 ? "Round dots at whole pixels: much faster on a 386, nearly the same look." :
                       s->snowlite == 2 ? "A plain white cover, holes where you push: the fastest. Same puzzle." :
                                          "The snow puzzle's dots as the game draws them (slow on a 386)."; break;
        case 7: help = "Shaking letters drawn still; the game itself plays the same."; break;
        case 8: help = "Faster text for slow PCs. Changes the pace of the dialogue, nothing else."; break;
        case 9: help = s->lite ? "Simpler scenery motion, glows, lava and fades for slow PCs. Same game." :
                                 "Full scenery animations and fades as made (slower on a 386)."; break;
        case 10: help = s->motion ? "Every Nth frame shown: each step the same, fewer pictures. Same game." :
                                    "A frame is left out whenever the PC is behind: uneven steps if slow."; break;
        case I_REC: help = rec_text; break;
        case I_CHECK: help = "Reads the data files and compares them with the installed ones (minutes)."; break;
        case I_PLAY: help = "Writes UNDERTAL.CFG and runs the game."; break;
        case I_SAVE: help = "Writes UNDERTAL.CFG. Command line options still override it."; break;
        case I_QUIT: help = "Leaves UNDERTAL.CFG unchanged."; break;
        }
        put_at(5, 23, A_HELP, help);
        put_at(5, 24, A_WARN, status);
        fill_line(25, A_SEL);
        put_at(2, 25, A_SEL, "Up/Down: select   Left/Right/Enter: change   Esc: exit without saving");
        dump_screen("UT_SETUP_DUMP");
        k = key();
        if (k == 0) {   /* extended key (DJGPP getch uses INT 21h AH=07: prefix 0) */
            int dir = 0;
            k = key();
            if (k == 72) sel = (sel + nitems - 1) % nitems;
            else if (k == 80) sel = (sel + 1) % nitems;
            else if (k == 75) dir = -1;
            else if (k == 77) dir = 1;
            if (dir && sel <= 10) {
                switch (sel) {
                case 0: s->video = video_order[(vi + nvideo + dir) % nvideo]; break;
                case 1: s->vsync = !s->vsync; break;
                case 2: s->profile = (s->profile + 5 + dir) % 5; break;
                case 3: s->sound = !s->sound; break;
                case 4: s->rate = rates[(ri + NRATES + dir) % NRATES]; break;
                case 5: s->hz200 = s->hz200 == 60 ? 70 : 60; break;
                case 6: s->snowlite = (s->snowlite + 3 + dir) % 3; break;
                case 7: s->stilltext = (s->stilltext + 3 + dir) % 3; break;
                case 8: s->fasttext = (s->fasttext + 3 + dir) % 3; break;
                case 9: s->lite = !s->lite; break;
                case 10: s->motion = !s->motion; break;
                }
            }
            status[0] = 0;
        } else if (k == 27) {
            *s = orig;
            done = 0;
        } else if (k == 13 || k == ' ') {
            if (sel <= 10) {
                switch (sel) {
                case 0: s->video = video_order[(vi + 1) % nvideo]; break;
                case 1: s->vsync = !s->vsync; break;
                case 2: s->profile = (s->profile + 1) % 5; break;
                case 3: s->sound = !s->sound; break;
                case 4: s->rate = rates[(ri + 1) % NRATES]; break;
                case 5: s->hz200 = s->hz200 == 60 ? 70 : 60; break;
                case 6: s->snowlite = (s->snowlite + 1) % 3; break;
                case 7: s->stilltext = (s->stilltext + 1) % 3; break;
                case 8: s->fasttext = (s->fasttext + 1) % 3; break;
                case 9: s->lite = !s->lite; break;
                case 10: s->motion = !s->motion; break;
                }
            } else if (sel == I_REC) {
                s->profile = rec.profile; s->snowlite = rec.snowlite; s->stilltext = rec.stilltext; s->fasttext = rec.fasttext;
                s->floweyfast = rec.floweyfast; s->lite = rec.lite;
                strcpy(status, "Recommended settings chosen - Save to keep them.");
            } else if (sel == I_CHECK) {
                check_files(status);
            } else if (sel == I_QUIT) {
                *s = orig;
                done = 0;
            } else if (!settings_save(cfgpath, s)) {
                sprintf(status, "Cannot write %.60s (read-only disk?)", cfgpath);
            } else {
                char lp[300];
                settings_last_path(lp, cfgpath);
                remove(lp);                 /* (the game's last settings give way to these) */
                done = sel == I_PLAY;
            }
        }
    }
    _wscroll = 1;
    textattr(0x07);
    clrscr();
    _setcursortype(_NORMALCURSOR);
    return done;
}
#else
int setup_menu(const char *cfgpath, Settings *s) {
    (void)cfgpath;
    (void)s;
    printf("The setup menu is part of the DOS version.\n");
    return 0;
}
#endif
