/* UNDERTALE DOS port - main loop */
#include "gm.h"
#ifdef __DJGPP__
#include <float.h>
#include <time.h>
#endif
#include "gfx.h"
#include "plat.h"
#include "setup.h"
#include "prof.h"
#include <stdarg.h>
#include <ctype.h>

void step_init(void);
void game_post_draw(void);
/* -debug: free physical memory at stages of the startup */
void mem_note(const char *what) {
    extern unsigned long plat_mem_free(void);
    if (g_debug) printf("[mem] %-12s free %lu KB\n", what, plat_mem_free() / 1024);
}
void input_load_script(const char *path);

/* ---- the memory guard (8 MB PCs).  The caches' budgets (graphics, sound effects, byte code) are set from the
 * free memory at the start.  When the game's own data grows past what was left for it - a monster's dust is a
 * thousand instances, ~1 MB - the DPMI host (CWSDPMI) starts paging to its swap file: on the PCem rig (386DX-40,
 * 8 MB) the dust's frames went from ~0.6 s to 3.3-3.8 s each, two thirds of it in the BIOS's disk code.  Here,
 * before that happens, the caches give back their least recently used items, until the free memory (pages the
 * host has not handed out, plus what malloc holds unused) is MEM_GUARD_KB again.  Only what is kept in memory
 * changes, never what is drawn or played (an image given back is read again when it is needed). */
#ifdef UT_COMPACT
/* With a swap file the physical free count often reads zero. Evicting a
 * full 384 KB then drops hot code pages and forces repeated disk reads. */
#define MEM_GUARD_KB 96
#else
#define MEM_GUARD_KB 384
#endif
unsigned long g_st_memguard, g_st_memguard_n;   /* debug: bytes the guard had the caches give back, times */
/* What the guard sees is the DPMI host's free memory alone (one cheap call): malloc never gives memory back to the
 * host, and asking malloc for its free space (mallinfo) walks the whole heap, ~300 ms on a 386 with a thousand
 * instances.  So once the free memory is below MEM_GUARD_KB, the caches give back as much as it went down since
 * (mem_credit counts what they gave back while below it): malloc then serves the next allocations from what was
 * given back instead of taking new pages from the host. */
static unsigned long mem_credit;
size_t mem_shortfall(size_t need) {
#ifdef __DJGPP__
    extern unsigned long plat_mem_free(void);
    extern unsigned long big_trim(unsigned long want);
    unsigned long fr = plat_mem_free(), want = (unsigned long)need + MEM_GUARD_KB * 1024ul;
    /* (first the big blocks' unused pages give back to the host what is short - plat_dos.c) */
    if (fr + mem_credit < want && big_trim(want - fr - mem_credit)) fr = plat_mem_free();
    if (fr >= MEM_GUARD_KB * 1024ul) mem_credit = 0;
    if (fr + mem_credit >= want) return 0;
    return (size_t)(want - fr - mem_credit);
#else
    (void)need;
    return 0;
#endif
}
void gfx_lower_budget(size_t by), audio_lower_budget(size_t by), code_lower_budget(size_t by);
void mem_guard(void) {
    extern size_t gfx_release(size_t bytes), audio_release(size_t bytes), code_release(size_t bytes);
    extern unsigned long plat_mem_free(void);
    size_t s = mem_shortfall(0), done, d;
    unsigned long f0, f1;
    if (!s) return;
    /* the guard only sees the host's pages go after malloc has taken them: twice the shortfall is given back, and
     * the caches' budgets go down by what they gave (else they would fill that memory again), so that the host's
     * free memory falls by a third of what the game takes instead of all of it */
    s *= 2;
    f0 = plat_mem_free();
    done = d = gfx_release(s);
    gfx_lower_budget(d);
    if (done < s) { d = audio_release(s - done); audio_lower_budget(d); done += d; }
    if (done < s) { d = code_release(s - done); code_lower_budget(d); done += d; }
    /* (what went back to the host - the big blocks' pages, plat_dos.c - shows in its free memory: the credit is the
     * rest, what malloc holds unused) */
#ifdef __DJGPP__
    { extern unsigned long big_trim(unsigned long want); big_trim(s); }   /* (big images given back: their pages) */
#endif
    f1 = plat_mem_free();
    mem_credit += f1 > f0 ? (done > f1 - f0 ? done - (f1 - f0) : 0) : done;
    g_st_memguard += done;
    g_st_memguard_n++;
}
void plat_last_frame_rgb(const uint8_t *fb, int w, int h, uint8_t *out);

static int opt_frames = -1, opt_dump = 0, opt_fast = 0, opt_maxskip = -1;
static int opt_geoint = -1;
#define FIGHT_SKIP 9    /* frames skipped in a row at most in the Flowey fight's reduced picture (main loop) */
/* Lite's pacing in the Flowey fight (the user's bar, 2026-11-29: with a 387 at least 12 pictures a second at 27 game
 * steps a second or more, without one 10 at 22 or more): where the PC cannot draw that many pictures at full speed,
 * the fight's clock slows (one step a second at a time, checked every second) down to that speed, and speeds up again
 * when pictures are to spare.  The game's steps are the same, only their pace changes. */
#ifdef UT_NOFPU
#define LITE_FPS 10
#define LITE_MINSPEED 22
#else
#define LITE_FPS 12
#define LITE_MINSPEED 27
#endif
static int lp_v, lp_drawn, lp_rem;      /* the clock's steps a second; pictures and time this second */
static uint32_t lp_t0;
static int opt_checkdata;   /* -checkdata: the five data files against the verified set (datacheck.c), then exit */
static int opt_video = -1, opt_vsync = -1, opt_setup = 0, opt_sound = -1, opt_rate_set = 0, opt_lores_set = -1, opt_dither_set = -1;
static const char *opt_profile = NULL;
int g_text_still;                 /* -stilltext N (gfx.h) */
int g_lite;                       /* -lite / -nolite: reduced scenery effects (286 mode's scenery savings) */
extern int g_text_fast;           /* natives.c */
static int opt_slow_set;          /* the slow-PC options given on the command line: 1 snow, 2 still text, 4 typing, 8 lite,
                                   * 16 motion */
/* -motion classic|even, UNDERTAL.CFG motion=: which frames a PC that cannot draw them all leaves out.
 * 0 classic (as before): a frame is left out whenever the loop is a tick behind - most frames drawn, but at uneven
 *   times: on a 386DX-40 without a 387 in Snowdin town 61% of the pictures came 1 frame apart and 15% 5 apart.
 * 1 even: 1 of every N frames, N the smallest the PC keeps up with (below) - every picture the same step, fewer of
 *   them (there 7 a second where classic shows 15, every 4th frame).  It also keeps the frame's exact length (33, 33,
 *   34 ms: 30 a second, not 30.3).  Every frame's events run whichever is drawn: the game is the same.
 * (Tried and left out, 2026-11-29: the 286 build's share rhythm - its estimate from the frames' times settled on 1 in
 *  3 where 1 in 2 keeps up - and classic with an adaptive cap on the frames left out in a row: the same 15.6 pictures
 *  a second and the same gaps as classic; main.c.with_smooth in claude-tmp/w386k15/chk.) */
int g_motion;
static char opt_dumpdir[256] = ".";
static const char *opt_room = NULL;
static int opt_dumpinst = -1;
static int opt_objtrace = 0;    /* -objtrace N (test): every N frames, the objects with instances and their counts */
static int opt_dumpfrom;     /* -dumpfrom F (test): -dump only from frame F on */
static int opt_statfrom = -1;
static int opt_rigprof;      /* -rigprof (test): the PCem rig's profiler runs from -statfrom on */
/* -ftlog FILE (test switch): one line per frame - times of the phases and the disk reads of that frame - kept in
 * memory and written when the buffer fills and at the end, so the log itself adds no disk access to most frames */
static FILE *ft_file;
static char *ft_buf;
static size_t ft_len;
#define FT_BUF (128u * 1024)
static void ft_flush(void) {
    if (ft_file && ft_len) { fwrite(ft_buf, 1, ft_len, ft_file); fflush(ft_file); }
    ft_len = 0;
}
static void ft_line(unsigned frame, int room, int skip, uint32_t st, uint32_t dr, uint32_t pr, uint32_t post, uint32_t period) {
    static IoStat last[4];
    char *p;
    int k;
    if (ft_len + 160 > FT_BUF) {
        uint32_t t0 = plat_time_ms();
        ft_flush();
        ft_len = (size_t)sprintf(ft_buf, "# log flush %u ms\n", (unsigned)(plat_time_ms() - t0));
    }
    p = ft_buf + ft_len;
    p += sprintf(p, "%u %d %d %u %u %u %u %u", frame, room, skip, (unsigned)st, (unsigned)dr, (unsigned)pr, (unsigned)post, (unsigned)period);
    for (k = 0; k < 4; k++) {
        p += sprintf(p, " %lu/%lu/%lu", g_io[k].n - last[k].n, (g_io[k].bytes - last[k].bytes + 1023) / 1024, g_io[k].ms - last[k].ms);
        last[k] = g_io[k];
    }
#ifdef __DJGPP__
    {
        /* bytes written to video memory by the 320x200 copy and mode Y ring spans, this frame */
        extern unsigned long g_st_vbytes, g_st_vspans;
        static unsigned long lb, ls;
        p += sprintf(p, " v %lu %lu", g_st_vbytes - lb, g_st_vspans - ls);
        lb = g_st_vbytes; ls = g_st_vspans;
    }
#endif
    *p++ = '\n';
    ft_len = (size_t)(p - ft_buf);
}
static int opt_nosharp;           /* -nosharp or -btext given */
#ifdef __DJGPP__
static int opt_hz200;             /* -hz200 given */
#endif
static int opt_floweyfast;        /* a command-line Flowey setting overrides the cfg */
static int opt_vramdump = -1;
static int opt_holdafter = -1;     /* test (-holdafter N): stay on frame N's picture for good (the rig's timeout screenshot) */
static int opt_forceskip = 0;
static int opt_codecache = -1;  /* KB of byte code kept in memory (-1: by free memory) */
static int opt_gfxcache = -1;   /* KB of graphics cache (-1: by free memory); tests the low-memory paths */
static int opt_f11test = -1;   /* debug: act as if F11 was pressed at this frame */
static int opt_menuhold = -1;  /* debug: open the F1 menu at this frame like a key press (-menuhold F:ms) */
static int opt_menutest = -1;  /* debug: open the F1 menu at this frame ... */
static const char *opt_menukeys;   /* ... and press these keys in it */
static const char *opt_menulist;   /* -menutest F:keys;F:keys... (or +): the entries after the current one */
static char menukeys_buf[128];
static void menutest_next(void) {
    const char *c, *e;
    size_t n;
    if (!opt_menulist || !*opt_menulist) { opt_menutest = -1; opt_menukeys = NULL; return; }
    opt_menutest = atoi(opt_menulist);
    c = strchr(opt_menulist, ':');
    e = strpbrk(opt_menulist, ";+");   /* (';' does not reach a DOS program's command line: '+' there) */
    if (c && (!e || c < e)) {
        n = e ? (size_t)(e - c - 1) : strlen(c + 1);
        if (n > sizeof menukeys_buf - 1) n = sizeof menukeys_buf - 1;
        memcpy(menukeys_buf, c + 1, n);
        menukeys_buf[n] = 0;
    } else menukeys_buf[0] = 0;
    opt_menukeys = menukeys_buf;
    opt_menulist = e ? e + 1 : "";
}
static FILE *wav_out;
static uint32_t wav_frames;
static void wav_header(FILE *f, uint32_t frames, int rate) {
    uint32_t v;
    uint16_t h;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); v = 36 + frames * 4; fwrite(&v, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); v = 16; fwrite(&v, 4, 1, f);
    h = 1; fwrite(&h, 2, 1, f); h = 2; fwrite(&h, 2, 1, f);
    v = rate; fwrite(&v, 4, 1, f); v = rate * 4; fwrite(&v, 4, 1, f);
    h = 4; fwrite(&h, 2, 1, f); h = 16; fwrite(&h, 2, 1, f);
    fwrite("data", 1, 4, f); v = frames * 4; fwrite(&v, 4, 1, f);
}
static const char *opt_warp = NULL;
static int opt_warp_frame = -1;

