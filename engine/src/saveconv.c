/* SAVECONV - save converter for the UNDERTALE DOS port, runs on DOS (the Linux twin: saveconv.py)
 *
 *   SAVECONV IMPORT dir    copy a PC save (file0, undertale.ini, ...) from dir into the game
 *   SAVECONV EXPORT dir    copy the game's save to dir with PC file names
 *   SAVECONV BACKUP        copy the game's save to SAVEBAK\nnn
 *   SAVECONV INFO [dir]    show a save
 *   /Y                     do not ask before replacing the current save
 *
 * Plain DOS shows long PC names as 8.3 aliases (undertale.ini -> UNDERT~1.INI); those are
 * recognised.  Without long file name support EXPORT writes 8.3 stand-ins (UNDERTAL.INI,
 * SYSINF62, SYSINF63) that must be renamed on the PC; under Windows 9x the real names are used.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <conio.h>
#include "savename.h"

#define NN 15
#define I_CONFIG 10
#define I_OPTIONS 11
#define I_UTINI 12
#define I_SYS962 13
#define I_SYS963 14
static const char *pc_name[NN] = {"file0", "file1", "file2", "file3", "file4", "file5", "file6", "file7",
                                  "file8", "file9", "config.ini", "options.ini", "undertale.ini",
                                  "system_information_962", "system_information_963"};
static const char *standin[NN] = {"FILE0", "FILE1", "FILE2", "FILE3", "FILE4", "FILE5", "FILE6", "FILE7",
                                  "FILE8", "FILE9", "CONFIG.INI", "OPTIONS.INI", "UNDERTAL.INI", "SYSINF62", "SYSINF63"};
static char dos_nm[NN][16];          /* the names the game itself uses */
static char game_dir[300];

typedef struct { char *data; long len; int have; char from[300]; } Slot;

static int is_setting(int i) { return i == I_CONFIG || i == I_OPTIONS; }

static void join(char *out, const char *dir, const char *name) {
    size_t n = strlen(dir);
    if (n && dir[n - 1] != '/' && dir[n - 1] != '\\' && dir[n - 1] != ':') sprintf(out, "%s\\%s", dir, name);
    else sprintf(out, "%s%s", dir, name);
}

static int read_file(const char *path, Slot *s) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    s->len = ftell(f);
    fseek(f, 0, SEEK_SET);
    s->data = (char *)malloc(s->len + 1);
    if (!s->data) { fclose(f); return 0; }
    s->len = (long)fread(s->data, 1, s->len, f);
    s->data[s->len] = 0;
    fclose(f);
    s->have = 1;
    snprintf(s->from, sizeof s->from, "%s", path);
    return 1;
}
static int write_file(const char *path, const Slot *s) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    if (fwrite(s->data, 1, s->len, f) != (size_t)s->len) { fclose(f); return 0; }
    return fclose(f) == 0;
}

/* which save file is this name?  -1 = none, -2 = a SYSTEM~n alias (962 or 963, can't tell) */
static int recognize(const char *fn) {
    char n[300];
    int i;
    size_t k;
    for (k = 0; fn[k] && k < sizeof n - 1; k++) n[k] = (char)tolower((unsigned char)fn[k]);
    n[k] = 0;
    for (i = 0; i < NN; i++)
        if (!strcmp(n, pc_name[i]) || !stricmp(n, dos_nm[i]) || !stricmp(n, standin[i])) return i;
    if (!strncmp(n, "undert~", 7) && k > 11 && !strcmp(n + k - 4, ".ini")) return I_UTINI;
    if (!strncmp(n, "system~", 7) && !strchr(n, '.')) return -2;
    return -1;
}

