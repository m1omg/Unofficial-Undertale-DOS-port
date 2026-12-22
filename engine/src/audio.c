/* Software mixer: 8-bit PCM effects + IMA ADPCM music streams.  Runs in the main loop. */
#include "gm.h"
#include "plat.h"
#include "prof.h"
#include <unistd.h>
#include <sys/types.h>
#include <fcntl.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif

#define MAXV 24
#define SND_BASE 100000
#define BLOCK_BYTES 1024
#define BLOCK_SAMPLES 2041

typedef struct Voice {
    int active, snd, id, loop, paused, prio;
    double gain, gtarget, gstep;
    int gframes;
    double pitch;
    uint32_t idx, frac;
    int stream;
    /* stream state: the decoded block lives in vblk[slot], allocated only for slots that play
     * music (24 slots x 4 KB inline cost 100 KB, of which sound effects never used a byte) */
    int16_t *blk;
    int blk_no;          /* currently decoded block, -1 none */
    uint32_t serial;
    int alt;             /* a stream read from a file at another rate (1 + its index in alt_def), chosen when it starts */
    /* audio_mix: the last chunk's volume and step and the bits they were made of (c_ok 0: none yet) */
    int c_ok, c_vol;
    uint32_t c_step, c_rate, c_out, c_astep;
    uint64_t c_g, c_sg, c_mv, c_p;
    uint32_t c_sv;
} Voice;

unsigned long g_mix_out, g_mix_sfx, g_mix_stream, g_mix_decoded, g_mix_chunks;   /* -prof counters */
static Voice V[MAXV];
static int16_t *vblk[MAXV];
static int next_id = SND_BASE;
static uint32_t vserial;
int g_audio_rate = 22050;
static int out_stereo = 1;
static FILE *mus_file;
static DFile *sfx_file;      /* SFX.DAT (dfile.c) */
/* MUSIC.DAT (95 MB) through one DOS handle per stream.  DOS finds the cluster of a file position by walking the FAT
 * chain - forward from the handle's last cluster, or from the file's start for a position before it.  Two streams
 * read through one handle (a room's music next to the last one's, the settings screen) made every read a walk from
 * the start: ~46 FAT sectors on a 335 MB FAT16 disk without a disk cache, 0.45 s a 4 KB read on the rig (386DX-40,
 * PIO IDE, FreeDOS), several such reads a frame.  With a handle of its own each stream reads forward.  The same
 * bytes are read. */
#define MUS_FDS 5
#define M11_FDS 3
static char mus_path[300];
typedef struct { int fd, snd; uint32_t pos, lru; } MusFd;   /* fd -1: not opened yet, 0: could not open */
static MusFd mus_fds[MUS_FDS];   /* MUSIC.DAT's handles (each file of other rates has its own, below) */
static uint32_t mus_fd_clock;
/* The songs at lower rates: MUSIC11.DAT (conv/mus11.py) at 11025 Hz, MUSIC8.DAT and MUSIC16.DAT (conv/musrate.py, the
 * same recipe) at 8000 and 16000 Hz.  A song started while the output runs at a file's rate reads that file (less
 * decoding than the 22050 Hz stream, whose samples the mixer would skip, and filtered instead of aliased); below
 * 11025 Hz without a file of its own, MUSIC11.DAT as before.  Per sound, only when its name matches the game's.
 * Without the files nothing changes.  MUSIC11.DAT's first handle is opened at the start as before, the others' when
 * their first song starts (a DOS handle each only when used). */
#define NALT 3
static const struct { const char *file, *magic; uint32_t rate; } alt_def[NALT] = {
    {"MUSIC11.DAT", "UTMUS11", 11025}, {"MUSIC8.DAT", "UTMUS08", 8000}, {"MUSIC16.DAT", "UTMUS16", 16000}};
struct M11 { uint32_t offset, length, samples; };
static struct AltMus { char path[300]; struct M11 *t; int ok; MusFd fds[M11_FDS]; } alt_mus[NALT];
#define V_RATE(v, sd) ((v)->alt ? alt_def[(v)->alt - 1].rate : (sd)->rate)
#define V_SAMPLES(v, sd) ((v)->alt ? alt_mus[(v)->alt - 1].t[(v)->snd].samples : (sd)->samples)
#define V_LENGTH(v, sd) ((v)->alt ? alt_mus[(v)->alt - 1].t[(v)->snd].length : (sd)->length)
/* The effects at those rates (conv/sfxrate.py: SFX11.DAT, SFX8.DAT, SFX16.DAT, from the same embedded sounds the same
 * way as SFX.DAT, filtered by the resampler).  An effect loaded while the output runs at a file's rate is read from it;
 * its voice still counts SFX.DAT's samples (position, end, loops, what the game asks: all as before), the mixer only
 * takes the samples it plays from the filtered copy at the same time.  A file's handle is opened when first used. */
static const struct { const char *file, *magic; uint32_t rate; } salt_def[NALT] = {
    {"SFX11.DAT", "UTSFX11", 11025}, {"SFX8.DAT", "UTSFX08", 8000}, {"SFX16.DAT", "UTSFX16", 16000}};
static struct AltSfx { char path[300]; uint32_t *t; DFile *f; int ok; } alt_sfx[NALT];   /* t: offset, length a sound */
static uint32_t *sfx_size;   /* the bytes of each loaded effect */
static uint16_t *sfx_arate;  /* the rate of its samples when read from an AltSfx file; 0: SFX.DAT's own */
/* The handle (of a file's pool, whose first handle is always open) for a read of stream snd at file offset off: its
 * own one while that reads forward; for a new stream (or a loop back) the idle handle that last read nearest below
 * off, so DOS walks the chain from there (a stream's first read used to walk from the file's start: 0.84 s on the
 * rig for a song near the end).  A handle read by another stream within the last 32 reads stays with it.  A handle
 * that cannot be opened (FILES=) leaves the stream on the first one. */