static void dump_instances(void) {
    Instance *in;
    fprintf(stderr, "=== frame %u room %s (%d) view %.1f,%.1f\n", (unsigned)g_frame, G.room[R.index].name->s, R.index, R.view[0].x, R.view[0].y);
    for (in = g_inst_first; in; in = in->next) {
        BBox b;
        int hb = inst_bbox(in, &b);
        fprintf(stderr, "  %6d %-28s x=%7.2f y=%7.2f spr=%4d mask=%4d sc=%.2f,%.2f vis=%d act=%d mk=%d depth=%.0f bbox=%s",
                in->id, G.obj[in->obj].name->s, in->x, in->y, in->sprite_index, in->mask_index, in->image_xscale,
                in->image_yscale, in->visible, in->active, in->marked, in->depth, hb ? "" : "none");
        if (hb) fprintf(stderr, "%.0f,%.0f-%.0f,%.0f", b.l, b.t, b.r, b.b);
        fprintf(stderr, "\n");
    }
}

static void obj_trace(void) {
    static int *cnt;
    Instance *in;
    int i;
    if (!cnt) cnt = (int *)calloc((size_t)G.nobj + 1, sizeof(int));
    if (!cnt) return;
    for (in = g_inst_first; in; in = in->next)
        if ((unsigned)in->obj < (unsigned)G.nobj) cnt[in->obj]++;
    printf("OBJT %u", (unsigned)g_frame);       /* (stdout: LOG.TXT on DOS) */
    for (i = 0; i < G.nobj; i++)
        if (cnt[i]) { printf(" %s:%d", G.obj[i].name->s, cnt[i]); cnt[i] = 0; }
    printf("\n");
}

/* -pinvar NAME=VALUE[@FROM-TO] (test): the global variable NAME is set to the number VALUE before
 * every step of frames FROM..TO (all frames without a range); e.g. my_hp=50 keeps the heart alive,
 * so that scripted input reaches the later phases of a fight.  OBJECT.x / OBJECT.y: the position of every instance
 * of the object (e.g. put the player somewhere for a test) */
#define NPIN 8
static struct { int slot, obj, from, to; double v; } pins[NPIN];
static int npins;
static void add_pin(const char *arg) {
    char name[64], *dot;
    const char *eq = strchr(arg, '='), *at = strchr(arg, '@');
    size_t n;
    if (!eq || npins >= NPIN) return;
    n = (size_t)(eq - arg) < sizeof name - 1 ? (size_t)(eq - arg) : sizeof name - 1;
    memcpy(name, arg, n);
    name[n] = 0;
    pins[npins].v = atof(eq + 1);
    pins[npins].from = 0;
    pins[npins].to = 0x7FFFFFFF;
    if (at) { pins[npins].from = atoi(at + 1); if (strchr(at, '-')) pins[npins].to = atoi(strchr(at, '-') + 1); }
    /* OBJECT.VAR: that variable of every instance of the object */
    pins[npins].obj = -1;
    dot = strchr(name, '.');
    if (dot) { *dot = 0; pins[npins].obj = find_object(name); memmove(name, dot + 1, strlen(dot + 1) + 1); }
    pins[npins].slot = dot && !strcmp(name, "x") ? -2 : dot && !strcmp(name, "y") ? -3 : game_var_slot(name);
    if (pins[npins].slot == -1 || (dot && pins[npins].obj < 0)) { fprintf(stderr, "-pinvar: no variable %s\n", arg); return; }
    npins++;
}
static const char *pin_args[NPIN];
static int npin_args;
static void apply_pins(void) {
    int k;
    for (k = 0; k < npins; k++)
        if ((int)g_frame >= pins[k].from && (int)g_frame <= pins[k].to) {
            if (pins[k].obj < 0) {
                rv_release(&g_globals[pins[k].slot]);
                g_globals[pins[k].slot] = rv_real(pins[k].v);
            } else {
                Instance *in;
                for (in = g_inst_first; in; in = in->next)
                    if (!in->marked && in->obj == pins[k].obj) {
                        RValue *e;
                        if (pins[k].slot == -2) { in->x = pins[k].v; continue; }
                        if (pins[k].slot == -3) { in->y = pins[k].v; continue; }
                        e = varmap_get(&in->vars, pins[k].slot);
                        rv_release(e);
                        e->r = pins[k].v;
                        e->type = VT_REAL;
                    }
            }
        }
}
static int opt_skipuntil;   /* -skipuntil F (test): frames before F are not drawn (their Draw events run) */
static unsigned long st_drawn;
static uint32_t st_t0;      /* time at -statfrom */

/* -statedump N (test): every N frames, after the frame, the game state as hashes: the random
 * generator, the globals, and per instance its fields and its variables (to compare two runs).
 * One line per frame; -statedump -N adds a line per instance (to find what differs). */
static int opt_statedump;
static int opt_stategame;     /* -stategame (test): the state without the decorating body layers of the Flowey fight */
static int opt_statenodust;   /* -statenodust (test): the state without the dust particles (obj_whtpxlgrav), which
                               * Scenery: Reduced leaves out at creation (natives.c, spec 078) */
static int opt_statenoember;  /* -statenoember (test): the state without Asgore's embers (obj_orangeparticle), which
                               * Scenery: Reduced leaves out at creation (natives.c, spec 080) */
static int opt_statenomercypart;  /* -statenomercypart (test): the state without the MERCY button's pieces
                                   * (obj_mercybutton_part), which Scenery: Reduced removes once they can never be seen
                                   * again (natives.c, spec 081) */
static uint32_t st_mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static uint32_t st_val(const RValue *v, int depth) {
    uint32_t h = 2166136261u;
    h = st_mix(h, (uint32_t)v->type);
    if (v->type == VT_REAL || v->type == VT_UNDEF) {
        uint32_t w[2];
        memcpy(w, &v->r, 8);
        if (v->type == VT_REAL) { h = st_mix(h, w[0]); h = st_mix(h, w[1]); }
    } else if (v->type == VT_STR) {
        int k;
        for (k = 0; k < v->s->len; k++) h = st_mix(h, (uint8_t)v->s->s[k]);
    } else if (v->type == VT_ARR && depth < 4) {
        int rr, cc;
        h = st_mix(h, (uint32_t)v->a->nrows);
        for (rr = 0; rr < v->a->nrows; rr++) {
            h = st_mix(h, (uint32_t)v->a->rows[rr].len);
            for (cc = 0; cc < v->a->rows[rr].len; cc++) h = st_mix(h, st_val(&v->a->rows[rr].v[cc], depth + 1));
        }
    }
    return h;
}
static FILE *g_tout;      /* -statestdout (test): the STATE lines on stdout (DOS: LOG.TXT) */
static void state_dump(int full) {
    extern uint32_t g_rng_state_hash(void);
    Instance *in;
    uint32_t hg = 0, hall = 2166136261u;
    int i, n = 0;
    for (i = 0; i < G.nslots; i++) hg ^= st_mix(st_val(&g_globals[i], 0), (uint32_t)i * 2654435761u);
    {
        /* (test) UT_GDUMP=FRAME: every global's value at that frame */
        static int gd = -2;
        if (gd == -2) gd = getenv("UT_GDUMP") ? atoi(getenv("UT_GDUMP")) : -1;
        if (gd >= 0 && (int)g_frame == gd) {
            extern const char *game_var_name(int slot);
            for (i = 0; i < G.nslots; i++)
                {
                    fprintf(g_tout ? g_tout : stderr, "GV %d %s %d %08x\n", i, game_var_name(i), (int)g_globals[i].type,
                            (unsigned)st_val(&g_globals[i], 0));
                    if (g_globals[i].type == VT_ARR && g_globals[i].a) {
                        int r, c;
                        for (r = 0; r < g_globals[i].a->nrows; r++)
                            for (c = 0; c < g_globals[i].a->rows[r].len; c++) {
                                const RValue *e = &g_globals[i].a->rows[r].v[c];
                                if (e->type == VT_REAL) fprintf(g_tout ? g_tout : stderr, "GA %d %s[%d,%d] %08x%08x\n", i, game_var_name(i), r, c,
                                                                (unsigned)(dbits(e->r) >> 32), (unsigned)dbits(e->r));
                                else if (e->type == VT_STR) fprintf(g_tout ? g_tout : stderr, "GA %d %s[%d,%d] str %08x\n", i, game_var_name(i), r, c,
                                                                    (unsigned)st_val(e, 0));
                            }
                    }
                }
        }
    }
    static uint8_t *decor;      /* -stategame (test): without the Flowey body layers that only decorate (Lite skips them) */
    if (opt_stategame && !decor) {
        static const char *nm[] = {"obj_floweypipetest", "obj_floweypipetest_2", "obj_floweypipetest_3", "obj_bgpipe",
                                   "obj_sidestalk", "obj_vines_flowey", "obj_flowey_bgdraw", "obj_fleshface"};
        int k;
        decor = (uint8_t *)xcalloc((size_t)G.nobj, 1);
        for (k = 0; k < (int)(sizeof nm / sizeof nm[0]); k++) { int o = find_object(nm[k]); if (o >= 0) decor[o] = 1; }
    }
    static int dust_obj = -2, ember_obj = -2, mpart_obj = -2;
    if (dust_obj == -2) dust_obj = opt_statenodust ? find_object("obj_whtpxlgrav") : -1;
    if (ember_obj == -2) ember_obj = opt_statenoember ? find_object("obj_orangeparticle") : -1;
    if (mpart_obj == -2) mpart_obj = opt_statenomercypart ? find_object("obj_mercybutton_part") : -1;
    for (in = g_inst_first; in; in = in->next)
        if ((dust_obj < 0 || in->obj != dust_obj) && (ember_obj < 0 || in->obj != ember_obj) && (mpart_obj < 0 || in->obj != mpart_obj)) n++;
    for (in = g_inst_first; in; in = in->next) {
        uint32_t hv = 0, hf = 2166136261u;
        if (decor && opt_stategame && decor[in->obj]) continue;
        if (dust_obj >= 0 && in->obj == dust_obj) continue;
        if (ember_obj >= 0 && in->obj == ember_obj) continue;
        if (mpart_obj >= 0 && in->obj == mpart_obj) continue;
        const double *fl[] = {&in->x, &in->y, &in->xprevious, &in->yprevious, &in->xstart, &in->ystart, &in->hspeed,
                              &in->vspeed, &in->friction, &in->gravity, &in->gravity_direction, &in->image_index,
                              &in->image_speed, &in->image_xscale, &in->image_yscale, &in->image_angle, &in->image_alpha,
                              &in->depth, &in->path_position, &in->path_speed};
        int k;
        for (k = 0; k < (int)(sizeof fl / sizeof fl[0]); k++) {
            uint32_t w[2];
            memcpy(w, fl[k], 8);
            hf = st_mix(st_mix(hf, w[0]), w[1]);
        }
        for (k = 0; k < 12; k++) { uint32_t w[2]; memcpy(w, &in->alarm[k], 8); hf = st_mix(st_mix(hf, w[0]), w[1]); }
        hf = st_mix(hf, (uint32_t)in->image_blend); hf = st_mix(hf, (uint32_t)in->sprite_index);
        hf = st_mix(hf, (uint32_t)in->mask_index); hf = st_mix(hf, (uint32_t)(in->visible | in->solid << 1 | in->persistent << 2 | in->active << 3 | in->marked << 4));
        if (in->vars.e && in->vars.e != &g_var_none)
            for (k = 0; k <= in->vars.mask; k++)
                if (in->vars.e[k].pad) hv ^= st_mix(st_val(&in->vars.e[k], 0), (uint32_t)in->vars.e[k].pad * 40503u);
        hall = st_mix(st_mix(st_mix(hall, (uint32_t)in->id), hf), hv);
        if (full)
            fprintf(g_tout ? g_tout : stderr, "  %6d %-28s fields %08x vars %08x x %.17g y %.17g\n", in->id, G.obj[in->obj].name->s,
                    (unsigned)hf, (unsigned)hv, in->x, in->y);
        if (full && getenv("UT_VARDUMP") && !strcmp(getenv("UT_VARDUMP"), G.obj[in->obj].name->s) && in->vars.e && in->vars.e != &g_var_none) {
            /* (test) every variable of that object's instances: its key, type and value */
            int q;
            for (q = 0; q <= in->vars.mask; q++)
                if (in->vars.e[q].pad) {
                    extern const char *game_var_name(int slot);
                    fprintf(g_tout ? g_tout : stderr, "    var %d %s type %d %.17g\n", (int)in->vars.e[q].pad, game_var_name(VAR_KEY_SLOT(in->vars.e[q].pad)),
                            (int)in->vars.e[q].type, in->vars.e[q].type == VT_REAL ? in->vars.e[q].r : 0.0);
                }
        }
    }
    fprintf(g_tout ? g_tout : stderr, "STATE f%u room %d rng %08x globals %08x instances %d all %08x\n", (unsigned)g_frame, R.index,
            (unsigned)g_rng_state_hash(), (unsigned)hg, n, (unsigned)hall);
}