/* collect the save files in a directory */
static int scan(const char *dir, Slot *s, int quiet) {
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = 0, amb = 0;
    char p[300];
    memset(s, 0, sizeof(Slot) * NN);
    if (!d) { if (!quiet) printf("Cannot open %s\n", dir); return -1; }
    while ((e = readdir(d)) != NULL) {
        int i = recognize(e->d_name);
        if (i == -2) { amb++; continue; }
        if (i < 0 || s[i].have) continue;
        join(p, dir, e->d_name);
        if (read_file(p, &s[i])) found++;
    }
    closedir(d);
    if (amb && !quiet)
        printf("Note: %d SYSTEM~n file(s) skipped - without long file names DOS cannot tell\n"
               "  system_information_962 from _963.  Rename them to SYSINF62 / SYSINF63 first.\n", amb);
    return found;
}

static int has_progress(const Slot *s) {
    int i;
    for (i = 0; i < NN; i++)
        if (s[i].have && !is_setting(i)) return 1;
    return 0;
}

/* line n (0-based, negative = from the end) of a text file */
static int nth_line(const Slot *s, int n, char *out, int max) {
    const char *starts[2048];
    int cnt = 0, len;
    const char *p = s->data, *e;
    if (!s->have) return 0;
    if (!memcmp(p, "\xEF\xBB\xBF", 3)) p += 3;   /* UTF-8 byte order mark */
    while (*p && cnt < 2048) {
        starts[cnt++] = p;
        e = strchr(p, '\n');
        if (!e) break;
        p = e + 1;
    }
    if (cnt && !*starts[cnt - 1]) cnt--;   /* trailing newline */
    if (n < 0) n += cnt;
    if (n < 0 || n >= cnt) return 0;
    p = starts[n];
    for (len = 0; p[len] && p[len] != '\r' && p[len] != '\n' && len < max - 1; len++) out[len] = p[len];
    out[len] = 0;
    return 1;
}
/* numbers as GameMaker writes them, as a whole number (truncated, as the cast of strtod's double was): "19",
 * "1.23457e+06", also "1,23457e+06" from a comma-decimal locale.  Integers only: SAVECONV has no 387 code, so it runs
 * on a 386 without a co-processor (strtod / atof there stopped it with no emulator). */
static long parse_num(const char *b) {
    long long m = 0;
    int neg = 0, frac = 0, exp = 0, eneg = 0, digits = 0, dot = 0;
    while (*b == ' ' || *b == '\t' || *b == '"') b++;
    if (*b == '-' || *b == '+') neg = *b++ == '-';
    for (;; b++) {
        if (*b >= '0' && *b <= '9') {
            if (m < 100000000000000LL) { m = m * 10 + (*b - '0'); if (dot) frac++; }
            else if (!dot) exp++;              /* (more digits than matter: the place still counts) */
            digits++;
        } else if ((*b == '.' || *b == ',') && !dot) dot = 1;
        else break;
    }
    if (!digits) return 0;
    if (*b == 'e' || *b == 'E') {
        int e = 0;
        b++;
        if (*b == '-' || *b == '+') eneg = *b++ == '-';
        while (*b >= '0' && *b <= '9') { if (e < 1000) e = e * 10 + (*b - '0'); b++; }
        exp += eneg ? -e : e;
    }
    exp -= frac;
    while (exp < 0 && m) { m /= 10; exp++; }
    while (exp > 0 && m) { if (m > 922337203685477580LL) { m = 2147483647; break; } m *= 10; exp--; }
    if (m > 2147483647) m = 2147483647;
    return neg ? -(long)m : (long)m;
}
static void describe(const Slot *s) {
    char name[64] = "?", buf[64];
    int lv = -1, room = -1;
    long frames = -1, kills = -1;
    if (nth_line(&s[0], 0, name, sizeof name)) {
        if (nth_line(&s[0], 1, buf, sizeof buf)) lv = (int)parse_num(buf);
        if (nth_line(&s[0], -2, buf, sizeof buf)) room = (int)parse_num(buf);
        if (nth_line(&s[0], -1, buf, sizeof buf)) frames = (long)parse_num(buf);
    }
    if (s[I_UTINI].have) {
        const char *k = strstr(s[I_UTINI].data, "Kills=");
        if (k) kills = parse_num(k + 6);
        if (lv < 0 && (k = strstr(s[I_UTINI].data, "Love=")) != NULL) lv = atoi(k + 5 + (k[5] == '"'));
        if (!strcmp(name, "?") && (k = strstr(s[I_UTINI].data, "Name=\"")) != NULL) {
            int j;
            for (j = 0; k[6 + j] && k[6 + j] != '"' && j < 63; j++) name[j] = k[6 + j];
            name[j] = 0;
        }
    }
    printf("%s", name);
    if (lv >= 0) printf(", LV %d", lv);
    if (frames >= 0) printf(", %ld:%02ld played", frames / 30 / 3600, frames / 30 / 60 % 60);
    if (room >= 0) printf(", room %d", room);
    if (kills >= 0) printf(", %ld kills", kills);
    printf("\n");
}