static int pool_fd(MusFd *fds, int nfd, const char *path, int snd, uint32_t off) {
    int i, best = -1, lru = -1;
    for (i = 0; i < nfd; i++)
        if (fds[i].fd > 0 && fds[i].snd == snd && fds[i].pos <= off) { best = i; goto take; }
    for (i = 0; i < nfd; i++) {
        if (fds[i].fd == 0) continue;
        if (fds[i].fd > 0 && fds[i].snd >= 0 && fds[i].snd != snd && mus_fd_clock - fds[i].lru < 32) continue;
        if (fds[i].fd < 0) {                            /* not opened yet: preferred to replacing one */
            if (lru < 0 || fds[lru].fd > 0) lru = i;
            continue;
        }
        if (fds[i].pos <= off && (best < 0 || fds[i].pos > fds[best].pos)) best = i;
        if (lru < 0 || (fds[lru].fd > 0 && fds[i].lru < fds[lru].lru)) lru = i;
    }
    if (best < 0) best = lru;
    if (best < 0) best = 0;                             /* every handle busy: share the first */
    if (fds[best].fd < 0) {
        fds[best].fd = open(path, O_RDONLY | O_BINARY);
        fds[best].pos = 0;
        if (fds[best].fd <= 0) { fds[best].fd = 0; best = 0; }
    }
take:
    fds[best].snd = snd;
    fds[best].lru = ++mus_fd_clock;
    return best;
}
/* the pool of file (0 MUSIC.DAT, k the k-th of alt_def) and the handle for the read; NULL without the file */
static MusFd *mus_fd(int snd, int file, uint32_t off) {
    int i;
    if (file) {
        struct AltMus *a = &alt_mus[file - 1];
        return a->ok ? &a->fds[pool_fd(a->fds, M11_FDS, a->path, snd, off)] : NULL;
    }
    if (!mus_fds[0].fd) {
        if (!mus_file) return NULL;
        mus_fds[0].fd = fileno(mus_file);
        mus_fds[0].snd = -1;
        for (i = 1; i < MUS_FDS; i++) { mus_fds[i].fd = -1; mus_fds[i].snd = -1; }
    }
    return &mus_fds[pool_fd(mus_fds, MUS_FDS, mus_path, snd, off)];
}
static size_t sfx_mem, sfx_budget = 2 * 1024 * 1024;
size_t audio_mem_used(void) { return sfx_mem; }    /* (debug summary) */
static uint32_t sfx_clock;
static uint32_t *sfx_lru;
static int audio_ok;
static int nvoices = MAXV;
double g_master_volume = 1.0;

static const int ima_index[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
static const int ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};

void audio_set_budget(size_t b) { sfx_budget = b; }
/* main.c mem_guard: the budget down by what the guard had the cache give back (not below 256 KB) */
void audio_lower_budget(size_t by) {
    size_t floor = 256u * 1024;
    sfx_budget = sfx_budget > floor + by ? sfx_budget - by : (sfx_budget > floor ? floor : sfx_budget);
}
/* the output format changed at runtime (settings menu); fades in flight are counted in
 * 256-frame chunks, so rescale them to keep their duration */
static double *asset_gstep, *asset_gtarget;   /* [min(G.nsnd, 2048)], from audio_init */
static int *asset_gframes;
static int nasset;
/* sound assets with a gain fade in progress: the mixer used to scan all ~500 sounds for
 * every 256-sample chunk, which on a 386 cost more than the mixing itself */
