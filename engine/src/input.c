/* keyboard state with GameMaker semantics */
#include "gm.h"
#include "plat.h"

static uint8_t cur[256], prev[256], suppress[256], sim[256], simval[256];
int g_last_key;
static uint8_t script_frame_keys[256];   /* held by the input script (0 / 1) */

/* scripted input for automated testing: lines "frame key state" */
typedef struct ScriptEv { uint32_t frame; int key, down; } ScriptEv;
static ScriptEv *sev;
static int nsev, psev;
/* "frame key state": what sscanf(line, "%u %31s %d") reads, without scanf (which brings the C
 * library's floating point code into the program) */
static int parse_event(const char *p, unsigned *fr, char *k, int *d) {
    char *e;
    int n = 0;
    *fr = (unsigned)strtoul(p, &e, 10);
    if (e == p) return 0;
    p = e;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
    while (*p && *p != ' ' && !(*p >= '\t' && *p <= '\r') && n < 31) k[n++] = *p++;
    k[n] = 0;
    if (!n) return 0;
    *d = (int)strtol(p, &e, 10);
    return e != p;
}
void input_load_script(const char *path) {
    FILE *f = fopen(path, "r");
    char line[128];
    int cap = 0;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        unsigned fr;
        char k[32];
        int d, key = 0;
        if (line[0] == '#' || !parse_event(line, &fr, k, &d)) continue;
        if (!strcmp(k, "left")) key = 37; else if (!strcmp(k, "up")) key = 38;
        else if (!strcmp(k, "right")) key = 39; else if (!strcmp(k, "down")) key = 40;
        else if (!strcmp(k, "enter")) key = 13; else if (!strcmp(k, "shift")) key = 16;
        else if (!strcmp(k, "ctrl")) key = 17; else if (!strcmp(k, "esc")) key = 27;
        else if (!strcmp(k, "space")) key = 32;
        else if (strlen(k) == 1) key = (k[0] >= 'a' && k[0] <= 'z') ? k[0] - 32 : k[0];
        else key = atoi(k);
        if (nsev == cap) { cap = cap ? cap * 2 : 64; sev = (ScriptEv *)xrealloc(sev, sizeof(ScriptEv) * cap); }
        sev[nsev].frame = fr;
        sev[nsev].key = key & 255;
        sev[nsev].down = d;
        nsev++;
    }
    fclose(f);
}

void input_frame(void) {
    int k;
    memcpy(prev, cur, sizeof cur);
    while (psev < nsev && sev[psev].frame <= g_frame) {
        script_frame_keys[sev[psev].key] = sev[psev].down != 0;
        psev++;
    }
    {
        /* where the keys of a word are not held, scripted, simulated or suppressed (nearly every word) they end up 0
         * with nothing else changed: such words go at once (the loop over single keys took ~1 ms a frame on a 386).
         * A word is the machine's: 4 keys on a 386, 8 on a 64-bit PC; key 0 is no key (cur[0] is never written). */
        typedef unsigned long KWord;
        typedef struct { KWord w; } __attribute__((may_alias, packed)) KW;
        const uint8_t *vk = plat_keys();
        for (k = 0; k < 256; k += (int)sizeof(KWord)) {
            int j;
            if (!(((const KW *)(vk + k))->w | ((const KW *)(script_frame_keys + k))->w | ((const KW *)(sim + k))->w |
                  ((const KW *)(suppress + k))->w)) {
                if (k) ((KW *)(cur + k))->w = 0;
                else for (j = 1; j < (int)sizeof(KWord); j++) cur[j] = 0;
                continue;
            }
            for (j = k ? k : 1; j < k + (int)sizeof(KWord); j++) {
                int d = vk[j] || script_frame_keys[j];
                if (sim[j]) d = simval[j];
                if (suppress[j]) {
                    if (!d) suppress[j] = 0;
                    d = 0;
                }
                if (d && !cur[j]) g_last_key = j;
                cur[j] = (uint8_t)d;
            }
        }
    }
    /* generic shift / control / alt */
    cur[16] = cur[16] || cur[160] || cur[161];
    cur[17] = cur[17] || cur[162] || cur[163];
    cur[18] = cur[18] || cur[164] || cur[165];
}

/* "any key" tests over keys 8..255: mostly nothing is held, so whole words are skipped */
static int any_set(const uint8_t *a, const uint8_t *notin) {
    int i, j;
    for (i = 8; i < 256; i += 4) {
        uint32_t w;
        memcpy(&w, a + i, 4);
        if (!w) continue;
        for (j = i; j < i + 4; j++)
            if (a[j] && !(notin && notin[j])) return 1;
    }
    return 0;
}
int key_down(int k) {
    if (k == 1) return any_set(cur, NULL);
    if (k == 0) return !any_set(cur, NULL);
    return k > 0 && k < 256 && cur[k];
}
int key_pressed(int k) {
    if (k == 1) return any_set(cur, prev);
    return k > 0 && k < 256 && cur[k] && !prev[k];
}
int key_released(int k) {
    if (k == 1) return any_set(prev, cur);
    return k > 0 && k < 256 && !cur[k] && prev[k];
}
/* ignore every key that is held right now until it is released (after the F1 menu) */
void input_suppress_held(void) {
    int k;
    for (k = 1; k < 256; k++)
        if (plat_key(k)) suppress[k] = 1;
}
void input_clear(int k) {
    if (k <= 0 || k >= 256) return;
    if (cur[k]) suppress[k] = 1;
    cur[k] = 0;
    prev[k] = 0;
}
void input_sim(int k, int down) {
    if (k <= 0 || k >= 256) return;
    cur[k] = (uint8_t)down;
    if (down) g_last_key = k;
}
