/* -prof: exclusive-time profiler (experimental build).  Each category gets only the time spent
 * while it is the innermost one, so nested drawing inside Draw-event scripts is counted apart. */
#ifndef PROF_H
#define PROF_H
enum { P_OTHER, P_STEP, P_DRAWEV, P_DRAWMISC, P_BG, P_TCACHE, P_TILE, P_BLIT, P_TEXT, P_FILL, P_FLUSH,
       P_PRESENT, P_CLEAR, P_LIST, P_SPRSETUP, P_GFXLOAD, P_ANIM, P_PURGE, P_AUDIO, P_INPUT, P_INST, P_SURF, P_ADECODE, P_ADMA,
       P_SEV, P_SMOT, P_SOUT, P_SCOL, P_FFMAKE, P_FFWALK, P_PLATE, P_PROF, P_N };
extern int g_prof;
void prof_push(int cat);
void prof_pop(void);
void prof_reset(void);
void prof_report(unsigned frames);
#define PROF_PUSH(c) do { if (g_prof) prof_push(c); } while (0)
#define PROF_POP() do { if (g_prof) prof_pop(); } while (0)
#endif