void fatal(const char *fmt, ...) {
    va_list ap;
    plat_shutdown();
    fprintf(stderr, "FATAL: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n  (code: %s, frame %u, room %d)\n", vm_cur_code_name(), (unsigned)g_frame, R.index);
    {
        FILE *f = fopen("CRASH.TXT", "w");
        if (f) {
            va_start(ap, fmt);
            vfprintf(f, fmt, ap);
            va_end(ap);
            fprintf(f, "\ncode: %s frame %u room %d\n", vm_cur_code_name(), (unsigned)g_frame, R.index);
            fclose(f);
        }
    }
    exit(1);
}

/* keep the sound card fed during long operations (graphics decompression, room loading) */
static int16_t pump_buf[1024 * 2];   /* mixed and handed over 1024 frames at a time (was 32 KB) */
static int pump_busy;
static uint32_t pump_last;
static int pump_loads;               /* pumps of loads (graphics, sounds, rooms) in this frame */
static void pump_now(void);
void audio_pump(void) {
    if (pump_busy || wav_out) return;
    pump_loads++;
    pump_now();
}
static void pump_now(void) {
    uint32_t now;
    int n;
    if (pump_busy || wav_out) return;
    now = plat_time_ms();
    if (now - pump_last < 8) return;
    pump_last = now;
    pump_busy = 1;
    PROF_PUSH(P_ADMA);
    n = plat_audio_needed();
    PROF_POP();
    if (n > 8192) n = 8192;
    /* mix whole 256-sample chunks only: ~150 ms stay queued anyway, and tiny mixes cost more in
     * per-call setup than in mixing (and advanced chunk-counted fades too fast) */
    if (n >= 256) {
        n &= ~255;
        /* pieces are multiples of 256 frames, so the mixer's 256-frame chunks are the same */
        while (n > 0) {
            int c = n > 1024 ? 1024 : n;
            audio_mix(pump_buf, c);
            PROF_PUSH(P_ADMA);
            plat_audio_submit(pump_buf, c);
            PROF_POP();
            n -= c;
        }
    }
    pump_busy = 0;
}
/* Slow drawing (fog rooms, the settings screen's leaves, the Flowey fight, a 386 in general): the sound card is fed
 * from inside the draw too, so that its queue (plat_dos.c, ~166 ms) does not run dry before the frame's own pump.
 * draw.c counts drawn instances down; every 8th one looks at the clock and pumps once half the queue
 * (g_audio_mid_ms, set by plat_dos.c with the card) has played since the last pump - only in a frame that follows a
 * frame which took longer than that without loading anything, and never in a frame that loads (loads pump the card
 * themselves; a loading frame, as at a room start, changes nothing).  At normal frame rates the sound is mixed
 * exactly as before. */
int g_audio_mid_ms;
int g_pump_countdown;
int g_audio_slow;                    /* plat_dos.c: the drawing is slow (lets the queue grow) */
static int mid_slow;                 /* the previous frame took longer than g_audio_mid_ms without a load */
static uint32_t mid_frame_t;
void audio_pump_mid(void) {
    g_pump_countdown = 8;
    if (g_audio_mid_ms > 0 && mid_slow && !pump_loads && !pump_busy && !wav_out &&
        plat_time_ms() - pump_last >= (uint32_t)g_audio_mid_ms) pump_now();
}
/* the frame's own pump (main loop) */
static void pump_frame(void) {
    uint32_t t = plat_time_ms();
    mid_slow = mid_frame_t && !pump_loads && g_audio_mid_ms > 0 && t - mid_frame_t >= (uint32_t)g_audio_mid_ms;
    g_audio_slow = mid_slow;
    mid_frame_t = t;
    pump_loads = 0;
    pump_last = 0;
    pump_now();
}

#if defined(__DJGPP__) && !defined(UT_NOFPU)
/* 1 if a 387 multiply costs at least 4 additions here: a 386 with a 387 (~9), a 486 (~11); DOSBox charges about a
 * cycle an instruction (~1), a Pentium pipelines its FPU (~3).  The blits' set-up is then cheaper in integer code
 * (gfx.c g_geo_int).  A few ms at startup on a 386. */
static int x87_slow(void) {
    static const double one = 1.0000001;
    uclock_t t0, t1, t2;
    unsigned n = 500;
    uclock();
    t0 = uclock();
    __asm__ __volatile__("fld1\n\tfldl %1\n"
                         "1: fmul %%st(1),%%st\n\tfmul %%st(1),%%st\n\tfmul %%st(1),%%st\n\tfmul %%st(1),%%st\n\t"
                         "fmul %%st(1),%%st\n\tfmul %%st(1),%%st\n\tfmul %%st(1),%%st\n\tfmul %%st(1),%%st\n\t"
                         "decl %0\n\tjnz 1b\n\tfstp %%st(0)\n\tfstp %%st(0)" : "+r"(n) : "m"(one) : "cc", "memory");
    t1 = uclock();
    n = 500;
    __asm__ __volatile__("xorl %%eax,%%eax\n"
                         "1: addl %%eax,%%eax\n\taddl %%eax,%%eax\n\taddl %%eax,%%eax\n\taddl %%eax,%%eax\n\t"
                         "addl %%eax,%%eax\n\taddl %%eax,%%eax\n\taddl %%eax,%%eax\n\taddl %%eax,%%eax\n\t"
                         "decl %0\n\tjnz 1b" : "+r"(n) : : "eax", "cc");
    t2 = uclock();
    return t1 - t0 >= 4 * (t2 - t1);
}
#endif

/* the picture the screen shows as RGB (w x h, malloc'ed): what the frame dumps and -fhash use */
static uint8_t *frame_rgb(int *pw, int *ph) {
    uint8_t *rgbbuf;
    if (gfx_sharp_frame() && g_screen.w == 320) {
        /* sharp text: the picture the 640x480 screen shows */
        uint8_t *comp = (uint8_t *)xmalloc(640 * 480);
        gfx_sharp_compose(g_screen.pix, comp);
        rgbbuf = (uint8_t *)xmalloc(640 * 480 * 3);
        plat_last_frame_rgb(comp, 640, 480, rgbbuf);
        *pw = 640; *ph = 480;
        free(comp);
    } else if (w200_active() && g_screen.w == 320 && g_screen.h == 240) {
        /* a 320x200 mode: the 200 rows the screen shows */
        uint8_t *comp = (uint8_t *)xmalloc(320 * 200);
        w200_compose(comp);
        rgbbuf = (uint8_t *)xmalloc(320 * 200 * 3);
        plat_last_frame_rgb(comp, 320, 200, rgbbuf);
        *pw = 320; *ph = 200;
        free(comp);
    } else {
        rgbbuf = (uint8_t *)xmalloc((size_t)g_screen.w * g_screen.h * 3);
        plat_last_frame_rgb(g_screen.pix, g_screen.w, g_screen.h, rgbbuf);
        *pw = g_screen.w; *ph = g_screen.h;
    }
    return rgbbuf;
}
void dump_frame_named(const char *name) {
    char path[400];
    FILE *f;
    uint8_t *rgbbuf;
    int w, h;
    sprintf(path, "%s/%s.PPM", opt_dumpdir, name);
    f = fopen(path, "wb");
    if (!f) return;
    rgbbuf = frame_rgb(&w, &h);
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgbbuf, 1, (size_t)w * h * 3, f);
    fclose(f);
    free(rgbbuf);
}
/* tests (-fhash N): every N frames a hash of the picture shown, on stderr */
static int opt_fhash;
static void frame_hash(void) {
    int w, h;
    size_t i, n;
    uint32_t hs = 2166136261u;
    uint8_t *p = frame_rgb(&w, &h);
    n = (size_t)w * h * 3;
    for (i = 0; i < n; i++) hs = (hs ^ p[i]) * 16777619u;
    free(p);
    fprintf(stderr, "FH %u %dx%d %08x\n", (unsigned)g_frame, w, h, (unsigned)hs);
}
static void dump_frame(void) {
    char nm[16];
    sprintf(nm, "F%05u", (unsigned)g_frame);
    dump_frame_named(nm);
}

/* quality profiles: 0 = 486, 1 = Pentium below 100 MHz, 2 = Pentium (also used by the F1 menu) */
int g_profile;
static int opt_skip_user;   /* -skip was given */
/* the profile's settings plus the command line overrides (e.g. after a video mode change) */
void refresh_profile(void) {
    extern int g_lores_all, g_dither_alpha;
    g_lores_all = g_profile <= 1;
    if (g_profile == 3) g_hires_all = 1;   /* "Pentium (all 640x480)": the 320x240 rooms at 640x480 too */
    g_dither_alpha = g_profile == 0;
    if (!opt_skip_user) opt_maxskip = g_profile == 0 ? 4 : 3;
    if (opt_lores_set >= 0) g_lores_all = opt_lores_set;
    if (opt_dither_set >= 0) g_dither_alpha = opt_dither_set;
    if (g_hires_all) g_lores_all = 0;
    if (plat_output_width() == 320) g_lores_all = 1;   /* a 320-wide screen shows 320x240 anyway */
}
/* a quality profile picked in the F1 menu replaces the command line overrides */
void apply_profile(int prof) {
    g_profile = prof;
    opt_lores_set = opt_dither_set = -1;
    opt_skip_user = 0;
    g_hires_all = 0;
    refresh_profile();
}
void options_menu(const char *test_keys);

static void restart_game(void) {
    Instance *in;
    int i;
    for (in = g_inst_first; in; in = in->next) in->marked = 1;
    inst_purge();
    for (i = 0; i < G.nslots; i++) { rv_release(&g_globals[i]); g_globals[i] = rv_undef(); }
    for (i = 0; i < G.nroom; i++) G.room[i].saved = NULL;
    audio_stop_all();
    room_start_game();
}

