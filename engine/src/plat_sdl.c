/* SDL2 platform layer (Linux/Windows test build) */
#include <SDL.h>
#include "plat.h"
#include "gm.h"
#include "gfx.h"
#include "ega.h"

PlatOpts g_plat = {0, 0, 22050, 0, 0, 0, 0x220, 5, 1, 5, 2};
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex320, *tex640, *tex200;
static uint32_t pal32[256];
static uint8_t keys[256];
static int quit;
static SDL_AudioDeviceID adev;
static int menu_req;
static int sdl_ega;   /* -mode ega: the EGA picture (ega.c), as the DOS build shows it */
static int sdl_v16;   /* -mode vga16: VGA 640x480 in its own 16 colours (ega.c pal16), as the DOS build picks them */
static uint8_t pal_cur[768];
int g_ring_top;       /* (-ringtop: the DOS build's scrolling rings; nothing here) */
static void open_audio(void) {
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = g_plat.rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (adev) SDL_PauseAudioDevice(adev, 0);
}
static uint32_t *rgb;

const char *plat_name(void) { return "SDL2"; }
int plat_audio_stereo(void) { return 1; }

int plat_init(void) {
    if (g_plat.headless) SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    if (g_plat.headless || g_plat.nosound) SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 0;
    }
    rgb = (uint32_t *)xmalloc(640 * 480 * 4);
    /* -mode 320x200 (13h, modey, vesa200): the 200-line picture of the DOS modes, frames drawn at 320x240 */
    g_w200 = VIDEO_IS200(g_plat.video);
    sdl_ega = g_plat.video == VIDEO_EGA;
    sdl_v16 = g_plat.video == VIDEO_VGA16;
    if (g_w200) { extern int g_lores_all; g_lores_all = 1; }
    if (!g_plat.headless) {
        int sc = g_plat.scale > 0 ? g_plat.scale : 1;
        win = SDL_CreateWindow("UNDERTALE (DOS port test build)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               640 * sc, 480 * sc, 0);
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
        if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
        SDL_RenderSetLogicalSize(ren, 640, 480);
        tex320 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 320, 240);
        tex640 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 640, 480);
        tex200 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 320, 200);
    }
    if (!g_plat.nosound) open_audio();
    return 1;
}
void plat_shutdown(void) {
    if (adev) SDL_CloseAudioDevice(adev);
    SDL_Quit();
}
int plat_palfade_ok(void) { return !sdl_ega && !sdl_v16; }
void plat_set_palette(const uint8_t *p) {
    int i;
    for (i = 0; i < 256; i++) pal32[i] = 0xFF000000u | (p[i * 3] << 16) | (p[i * 3 + 1] << 8) | p[i * 3 + 2];
    if (sdl_ega && !ega_build(p)) sdl_ega = 0;
    memcpy(pal_cur, p, 768);
    if (sdl_v16) pal16_reset();
}

/* last presented frame as RGB (for screenshots) */
void plat_last_frame_rgb(const uint8_t *fb, int w, int h, uint8_t *out) {
    int i;
    if (sdl_ega && w == 320 && h == 200) {
        for (i = 0; i < 200; i++) ega_rgb_row(fb + i * 320, i, 320, out + i * 960);
        return;
    }
    if (sdl_v16 && ega_cell) {
        /* (a 320-wide frame: the even screen pixels of its doubled picture) */
        static uint8_t row[640];
        int x;
        for (i = 0; i < h; i++) {
            if (w == 320) {
                for (x = 0; x < 320; x++) row[x] = fb[i * 320 + x];
                for (x = 0; x < 320; x++) memcpy(out + (i * 320 + x) * 3, ega_out[ega_cell[(((2 * i) & 3) << 2) | ((2 * x) & 3)][row[x]]], 3);
            } else ega_rgb_row(fb + i * w, i, w, out + i * w * 3);
        }
        return;
    }
    for (i = 0; i < w * h; i++) {
        uint32_t c = pal32[fb[i]];
        out[i * 3] = (c >> 16) & 255;
        out[i * 3 + 1] = (c >> 8) & 255;
        out[i * 3 + 2] = c & 255;
    }
}