static short *afade;
static int nafade;
static void afade_add(int id) {
    int j;
    for (j = 0; j < nafade; j++)
        if (afade[j] == id) return;
    afade[nafade++] = (short)id;
}
size_t audio_release(size_t bytes);
void audio_set_output(int rate, int stereo) {
    int i;
    if (rate != g_audio_rate && g_audio_rate > 0) {
        for (i = 0; i < MAXV; i++)
            if (V[i].gframes > 0) {
                int f = (int)((double)V[i].gframes * rate / g_audio_rate);
                if (f < 1) f = 1;
                V[i].gstep = (V[i].gtarget - V[i].gain) / f;
                V[i].gframes = f;
            }
        for (i = 0; i < nasset; i++)
            if (asset_gframes[i] > 0) {
                int f = (int)((double)asset_gframes[i] * rate / g_audio_rate);
                if (f < 1) f = 1;
                asset_gstep[i] = (asset_gtarget[i] - G.snd[i].gain) / f;
                asset_gframes[i] = f;
            }
    }
    if (rate != g_audio_rate && sfx_size) {
        /* (effects not playing are dropped, to be read again at the new rate - from its file, if there is one) */
        g_audio_rate = rate;
        audio_release((size_t)-1);
    }
    g_audio_rate = rate;
    out_stereo = stereo;
}
/* a file of songs at another rate (alt_def[k]): its table, for the sounds whose names match the game's */
static void alt_load(int k) {
    struct AltMus *a = &alt_mus[k];
    FILE *f;
    uint8_t hdr[12];
    uint32_t n, i, *t;
    sprintf(a->path, "%s%s", g_data_dir, alt_def[k].file);
    f = fopen(a->path, "rb");
    if (f && fread(hdr, 1, 12, f) == 12 && !memcmp(hdr, alt_def[k].magic, 8) && (memcpy(&n, hdr + 8, 4), n == (uint32_t)G.nsnd)) {
        t = (uint32_t *)xmalloc(16 * n + 4);
        if (fread(t, 16, n, f) == n) {
            a->t = (struct M11 *)xcalloc(n + 1, sizeof(struct M11));
            for (i = 0; i < n; i++) {
                const GMStr *nm = G.snd[i].name;
                uint32_t h = 0x811C9DC5u;
                int j;
                for (j = 0; nm && j < nm->len; j++) h = (h ^ (uint8_t)nm->s[j]) * 0x01000193u;
                if (!h) h = 1;
                if (G.snd[i].kind != 2 || t[4 * i + 3] != h || !t[4 * i + 2] || !G.snd[i].rate) continue;
                a->t[i].offset = t[4 * i];
                a->t[i].length = t[4 * i + 1];
                /* at most the 22050 Hz stream's length at this rate: the song ends and loops where it did (one stream
                 * of MUSIC11.DAT came out 112 samples longer); for MUSIC11.DAT the half, as before */
                {
                    uint32_t cap = k == 0 ? (G.snd[i].samples + 1) / 2
                                          : (uint32_t)(((uint64_t)G.snd[i].samples * alt_def[k].rate + G.snd[i].rate - 1) / G.snd[i].rate);
                    a->t[i].samples = t[4 * i + 2] < cap ? t[4 * i + 2] : cap;
                }
                a->ok = 1;
            }
        }
        free(t);
    }
    if (f) fclose(f);
    {
        int j;
        for (j = 0; j < M11_FDS; j++) { a->fds[j].fd = -1; a->fds[j].snd = -1; }
    }
    if (a->ok && k == 0) {        /* (MUSIC11.DAT: its first handle stays open, the pool's last resort, as before) */
        a->fds[0].fd = open(a->path, O_RDONLY | O_BINARY);
        if (a->fds[0].fd <= 0) a->ok = 0;
    }
}
/* a file of effects at another rate (salt_def[k]): its table, for the effects whose names and sizes match */
static void salt_load(int k) {
    struct AltSfx *a = &alt_sfx[k];
    FILE *f;
    uint8_t hdr[12];
    uint32_t n, i, *t;
    sprintf(a->path, "%s%s", g_data_dir, salt_def[k].file);
    f = fopen(a->path, "rb");
    if (f && fread(hdr, 1, 12, f) == 12 && !memcmp(hdr, salt_def[k].magic, 8) && (memcpy(&n, hdr + 8, 4), n == (uint32_t)G.nsnd)) {
        t = (uint32_t *)xmalloc(16 * n + 4);
        if (fread(t, 16, n, f) == n) {
            a->t = (uint32_t *)xcalloc(2 * n + 2, sizeof(uint32_t));
            for (i = 0; i < n; i++) {
                const GMStr *nm = G.snd[i].name;
                uint32_t h = 0x811C9DC5u;
                int j;
                for (j = 0; nm && j < nm->len; j++) h = (h ^ (uint8_t)nm->s[j]) * 0x01000193u;
                if (!h) h = 1;
                if (G.snd[i].kind != 1 || t[4 * i + 3] != h || !t[4 * i + 1] || t[4 * i + 2] != G.snd[i].length ||
                    G.snd[i].rate != 22050) continue;
                a->t[2 * i] = t[4 * i];
                a->t[2 * i + 1] = t[4 * i + 1];
                a->ok = 1;
            }
        }
        free(t);
    }
    if (f) fclose(f);
}
/* the file's first handle, opened with its first song (0: the file can't be used) */
static int alt_ready(int k) {
    struct AltMus *a = &alt_mus[k];
    if (!a->ok) return 0;
    if (a->fds[0].fd < 0) {
        a->fds[0].fd = open(a->path, O_RDONLY | O_BINARY);
        a->fds[0].snd = -1;
        if (a->fds[0].fd <= 0) { a->fds[0].fd = 0; a->ok = 0; }
    }
    return a->ok;
}
/* which file a song started now reads: 1 + its index in alt_def, 0 MUSIC.DAT */
static int alt_pick(int snd) {
    int k;
    for (k = 0; k < NALT; k++)
        if ((uint32_t)g_audio_rate == alt_def[k].rate && alt_mus[k].ok && alt_mus[k].t[snd].samples && alt_ready(k)) return k + 1;
    if (g_audio_rate <= 11025 && alt_mus[0].ok && alt_mus[0].t[snd].samples) return 1;   /* (as before) */
    return 0;
}
void audio_init(int rate, int stereo) {
    char path[300];
    g_audio_rate = rate;
    out_stereo = stereo;
    sprintf(path, "%sSFX.DAT", g_data_dir);
    sfx_file = df_open(path, 1);
    sprintf(path, "%sMUSIC.DAT", g_data_dir);
    mus_file = fopen(path, "rb");
    strcpy(mus_path, path);
    {
        int k;
        for (k = 0; k < NALT; k++) alt_load(k);
        for (k = 0; k < NALT; k++) salt_load(k);
    }
    sfx_size = (uint32_t *)xcalloc(G.nsnd + 1, sizeof(uint32_t));
    sfx_arate = (uint16_t *)xcalloc(G.nsnd + 1, sizeof(uint16_t));
    /* music is read with lseek/read on the descriptor in 8 KB pieces (mus_block): DJGPP's
     * unbuffered stdio would read byte by byte, a buffered one copies everything twice */
    sfx_lru = (uint32_t *)xcalloc(G.nsnd + 1, sizeof(uint32_t));
    nasset = G.nsnd < 2048 ? G.nsnd : 2048;
    asset_gstep = (double *)xcalloc(nasset + 1, sizeof(double));
    asset_gtarget = (double *)xcalloc(nasset + 1, sizeof(double));
    asset_gframes = (int *)xcalloc(nasset + 1, sizeof(int));
    afade = (short *)xcalloc(nasset + 1, sizeof(short));
    audio_ok = 1;
}

/* the least recently used sound effect that is not playing out of the cache; the bytes freed (0: none) */
static size_t sfx_evict_one(void) {
    int i, j, best = -1;
    uint32_t bl = 0xFFFFFFFFu;
    for (i = 0; i < G.nsnd; i++) {
        int busy = 0;
        if (!G.snd[i].data) continue;
        for (j = 0; j < MAXV; j++) if (V[j].active && V[j].snd == i) busy = 1;
        if (!busy && sfx_lru[i] < bl) { bl = sfx_lru[i]; best = i; }
    }
    if (best < 0) return 0;
    free(G.snd[best].data);
    G.snd[best].data = NULL;
    sfx_mem -= sfx_size[best];
    return sfx_size[best];
}
/* main.c mem_guard: give back at least `bytes` of sound effects not playing; what was freed */
size_t audio_release(size_t bytes) {
    size_t done = 0, n;
    if (!sfx_lru) return 0;
    while (done < bytes && (n = sfx_evict_one()) > 0) done += n;
    return done;
}
static void sfx_evict(size_t need) {
    while (sfx_mem + need > sfx_budget && sfx_evict_one()) {}
}

/* the AltSfx file an effect loaded now is read from (its index), -1: SFX.DAT */
static int sfx_alt_pick(int s) {
    int k;
    for (k = 0; k < NALT; k++) {
        struct AltSfx *a = &alt_sfx[k];
        if ((uint32_t)g_audio_rate != salt_def[k].rate || !a->ok || !a->t[2 * s + 1]) continue;
        if (!a->f) {
            a->f = df_open(a->path, 1);
            if (!a->f) { a->ok = 0; continue; }
        }
        return k;
    }
    return -1;
}
static int load_sfx(int s) {
    Sound *sd = &G.snd[s];
    uint32_t off = sd->offset, len = sd->length;
    DFile *f = sfx_file;
    int k;
    if (sd->data) return 1;
    if (!sfx_file || !sd->length) return 0;
    k = sfx_alt_pick(s);
    if (k >= 0) { off = alt_sfx[k].t[2 * s]; len = alt_sfx[k].t[2 * s + 1]; f = alt_sfx[k].f; }
    sfx_evict(len);
    sd->data = (int8_t *)xmalloc(len);
    {
        uint32_t t0 = plat_time_ms();
        if (df_read(f, off, sd->data, len) != len) { free(sd->data); sd->data = NULL; return 0; }
        g_io[2].n++; g_io[2].bytes += len; g_io[2].ms += plat_time_ms() - t0;
    }
    sfx_size[s] = len;
    sfx_arate[s] = (uint16_t)(k >= 0 ? salt_def[k].rate : 0);
    sfx_mem += len;
    audio_pump();
    return 1;
}

