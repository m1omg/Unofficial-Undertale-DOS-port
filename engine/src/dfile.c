/* dfile.c: reads at random places of the big data files (GAME.DAT, GFX.DAT, SFX.DAT).
 *
 * DOS finds the cluster of a file position by walking the file's FAT chain: forward from the cluster the handle
 * read last, or from the file's first cluster when the position lies before that.  Measured on the PCem rig
 * (386DX-40, MS-DOS 6.00, FAT16 with 8 KB clusters, no disk cache; tests/iobench.c): a 2 KB read costs ~3.4 ms
 * plus ~1.7 ms for every MB walked, so through one handle a read 9 MB into GAME.DAT after one near its end cost
 * 21 ms, 64 random 2 KB reads in its first 4 MB 10.4 ms each and the same reads in file order 7.5 ms.  A real IDE
 * disk adds its seeks, and the FAT sectors themselves are read again when BUFFERS= is small.
 *
 * Here a file is read through a few handles: each read uses the handle that stands nearest below the place (DOS
 * then walks only the distance between), so reads that move about between two or three regions of a file (code
 * pages, literals, room data) no longer walk from the file's start.  Reads smaller than a block go through a
 * small cache of aligned blocks (a literal's length and its text, neighbouring small records: one read instead
 * of two).  The bytes are the same; a handle that cannot be opened (FILES= in CONFIG.SYS) just leaves fewer.
 * Long reads are cut into pieces, and the sound card is fed between them (audio_pump: a long read does not run
 * the card's queue dry; it changes when the sound is mixed, never what is mixed).
 */
#include "gm.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif

#define DF_MAXH 4
#define DF_BLOCK 4096u                   /* cache block (aligned) */
#define DF_NBLK 4
#define DF_PIECE 61440u                  /* longest single read (one DOS call with the 63.5 KB transfer buffer, Makefile);
                                            the card is fed between pieces */
#define DF_SMALL 768u                    /* reads up to this size go through the block cache (literals, records) */

struct DFile {
    char path[300];
    int nh;                              /* handles wanted */
    int fd[DF_MAXH];                     /* -1: not opened yet, -2: could not be opened */
    uint32_t pos[DF_MAXH], lru[DF_MAXH];
    uint32_t clock, size;
    uint32_t boff[DF_NBLK], blen[DF_NBLK], bl[DF_NBLK];   /* cached blocks: offset, bytes valid, last use */
    uint8_t *blk;                        /* DF_NBLK * DF_BLOCK, allocated with the first small read */
};

void audio_pump(void);                   /* main.c */
unsigned long g_st_dfreads, g_st_dfhits; /* debug: DOS reads made, small reads served from the cache */

DFile *df_open(const char *path, int nh) {
    DFile *f;
    struct stat st;
    int fd = open(path, O_RDONLY | O_BINARY), k;
    if (fd < 0) return NULL;
    f = (DFile *)xcalloc(1, sizeof(DFile));
    strncpy(f->path, path, sizeof f->path - 1);
    f->nh = nh < 1 ? 1 : nh > DF_MAXH ? DF_MAXH : nh;
    f->fd[0] = fd;
    for (k = 1; k < DF_MAXH; k++) f->fd[k] = -1;
    f->size = fstat(fd, &st) == 0 ? (uint32_t)st.st_size : 0;
    for (k = 0; k < DF_NBLK; k++) f->blen[k] = 0;
    return f;
}
uint32_t df_size(const DFile *f) { return f ? f->size : 0; }

/* Extra handles are opened only once the game has opened all its other files (main.c sets g_df_extras after the
 * sound files) and only while DOS has at least two handles to spare: with a small FILES= in CONFIG.SYS they would
 * otherwise take the handles of the sound files or of the save files. */
int g_df_extras;
static int spare_handles(void) {
#ifdef __DJGPP__
    const char *nul = "NUL";
#else
    const char *nul = "/dev/null";
#endif
    int a = open(nul, O_RDONLY), b = open(nul, O_RDONLY), ok = a >= 0 && b >= 0;
    if (a >= 0) close(a);
    if (b >= 0) close(b);
    return ok;
}
/* the handle for a read at off: the least walking (from a handle at or below off: the distance; otherwise, or
 * from a handle not opened yet: off itself, a walk from the file's start); ties go to the least recently used */
static int pick(DFile *f, uint32_t off) {
    int k, best = -1;
    uint32_t bw = 0;
    for (k = 0; k < f->nh; k++) {
        uint32_t w;
        if (f->fd[k] == -2 || (f->fd[k] == -1 && !g_df_extras)) continue;
        w = f->fd[k] >= 0 && f->pos[k] <= off ? off - f->pos[k] : off;
        if (f->fd[k] == -1) w = off;
        if (best < 0 || w < bw || (w == bw && f->lru[k] < f->lru[best])) { best = k; bw = w; }
    }
    if (f->fd[best] == -1) {
        f->fd[best] = spare_handles() ? open(f->path, O_RDONLY | O_BINARY) : -1;
        if (f->fd[best] < 0) {          /* no more handles: use the others from now on */
            f->fd[best] = -2;
            return pick(f, off);
        }
        f->pos[best] = 0;
    }
    return best;
}

/* one DOS read of n bytes at off (n <= DF_PIECE) */
static int raw_read(DFile *f, uint32_t off, void *dst, uint32_t n) {
    int k = pick(f, off), got;
    f->lru[k] = ++f->clock;
    if (lseek(f->fd[k], (off_t)off, SEEK_SET) < 0) return -1;
    got = (int)read(f->fd[k], dst, n);
    f->pos[k] = off + (got > 0 ? (uint32_t)got : 0);
    g_st_dfreads++;
    return got;
}

/* n bytes at off into dst; the number read (less at the end of the file) */
uint32_t df_read(DFile *f, uint32_t off, void *dst, uint32_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint32_t done = 0;
    if (!f || !n) return 0;
    if (n <= DF_SMALL) {
        /* small: from the cached blocks (one or two) */
        while (done < n) {
            uint32_t o = off + done, b = o & ~(DF_BLOCK - 1), k, best = 0, c;
            for (k = 0; k < DF_NBLK; k++) if (f->blen[k] && f->boff[k] == b) break;
            if (k < DF_NBLK) g_st_dfhits++;
            else {
                int got;
                if (!f->blk) f->blk = (uint8_t *)xmalloc(DF_NBLK * DF_BLOCK);
                for (k = 1; k < DF_NBLK; k++) if (f->bl[k] < f->bl[best]) best = k;
                k = best;
                got = raw_read(f, b, f->blk + k * DF_BLOCK, DF_BLOCK);
                f->boff[k] = b;
                f->blen[k] = got > 0 ? (uint32_t)got : 0;
                if (!f->blen[k]) return done;
            }
            f->bl[k] = ++f->clock;
            if (o - b >= f->blen[k]) return done;
            c = f->blen[k] - (o - b);
            if (c > n - done) c = n - done;
            memcpy(d + done, f->blk + k * DF_BLOCK + (o - b), c);
            done += c;
        }
        return done;
    }
    while (done < n) {
        uint32_t c = n - done > DF_PIECE ? DF_PIECE : n - done;
        int got = raw_read(f, off + done, d + done, c);
        if (got <= 0) break;
        done += (uint32_t)got;
        if ((uint32_t)got < c) break;
        if (done < n) audio_pump();
    }
    return done;
}
