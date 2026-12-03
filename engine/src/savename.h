/* DOS 8.3 names for GameMaker file names - shared by the game (bi_file.c) and SAVECONV.EXE,
 * mirrored in saveconv.py.  Names that fit 8.3 are only upper-cased (file0 -> FILE0); longer
 * ones become their first four letters/digits + '~' + three hex digits of an FNV-1a hash of
 * the whole name (undertale.ini -> UNDE~E65.INI).  Changing this orphans existing saves. */
#ifndef SAVENAME_H
#define SAVENAME_H
#include <stdio.h>
#include <string.h>
#include <stdint.h>

/* out: at least 13 bytes; directories in `gm` are ignored */
static inline void gm_dos_name(const char *gm, char *out) {
    char base[256], ext[16], nb[16], ne[8];
    const char *p, *dot;
    uint32_t h = 2166136261u;
    int i, n, ok = 1;
    for (p = gm; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') gm = p + 1;
    for (p = gm; *p; p++) h = (h ^ (uint8_t)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p)) * 16777619u;
    dot = strrchr(gm, '.');
    n = dot ? (int)(dot - gm) : (int)strlen(gm);
    if (n > 255) n = 255;
    memcpy(base, gm, n);
    base[n] = 0;
    ext[0] = 0;
    if (dot) { strncpy(ext, dot + 1, 15); ext[15] = 0; }
    if (n > 8 || strlen(ext) > 3 || n == 0) ok = 0;
    for (i = 0; base[i]; i++) {
        char c = base[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) ok = 0;
    }
    if (ok) {
        for (i = 0; base[i]; i++) nb[i] = (base[i] >= 'a' && base[i] <= 'z') ? base[i] - 32 : base[i];
        nb[i] = 0;
    } else {
        int k = 0;
        for (i = 0; base[i] && k < 4; i++) {
            char c = base[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
                nb[k++] = (c >= 'a' && c <= 'z') ? c - 32 : c;
        }
        while (k < 4) nb[k++] = 'X';
        sprintf(nb + 4, "~%03X", (unsigned)(h & 0xFFF));
    }
    for (i = 0; ext[i] && i < 3; i++) ne[i] = (ext[i] >= 'a' && ext[i] <= 'z') ? ext[i] - 32 : ext[i];
    ne[i] = 0;
    if (ne[0]) sprintf(out, "%s.%s", nb, ne);
    else strcpy(out, nb);
}
#endif