/* IMA ADPCM step tables folded per (index, nibble) into one word: the signed difference times 2048 plus the next
 * index's row offset (index * 16, below 2048).  e >> 11 is the difference (|diff| <= 61438: no overflow), e & 2047
 * the row of the next nibble: one table load a nibble (two tables cost a 386 ~70 clocks a sample with the clamps) */
static int32_t adpcm_tab[89 * 16];
static int adpcm_ready;
static void adpcm_tables(void) {
    int index, nib;
    for (index = 0; index < 89; index++)
        for (nib = 0; nib < 16; nib++) {
            int step = ima_step[index], diff = step >> 3, ni = index + ima_index[nib];
            if (nib & 4) diff += step;
            if (nib & 2) diff += step >> 1;
            if (nib & 1) diff += step >> 2;
            if (nib & 8) diff = -diff;
            ni = ni < 0 ? 0 : ni > 88 ? 88 : ni;
            adpcm_tab[index * 16 + nib] = diff * 2048 + ni * 16;
        }
    adpcm_ready = 1;
}
/* music read-ahead: a few slots of RA_BLOCKS consecutive blocks, so a playing stream costs
 * one DOS read per RA_BLOCKS blocks (~1.5 s at 22 kHz, ~3 s at 11 kHz) instead of one per block.  (6.30: 16, was 8.
 * A read's cost on a 386 with an early IDE disk is mostly its head move and the DOS call, not the bytes - the rig
 * measured up to ~90 ms when other files had been read in between - so half as many reads are half as many of those
 * small pauses; the slots are allocated only for the streams that play) */
#define RA_SLOTS 4
#define RA_BLOCKS 16
/* the last Flowey fight with the reduced picture (ffast.c): its drawn frames load graphics between two music
 * reads, and on the 386DX-40 (8 MB: 4 blocks a read) such a read then took about 90 ms; 16 blocks a read there */
#define RA_BLOCKS_FIGHT 16
static struct { int snd; uint32_t first, bytes, lru, cap; uint8_t *data; } ra[RA_SLOTS];
static uint32_t ra_blocks = RA_BLOCKS;   /* half when memory is short (8 KB less per stream slot) */
static uint32_t ra_clock;
static int ra_init;
/* the bytes of block bno of sound snd - exactly what fread(1024) at that offset returned before;
 * sets *n to how many are valid, or returns NULL */
static const uint8_t *mus_block(int snd, int file, uint32_t bno, uint32_t nblocks, int *n) {
    Sound *sd = &G.snd[snd];
    uint32_t off, base = file ? alt_mus[file - 1].t[snd].offset : sd->offset;
    int i, key = snd * 4 + file;     /* the read-ahead slots hold (sound, file) */
    if (!ra_init) {
        if (sfx_budget < 1024u * 1024) ra_blocks = RA_BLOCKS / 2;
        for (i = 0; i < RA_SLOTS; i++) ra[i].snd = -1;
        ra_init = 1;
    }
    for (i = 0; i < RA_SLOTS; i++)
        if (ra[i].snd == key && bno >= ra[i].first && (bno - ra[i].first) * BLOCK_BYTES < ra[i].bytes) break;
    if (i == RA_SLOTS) {
        int best = 0;
        uint32_t want;
        for (i = 1; i < RA_SLOTS; i++)
            if (ra[i].lru < ra[best].lru) best = i;
        i = best;
        {
            extern int g_ffast_on;
            uint32_t nb = g_ffast_on ? RA_BLOCKS_FIGHT : ra_blocks;
            want = nblocks - bno < nb ? nblocks - bno : nb;
            if (ra[i].cap < nb) { ra[i].data = (uint8_t *)xrealloc(ra[i].data, nb * BLOCK_BYTES); ra[i].cap = nb; }
        }
        {
            uint32_t off = base + bno * BLOCK_BYTES;
            MusFd *h = mus_fd(snd, file, off);
            int fd = h ? h->fd : -1, got = -1;
            uint32_t t0 = plat_time_ms();
            if (fd > 0 && lseek(fd, (off_t)off, SEEK_SET) >= 0)
                got = (int)read(fd, ra[i].data, want * BLOCK_BYTES);
            ra[i].bytes = got > 0 ? (uint32_t)got : 0;
            if (h) h->pos = got > 0 ? off + (uint32_t)got : off;
            g_io[3].n++; g_io[3].bytes += ra[i].bytes; g_io[3].ms += plat_time_ms() - t0;
        }
        ra[i].snd = key;
        ra[i].first = bno;
    }
    ra[i].lru = ++ra_clock;
    off = (bno - ra[i].first) * BLOCK_BYTES;
    if (off >= ra[i].bytes) return NULL;
    *n = (int)(ra[i].bytes - off < BLOCK_BYTES ? ra[i].bytes - off : BLOCK_BYTES);
    return ra[i].data + off;
}
static void decode_block_body(Voice *v, int bno);
static void decode_block(Voice *v, int bno) {
    PROF_PUSH(P_ADECODE);
    decode_block_body(v, bno);
    PROF_POP();
}
/* bytes 4..1023 of a block: 2 x 1020 = 2040 samples after the header's one, every one stored.  The clamp to
 * [-32768, 32767] is one unsigned compare (the same values).  A function of its own: in decode_block_body, next to its
 * 1 KB buffer and the read-ahead, a 386 kept the output pointer on the stack (a load each byte); here every variable
 * has a register (rig profile: the decoder was 5.6% of a Snowdin frame). */