int plat_sharp_possible(void) { return !sdl_ega; }   /* (the DOS EGA mode keeps its 16 colours: no sharp text) */
void plat_sharp_screen(int want) { (void)want; }
void plat_sharp_forget(void) { }
void plat_present(const uint8_t *fb, int w, int h, int flowey_low) {
    (void)flowey_low;   /* w200_compose expands the low rows for the SDL texture */
    SDL_Texture *t;
    int i;
    static uint8_t comp[640 * 480];
    if (sdl_v16) { static unsigned n; pal16_update(pal_cur, fb, w, h, !(n++ & 255)); }
    if (!ren) return;
    if (w == 320 && gfx_sharp_frame()) {
        gfx_sharp_compose(fb, comp);
        fb = comp;
        w = 640;
        h = 480;
    } else if (w == 320 && h == 240 && w200_active()) {
        w200_compose(comp);
        fb = comp;
        h = 200;
    }
    if (sdl_v16) {
        /* VGA 640x480 16 colours: the frame's own 16 colours, the picture at 640x480 (a 320 frame doubled) */
        uint8_t row[640], line[1920];
        int y, x;
        for (y = 0; y < 480; y++) {
            const uint8_t *s = fb + (w == 320 ? (y >> 1) * 320 : y * 640);
            if (w == 320) for (x = 0; x < 640; x++) row[x] = s[x >> 1];
            else memcpy(row, s, 640);
            ega_rgb_row(row, y, 640, line);
            for (x = 0; x < 640; x++) rgb[y * 640 + x] = 0xFF000000u | (line[x * 3] << 16) | (line[x * 3 + 1] << 8) | line[x * 3 + 2];
        }
        SDL_UpdateTexture(tex640, NULL, rgb, 640 * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex640, NULL, NULL);
        SDL_RenderPresent(ren);
        return;
    }
    t = w == 320 ? (h == 200 ? tex200 : tex320) : tex640;
    if (sdl_ega && w == 320 && h == 200) {
        uint8_t line[960];
        int y, x;
        for (y = 0; y < 200; y++) {
            ega_rgb_row(fb + y * 320, y, 320, line);
            for (x = 0; x < 320; x++) rgb[y * 320 + x] = 0xFF000000u | (line[x * 3] << 16) | (line[x * 3 + 1] << 8) | line[x * 3 + 2];
        }
    } else
        for (i = 0; i < w * h; i++) rgb[i] = pal32[fb[i]];
    SDL_UpdateTexture(t, NULL, rgb, w * 4);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, t, NULL, NULL);
    SDL_RenderPresent(ren);
}

static int map_key(SDL_Keycode k) {
    if (k >= SDLK_a && k <= SDLK_z) return 'A' + (k - SDLK_a);
    if (k >= SDLK_0 && k <= SDLK_9) return '0' + (k - SDLK_0);
    if (k >= SDLK_F1 && k <= SDLK_F12) return 112 + (k - SDLK_F1);
    switch (k) {
    case SDLK_LEFT: return 37;
    case SDLK_UP: return 38;
    case SDLK_RIGHT: return 39;
    case SDLK_DOWN: return 40;
    case SDLK_RETURN: case SDLK_KP_ENTER: return 13;
    case SDLK_ESCAPE: return 27;
    case SDLK_SPACE: return 32;
    case SDLK_BACKSPACE: return 8;
    case SDLK_TAB: return 9;
    case SDLK_LSHIFT: return 160;
    case SDLK_RSHIFT: return 161;
    case SDLK_LCTRL: return 162;
    case SDLK_RCTRL: return 163;
    case SDLK_LALT: return 164;
    case SDLK_RALT: return 165;
    case SDLK_DELETE: return 46;
    case SDLK_INSERT: return 45;
    case SDLK_HOME: return 36;
    case SDLK_END: return 35;
    case SDLK_PAGEUP: return 33;
    case SDLK_PAGEDOWN: return 34;
    }
    return 0;
}