static int ask(const char *q) {
    int c;
    printf("%s (Y/N) ", q);
    fflush(stdout);
    do c = toupper(getch()); while (c != 'Y' && c != 'N' && c != 27);
    printf("%c\n", c == 'Y' ? 'Y' : 'N');
    return c == 'Y';
}

/* copy the game's save into SAVEBAK\nnn; returns 1 and the folder, 0 if there is nothing */
static int backup(char *folder) {
    Slot cur[NN];
    char base[300], p[300];
    int i, n;
    if (scan(game_dir, cur, 1) <= 0) return 0;
    join(base, game_dir, "SAVEBAK");
    mkdir(base, 0777);
    for (n = 1; n < 1000; n++) {
        char sub[8];
        struct stat st;
        sprintf(sub, "%03d", n);
        join(folder, base, sub);
        if (stat(folder, &st) != 0) break;
    }
    if (n >= 1000 || mkdir(folder, 0777) != 0) { printf("Cannot create a backup folder in %s\n", base); return -1; }
    for (i = 0; i < NN; i++)
        if (cur[i].have) {
            join(p, folder, dos_nm[i]);
            if (!write_file(p, &cur[i])) { printf("Cannot write %s\n", p); return -1; }
        }
    return 1;
}

static int do_import(const char *dir, int yes) {
    Slot in[NN], cur[NN];
    char p[300], bak[300];
    int i, n = scan(dir, in, 0), b;
    if (n < 0) return 1;
    if (!has_progress(in)) { printf("No UNDERTALE save files (file0, undertale.ini, ...) in %s\n", dir); return 1; }
    printf("Importing:     ");
    describe(in);
    printf("  files:");
    for (i = 0; i < NN; i++)
        if (in[i].have) printf(" %s", pc_name[i]);
    printf("\n");
    if (scan(game_dir, cur, 1) > 0 && has_progress(cur)) {
        printf("Current save:  ");
        describe(cur);
        if (!yes && !ask("Replace it? (it is backed up first)")) { printf("Nothing changed.\n"); return 1; }
    }
    b = backup(bak);
    if (b < 0) return 1;
    if (b) printf("Old save backed up to %s\n", bak);
    for (i = 0; i < NN; i++)
        if (cur[i].have && (!is_setting(i) || in[i].have)) {
            join(p, game_dir, dos_nm[i]);
            remove(p);
        }
    if (in[0].have && !in[9].have) in[9] = in[0];   /* the game keeps file9 as a copy of file0 */
    for (i = 0; i < NN; i++)
        if (in[i].have) {
            join(p, game_dir, dos_nm[i]);
            if (!write_file(p, &in[i])) { printf("Cannot write %s\n", p); return 1; }
            printf("  %-22s -> %s\n", pc_name[i], dos_nm[i]);
        }
    printf("Done.\n");
    return 0;
}

