#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "prof.h"
uint32_t plat_ticks_us(void);       /* platform tick counter (see plat_ticks_per_s) */
int g_prof;
static uint64_t acc[P_N];          /* in 1/256 clock ticks */
static int stack[64], sp;
static uint32_t last;
static uint64_t ovh;               /* measured cost of one timed step, subtracted from each interval */
static const char *names[P_N] = {"other", "step (logic)", "draw-event scripts", "draw misc", "backgrounds",
                                 "tile cache", "tiles (live)", "sprite blits", "text", "fills",
                                 "fade flushes", "screen copy", "screen clear", "draw list sort",
                                 "sprite setup", "graphics loading", "animation", "instance purge", "audio mixing",
                                 "input", "instance draw", "surfaces", "audio: music decoding",
                                 "audio: sound card buffer", "step: events", "step: motion", "step: outside",
                                 "step: collisions", "sprite copies made", "sprite walks", "body picture copies", "(profiler itself)"};
/* every interval between two clock reads holds one push/pop's worth of the profiler's own work;
 * that is taken off and booked as P_PROF, so small frequent calls are not overstated */
static void account(void) {
    uint32_t now = plat_ticks_us();
    uint64_t d = (uint64_t)(uint32_t)(now - last) << 8;
    int c = sp > 0 ? stack[sp - 1] : P_OTHER;
    if (d > ovh) { acc[c] += d - ovh; acc[P_PROF] += ovh; }
    else acc[P_PROF] += d;
    last = now;
}
void prof_push(int c) { account(); if (sp < 64) stack[sp++] = c; }
void prof_pop(void) { account(); if (sp > 0) sp--; }
void prof_reset(void) {
    extern unsigned long g_mix_out, g_mix_sfx, g_mix_stream, g_mix_decoded;
    memset(acc, 0, sizeof acc);
    {
        extern unsigned long g_mix_chunks;
        g_mix_out = g_mix_sfx = g_mix_stream = g_mix_decoded = g_mix_chunks = 0;
    }
    {
        /* calibrate: 256 empty push/pop pairs = 512 timed steps */
        int i, save = sp;
        uint32_t t0;
        ovh = 0;
        last = t0 = plat_ticks_us();
        for (i = 0; i < 256; i++) { prof_push(P_PROF); prof_pop(); }
        ovh = ((uint64_t)(uint32_t)(last - t0) << 8) / 512;
        sp = save;
        memset(acc, 0, sizeof acc);
    }
    last = plat_ticks_us();
}
/* the report is printed with integers only: in UTNOFPU.EXE the C library's %f would execute x87
 * instructions (hundredths and tenths are formatted by hand) */
uint32_t plat_ticks_per_s(void);
static void hundredths(uint64_t v100, int width) {
    char b[32];
    sprintf(b, "%lu.%02u", (unsigned long)(v100 / 100), (unsigned)(v100 % 100));
    printf("%*s", width, b);
}
void prof_report(unsigned frames) {
    extern unsigned long g_mix_out, g_mix_sfx, g_mix_stream, g_mix_decoded, g_mix_chunks;
    int i;
    uint64_t tot = 0, tps = plat_ticks_per_s();
    if (!frames) return;
    if (g_mix_out) {
        printf("audio per output sample: ");
        hundredths((uint64_t)g_mix_sfx * 100 / g_mix_out, 0);
        printf(" effect voices, ");
        hundredths((uint64_t)g_mix_stream * 100 / g_mix_out, 0);
        printf(" music streams, ");
        hundredths((uint64_t)g_mix_decoded * 100 / g_mix_out, 0);
        printf(" music samples decoded; %lu samples per mixer chunk\n",
               g_mix_chunks ? (g_mix_out + g_mix_chunks / 2) / g_mix_chunks : 0ul);
    }
    for (i = 0; i < P_N; i++) tot += acc[i];
    printf("profile, ms per frame over %u frames:\n", frames);
    for (i = 0; i < P_N; i++)
        if (acc[i]) {
            /* acc is in 1/256 ticks: ms * 100 = acc * 100000 / (256 * ticks per second * frames) */
            uint64_t ms100 = (acc[i] * 100000 / 256 + (tps * frames) / 2) / (tps * frames);
            uint64_t pc10 = tot ? (acc[i] * 1000 + tot / 2) / tot : 0;
            printf("  %-20s ", names[i]);
            hundredths(ms100, 7);
            printf("  %2lu.%lu%%\n", (unsigned long)(pc10 / 10), (unsigned long)(pc10 % 10));
        }
}