static int g_stackcheck;
static void stack_report(void) {
#ifdef __DJGPP__
    extern unsigned int __djgpp_stack_limit, __djgpp_stack_top, _stklen;
    const uint8_t *p = (const uint8_t *)__djgpp_stack_limit + 64;
    while (p < (const uint8_t *)__djgpp_stack_top && *p == 0xA5) p++;
    printf("stack: deepest use %u KB of %u KB\n", (unsigned)(((uintptr_t)__djgpp_stack_top - (uintptr_t)p) / 1024),
           _stklen / 1024);
#endif
}
/* The even rhythm, judged by the clock rather than by the frames' times: here a drawn frame
 * costs more the more frames came before it unseen (the retained frame, dr.c, draws only what changed: Snowdin town on
 * a 386DX-40 without a 387, 12 ms for the frame after a drawn one, 22 after one left out, ~40 after four), so the times
 * of one rhythm do not tell what another would cost (the 286 build's estimate, tried here first, settled on 1 in 3
 * where 1 in 2 keeps up).  Each second (a window of `speed` frames, begun again after a load or a pause) says whether
 * the game kept its time.  1 of every pace_n frames is drawn; behind -> pace_n + 1; a second in time -> after a wait,
 * pace_n - 1 is tried for a second and kept if the game stays in time (else back, and the next try waits twice as
 * long). */
static int pace_n = 1, pace_phase, pace_win, pace_probe, pace_wait = 2, pace_back = 1, pace_dropped, pace_recent;
static int32_t pace_min2;              /* the least lag at the drawn frames of the window's second half */
static int pace_nd, pace_nin;          /* even: drawn frames in the window, of them begun in time (lag <= t / 4) */
void pace_reset(void) {
    pace_n = 1;
    pace_phase = 0; pace_win = 0; pace_probe = 0; pace_wait = 2; pace_back = 1; pace_dropped = 0; pace_recent = 0;
}
static void pace_restart(void) { pace_win = 0; pace_dropped = 0; }   /* a load, a pause: this second is not judged */
/* even: the verdict for this frame, 1 draw it */
static int pace_draw_even(void) {
    if (pace_phase <= 0) { pace_phase = pace_n - 1; return 1; }
    pace_phase--;
    return 0;
}
static void pace_backoff(void) { if (pace_back < 16) pace_back *= 2; pace_wait = pace_back; }
/* after a frame: lag (ms late when it began), drawn (it was), t a tick's ms, nmax frames a picture at most.  Behind =
 * the debt dropped, or never back within half a tick of the time in the window's second half: a single slow frame
 * (Snowdin's tile cache moving, ~100 ms on a 386DX-40 every 2 s of walking) that the next frames make good is not */
static void pace_set(int32_t lag, int drawn, int t, int nmax, int speed, int loaded) {
    int behind, len = speed > 0 ? speed : 30, judge = drawn;
    if (loaded) { pace_restart(); return; }
    if (pace_win == 0) { pace_dropped = 0; pace_min2 = 0x7FFFFFFF; pace_nd = pace_nin = 0; }
    pace_win++;
    if (judge) {
        if (pace_win > len / 2 && lag < pace_min2) pace_min2 = lag;
        if (drawn) { pace_nd++; if (lag <= t / 4) pace_nin++; }
    }
    if (pace_win < len || !judge || pace_min2 == 0x7FFFFFFF) return;
    behind = pace_dropped || pace_min2 > t / 2;
    pace_win = 0;
    if (pace_probe) {                               /* the second at pace_n - 1 just tried */
        pace_probe = 0;
        if (behind) { pace_n++; pace_backoff(); }  /* (back to the one that kept up) */
        else pace_recent = 5;                       /* (watched for some seconds more) */
        return;
    }
    if (behind) {
        if (pace_n < nmax) pace_n++;
        if (pace_recent) pace_backoff();            /* (soon after a step down: that step did not hold) */
        else pace_wait = 2;
        pace_recent = 0;
        if (pace_phase > pace_n - 1) pace_phase = pace_n - 1;
        return;
    }
    if (pace_recent && !--pace_recent) { pace_back = 1; pace_wait = 2; }   /* (the step down held) */
    /* (a step down tried when most pictures began in time: the PC waited for the clock before them) */
    if (!pace_recent && pace_n > 1 && pace_nin * 4 >= pace_nd * 3 && --pace_wait <= 0) {
        pace_n--;
        pace_probe = 1;
        if (pace_phase > pace_n - 1) pace_phase = pace_n - 1;
    }
}

int main(int argc, char **argv) {
    int i;
    char path[300];
    uint32_t next_tick, last_fps_t, fps_frames = 0;
    uint32_t t_a, t_b, t_c, t_d, st_step = 0, st_draw = 0, st_pres = 0, st_n = 0, t_start;
    uint32_t last_present = 0;
    int catchup = 0;
    int skip_draw = 0, skipped = 0, fight_skip = 0, tick_rem = 0, tick_ms = 33;
    int32_t pace_lag = 0;
    uint32_t t_end = 0;
    static int16_t abuf[1024 * 2];
#ifdef __DJGPP__
    /* -stackcheck (debug): fill the unused stack with a pattern now, report the deepest use at exit */
    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "-stackcheck")) {
            extern unsigned int __djgpp_stack_limit, __djgpp_stack_top;
            volatile uint8_t here;
            uint8_t *lo = (uint8_t *)__djgpp_stack_limit + 64, *hi = (uint8_t *)((uintptr_t)&here - 4096);
            g_stackcheck = 1;
            if (hi > lo) memset(lo, 0xA5, (size_t)(hi - lo));
        }
#endif
#if defined(__DJGPP__) && !defined(UT_NOFPU)
    {
        /* every game value is a double: without a 387/487 the first one would crash the program */
        extern int _8087;
        /* x87 at double precision (53-bit mantissa), as Windows programs - the original game's
         * runner among them - run it: sums and products then round exactly as IEEE doubles do
         * (at the 64-bit default, the magic-number rounding in gfx.c could round twice) */
        if (_8087) _control87(PC_53, MCW_PC);
        if (!_8087) {
            /* exit code 87: PLAY.BAT then starts UTNOFPU.EXE, the build without x87 code
             * (starting it from here would keep this program's memory in use) */
            puts("This PC has no math co-processor: UNDERTAL.EXE needs one (a 387, 487, a 486DX\n"
                 "or a Pentium).  Use UTNOFPU.EXE, or start the game with PLAY, which picks it.");
            return 87;
        }
    }
#endif
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-data") && i + 1 < argc) {
            strncpy(g_data_dir, argv[++i], 200);
            if (g_data_dir[0] && g_data_dir[strlen(g_data_dir) - 1] != '/' && g_data_dir[strlen(g_data_dir) - 1] != '\\')
                strcat(g_data_dir, "/");
        } else if (!strcmp(argv[i], "-save") && i + 1 < argc) {
            strncpy(g_save_dir, argv[++i], 200);
            if (g_save_dir[0] && g_save_dir[strlen(g_save_dir) - 1] != '/' && g_save_dir[strlen(g_save_dir) - 1] != '\\')
                strcat(g_save_dir, "/");
        } else if (!strcmp(argv[i], "-hires")) g_hires_all = 1;
        else if (!strcmp(argv[i], "-showbbox")) { extern int g_show_bbox; g_show_bbox = 1; }
        else if (!strcmp(argv[i], "-debug")) g_debug = 1;
        else if (!strcmp(argv[i], "-headless")) g_plat.headless = 1;
        else if (!strcmp(argv[i], "-nosound")) { g_plat.nosound = 1; opt_sound = 0; }
        else if (!strcmp(argv[i], "-sound")) { g_plat.nosound = 0; opt_sound = 1; }
        else if (!strcmp(argv[i], "-nolfb")) g_plat.nolfb = 1;
        else if (!strcmp(argv[i], "-fast")) opt_fast = 1;
        else if (!strcmp(argv[i], "-catchup")) catchup = 1;
        else if (!strcmp(argv[i], "-lores")) opt_lores_set = 1;
        else if (!strcmp(argv[i], "-nolores")) opt_lores_set = 0;
        else if (!strcmp(argv[i], "-seed") && i + 1 < argc) { extern uint32_t g_fixed_seed; g_fixed_seed = (uint32_t)atoi(argv[++i]); }
        else if (!strcmp(argv[i], "-nocache")) { extern int g_tile_cache; g_tile_cache = 0; }
        else if (!strcmp(argv[i], "-nodr")) { extern int g_dr_opt; g_dr_opt = 0; }        /* every frame drawn at once */
        else if (!strcmp(argv[i], "-drfull")) { extern int g_dr_opt; g_dr_opt = 2; }      /* recorded, drawn whole */
        else if (!strcmp(argv[i], "-drcheck")) { extern int g_dr_check; g_dr_check = 1; } /* tests: compared with whole */
        else if (!strcmp(argv[i], "-drstat")) { extern int g_dr_stat; g_dr_stat = 1; }
        else if (!strcmp(argv[i], "-drside")) { extern int g_dr_side; g_dr_side = 1; }
        else if (!strcmp(argv[i], "-nodrside")) { extern int g_dr_side; g_dr_side = 0; }   /* sideways moves drawn whole */
        else if (!strcmp(argv[i], "-nofbmove")) { extern int g_fb_move; g_fb_move = 0; }   /* scrolled frames copied */
        else if (!strcmp(argv[i], "-notcslide")) { extern int g_tc_slide; g_tc_slide = 0; }   /* tile cache rebuilt */
#ifdef __DJGPP__
        else if (!strcmp(argv[i], "-noringcells")) { extern int g_ring_cells; g_ring_cells = 0; }   /* present: exact spans */
#endif
        else if (!strcmp(argv[i], "-drrelax")) { extern int g_dr_relax; g_dr_relax = 1; }
        else if (!strcmp(argv[i], "-nodrbase")) { extern int g_dr_base; g_dr_base = 0; }
        else if (!strcmp(argv[i], "-drlayer")) { extern int g_dr_layer; g_dr_layer = 1; }
        else if (!strcmp(argv[i], "-nodrbattle")) { extern int g_dr_battle; g_dr_battle = 0; }
        else if (!strcmp(argv[i], "-nodrsame")) { extern int g_dr_samelist; g_dr_samelist = 0; }
        else if (!strcmp(argv[i], "-drstat2")) { extern int g_dr_stat; g_dr_stat = 2; }
        else if (!strcmp(argv[i], "-drstat3")) { extern int g_dr_stat; g_dr_stat = 3; }   /* (test) + every op */
        else if (!strcmp(argv[i], "-nodraxis")) { extern int g_dr_axis; g_dr_axis = 0; }  /* (test) */
        else if (!strcmp(argv[i], "-drlog") && i + 1 < argc) { extern FILE *g_dr_log; g_dr_log = fopen(argv[++i], "w"); }
        else if (!strcmp(argv[i], "-fhash") && i + 1 < argc) opt_fhash = atoi(argv[++i]);   /* tests */
        else if (!strcmp(argv[i], "-skip") && i + 1 < argc) { opt_maxskip = atoi(argv[++i]); opt_skip_user = 1; }
        else if (!strcmp(argv[i], "-vga")) opt_video = VIDEO_VGA;
        else if (!strcmp(argv[i], "-svga320")) opt_video = VIDEO_SVGA320;
        else if (!strcmp(argv[i], "-mode") && i + 1 < argc) {
            char m[32];
            int k;
            strncpy(m, argv[++i], 31);
            m[31] = 0;
            for (k = 0; m[k]; k++) m[k] = (char)tolower((unsigned char)m[k]);
            opt_video = settings_parse_video(m);
            if (opt_video < 0) { fprintf(stderr, "unknown -mode %s (auto, vga, svga320, svga640, 320x200, 13h, modey, vesa200, ega, vga16)\n", argv[i]); return 1; }
        }
        else if (!strcmp(argv[i], "-320x200") || !strcmp(argv[i], "-13h")) opt_video = !strcmp(argv[i], "-13h") ? VIDEO_13H : VIDEO_V200;
        else if (!strcmp(argv[i], "-w200noclip")) g_w200_noclip = 1;
        else if (!strcmp(argv[i], "-w200log")) g_w200_log = 1;
        else if (!strcmp(argv[i], "-geoint")) opt_geoint = 1;      /* blit set-up in integers (gfx.c geo_whole) */
        else if (!strcmp(argv[i], "-nogeoint")) opt_geoint = 0;