static int do_export(const char *dir) {
    Slot cur[NN];
    char p[300];
    int i, lfn, renamed = 0;
    if (scan(game_dir, cur, 1) <= 0) { printf("No save in %s\n", game_dir); return 1; }
    mkdir(dir, 0777);
    lfn = _use_lfn(dir);
    for (i = 0; i < NN; i++)
        if (cur[i].have) {
            const char *nm = lfn ? pc_name[i] : standin[i];
            join(p, dir, nm);
            if (!write_file(p, &cur[i])) { printf("Cannot write %s\n", p); return 1; }
            printf("  %-13s -> %s\n", dos_nm[i], p);
            if (!lfn && i >= I_UTINI) renamed = 1;
        }
    if (renamed)
        printf("No long file names here: on the PC rename UNDERTAL.INI to undertale.ini,\n"
               "SYSINF62 / SYSINF63 to system_information_962 / _963 (or use saveconv.py,\n"
               "which understands these names).\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *cmd = NULL, *arg = NULL;
    int i, yes = 0;
    char *sl;
    for (i = 0; i < NN; i++) gm_dos_name(pc_name[i], dos_nm[i]);
    for (i = 1; i < argc; i++) {
        if (!stricmp(argv[i], "/Y") || !stricmp(argv[i], "-y")) yes = 1;
        else if (!cmd) cmd = argv[i];
        else if (!arg) arg = argv[i];
    }
    /* the game folder is where SAVECONV.EXE lives (falls back to the current directory) */
    strncpy(game_dir, argv[0], sizeof game_dir - 1);
    sl = strrchr(game_dir, '/');
    if (!sl || strrchr(game_dir, '\\') > sl) sl = strrchr(game_dir, '\\');
    if (sl) *sl = 0;
    else strcpy(game_dir, ".");
    {
        char p[300];
        struct stat st;
        join(p, game_dir, "GAME.DAT");
        if (stat(p, &st) != 0) strcpy(game_dir, ".");
        for (sl = game_dir; *sl; sl++)
            if (*sl == '/') *sl = '\\';   /* DJGPP's argv[0] uses forward slashes */
    }
    if (!cmd) {
        printf("SAVECONV - UNDERTALE DOS port save converter\n\n"
               "  SAVECONV IMPORT dir   copy a PC save (file0, undertale.ini, ...) from dir into the game\n"
               "  SAVECONV EXPORT dir   copy the game's save to dir with PC file names\n"
               "  SAVECONV BACKUP       copy the game's save to SAVEBAK\\nnn\n"
               "  SAVECONV INFO [dir]   show a save\n"
               "  /Y                    do not ask before replacing the current save\n\n"
               "Restore a backup with  SAVECONV IMPORT SAVEBAK\\001\n");
        return 1;
    }
    if (!stricmp(cmd, "IMPORT")) {
        if (!arg) { printf("IMPORT from which directory?  e.g. SAVECONV IMPORT A:\\\n"); return 1; }
        return do_import(arg, yes);
    }
    if (!stricmp(cmd, "EXPORT")) {
        if (!arg) { printf("EXPORT to which directory?  e.g. SAVECONV EXPORT A:\\\n"); return 1; }
        return do_export(arg);
    }
    if (!stricmp(cmd, "BACKUP")) {
        char bak[300];
        int b = backup(bak);
        if (b > 0) printf("Backed up to %s\n", bak);
        else if (b == 0) printf("No save in %s\n", game_dir);
        return b > 0 ? 0 : 1;
    }
    if (!stricmp(cmd, "INFO")) {
        Slot s[NN];
        const char *d = arg ? arg : game_dir;
        if (scan(d, s, 0) <= 0) { printf("No save files in %s\n", d); return 1; }
        describe(s);
        for (i = 0; i < NN; i++)
            if (s[i].have) printf("  %s\n", s[i].from);
        return 0;
    }
    printf("Unknown command %s (IMPORT, EXPORT, BACKUP, INFO)\n", cmd);
    return 1;
}