static __attribute__((noinline)) void adpcm_run(const uint8_t *p, int16_t *o, int pred, const int32_t *row) {
    const uint8_t *end = p + (BLOCK_BYTES - 4);
#if defined(__DJGPP__) && !defined(ADPCM_C)
    /* The DOS program: the loop below in 386 code.  GCC kept the source on the stack and took three jumps a byte in
     * the usual case (no clamp) - a taken jump is ~10 clocks on a 386; here one (the loop's).  esi the bytes, edi the
     * samples, ebx the predictor, edx the table row (a pointer; the entry's low 11 bits are the next row's index), eax the
     * byte, ecx the entry; the clamps out of line.  Checked against the C (ADPCM_C) on 200,000 random blocks, clamps
     * included (scratch adpcmtest). */
    __asm__ volatile (
        "0:\n\t"
        "movzbl (%%esi),%%eax\n\t"
        "incl %%esi\n\t"
        "movl %%eax,%%ecx\n\t"
        "andl $15,%%ecx\n\t"
        "movl (%%edx,%%ecx,4),%%ecx\n\t"          /* e = row[b & 15] */
        "movl %%ecx,%%edx\n\t"
        "andl $2047,%%edx\n\t"                    /* the next row */
        "sarl $11,%%ecx\n\t"
        "addl %%ecx,%%ebx\n\t"                    /* pred += e >> 11 */
        "leal 32768(%%ebx),%%ecx\n\t"
        "cmpl $65535,%%ecx\n\t"
        "ja 3f\n"
        "1:\n\t"
        "leal %c[tab](,%%edx,4),%%edx\n\t"
        "movw %%bx,(%%edi)\n\t"
        "shrl $4,%%eax\n\t"
        "movl (%%edx,%%eax,4),%%ecx\n\t"          /* e = row[b >> 4] */
        "movl %%ecx,%%edx\n\t"
        "andl $2047,%%edx\n\t"
        "sarl $11,%%ecx\n\t"
        "addl %%ecx,%%ebx\n\t"
        "leal 32768(%%ebx),%%ecx\n\t"
        "cmpl $65535,%%ecx\n\t"
        "ja 5f\n"
        "2:\n\t"
        "leal %c[tab](,%%edx,4),%%edx\n\t"
        "movw %%bx,2(%%edi)\n\t"
        "addl $4,%%edi\n\t"
        "cmpl %[end],%%esi\n\t"
        "jne 0b\n\t"
        "jmp 9f\n"
        "3:\n\t"                                    /* the clamps: pred < 0 ? -32768 : 32767 */
        "testl %%ebx,%%ebx\n\t"
        "movl $32767,%%ebx\n\t"
        "jns 1b\n\t"
        "movl $-32768,%%ebx\n\t"
        "jmp 1b\n"
        "5:\n\t"
        "testl %%ebx,%%ebx\n\t"
        "movl $32767,%%ebx\n\t"
        "jns 2b\n\t"
        "movl $-32768,%%ebx\n\t"
        "jmp 2b\n"
        "9:"
        : "+S"(p), "+D"(o), "+b"(pred), "+d"(row)
        : [end] "m"(end), [tab] "i"(adpcm_tab)
        : "eax", "ecx", "cc", "memory");
#else
    do {
        int b = *p++;
        int32_t e = row[b & 15];
        pred += e >> 11;
        if ((uint32_t)(pred + 32768) > 65535u) pred = pred < 0 ? -32768 : 32767;
        row = adpcm_tab + (e & 2047);
        o[0] = (int16_t)pred;
        e = row[b >> 4];
        pred += e >> 11;
        if ((uint32_t)(pred + 32768) > 65535u) pred = pred < 0 ? -32768 : 32767;
        row = adpcm_tab + (e & 2047);
        o[1] = (int16_t)pred;
        o += 2;
    } while (p != end);
#endif
}
static void decode_block_body(Voice *v, int bno) {
    Sound *sd = &G.snd[v->snd];
    uint8_t buf[BLOCK_BYTES];
    const uint8_t *in;
    int pred, index, n;
    uint32_t nblocks = (V_LENGTH(v, sd) + BLOCK_BYTES - 1) / BLOCK_BYTES;
    v->blk_no = bno;
    if (!mus_file || bno < 0 || (uint32_t)bno >= nblocks) { memset(v->blk, 0, sizeof(int16_t) * BLOCK_SAMPLES); return; }
    {
        const uint8_t *src = mus_block(v->snd, v->alt, (uint32_t)bno, nblocks, &n);
        if (!src || n < 4) { memset(v->blk, 0, sizeof(int16_t) * BLOCK_SAMPLES); return; }
        if (n == BLOCK_BYTES) in = src;               /* (a whole block: decoded where the read-ahead holds it) */
        else {
            memcpy(buf, src, n);
            memset(buf + n, 0, BLOCK_BYTES - n);      /* a short last block decodes zero bytes */
            in = buf;
        }
    }
    if (!adpcm_ready) adpcm_tables();
    g_mix_decoded += BLOCK_SAMPLES;
    pred = (int16_t)(in[0] | (in[1] << 8));
    index = in[2];
    if (index > 88) index = 88;
    v->blk[0] = (int16_t)pred;
    adpcm_run(in + 4, v->blk + 1, pred, adpcm_tab + index * 16);
}

static Voice *find_voice(int id) {
    int i;
    for (i = 0; i < MAXV; i++) if (V[i].active && V[i].id == id) return &V[i];
    return NULL;
}

int audio_play(int snd, int prio, int loop) {
    int i, best = -1;
    Voice *v;
    Sound *sd;
    if (!audio_ok || snd < 0 || snd >= G.nsnd) return -1;
    sd = &G.snd[snd];
    if (sd->kind == 0) return -1;
    /* Muted effects still run their full timeline. Nothing needs their
     * PCM bytes until mixing starts (including after a sound toggle). */
    if (sd->kind == 1 && !sd->data) {
        if (!sfx_file || !sd->length) return -1;
        if (plat_sound_active() && !load_sfx(snd)) return -1;
    }
    for (i = 0; i < nvoices; i++) if (!V[i].active) { best = i; break; }
    if (best < 0) {
        /* steal lowest priority, oldest */
        for (i = 0; i < nvoices; i++)
            if (V[i].prio <= prio && (best < 0 || V[i].prio < V[best].prio ||
                                      (V[i].prio == V[best].prio && V[i].serial < V[best].serial))) best = i;
        if (best < 0) return -1;
    }
    v = &V[best];
    memset(v, 0, sizeof(*v));
    v->active = 1;
    v->snd = snd;
    v->id = next_id++;
    v->loop = loop;
    v->prio = prio;
    v->gain = 1;
    v->gtarget = 1;
    v->pitch = 1;
    v->stream = sd->kind == 2;
    v->alt = v->stream ? alt_pick(snd) : 0;
    if (v->stream) {
        if (!vblk[best]) vblk[best] = (int16_t *)xmalloc(sizeof(int16_t) * BLOCK_SAMPLES);
        v->blk = vblk[best];
    } else if (vblk[best]) {
        free(vblk[best]);
        vblk[best] = NULL;
    }
    v->blk_no = -1;
    v->serial = ++vserial;
    sfx_lru[snd] = ++sfx_clock;
    dbg("[audio] frame %u play %s (kind %d, rate %u, samples %u, loop %d) -> id %d", (unsigned)g_frame, sd->name->s, sd->kind, sd->rate, sd->samples, loop, v->id);
    return v->id;
}