#ifdef __DJGPP__
        else if (!strcmp(argv[i], "-noscroll")) { extern int g_ring_opt; g_ring_opt = 0; }   /* mode Y: copy rows, no ring */
        else if (!strcmp(argv[i], "-ring1")) { extern int g_ring_pages; g_ring_pages = 1; }   /* mode Y ring: one page (as before) */
        else if (!strcmp(argv[i], "-noringband")) { extern int g_ring_band; g_ring_band = 0; }   /* (test) mode Y ring: planes for the whole frame */
        else if (!strcmp(argv[i], "-ringflip")) { extern int g_ring_still; g_ring_still = 0; }   /* (test) mode Y: a still picture flips too */
        else if (!strcmp(argv[i], "-ringcheck")) { extern int g_ring_check; g_ring_check = 1; }  /* (test) mode Y: ring = frame = card */
#endif
#ifdef __DJGPP__
        else if (!strcmp(argv[i], "-hz200") && i + 1 < argc) { extern int g_hz200; g_hz200 = atoi(argv[++i]) == 60 ? 60 : 70; opt_hz200 = 1; }
#endif
        else if (!strcmp(argv[i], "-vsync")) opt_vsync = 1;
        else if (!strcmp(argv[i], "-novsync")) opt_vsync = 0;
        else if (!strcmp(argv[i], "-setup")) opt_setup = 1;
        else if (!strcmp(argv[i], "-checkdata")) opt_checkdata = 1;
        else if (!strcmp(argv[i], "-rate") && i + 1 < argc) { g_plat.rate = atoi(argv[++i]); opt_rate_set = 1; }
        else if (!strcmp(argv[i], "-vesa") || !strcmp(argv[i], "-svga")) opt_video = VIDEO_SVGA640;
        else if (!strcmp(argv[i], "-dither")) opt_dither_set = 1;
        else if (!strcmp(argv[i], "-nodither")) opt_dither_set = 0;
        else if (!strcmp(argv[i], "-profile") && i + 1 < argc) opt_profile = argv[++i];
        else if (!strcmp(argv[i], "-scale") && i + 1 < argc) g_plat.scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-frames") && i + 1 < argc) opt_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-dump") && i + 2 < argc) { opt_dump = atoi(argv[++i]); strncpy(opt_dumpdir, argv[++i], 250); }
        else if (!strcmp(argv[i], "-input") && i + 1 < argc) input_load_script(argv[++i]);
        else if (!strcmp(argv[i], "-room") && i + 1 < argc) opt_room = argv[++i];
        else if (!strcmp(argv[i], "-dumpinst") && i + 1 < argc) opt_dumpinst = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-objtrace") && i + 1 < argc) opt_objtrace = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-statestdout")) g_tout = stdout;
        else if (!strcmp(argv[i], "-dumpfrom") && i + 1 < argc) opt_dumpfrom = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-statedump") && i + 1 < argc) opt_statedump = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-stategame")) opt_stategame = 1;
        else if (!strcmp(argv[i], "-statenodust")) opt_statenodust = 1;
        else if (!strcmp(argv[i], "-statenoember")) opt_statenoember = 1;
        else if (!strcmp(argv[i], "-statenomercypart")) opt_statenomercypart = 1;
        else if (!strcmp(argv[i], "-pinvar") && i + 1 < argc) { if (npin_args < NPIN) pin_args[npin_args++] = argv[i + 1]; i++; }
        else if (!strcmp(argv[i], "-skipuntil") && i + 1 < argc) opt_skipuntil = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-statfrom") && i + 1 < argc) opt_statfrom = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-rigprof")) opt_rigprof = 1;
        else if (!strcmp(argv[i], "-ftlog") && i + 1 < argc) {
            ft_file = fopen(argv[++i], "w");
            ft_buf = ft_file ? (char *)malloc(FT_BUF) : NULL;
            if (!ft_buf && ft_file) { fclose(ft_file); ft_file = NULL; }
            if (ft_file) fprintf(ft_file, "# frame room skipped step draw present post period(ms) | reads/KB/ms: GAME GFX SFX MUSIC\n");
        }
        else if (!strcmp(argv[i], "-vramdump") && i + 1 < argc) opt_vramdump = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-holdafter") && i + 1 < argc) opt_holdafter = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-ringtop")) { extern int g_ring_top; g_ring_top = 1; }
        else if (!strcmp(argv[i], "-forceskip") && i + 1 < argc) opt_forceskip = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-f11test") && i + 1 < argc) opt_f11test = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-menutest") && i + 1 < argc) {   /* F:keys, or several: F:keys;F:keys */
            opt_menulist = argv[++i];
            menutest_next();
        }
        else if (!strcmp(argv[i], "-roomlog")) { extern int g_room_log; g_room_log = 1; }
        else if (!strcmp(argv[i], "-menuhold") && i + 1 < argc) {
            extern int g_menu_hold_ms;
            char *c;
            opt_menuhold = atoi(argv[++i]);
            c = strchr(argv[i], ':');
            g_menu_hold_ms = c ? atoi(c + 1) : 3000;
        }
        else if (!strcmp(argv[i], "-audiolog") && i + 1 < argc) { extern const char *g_audio_log; g_audio_log = argv[++i]; }
        else if (!strcmp(argv[i], "-codecache") && i + 1 < argc) opt_codecache = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-gfxcache") && i + 1 < argc) opt_gfxcache = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-nofastfill")) { extern int g_no_fastfill; g_no_fastfill = 1; }
        else if (!strcmp(argv[i], "-noamap")) { extern int g_no_amap; g_no_amap = 1; }
        else if (!strcmp(argv[i], "-norotdda")) { extern int g_no_rotdda; g_no_rotdda = 1; }
        else if (!strcmp(argv[i], "-norotjump")) { extern int g_no_rotjump; g_no_rotjump = 1; }
        else if (!strcmp(argv[i], "-norotspan")) { extern int g_no_rotspan; g_no_rotspan = 1; }
        else if (!strcmp(argv[i], "-norotkeep")) { extern int g_no_rotkeep; g_no_rotkeep = 1; }
        else if (!strcmp(argv[i], "-norotshift")) { extern int g_no_rotshift; g_no_rotshift = 1; }
        else if (!strcmp(argv[i], "-norotaxis")) { extern int g_no_rotaxis; g_no_rotaxis = 1; }
        else if (!strcmp(argv[i], "-thintext")) { extern int g_thin_text; g_thin_text = 1; }
        else if (!strcmp(argv[i], "-nosharp")) { gfx_set_battle_text(BT_REDUCED); opt_nosharp = 1; }
        else if (!strcmp(argv[i], "-btext") && i + 1 < argc) {
            /* battle text: font (the low-res fonts), sharp (640x480 screen), reduced (half-size glyphs) */
            const char *m = argv[++i];
            gfx_set_battle_text(!strcmp(m, "sharp") ? BT_SHARP : !strcmp(m, "reduced") ? BT_REDUCED : BT_FONT);
            opt_nosharp = 1;
        }
        else if (!strcmp(argv[i], "-exactflowey")) { g_flowey_fast = 0; opt_floweyfast = 1; }
        else if (!strcmp(argv[i], "-nonative")) { extern int g_native_off; g_native_off = 1; }
        else if (!strcmp(argv[i], "-objprof")) { extern int g_objprof, g_vm_cold; g_objprof = 1; g_vm_cold = 1; }
        else if (!strcmp(argv[i], "-nocover")) { extern int g_ffast_nocover; g_ffast_nocover = 1; }
        else if (!strcmp(argv[i], "-nobg")) { extern int g_ffast_nobg; g_ffast_nobg = 1; }
        else if (!strcmp(argv[i], "-noreach")) { extern int g_noreach; g_noreach = 1; }
        else if (!strcmp(argv[i], "-fastflowey")) { g_flowey_fast = 1; opt_floweyfast = 1; }
        else if (!strcmp(argv[i], "-nopost")) g_ffast_nopost = 1;           /* (test: the vine attack as in 6.18) */
        else if (!strcmp(argv[i], "-litecmp")) { extern int g_flite_cmp; g_flite_cmp = 1; }   /* (test: Lite's heart test against the exact one) */
        else if (!strcmp(argv[i], "-gfxloadlog")) { extern int g_gfxloadlog; g_gfxloadlog = 1; }
        else if (!strcmp(argv[i], "-lcellcheck")) { extern int g_lcell_check, g_lcell_opt; g_lcell_check = 1; g_lcell_opt = 1; }
        else if (!strcmp(argv[i], "-lcells")) { extern int g_lcell_opt; g_lcell_opt = 1; }
        else if (!strcmp(argv[i], "-litenoapprox")) { extern int g_flite_noapprox; g_flite_noapprox = 1; }   /* (test: no parked eye shots) */
        else if (!strcmp(argv[i], "-liteexact")) { extern int g_flite_exact; g_flite_exact = 1; }   /* (test: Lite with the exact game) */
        else if (!strcmp(argv[i], "-novinecut")) g_ffast_novine = 1;      /* (test: vines and flames as in 6.18) */
        else if (!strcmp(argv[i], "-texvines")) g_ffast_texvine = 1;      /* (test: Fast's vines with their texture) */
        else if (!strcmp(argv[i], "-plainflowey") || !strcmp(argv[i], "-lowflowey")) { g_flowey_fast = 3; opt_floweyfast = 1; }
        else if (!strcmp(argv[i], "-386flowey")) { g_flowey_fast = 4; opt_floweyfast = 1; }     /* Plain cut further for 386 PCs */
        else if (!strcmp(argv[i], "-no386cut") && i + 1 < argc) { extern int g_f386_off; g_f386_off = atoi(argv[++i]); }   /* (test) */
        else if (!strcmp(argv[i], "-litedust") && i + 1 < argc) { extern int g_lite_dust; g_lite_dust = atoi(argv[++i]) & 7; }   /* with -lite: one dust particle in 2^N drawn (6.32: 2; 0 all) */
        else if (!strcmp(argv[i], "-liteflowey")) { g_flowey_fast = 2; opt_floweyfast = 1; }   /* the fast picture cut further */
#ifdef __DJGPP__
        else if (!strcmp(argv[i], "-isa")) { extern int g_span_opt; g_span_opt = 1; }
        else if (!strcmp(argv[i], "-noisa")) { extern int g_span_opt; g_span_opt = -1; }
        /* test: VESA modes act as if the BIOS would not move the display start (no page flipping) */
        else if (!strcmp(argv[i], "-testnoflip")) { extern int g_test_noflip; g_test_noflip = 1; }
#endif
        else if (!strcmp(argv[i], "-prof")) g_prof = 1;
        else if (!strcmp(argv[i], "-nodrellclip")) { extern int g_dr_ellclip; g_dr_ellclip = 0; }
        else if (!strcmp(argv[i], "-snowlite")) { g_snow_simple = 1; opt_slow_set |= 1; }   /* the snow puzzle's dots simplified */
        else if (!strcmp(argv[i], "-nosnowlite")) { g_snow_simple = 0; opt_slow_set |= 1; }
        else if (!strcmp(argv[i], "-nosoulhalf")) { extern int g_soul_half; g_soul_half = 0; }   /* (test: souls sampled as before) */
        else if (!strcmp(argv[i], "-oldbubblefont")) g_lr_bubble = 0;   /* (test: the speech bubbles' letters as in 6.23) */
        else if (!strcmp(argv[i], "-nostc")) { extern int g_stc_on; g_stc_on = 0; }   /* (test: Plain's scaled text drawn as before) */
        else if (!strcmp(argv[i], "-snowplain")) { g_snow_simple = 2; opt_slow_set |= 1; }   /* the snow puzzle: a plain cover */
        else if (!strcmp(argv[i], "-stilltext") && i + 1 < argc) { g_text_still = atoi(argv[++i]); opt_slow_set |= 2; }   /* 0, 1 battles, 2 all */
        else if (!strcmp(argv[i], "-fasttext") && i + 1 < argc) { g_text_fast = atoi(argv[++i]); opt_slow_set |= 4; }     /* 0, 1 fast, 2 a page at once */
        else if (!strcmp(argv[i], "-lite")) { g_lite = 1; opt_slow_set |= 8; }
        else if (!strcmp(argv[i], "-nolite")) { g_lite = 0; opt_slow_set |= 8; }
        else if (!strcmp(argv[i], "-motion") && i + 1 < argc) {
            i++;
            g_motion = !strcmp(argv[i], "even");
            opt_slow_set |= 16;
        }
        else if (!strcmp(argv[i], "-noelcache")) { extern int g_el_cache; g_el_cache = 0; }
