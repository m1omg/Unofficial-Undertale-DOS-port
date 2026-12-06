/* datacheck.c - "Check the game files" (SETUP, -checkdata): each of the five data files against the verified set,
 * by size and CRC-32. The set is the converter's verified output (installer and converter check it by SHA-256;
 * HANDOVER.md), the same for 6.22 to 6.26; a converter that makes other files needs a new table here.
 * CRC-32 rather than SHA-256: it catches a damaged copy just as well and is several times faster on a 386
 * (about 160 MB to read). No floating point. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "datacheck.h"

const DataRef g_dataref[DC_NFILES] = {
    {"GAME.DAT", 10111468u, 0xE4BB1545u},
    {"GFX.DAT", 3457332u, 0x394FA42Du},
    {"SFX.DAT", 4496004u, 0x580F526Eu},
    {"MUSIC.DAT", 94896136u, 0x26C046E8u},
    {"MUSIC11.DAT", 47511484u, 0xDB51C09Du},
};

enum { BLOCK = 32768 };

/* CRC-32 (the zlib / PKZIP one), four bytes at a time: tab[k][b] is the CRC of byte b followed by k zero bytes */
static uint32_t (*crc_tab)[256];

static int tab_make(void) {
    uint32_t i, c;
    int k;
    if (crc_tab) return 1;
    crc_tab = malloc(sizeof(uint32_t) * 4 * 256);
    if (!crc_tab) return 0;
    for (i = 0; i < 256; i++) {
        c = i;
        for (k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_tab[0][i] = c;
    }
    for (i = 0; i < 256; i++)
        for (k = 1; k < 4; k++) crc_tab[k][i] = (crc_tab[k - 1][i] >> 8) ^ crc_tab[0][crc_tab[k - 1][i] & 0xFF];
    return 1;
}

static uint32_t crc_update(uint32_t c, const unsigned char *p, uint32_t n) {
    while (n >= 4) {   /* (little-endian: the PC) */
        c ^= (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        c = crc_tab[3][c & 0xFF] ^ crc_tab[2][(c >> 8) & 0xFF] ^ crc_tab[1][(c >> 16) & 0xFF] ^ crc_tab[0][c >> 24];
        p += 4;
        n -= 4;
    }
    while (n--) c = crc_tab[0][(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c;
}

int datacheck_file(const char *dir, int file, DcProgress progress, void *ctx) {
    const DataRef *r = &g_dataref[file];
    char path[300];
    FILE *f;
    unsigned char *buf;
    uint32_t done = 0, c = 0xFFFFFFFFu;
    long size;
    int result = DC_OK;
    snprintf(path, sizeof path, "%s%s", dir ? dir : "", r->name);
    f = fopen(path, "rb");
    if (!f) return DC_MISSING;
    if (fseek(f, 0, SEEK_END) || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return DC_READ; }
    if ((uint32_t)size != r->size) { fclose(f); return DC_SIZE; }
    buf = malloc(BLOCK);
    if (!buf || !tab_make()) { free(buf); fclose(f); return DC_NOMEM; }
    while (done < r->size) {
        uint32_t want = r->size - done < BLOCK ? r->size - done : BLOCK;
        if (fread(buf, 1, want, f) != want) { result = DC_READ; break; }
        c = crc_update(c, buf, want);
        done += want;
        if (progress && progress(file, done, r->size, ctx)) { result = DC_CANCEL; break; }
    }
    free(buf);
    fclose(f);
    if (result == DC_OK && (c ^ 0xFFFFFFFFu) != r->crc) result = DC_CRC;
    return result;
}

const char *datacheck_word(int result) {
    switch (result) {
    case DC_OK: return "OK";
    case DC_MISSING: return "MISSING";
    case DC_SIZE: return "WRONG SIZE";
    case DC_CRC: return "DAMAGED";
    case DC_READ: return "READ ERROR";
    case DC_CANCEL: return "not checked";
    default: return "no memory";
    }
}

const char *datacheck_why(int result) {
    switch (result) {
    case DC_OK: return "as installed";
    case DC_MISSING: return "not in this folder";
    case DC_SIZE: return "another version, or cut short while copying";
    case DC_CRC: return "its contents differ from the installed file";
    case DC_READ: return "the disk could not read all of it";
    case DC_CANCEL: return "the check was stopped";
    default: return "not enough memory to check it";
    }
}

static int cli_progress(int file, uint32_t done, uint32_t total, void *ctx) {
    int *last = ctx, pct = (int)((done / 1024) * 100 / (total / 1024 ? total / 1024 : 1));
    if (pct != *last) { *last = pct; printf("\r%-12s %3d%%", g_dataref[file].name, pct); fflush(stdout); }
    return 0;
}

int datacheck_cli(const char *dir) {
    int k, bad = 0;
    printf("Checking the game files in %s\n", dir && dir[0] ? dir : "the current folder");
    for (k = 0; k < DC_NFILES; k++) {
        int last = -1, r = datacheck_file(dir, k, cli_progress, &last);
        printf("\r%-12s %-11s %s\n", g_dataref[k].name, datacheck_word(r), datacheck_why(r));
        if (r != DC_OK) bad++;
    }
    if (!bad) printf("All five files are as installed.\n");
    else printf("%d of the five files %s not as installed: copy %s again from the folder the installer made,\n"
                "or run the installer again.\n", bad, bad == 1 ? "is" : "are", bad == 1 ? "it" : "them");
    return bad;
}