static int match(Voice *v, int id) { return v->active && (id < SND_BASE ? v->snd == id : v->id == id); }

void audio_stop(int id) {
    int i;
    for (i = 0; i < MAXV; i++) if (match(&V[i], id)) V[i].active = 0;
}
void audio_stop_all(void) {
    int i;
    for (i = 0; i < MAXV; i++) V[i].active = 0;
}
int audio_is_playing(int id) {
    int i;
    for (i = 0; i < MAXV; i++) if (match(&V[i], id)) return 1;
    return 0;
}
void audio_pause(int id, int p) {
    int i;
    for (i = 0; i < MAXV; i++) if (match(&V[i], id)) V[i].paused = p;
}
void audio_pause_all(int p) {
    int i;
    for (i = 0; i < MAXV; i++) if (V[i].active) V[i].paused = p;
}
static void set_fade(double *cur, double *target, double *step, int *frames, double vol, double ms) {
    int fr = (int)(ms * g_audio_rate / 1000.0 / 256.0);
    if (vol < 0) vol = 0;
    *target = vol;
    if (fr <= 0) { *cur = vol; *frames = 0; *step = 0; }
    else { *frames = fr; *step = (vol - *cur) / fr; }
}
void audio_gain(int id, double vol, double ms) {
    int i;
    dbg("[audio] frame %u gain id %d -> %.3f over %.0f ms", (unsigned)g_frame, id, vol, ms);
    if (id >= 0 && id < SND_BASE) {
        if (id < nasset) {
            set_fade(&G.snd[id].gain, &asset_gtarget[id], &asset_gstep[id], &asset_gframes[id], vol, ms);
            if (asset_gframes[id] > 0) afade_add(id);
        }
        return;
    }
    for (i = 0; i < MAXV; i++)
        if (match(&V[i], id)) set_fade(&V[i].gain, &V[i].gtarget, &V[i].gstep, &V[i].gframes, vol, ms);
}
double audio_get_gain(int id) {
    Voice *v;
    if (id >= 0 && id < SND_BASE) return (id < G.nsnd) ? G.snd[id].gain : 0;
    v = find_voice(id);
    return v ? v->gain : 0;
}
void audio_pitch(int id, double p) {
    int i;
    dbg("[audio] frame %u pitch id %d -> %.3f", (unsigned)g_frame, id, p);
    if (p < 0.01) p = 0.01;
    if (p > 8) p = 8;
    if (id >= 0 && id < SND_BASE) {
        if (id < G.nsnd) G.snd[id].apitch = p;
        for (i = 0; i < MAXV; i++) if (V[i].active && V[i].snd == id) V[i].pitch = p;
        return;
    }
    for (i = 0; i < MAXV; i++) if (match(&V[i], id)) V[i].pitch = p;
}
double audio_get_pitch(int id) {
    Voice *v;
    if (id >= 0 && id < SND_BASE) return (id < G.nsnd) ? G.snd[id].apitch : 1;
    v = find_voice(id);
    return v ? v->pitch : 1;
}
double audio_get_pos(int id) {
    int i;
    for (i = 0; i < MAXV; i++)
        if (match(&V[i], id)) {
            uint32_t rate = V_RATE(&V[i], &G.snd[V[i].snd]);
            return (double)V[i].idx / (rate ? rate : 22050);
        }
    return 0;
}
void audio_set_pos(int id, double secs) {
    int i;
    for (i = 0; i < MAXV; i++)
        if (match(&V[i], id)) {
            Sound *sd = &G.snd[V[i].snd];
            uint32_t rate = V_RATE(&V[i], sd), ns = V_SAMPLES(&V[i], sd);
            double p = secs * (rate ? rate : 22050);
            if (p < 0) p = 0;
            if (p >= ns) p = ns ? ns - 1 : 0;
            V[i].idx = (uint32_t)p;
            V[i].frac = 0;
        }
}
void audio_set_channels(int n) {
    if (n < 1) n = 1;
    if (n > MAXV) n = MAXV;
    nvoices = n;
}

static int32_t mixbuf[256];      /* audio_mix works in chunks of at most 256 frames */

/* advance every voice by `frames` output frames without making sound.  With no sound card
 * sounds must still end, fades finish and music move on, or scripts that wait for them stall. */
void audio_advance(int frames) {
    int vi, i, chunks;
    if (frames <= 0) return;
    chunks = (frames + 255) / 256;
    for (vi = 0; vi < nafade;) {
        i = afade[vi];
        if (asset_gframes[i] > 0) {
            int c = chunks < asset_gframes[i] ? chunks : asset_gframes[i];
            G.snd[i].gain += asset_gstep[i] * c;
            if ((asset_gframes[i] -= c) == 0) G.snd[i].gain = asset_gtarget[i];
        }
        if (asset_gframes[i] <= 0) afade[vi] = afade[--nafade];
        else vi++;
    }
    for (vi = 0; vi < MAXV; vi++) {
        Voice *v = &V[vi];
        Sound *sd;
        uint64_t pos;
        uint32_t step, len;
        if (!v->active || v->paused) continue;
        sd = &G.snd[v->snd];
        if (v->gframes > 0) {
            int c = chunks < v->gframes ? chunks : v->gframes;
            v->gain += v->gstep * c;
            if ((v->gframes -= c) == 0) v->gain = v->gtarget;
        }
        len = V_SAMPLES(v, sd);
        if (!len) { v->active = 0; continue; }
        /* Normal pitch at the output rate or twice it is an exact whole
         * step, avoiding software floating point every silent frame. */
        if (done(v->pitch) && V_RATE(v, sd) == (uint32_t)g_audio_rate) step = 65536;
        else if (done(v->pitch) && V_RATE(v, sd) == 2u * g_audio_rate) step = 131072;
        else step = (uint32_t)((double)V_RATE(v, sd) / g_audio_rate * v->pitch * 65536.0);
        pos = (uint64_t)step * (uint32_t)frames + v->frac;
        v->frac = (uint32_t)(pos & 0xFFFF);
        pos = (pos >> 16) + v->idx;
        if (pos >= len) {
            if (!v->loop) { v->active = 0; continue; }
            pos %= len;
        }
        v->idx = (uint32_t)pos;
    }
}