#ifdef __DJGPP__
        else if (!strcmp(argv[i], "-keylog")) { extern int g_keylog; g_keylog = 1; }
        else if (!strcmp(argv[i], "-nokeylatch")) { extern int g_keylatch; g_keylatch = 0; }
#endif
        else if (!strcmp(argv[i], "-listmodes")) { extern void plat_list_modes(void); plat_list_modes(); return 0; }
        else if (!strcmp(argv[i], "-wavout") && i + 1 < argc) { wav_out = fopen(argv[++i], "wb"); if (wav_out) wav_header(wav_out, 0, 22050); }
        else if (!strcmp(argv[i], "-warp") && i + 2 < argc) { opt_warp = argv[++i]; opt_warp_frame = atoi(argv[++i]); }
    }
    if (!g_data_dir[0] && argc > 0 && argv[0]) {
        /* default: directory of the executable */
        char *sl;
        strncpy(g_data_dir, argv[0], 200);
        g_data_dir[200] = 0;
        sl = strrchr(g_data_dir, '/');
        if (!sl || (strrchr(g_data_dir, '\\') > sl)) sl = strrchr(g_data_dir, '\\');
        if (sl) sl[1] = 0; else g_data_dir[0] = 0;
        {
            FILE *t;
            char probe[300];
            sprintf(probe, "%sGAME.DAT", g_data_dir);
            t = fopen(probe, "rb");
            if (t) fclose(t); else g_data_dir[0] = 0;
        }
    }
    if (!g_save_dir[0]) strcpy(g_save_dir, g_data_dir);
    if (opt_checkdata) { extern int datacheck_cli(const char *dir); return datacheck_cli(g_data_dir) ? 1 : 0; }
#ifdef __DJGPP__
    {
        /* UNDERTAL.CFG (written by SETUP) supplies defaults; the command line wins */
        Settings st;
        char cfg[300];
        static const char *pkey[] = {NULL, "fast", "medium", "full", "full640"};   /* (setup.h PROFILE_*) */
        settings_default(&st);
        sprintf(cfg, "%sUNDERTAL.CFG", g_data_dir);
        settings_load(cfg, &st);
        if (!opt_setup) {
            /* the settings last used in the game (F1, F11: options.c), over the defaults */
            char lp[300];
            settings_last_path(lp, cfg);
            settings_load(lp, &st);
        }
        if (opt_setup) {
            if (!setup_menu(cfg, &st)) return 0;
            opt_video = st.video;
            opt_vsync = st.vsync;
            opt_profile = pkey[st.profile];
            g_plat.nosound = !st.sound;
            if (st.rate) { g_plat.rate = st.rate; opt_rate_set = 1; }
        } else {
            if (opt_video < 0) opt_video = st.video;
            if (opt_vsync < 0) opt_vsync = st.vsync;
            if (!opt_profile) opt_profile = pkey[st.profile];
            if (!st.sound && opt_sound != 1) g_plat.nosound = 1;
            if (!opt_rate_set && st.rate) { g_plat.rate = st.rate; opt_rate_set = 1; }
        }
        if (!opt_nosharp) gfx_set_battle_text(st.btext);
        if (!opt_hz200) { extern int g_hz200; g_hz200 = st.hz200; }
        if (!opt_floweyfast) g_flowey_fast = st.floweyfast;
        if (!(opt_slow_set & 1)) g_snow_simple = st.snowlite;
        if (!(opt_slow_set & 2)) g_text_still = st.stilltext;
        if (!(opt_slow_set & 4)) g_text_fast = st.fasttext;
        if (!(opt_slow_set & 8)) g_lite = st.lite;
        if (!(opt_slow_set & 16)) g_motion = st.motion;
    }
#endif
    /* (out of range, from the command line: off, as the menus would show them) */
    if (g_text_still < 0 || g_text_still > 2) g_text_still = 0;
    if (g_text_fast < 0 || g_text_fast > 2) g_text_fast = 0;
    if (g_snow_simple < 0 || g_snow_simple > 2) g_snow_simple = 0;
#ifdef UT_COMPACT
    if (!opt_profile) opt_profile = "fast";