void plat_poll(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) quit = 1;
        else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
            int k = map_key(e.key.keysym.sym);
            if (k == 112) {   /* F1: the port's settings menu, never passed to the game */
                if (e.type == SDL_KEYDOWN && !e.key.repeat) menu_req = 1;
                k = 0;
            }
            if (k) keys[k] = e.type == SDL_KEYDOWN;
        }
    }
}
int plat_key(int vk) { return vk > 0 && vk < 256 && keys[vk]; }
const uint8_t *plat_keys(void) { return keys; }
int plat_quit_requested(void) { return quit; }
uint32_t plat_time_ms(void) { return SDL_GetTicks(); }
/* UT_PROF_INSN=N: the -prof clock counts this process's user-mode instructions instead of time,
 * N instructions per "microsecond" (8 ~ a 386DX-40, 27 ~ a 486DX2-66): a deterministic stand-in
 * for profiling the DOS build in an emulator.  Linux only. */
#ifdef __linux__
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
static int insn_fd = -2, insn_div = 8;
static uint32_t ticks_insn(void) {
    uint64_t v = 0;
    if (read(insn_fd, &v, sizeof v) != sizeof v) return 0;
    return (uint32_t)(v / (uint64_t)insn_div);
}
#endif
uint32_t plat_ticks_per_s(void) { return 1000000; }
const char *g_audio_log;   /* -audiolog: DOS build only */
uint32_t plat_ticks_us(void) {
#ifdef __linux__
    if (insn_fd == -2) {
        const char *e = getenv("UT_PROF_INSN");
        insn_fd = -1;
        if (e && atoi(e) > 0) {
            struct perf_event_attr a;
            memset(&a, 0, sizeof a);
            a.size = sizeof a;
            a.type = PERF_TYPE_HARDWARE;
            a.config = PERF_COUNT_HW_INSTRUCTIONS;
            a.exclude_kernel = 1;
            a.exclude_hv = 1;
            insn_div = atoi(e);
            insn_fd = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
            if (insn_fd < 0) fprintf(stderr, "UT_PROF_INSN: perf_event_open failed\n");
        }
    }
    if (insn_fd >= 0) return ticks_insn();
#endif
    return (uint32_t)(SDL_GetPerformanceCounter() * 1000000.0 / SDL_GetPerformanceFrequency());
}
void plat_idle(void) { SDL_Delay(1); }
void plat_rig_prof(int on) { (void)on; }
int plat_audio_needed(void) {
    int queued, want;
    if (!adev) return 0;
    queued = (int)(SDL_GetQueuedAudioSize(adev) / 4);
    want = g_plat.rate / 8;  /* keep ~125ms queued */
    return queued < want ? want - queued : 0;
}
void plat_audio_submit(const int16_t *buf, int frames) {
    if (adev && frames > 0) SDL_QueueAudio(adev, buf, frames * 4);
}
uint32_t plat_seed(void) { return (uint32_t)SDL_GetPerformanceCounter(); }

void plat_audio_debug(void) { }
unsigned long plat_mem_free(void) { return 64ul * 1024 * 1024; }
void plat_cpu_info(int *family, int *mhz) { *family = 6; *mhz = 0; }
void plat_vram_dump(const char *path) { (void)path; }
void plat_list_modes(void) { }
void plat_set_vsync(int on) { g_plat.vsync = on; }
void plat_toggle_vsync_key(void) { g_plat.vsync = !g_plat.vsync; }
int plat_menu_requested(void) {
    int r = menu_req;
    menu_req = 0;
    return r;
}
int plat_video_mode(void) { return VIDEO_AUTO; }
int plat_video_chosen(void) { return VIDEO_AUTO; }
int plat_video_available(int video) { (void)video; return 0; }
int plat_set_video(int video) { (void)video; return 1; }
int plat_output_width(void) { return g_w200 ? 320 : 640; }
void audio_set_output(int rate, int stereo);
int plat_set_sound(int on) {
    if (on && !adev) {
        g_plat.nosound = 0;
        open_audio();
        if (!adev) g_plat.nosound = 1;
    } else if (!on && adev) {
        SDL_CloseAudioDevice(adev);
        adev = 0;
        g_plat.nosound = 1;
    }
    return adev != 0;
}
int plat_sound_active(void) { return adev != 0; }
int plat_set_rate(int rate) {
    g_plat.rate = rate;
    if (adev) {
        SDL_CloseAudioDevice(adev);
        open_audio();
    }
    audio_set_output(rate, 1);
    return rate;
}