/* mix `frames` output frames into out (stereo interleaved if out_stereo) */
void audio_mix(int16_t *out, int frames) {
    int vi, i;
    while (frames > 0) {
        int n = frames > 256 ? 256 : frames;
        g_mix_out += n;
        g_mix_chunks++;
        memset(mixbuf, 0, sizeof(int32_t) * n);
        /* asset gain fades advance per chunk (same update as before, only for fading sounds) */
        for (vi = 0; vi < nafade;) {
            i = afade[vi];
            if (asset_gframes[i] > 0) {
                G.snd[i].gain += asset_gstep[i];
                if (--asset_gframes[i] == 0) G.snd[i].gain = asset_gtarget[i];
            }
            if (asset_gframes[i] <= 0) afade[vi] = afade[--nafade];
            else vi++;
        }
        for (vi = 0; vi < MAXV; vi++) {
            Voice *v = &V[vi];
            Sound *sd;
            int vol, k;
            uint32_t step, len;
            if (!v->active || v->paused) continue;
            sd = &G.snd[v->snd];
            if (!v->stream && !sd->data && !load_sfx(v->snd)) { v->active = 0; continue; }
            if (v->gframes > 0) {
                v->gain += v->gstep;
                if (--v->gframes == 0) v->gain = v->gtarget;
            }
            {
                /* the volume and the step: worked out again only when what they are made of changed - the same
                 * expressions on the same values, so the same results (a 386 + 387: an fdiv, six fmul, two
                 * rounding-mode changes per voice and chunk; the no-FPU program: ten soft-float calls) */
                uint64_t kg, ksg, kmv, kp;
                uint32_t kr = V_RATE(v, sd), ko = (uint32_t)g_audio_rate, ksv;   /* (sd->volume is a float) */
                memcpy(&kg, &v->gain, 8); memcpy(&ksg, &sd->gain, 8); memcpy(&ksv, &sd->volume, 4);
                memcpy(&kmv, &g_master_volume, 8); memcpy(&kp, &v->pitch, 8);
                if (!v->c_ok || kg != v->c_g || ksg != v->c_sg || ksv != v->c_sv || kmv != v->c_mv) {
                    vol = (int)(v->gain * sd->gain * sd->volume * g_master_volume * 256);
                    if (vol < 0) vol = 0;
                    if (vol > 512) vol = 512;
                    v->c_vol = vol;
                    v->c_g = kg; v->c_sg = ksg; v->c_sv = ksv; v->c_mv = kmv;
                    if (!v->c_ok) v->c_rate = ~kr;          /* (the step below too) */
                    v->c_ok = 1;
                } else vol = v->c_vol;
                if (kr != v->c_rate || ko != v->c_out || kp != v->c_p) {
                    step = (uint32_t)((double)V_RATE(v, sd) / g_audio_rate * v->pitch * 65536.0);
                    v->c_step = step; v->c_rate = kr; v->c_out = ko; v->c_p = kp;
                    /* (an effect from a file at another rate: the step through its samples) */
                    v->c_astep = !v->stream && sfx_arate[v->snd] ? (uint32_t)((double)sfx_arate[v->snd] / g_audio_rate * v->pitch * 65536.0) : 0;
                } else step = v->c_step;
            }
            len = V_SAMPLES(v, sd);
            if (!len) { v->active = 0; continue; }
            if (vol == 0 && (v->stream || sd->data)) {
                /* silent voice (a muted crossfade track): it would add exactly 0, so only move it
                 * on - same position arithmetic as the sample loop, without decoding */
                uint64_t pos = (uint64_t)step * (uint32_t)n + v->frac;
                v->frac = (uint32_t)(pos & 0xFFFF);
                pos = (pos >> 16) + v->idx;
                if (pos >= len) {
                    if (!v->loop) { v->active = 0; continue; }
                    pos %= len;
                }
                v->idx = (uint32_t)pos;
                continue;
            }
            if (v->stream) g_mix_stream += n; else g_mix_sfx += n;
            if (!v->stream && sfx_arate[v->snd]) {
                /* an effect read from its file at the output's rate: the position and the end move exactly as in the
                 * loop below (the same frame counts and the same idx / frac arithmetic for each kind of step); the
                 * samples heard are the filtered copy's at the same time, its position worked out from SFX.DAT's */
                const int8_t *d = sd->data;
                uint32_t idx = v->idx, frac = v->frac, last = sfx_size[v->snd] - 1, astep = v->c_astep;
                if (!d || !sfx_size[v->snd]) { v->active = 0; continue; }
                k = 0;
                while (k < n) {
                    uint32_t m, j;
                    uint64_t apos = ((((uint64_t)idx << 16) | frac) * sfx_arate[v->snd]) / sd->rate;
                    int32_t *mb = mixbuf + k;
                    if (step == 0x10000u || step == 0x20000u) {
                        uint32_t s = step >> 16;
                        m = (len - idx + s - 1) / s;
                        if (m > (uint32_t)(n - k)) m = (uint32_t)(n - k);
                        idx += m * s;
                    } else if (step) {
                        uint64_t dd = idx < len ? ((uint64_t)(len - idx) << 16) - frac : 0;
                        uint32_t acc;
                        m = (uint32_t)((dd + step - 1) / step);
                        if (m > (uint32_t)(n - k)) m = (uint32_t)(n - k);
                        acc = frac + m * step;
                        idx += acc >> 16;
                        frac = acc & 0xFFFF;
                    } else m = (uint32_t)(n - k);
                    if (apos + (uint64_t)m * astep < ((uint64_t)1 << 32)) {
                        /* (the position stays below 2^32 over these frames - an effect under 65536 samples: the same
                         * sums in a 32-bit word, not a 64-bit one, a 386's two-word add and shift each sample) */
                        uint32_t a32 = (uint32_t)apos;
                        for (j = 0; j < m; j++, a32 += astep) {
                            uint32_t ai = a32 >> 16;
                            mb[j] += d[ai < last ? ai : last] * vol;
                        }
                        apos += (uint64_t)m * astep;
                    } else
                    for (j = 0; j < m; j++, apos += astep) {
                        uint32_t ai = (uint32_t)(apos >> 16);
                        mb[j] += d[ai < last ? ai : last] * vol;
                    }
                    k += (int)m;
                    if (idx < len) break;
                    if (v->loop) idx %= len;
                    else { v->active = 0; break; }
                }
                v->idx = idx;
                v->frac = frac;
            } else if (!v->stream) {
                const int8_t *d = sd->data;
                uint32_t idx = v->idx, frac = v->frac;
                if (!d) { v->active = 0; continue; }
                /* (d * (vol << 8)) >> 8 == d * vol exactly */
                k = 0;
                while (k < n) {
                    if (step == 0x10000u || step == 0x20000u) {
                        /* a whole step (the 22050 Hz effects at 11025 or 22050 Hz): frac stays, idx moves by s a
                         * frame - the loop below without its fraction arithmetic */
                        uint32_t s = step >> 16, m = (len - idx + s - 1) / s;
                        int j;
                        const int8_t *q = d + idx;
                        if (m > (uint32_t)(n - k)) m = (uint32_t)(n - k);
                        int32_t *mb = mixbuf + k;
                        /* (q * 256 is q << 8: full volume without the multiply) */
                        if (vol == 256) {
                            if (s == 1) for (j = 0; j < (int)m; j++) mb[j] += (int32_t)q[j] << 8;
                            else for (j = 0; j < (int)m; j++) mb[j] += (int32_t)q[2 * j] << 8;
                        } else if (s == 1) for (j = 0; j < (int)m; j++) mb[j] += q[j] * vol;
                        else for (j = 0; j < (int)m; j++) mb[j] += q[2 * j] * vol;
                        k += (int)m;
                        idx += m * s;
                    } else if (step) {
                        /* frames before idx reaches len: ceil(((len - idx) * 65536 - frac) / step), at most n - k; then
                         * the position as one 16.16 number from idx (the same idx + (frac >> 16) as the steps give) */
                        uint64_t dd = idx < len ? ((uint64_t)(len - idx) << 16) - frac : 0;
                        uint32_t m = (uint32_t)((dd + step - 1) / step), acc = frac, j;
                        const int8_t *q = d + idx;
                        int32_t *mb = mixbuf + k;
                        if (m > (uint32_t)(n - k)) m = (uint32_t)(n - k);
                        for (j = 0; j < m; j++, acc += step) mb[j] += q[acc >> 16] * vol;
                        k += (int)m;
                        idx += acc >> 16;
                        frac = acc & 0xFFFF;
                    } else {
                        /* (step 0: the same sample to the chunk's end, idx never reaching len) */
                        int32_t v0 = d[idx] * vol;
                        for (; k < n; k++) mixbuf[k] += v0;
                    }
                    if (idx < len) break;
                    if (v->loop) idx %= len;
                    else { v->active = 0; break; }
                }
                v->idx = idx;
                v->frac = frac;
            } else {
                uint32_t idx = v->idx, frac = v->frac;
                k = 0;
                while (k < n) {
                    /* mix up to the end of the decoded block without testing it per sample */
                    uint32_t b = idx / BLOCK_SAMPLES, bstart = b * BLOCK_SAMPLES, bn, pos;
                    const int16_t *blk;
                    if ((int)b != v->blk_no) decode_block(v, (int)b);
                    bn = (len - bstart < BLOCK_SAMPLES) ? len - bstart : BLOCK_SAMPLES;
                    pos = idx - bstart;
                    blk = v->blk;
                    if (step == 0x10000u && pos < bn) {
                        /* the song at the output's rate (MUSIC11 at 11025 Hz, MUSIC at 22050): one sample a frame,
                         * frac unchanged - the loop below without its fraction arithmetic */
                        uint32_t m = bn - pos;
                        int j;
                        const int16_t *q = blk + pos;
                        if (m > (uint32_t)(n - k)) m = (uint32_t)(n - k);
                        /* (full volume, the usual music: (q * 256) >> 8 is q - no multiply, a 386's slowest step here) */
                        if (vol == 256) for (j = 0; j < (int)m; j++) mixbuf[k + j] += q[j];
                        else for (j = 0; j < (int)m; j++) mixbuf[k + j] += (q[j] * vol) >> 8;
                        k += (int)m;
                        pos += m;
                    } else if (pos < bn && step) {
                        /* frames before pos reaches bn: ceil(((bn - pos) * 65536 - frac) / step) (< 2^27: a block), at
                         * most n - k; the position one 16.16 number, as the steps would make it */
                        uint32_t dd = ((bn - pos) << 16) - frac, m = (dd + step - 1) / step, acc = (pos << 16) | frac, j;
                        int32_t *mb = mixbuf + k;
                        if (m > (uint32_t)(n - k)) m = (uint32_t)(n - k);
                        /* ((q * 256) >> 8 is q: at full volume no multiply) */
                        if (vol == 256) for (j = 0; j < m; j++, acc += step) mb[j] += blk[acc >> 16];
                        else for (j = 0; j < m; j++, acc += step) mb[j] += (blk[acc >> 16] * vol) >> 8;
                        k += (int)m;
                        pos = acc >> 16;
                        frac = acc & 0xFFFF;
                    } else if (pos < bn) {
                        /* (step 0: one sample for the rest of the chunk) */
                        int32_t v0 = (blk[pos] * vol) >> 8;
                        for (; k < n; k++) mixbuf[k] += v0;
                    }
                    idx = bstart + pos;
                    if (idx < len) continue;
                    if (v->loop) idx %= len;
                    else { v->active = 0; break; }
                }
                v->idx = idx;
                v->frac = frac;
            }
        }
        /* clamp to 16 bits (one unsigned compare in the common case); stereo: both halves in one 32-bit store */
        if (out_stereo)
            for (i = 0; i < n; i++) {
                int32_t s = mixbuf[i];
                uint32_t w;
                if ((uint32_t)(s + 32768) > 65535u) s = s < 0 ? -32768 : 32767;
                w = (uint16_t)s;
                w |= w << 16;
                memcpy(out, &w, 4);
                out += 2;
            }
        else
            for (i = 0; i < n; i++) {
                int32_t s = mixbuf[i];
                if ((uint32_t)(s + 32768) > 65535u) s = s < 0 ? -32768 : 32767;
                *out++ = (int16_t)s;
            }
        frames -= n;
    }
}