#endif
    mem_note("start");
    sprintf(path, "%sGAME.DAT", g_data_dir);
    if (!game_load(path)) {
        fprintf(stderr, "Cannot load %s\n", path);
        return 1;
    }
    mem_note("game data");
    gfx_init();
    if (g_lite) { extern void lite_set(int on); lite_set(1); }
    vm_init();
    for (i = 0; i < npin_args; i++) add_pin(pin_args[i]);
    step_init();
    mem_note("gfx/vm init");
    {
        /* the blits' set-up in integers (gfx.c geo_whole) where the 387 is slow next to the CPU (same pixels) */
        extern int g_geo_int;
#if defined(__DJGPP__) && !defined(UT_NOFPU)
        g_geo_int = opt_geoint >= 0 ? opt_geoint : x87_slow();
#else
        if (opt_geoint >= 0) g_geo_int = opt_geoint;
#endif
        if (g_debug) printf("blit set-up: %s\n", g_geo_int ? "integer" : "double");
    }
    {
        /* pick a hardware profile: 486 / slow Pentium / Pentium; every setting can be overridden */
        extern void plat_cpu_info(int *family, int *mhz);
        extern int g_lores_all, g_dither_alpha;
        int fam, mhz, prof;
        const char *pname[] = {"386 (fastest)", "486", "486 full (rooms 2x)", "Pentium (all 640x480)"};
        plat_cpu_info(&fam, &mhz);
        prof = fam <= 4 ? 0 : (mhz && mhz < 100) ? 1 : 2;
        /* (the presets' keys, their CPU names, and the old keys 486 / p75 / pentium with their old meaning) */
        if (opt_profile)
            prof = !strcmp(opt_profile, "fast") || !strcmp(opt_profile, "386") || !strcmp(opt_profile, "486") ? 0 :
                   !strcmp(opt_profile, "medium") || !strcmp(opt_profile, "p75") ? 1 :
                   !strcmp(opt_profile, "full640") || !strcmp(opt_profile, "pentium640") ? 3 : 2;
        g_profile = prof;
        if (prof == 0) {
            g_lores_all = 1;
            g_dither_alpha = 1;
            if (!opt_rate_set) g_plat.rate = 11025;
            if (opt_maxskip < 0) opt_maxskip = 4;
        } else if (prof == 1) {
            g_lores_all = 1;
        } else if (prof == 3) {
            g_hires_all = 1;     /* every room at 640x480 (refresh_profile) */
        }
        if (opt_lores_set >= 0) g_lores_all = opt_lores_set;
        if (opt_dither_set >= 0) g_dither_alpha = opt_dither_set;
        if (opt_maxskip < 0) opt_maxskip = 3;
        if (g_hires_all) g_lores_all = 0;
        /* automatic video mode: when everything is rendered at 320x240 anyway, a 320x240 screen
         * shows the same picture with a quarter of the bytes per frame; if the card has no VESA
         * 320x240 mode, the 320x200 choice (mode 13h, win200.c) rather than VGA mode X: under half
         * the time per frame for the picture on an ISA card */
        g_plat.video = opt_video > 0 ? opt_video : g_lores_all ? VIDEO_SVGA320 : VIDEO_SVGA640;
        g_plat.video_auto = opt_video <= 0;
#ifdef __DJGPP__
        { extern int plat_vesa_has(int w, int h);
          if (opt_video <= 0 && g_lores_all && !plat_vesa_has(320, 240)) g_plat.video = VIDEO_V200; }
#endif
        g_plat.vsync = opt_vsync > 0;
        if (mhz) printf("UNDERTALE DOS runtime - CPU family %d, %d MHz, profile: %s\n", fam, mhz, pname[prof]);
        else printf("UNDERTALE DOS runtime - CPU family %d, profile: %s\n", fam, pname[prof]);
    }
    if (!plat_init()) return 1;
    {
        extern unsigned long plat_mem_free(void);
        extern void audio_set_budget(size_t b);
        unsigned long fr = plat_mem_free();
        size_t gb, sb, cb;
#ifdef UT_COMPACT
        /* Bound the caches even when a DPMI host counts virtual memory as free. */
        cb = 160u * 1024;
        gb = 384u * 1024;
        sb = 96u * 1024;
#else
        long avail;
        /* byte code is loaded from GAME.DAT as it is run and kept up to this much: a room needs
         * 50-250 KB, a long session with all of its dialogue code about 1 MB */
        cb = fr / 12;
        if (cb < 256u * 1024) cb = 256u * 1024;
        if (cb > 1536u * 1024) cb = 1536u * 1024;
        /* leave room for instances, strings and the ds_maps the game builds at startup */
        avail = (long)fr - 2304l * 1024 - (opt_codecache >= 0 ? (long)opt_codecache * 1024 : (long)cb);
        if (avail < 2l * 1024 * 1024) avail = 2l * 1024 * 1024;
        gb = (size_t)(avail * 0.65);
        sb = (size_t)(avail * 0.20);
        if (gb > 10u * 1024 * 1024) gb = 10u * 1024 * 1024;
        if (sb > 3u * 1024 * 1024) sb = 3u * 1024 * 1024;
        if (sb < 512u * 1024) sb = 512u * 1024;
#endif
        if (opt_codecache >= 0) cb = (size_t)opt_codecache * 1024;
        code_set_budget(cb);
        if (opt_gfxcache >= 0) gb = (size_t)opt_gfxcache * 1024;
        gfx_set_budget(gb);
        audio_set_budget(sb);
        { extern FILE *g_dr_log; if (g_dr_log) fprintf(g_dr_log, "free memory %lu KB -> gfx cache %u KB, code cache %u KB\n", fr / 1024, (unsigned)(gb / 1024), (unsigned)(cb / 1024)); }
        if (g_debug) printf("free memory %lu KB -> gfx cache %u KB, sound cache %u KB, code cache %u KB\n", fr / 1024,
                            (unsigned)(gb / 1024), (unsigned)(sb / 1024), (unsigned)(cb / 1024));
    }
    audio_init(g_plat.rate, plat_audio_stereo());
    { extern int g_df_extras; g_df_extras = 1; }   /* dfile.c: more handles only now (the sound files have theirs) */
    plat_set_palette(G.pal);
    room_start_game();
    mem_note("game start");
    if (g_debug) { extern void code_debug_stats(void); code_debug_stats(); }
    if (opt_room) {
        for (i = 0; i < G.nroom; i++)
            if (!strcmp(G.room[i].name->s, opt_room)) { g_room_goto = i; break; }
    }
    pace_reset();
    next_tick = plat_time_ms();
    last_fps_t = next_tick;
    t_start = next_tick;
    for (;;) {
        int speed = R.speed > 0 ? R.speed : 30;
        uint32_t now;
        PROF_PUSH(P_INPUT);
        plat_poll();
        PROF_POP();
        if (plat_quit_requested()) break;
        {
            extern int g_vsync_keyed;
            extern void options_vsync_keyed(void);
            if (g_vsync_keyed) { g_vsync_keyed = 0; options_vsync_keyed(); }
        }
        if (plat_menu_requested() || (opt_menukeys && (int)g_frame == opt_menutest) || (int)g_frame == opt_menuhold) {
            if ((int)g_frame == opt_menuhold) opt_menuhold = -1;
            extern int g_menu_dump;
            g_menu_dump = opt_dump && opt_menukeys && (int)g_frame == opt_menutest;
            options_menu((int)g_frame == opt_menutest ? opt_menukeys : NULL);
            { extern void dr_invalidate(void); dr_invalidate(); }   /* (the menu was drawn over the frame) */
            if ((int)g_frame == opt_menutest) menutest_next();
            g_menu_dump = 0;
            next_tick = plat_time_ms();   /* the game was paused: no catching up */
            pace_restart();
            skipped = 0;
            if (plat_quit_requested()) break;
            plat_poll();
        }
        input_frame();
        mem_guard();
        if (npins) apply_pins();
        if ((int)g_frame == opt_statfrom) {
            if (opt_rigprof) plat_rig_prof(1);
            if (g_prof) prof_reset();
            extern unsigned long g_st_blits, g_st_pix[6], g_st_fill, g_st_rot, g_st_tiles, g_st_bgs;
            st_step = st_draw = st_pres = st_n = 0;
            st_drawn = 0;
            st_t0 = plat_time_ms();
            { extern void objprof_reset(void); objprof_reset(); }
            { extern unsigned long g_flite_calls, g_flite_miss, g_flite_loops, g_flite_px; g_flite_calls = g_flite_miss = g_flite_loops = g_flite_px = 0; }
            { extern unsigned long g_st_ffhits, g_st_ffmiss, g_st_ffexact, g_st_ffdda; g_st_ffhits = g_st_ffmiss = g_st_ffexact = g_st_ffdda = 0; }
            { extern void ffast_lcell_reset(void); ffast_lcell_reset(); }
            { extern unsigned long g_st_tcache, g_vm_icount, g_vm_opcount[128]; g_st_tcache = 0; g_vm_icount = 0; memset(g_vm_opcount, 0, sizeof(unsigned long) * 128); }
            g_st_blits = g_st_fill = g_st_rot = g_st_tiles = g_st_bgs = 0;
            { extern unsigned long g_st_runs, g_st_runpx, g_st_rowsw, g_st_opx, g_st_ppx; g_st_runs = g_st_runpx = g_st_rowsw = g_st_opx = g_st_ppx = 0; }
            { extern unsigned long g_st_tcalls, g_st_tchars, g_st_tglyphs; g_st_tcalls = g_st_tchars = g_st_tglyphs = 0; }
            { extern unsigned long g_st_geo[3]; g_st_geo[0] = g_st_geo[1] = g_st_geo[2] = 0; }
            memset(g_st_pix, 0, sizeof g_st_pix);
        }
        extern unsigned long g_st_loads, g_st_tcbuilds;
        unsigned long pace_ld0 = g_st_loads + g_st_tcbuilds + g_io[2].n;
        int pace_rm0 = R.index;
        t_a = plat_time_ms();
        PROF_PUSH(P_STEP);
        game_step();
        PROF_POP();
        t_b = plat_time_ms();
        if ((int)g_frame == opt_dumpinst) dump_instances();
        if (opt_objtrace && (int)g_frame % opt_objtrace == 0) obj_trace();
        if (g_game_end) break;
        skip_draw = 0;
        {
            /* the last Flowey fight's reduced picture (ffast.c): a drawn frame there costs several ticks
             * on a 386, so the loop may skip up to FIGHT_SKIP frames in a row (at least 3 drawn frames a
             * second at full speed) and keeps up to FIGHT_SKIP + 3 ticks of debt, so that the game holds
             * its speed; -skip N gives the usual policy back.  Everywhere else: unchanged. */
            extern int g_ffast_on;
            fight_skip = g_ffast_on && !opt_skip_user;
        }
        {
            extern int g_flite_exact;
            int lite = fight_skip && g_flowey_fast >= 2 && !g_flite_exact && !opt_fast && !g_plat.headless;
            if (!lite) { lp_v = 0; tick_ms = 1000 / speed; }
            else {
                uint32_t now = plat_time_ms();
                if (!lp_v || lp_v > speed) { lp_v = speed; lp_drawn = 0; lp_t0 = now; lp_rem = 0; }
                else if ((uint32_t)(now - lp_t0) >= 1000) {
                    /* (the pictures of the last second against the bar: the clock one step slower or faster) */
                    int fps10 = (int)((uint32_t)lp_drawn * 10000u / (uint32_t)(now - lp_t0));
                    if (fps10 < LITE_FPS * 10 && lp_v > LITE_MINSPEED) lp_v--;
                    else if (fps10 >= LITE_FPS * 10 + 15 && lp_v < speed) lp_v++;
                    lp_drawn = 0;
                    lp_t0 = now;
                }
                tick_ms = 1000 / lp_v;
            }
        }
        pace_lag = (int32_t)(plat_time_ms() - next_tick);
        if (!opt_fast && !g_plat.headless && opt_maxskip > 0) {
            if (g_motion && !fight_skip) {
                /* even: strictly 1 of every pace_n frames */
                if (!pace_draw_even()) skip_draw = 1;
            } else if (skipped < (fight_skip ? FIGHT_SKIP : opt_maxskip) && pace_lag > tick_ms) {
                skip_draw = 1;
                /* PLAY4: limit time spent on unseen steps after a slow draw.
                 * The Flowey fight and explicit -skip keep their own rules. */
                if (catchup && !fight_skip && !opt_skip_user && skipped && t_a - last_present >= 42u)
                    skip_draw = 0;
            }
        }
        if (opt_forceskip > 1 && g_frame % opt_forceskip) skip_draw = 1;
        if ((int)g_frame < opt_skipuntil) skip_draw = 1;
        if (opt_dump && g_frame % opt_dump == 0 && (int)g_frame >= opt_dumpfrom) skip_draw = 0;
        if (skip_draw) {
            /* GameMaker games keep logic in Draw events: run them, but render nothing */
            extern int g_null_render;
            skipped++;
            g_null_render = 1;
            game_draw();
            g_null_render = 0;
            t_c = t_d = plat_time_ms();
        } else {
            skipped = 0;
            game_draw();
            t_c = plat_time_ms();
            PROF_PUSH(P_PRESENT);
            gfx_sharp_finish();
            w200_finish();
            { extern void plat_sharp_screen(int want); plat_sharp_screen(gfx_sharp_frame()); }
            { extern int gfx_pfade_active(void); extern void gfx_pfade_present(void);
              if (g_lite || gfx_pfade_active()) gfx_pfade_present(); }      /* (-lite: a fade by the palette) */
            if (!g_plat.headless) plat_present(g_screen.pix, g_screen.w, g_screen.h, g_flowey_low_rows);
            PROF_POP();
            t_d = plat_time_ms();
        }
        {
            extern unsigned long g_st_loadms, g_st_loads, g_st_loadbytes, g_st_tcbuilds;
            static unsigned long pl_ms, pl_n, pl_b, pl_tc;
            if (g_debug && (t_d - t_a) > 50)
                printf("[slow] frame %u room %s: step %u draw %u present %u ms | gfx loads %lu (%lu KB, %lu ms) tilecache builds %lu\n",
                       (unsigned)g_frame, G.room[R.index].name->s, (unsigned)(t_b - t_a), (unsigned)(t_c - t_b),
                       (unsigned)(t_d - t_c), g_st_loads - pl_n, (g_st_loadbytes - pl_b) / 1024, g_st_loadms - pl_ms,
                       g_st_tcbuilds - pl_tc);
            pl_ms = g_st_loadms; pl_n = g_st_loads; pl_b = g_st_loadbytes; pl_tc = g_st_tcbuilds;
        }
        st_step += t_b - t_a;
        st_draw += t_c - t_b;
        st_pres += t_d - t_c;
        st_n++;
        if (!skip_draw) {
            st_drawn++;
            last_present = t_d;
        }
        if (opt_dump && g_frame % opt_dump == 0 && (int)g_frame >= opt_dumpfrom && !skip_draw) dump_frame();
        if (opt_fhash && g_frame % opt_fhash == 0 && !skip_draw) frame_hash();
        if ((int)g_frame == opt_f11test) {
            extern void plat_toggle_vsync_key(void);
            FILE *lf;
            plat_toggle_vsync_key();
            lf = fopen("F11.TXT", "a");
            if (lf) { fprintf(lf, "frame %u t=%u: vsync %d, %s\n", (unsigned)g_frame, (unsigned)plat_time_ms(), g_plat.vsync, plat_name()); fclose(lf); }
        }
        if (opt_f11test >= 0 && (int)g_frame == opt_vramdump) {
            FILE *lf = fopen("F11.TXT", "a");
            if (lf) { fprintf(lf, "frame %u t=%u: dump, skip_draw %d, %s\n", (unsigned)g_frame, (unsigned)plat_time_ms(), skip_draw, plat_name()); fclose(lf); }
        }
        if ((int)g_frame == opt_vramdump && !skip_draw) {
            extern void plat_vram_dump(const char *path);
            plat_vram_dump("VRAM.PPM");
            dump_frame();
        }
        if ((int)g_frame == opt_holdafter && !skip_draw) for (;;) plat_poll();
        PROF_PUSH(P_ANIM);
        game_post_draw();
        PROF_POP();
        if (opt_statedump && g_frame % (opt_statedump > 0 ? opt_statedump : -opt_statedump) == 0) state_dump(opt_statedump < 0);
        if (g_game_restart) { g_game_restart = 0; restart_game(); }
        if (opt_warp && (int)g_frame == opt_warp_frame) {
            for (i = 0; i < G.nroom; i++)
                if (!strcmp(G.room[i].name->s, opt_warp)) { g_room_goto = i; break; }
        }
        if (g_room_goto >= 0) {
            int r = g_room_goto;
            g_room_goto = -1;
            room_switch(r);
        }
        PROF_PUSH(P_PURGE);
        inst_purge();
        game_vars_release();
        PROF_POP();
        PROF_PUSH(P_AUDIO);
        if (wav_out) {
            int n = g_audio_rate / speed, done = 0;
            while (done < n) {   /* 1024-frame pieces keep the mixer's 256-frame chunking */
                int c = n - done > 1024 ? 1024 : n - done;
                audio_mix(abuf, c);
                fwrite(abuf, 4, c, wav_out);
                done += c;
            }
            wav_frames += n;
        } else if (!plat_sound_active()) {
            /* no sound card: sounds still have to end and music move on, in game time */
            extern void audio_advance(int frames);
            audio_advance(g_audio_rate / speed);
        } else pump_frame();
        PROF_POP();
        g_current_time_ms += 1000.0 / speed;
        if (opt_frames >= 0 && (int)g_frame >= opt_frames) break;
        if (g_debug && g_frame % 30 == 0) { extern void plat_audio_debug(void); plat_audio_debug(); }
        fps_frames++;
        now = plat_time_ms();
        if (now - last_fps_t >= 1000) {
            g_fps = (int)(fps_frames * 1000 / (now - last_fps_t));
            fps_frames = 0;
            last_fps_t = now;
        }
        if (ft_file) {
            static uint32_t ft_prev;
            uint32_t te = plat_time_ms();
            ft_line((unsigned)g_frame, R.index, skip_draw, t_b - t_a, t_c - t_b, t_d - t_c, te - t_d, ft_prev ? t_a - ft_prev : 0);
            ft_prev = t_a;
        }
        if (g_motion && !fight_skip && !opt_fast && !g_plat.headless && opt_maxskip > 0)
            pace_set(pace_lag, !skip_draw, 1000 / speed, opt_maxskip + 1, speed,
                     (g_st_loads + g_st_tcbuilds + g_io[2].n) != pace_ld0 || R.index != pace_rm0);
        if (!skip_draw && lp_v) lp_drawn++;
        if (!opt_fast && !g_plat.headless && lp_v) {
            /* (Lite's clock: 1000 / lp_v ms a step, the remainder carried) */
            next_tick += 1000 / lp_v;
            lp_rem += 1000 % lp_v;
            if (lp_rem >= lp_v) { lp_rem -= lp_v; next_tick++; }
            if ((int32_t)(plat_time_ms() - next_tick) > (FIGHT_SKIP + 3) * tick_ms) {
                next_tick = plat_time_ms() - (FIGHT_SKIP + 2) * tick_ms;
                pace_dropped = 1;
            }
            while ((int32_t)(plat_time_ms() - next_tick) < 0) plat_idle();
        } else if (!opt_fast && !g_plat.headless) {
            next_tick += 1000 / speed;
            if (g_motion) {             /* (the exact length on average: 33, 33, 34 ms) */
                tick_rem += 1000 % speed;
                if (tick_rem >= speed) { tick_rem -= speed; next_tick++; }
            }
            /* after a long hitch don't fast-forward through more than ~4 frames (the Flowey fight: keep
             * FIGHT_SKIP + 2 ticks of it, so that the frames after a slow drawn one are skipped too
             * rather than drawn again at once: there the game's speed comes first) */
            if ((int32_t)(plat_time_ms() - next_tick) > (fight_skip ? FIGHT_SKIP + 3 : 4) * 1000 / speed)
            {
                int debt = 0;
                if (fight_skip) debt = (FIGHT_SKIP + 2) * 1000 / speed;
                /* When drawing itself takes over five ticks, dropping all
                 * debt forces another expensive draw immediately. Keep two
                 * ticks to catch up, except after loading or changing rooms. */
                else if (catchup && !opt_skip_user && !g_motion && R.index == pace_rm0 &&
                         g_st_loads + g_st_tcbuilds + g_io[2].n == pace_ld0) debt = 2 * tick_ms;
                next_tick = plat_time_ms() - debt;
                pace_dropped = 1;           /* (the game fell behind its time) */
            }
            while ((int32_t)(plat_time_ms() - next_tick) < 0) plat_idle();
        }
    }
    if (opt_rigprof) plat_rig_prof(0);
    if (wav_out) { wav_header(wav_out, wav_frames, g_audio_rate); fclose(wav_out); }
    if (ft_file) { ft_flush(); fclose(ft_file); ft_file = NULL; }
    t_end = plat_time_ms();
    {
        extern unsigned long g_st_blits, g_st_pix[6], g_st_fill, g_st_rot, g_st_tiles, g_st_bgs;
        extern unsigned long g_st_tcache, g_vm_icount, g_vm_opcount[128];
        if (g_debug && st_n && g_vm_icount) {
            int k;
            printf("VM instructions per frame: %.0f\n", (double)g_vm_icount / st_n);
            for (k = 0; k < 128; k++) if (g_vm_opcount[k] * 50 > g_vm_icount) printf("   op %2d: %4.1f%%\n", k, 100.0 * g_vm_opcount[k] / g_vm_icount);
        }
        if (g_debug) {
            extern void code_debug_stats(void);
            extern size_t gfx_mem_used(void), audio_mem_used(void);
            mem_note("end");
            code_debug_stats();
            printf("caches: graphics %u KB, sounds %u KB\n", (unsigned)(gfx_mem_used() / 1024), (unsigned)(audio_mem_used() / 1024));
        }
        if (g_debug && st_n) printf("per frame: tiles %.1f bg blits %.1f cache-frames %.2f\n", (double)g_st_tiles / st_n, (double)g_st_bgs / st_n, (double)g_st_tcache / st_n);
        { extern unsigned long g_st_fgbuilds, g_st_fgdraws;
          if (g_debug) printf("foreground tile layers: %lu builds, %lu group draws (whole run)\n", g_st_fgbuilds, g_st_fgdraws); }
        { extern unsigned long g_st_elhit, g_st_elmiss, g_st_elnewgen;
          if (g_debug && (g_st_elhit || g_st_elmiss)) printf("filled ellipses: %lu from kept spans, %lu made (whole run; %lu transforms)\n", g_st_elhit, g_st_elmiss, g_st_elnewgen); }
        { extern unsigned long g_st_glyphbytes; if (g_debug) printf("glyph images: %lu KB\n", g_st_glyphbytes / 1024); }
        if (g_debug) printf("memory guard: %lu times, %lu KB given back by the caches\n", g_st_memguard_n, g_st_memguard / 1024);
#ifdef __DJGPP__
        if (g_debug) {
            extern unsigned long g_big_peak, g_big_allocs, g_big_refused, g_big_trims;
            printf("big blocks in the page region: %lu, at most %lu KB at once, %lu left to malloc, %lu trims\n", g_big_allocs, g_big_peak / 1024,
                   g_big_refused, g_big_trims);
        }
#endif
        { extern unsigned long g_st_sharp, g_st_sharp_ok; if (g_debug && g_st_sharp) printf("sharp text: %lu glyphs recorded, %lu drawn sharp\n", g_st_sharp, g_st_sharp_ok); }
        { extern unsigned long g_st_native, g_st_native_vm;
          if (g_debug) printf("translated events (natives.c): %lu run in C, %lu left to the VM for a missing variable\n", g_st_native, g_st_native_vm); }
        { extern unsigned long g_st_rotslow, g_st_rotxf_miss, g_st_rk_hit, g_st_rk_rec, g_st_rk_big;
          if (g_debug) printf("rotated blits: %lu transforms computed, %lu pixels left to the doubles, %lu drawn from kept pictures (%lu kept, %lu too big)\n",
                              g_st_rotxf_miss, g_st_rotslow, g_st_rk_hit, g_st_rk_rec, g_st_rk_big); }
        { extern unsigned long g_st_amaps; if (g_debug) printf("blend maps allocated: %lu\n", g_st_amaps); }
        { extern unsigned long g_st_geo_near; if (g_debug) printf("fractional blits' samples left to the doubles: %lu\n", g_st_geo_near); }
        { extern unsigned long g_st_ffhits, g_st_ffmiss, g_st_ffexact, g_st_ffdda, g_st_ffbytes_max;
          if (g_debug && (g_st_ffhits || g_st_ffmiss)) printf("flowey fast: %lu copies drawn, %lu made, %lu walked, %lu left exact, cache peak %lu KB (whole run)\n", g_st_ffhits, g_st_ffmiss, g_st_ffdda, g_st_ffexact, g_st_ffbytes_max / 1024); }
#ifdef __DJGPP__
        { extern unsigned long g_st_sharprows, g_st_rowsent; if (g_debug) printf("doubled rows sent: %lu, of them for sharp text changes: %lu\n", g_st_rowsent, g_st_sharprows); }
#endif
        { extern unsigned long g_st_geo[3]; if (g_debug) printf("blit setup (from -statfrom): %lu with integers, %lu with doubles, %lu skipped far off screen\n", g_st_geo[1], g_st_geo[0], g_st_geo[2]); }
        { extern unsigned long g_st_quick[2]; if (g_debug) printf("instances drawn at once (gfx_quick_inst, whole run): %lu fills, %lu half-size copies\n", g_st_quick[0], g_st_quick[1]); }
        { extern unsigned long g_st_halfbuilds, g_st_halfbytes;
          if (g_debug) printf("half-size copies: %lu built, %lu KB (whole run)\n", g_st_halfbuilds, g_st_halfbytes / 1024); }
        {
            extern unsigned long g_st_runs, g_st_runpx, g_st_rowsw, g_st_opx, g_st_ppx;
            if (g_debug && st_n) printf("per frame: opaque-row px %.0f, per-pixel-tested px %.0f\n", (double)g_st_opx / st_n, (double)g_st_ppx / st_n);
            { extern unsigned long g_st_tcalls, g_st_tchars, g_st_tglyphs;
              if (g_debug && st_n) printf("per frame: text calls %.1f, characters %.1f, glyphs drawn %.1f\n", (double)g_st_tcalls / st_n,
                                          (double)g_st_tchars / st_n, (double)g_st_tglyphs / st_n); }
            if (g_debug && st_n && g_st_runs)
                printf("per frame: sprite rows %.0f, runs %.0f, run pixels %.0f (%.1f px per run)\n", (double)g_st_rowsw / st_n,
                       (double)g_st_runs / st_n, (double)g_st_runpx / st_n, (double)g_st_runpx / g_st_runs);
        }
        if (g_debug && st_n)
            printf("per frame: blits %.1f  px direct %.0f lut %.0f alpha %.0f mask %.0f maskalpha %.0f (scaled %.0f) fill %.0f rot %.0f\n",
                   (double)g_st_blits / st_n, (double)g_st_pix[0] / st_n, (double)g_st_pix[1] / st_n,
                   (double)g_st_pix[2] / st_n, (double)g_st_pix[3] / st_n, (double)g_st_pix[4] / st_n,
                   (double)g_st_pix[5] / st_n, (double)g_st_fill / st_n, (double)g_st_rot / st_n);
        { extern unsigned long g_st_hold[2], g_st_pfade[2];
          if (g_debug && (g_lite || g_st_hold[0] || g_st_hold[1] || g_st_pfade[0] || g_st_pfade[1]))
              printf("lite: pictures kept %lu, made %lu; frames faded by the palette %lu, with covers drawn %lu\n",
                     g_st_hold[0], g_st_hold[1], g_st_pfade[0], g_st_pfade[1]); }
    }
    plat_shutdown();
    if (g_stackcheck) stack_report();
    if (g_prof) prof_report(st_n);
    if (st_n && st_drawn < st_n)
        printf("drawn: %lu of %u frames in %u ms\n", st_drawn, (unsigned)st_n, (unsigned)(t_end - (st_t0 ? st_t0 : t_start)));
    { extern void objprof_report(unsigned frames, unsigned drawn); objprof_report((unsigned)st_n, (unsigned)st_drawn); }
    { extern int g_flite_cmp; extern unsigned long g_flite_n, g_flite_fp, g_flite_fn, g_flite_hits;
      extern unsigned long g_flite_loops, g_flite_px, g_flite_miss, g_flite_calls;
      if (!g_flite_cmp && g_flite_calls) printf("lite heart tests: %lu calls, %lu shapes made, %lu pixel loops, %lu pixels\n", g_flite_calls, g_flite_miss, g_flite_loops, g_flite_px);
      { extern unsigned long g_st_ffhits, g_st_ffmiss, g_st_ffexact, g_st_ffdda;
        if (g_flite_calls && (g_st_ffhits || g_st_ffmiss)) printf("lite sprites: %lu from copies, %lu copies made, %lu walked, %lu exact\n", g_st_ffhits, g_st_ffmiss, g_st_ffdda, g_st_ffexact); }
    { extern unsigned long g_st_stc[2], g_st_lrbubble;
      if (g_prof && (g_st_stc[0] || g_st_stc[1])) printf("plain scaled text: %lu put from kept pixels, %lu drawn to keep\n", g_st_stc[0], g_st_stc[1]);
      if (g_prof && g_st_lrbubble) printf("speech-bubble letters laid out: %lu\n", g_st_lrbubble); }
      { extern void ffast_lcell_report(void); ffast_lcell_report(); }
      if (g_flite_cmp) printf("litecmp: %lu tests, %lu exact hits, %lu extra, %lu missed; %lu pixel loops, %lu pixels; %lu calls, %lu shapes made\n", g_flite_n, g_flite_hits, g_flite_fp, g_flite_fn, g_flite_loops, g_flite_px, g_flite_calls, g_flite_miss); }
    { extern int g_dr_stat; extern void dr_report(FILE *f); if (g_dr_stat) dr_report(stdout); }
    if (st_n) printf("frames %u  avg ms: step %.2f draw %.2f present %.2f  total wall %.1f s  (%s)\n", (unsigned)st_n,
                     (double)st_step / st_n, (double)st_draw / st_n, (double)st_pres / st_n,
                     (t_end - t_start) / 1000.0, plat_name());
    return 0;
}
