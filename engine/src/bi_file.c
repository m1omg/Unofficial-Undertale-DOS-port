/* files (8.3 name mapping), text files, ini files, buffers */
#include "bi.h"
#include "savename.h"
#include <ctype.h>
#include <unistd.h>

char g_save_dir[256] = "";
char g_data_dir[256] = "";

/* map a GameMaker file name to a DOS 8.3 name inside the save directory (savename.h) */
static void dos_name(const char *gm, char *out) {
    char nm[16];
    gm_dos_name(gm, nm);
    sprintf(out, "%s%s", g_save_dir, nm);
}

/* files the game ships in its own folder and reads at runtime (GameMaker "included files").
 * Only these fall back to the game folder: it also holds the default saves, so with -save DIR
 * a save file must never be picked up from there. */
static int bundled(const char *gm) {
    static const char *names[] = {"credits.txt", NULL};
    const char *p, *base = gm;
    int i;
    for (p = gm; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
    for (i = 0; names[i]; i++)
        if (!strcasecmp(base, names[i])) return 1;
    return 0;
}
FILE *gm_fopen(const char *gm, const char *mode) {
    char path[300];
    FILE *f;
    dos_name(gm, path);
    f = fopen(path, mode);
    if (!f && mode[0] == 'r' && strcmp(g_save_dir, g_data_dir) && bundled(gm)) {
        char nm[16];
        gm_dos_name(gm, nm);
        sprintf(path, "%s%s", g_data_dir, nm);
        f = fopen(path, mode);
    }
    return f;
}
/* Save-folder files the game reads again and again (the title reads UNDERTALE.INI once for every setting it shows:
 * 64 opens at the start; every save reads it before writing it) are kept in memory once read, by their DOS name,
 * until the game itself writes, deletes or renames that file - nothing else can change them while it runs (DOS runs
 * one program at a time; SAVECONV is not run alongside).  A file found missing is remembered as missing too.  On a
 * 386 without a disk cache each open, read and close was a few directory and FAT reads and a head move or two.  The
 * bytes read are the same.  (A file found only in the game's folder - credits.txt - is not kept.) */
#define FC_N 8
#define FC_MAX 65536L
static struct { char path[300]; char *data; long len; int miss; unsigned use; } fc[FC_N];
static unsigned fc_clock;
static int fc_find(const char *path) {
    int k;
    for (k = 0; k < FC_N; k++) if (fc[k].path[0] && !strcmp(fc[k].path, path)) return k;
    return -1;
}
static void fc_drop(const char *path) {
    int k = fc_find(path);
    if (k >= 0) { free(fc[k].data); memset(&fc[k], 0, sizeof fc[k]); }
}
static void fc_put(const char *path, const char *data, long len, int miss) {
    int k = fc_find(path), j;
    if (k < 0) {
        for (k = 0, j = 1; j < FC_N; j++) if (fc[j].use < fc[k].use) k = j;
        free(fc[k].data);
        memset(&fc[k], 0, sizeof fc[k]);
        strncpy(fc[k].path, path, sizeof fc[k].path - 1);
    }
    free(fc[k].data);
    fc[k].data = NULL;
    fc[k].miss = miss;
    fc[k].len = len;
    if (!miss) { fc[k].data = (char *)xmalloc(len + 1); memcpy(fc[k].data, data, len); fc[k].data[len] = 0; }
    fc[k].use = ++fc_clock;
}
/* the whole file (malloc'd, a 0 after it) and its length, or NULL when it cannot be opened - as gm_fopen(gm, "rb")
 * then reading it all */
static char *gm_read_all(const char *gm, long *len) {
    char path[300], *b;
    FILE *f;
    long n;
    int k;
    dos_name(gm, path);
    k = fc_find(path);
    if (k >= 0) {
        fc[k].use = ++fc_clock;
        if (fc[k].miss) return NULL;
        b = (char *)xmalloc(fc[k].len + 1);
        memcpy(b, fc[k].data, fc[k].len + 1);
        *len = fc[k].len;
        return b;
    }
    f = fopen(path, "rb");
    if (!f) {
        if (strcmp(g_save_dir, g_data_dir) && bundled(gm) && (f = gm_fopen(gm, "rb"))) {
            fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
            b = (char *)xmalloc(n + 1); n = (long)fread(b, 1, n, f); b[n] = 0; fclose(f);
            *len = n;
            return b;
        }
        fc_put(path, NULL, 0, 1);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = (char *)xmalloc(n + 1);
    n = (long)fread(b, 1, n, f);
    b[n] = 0;
    fclose(f);
    if (n <= FC_MAX) fc_put(path, b, n, 0);
    *len = n;
    return b;
}
int gm_file_exists(const char *gm) {
    char path[300];
    int k;
    FILE *f;
    dos_name(gm, path);
    k = fc_find(path);
    if (k >= 0) { fc[k].use = ++fc_clock; if (!fc[k].miss) return 1; if (!(strcmp(g_save_dir, g_data_dir) && bundled(gm))) return 0; }
    f = gm_fopen(gm, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}
int gm_file_delete(const char *gm) {
    char path[300];
    dos_name(gm, path);
    fc_drop(path);
    return remove(path) == 0;
}
int gm_file_rename(const char *a, const char *b) {
    char pa[300], pb[300];
    dos_name(a, pa);
    dos_name(b, pb);
    fc_drop(pa);
    fc_drop(pb);
    remove(pb);
    return rename(pa, pb) == 0;
}

/* A save or ini file written over the one already there: opened without truncating and written from its start, then
 * cut to the new length if it got shorter (rw_close).  With "wb" DOS freed the file's clusters at the open and
 * allocated them again at the first write: two more updates of both FAT copies and of the directory, each a head move
 * between the FAT and the data on an early IDE disk without a cache - three files at every save (FILE0, FILE9,
 * UNDERTALE.INI; the user's PCem: a pause at each save).  Overwritten in place, a file that keeps to its clusters
 * changes only its data and its directory entry.  The bytes written and the file left are the same. */
FILE *gm_fopen_rewrite(const char *gm, long *oldlen) {
    char path[300];
    FILE *f;
    dos_name(gm, path);
    fc_drop(path);
    f = fopen(path, "r+b");
    if (f) {
        *oldlen = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
        if (*oldlen < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); f = NULL; }
        else return f;
    }
    *oldlen = 0;
    return fopen(path, "wb");
}
int gm_fclose_rewrite(FILE *f, long oldlen) {
    int r = 0;
    if (fflush(f) == 0) {
        long len = ftell(f);
        if (len >= 0 && len < oldlen) r = ftruncate(fileno(f), (off_t)len);
    }
    return fclose(f) | r;
}

BI(file_exists) { ret_real(ret, gm_file_exists(AS(argc, a, 0))); }
BI(file_delete) { ret_real(ret, gm_file_delete(AS(argc, a, 0))); }
BI(file_rename) { ret_real(ret, gm_file_rename(AS(argc, a, 0), AS(argc, a, 1))); }

/* ---------------------------------------------------------- text files */
#define MAXTF 32
typedef struct TFile { int used, write, rewrite; char *buf; long len, pos, oldlen; FILE *f; } TFile;   /* rewrite: gm_fopen_rewrite */
static TFile tf[MAXTF];

static int tf_alloc(void) {
    int i;
    for (i = 1; i < MAXTF; i++) if (!tf[i].used) return i;
    return -1;
}
BI(file_text_open_read) {
    int i = tf_alloc();
    if (i < 0) { ret_real(ret, -1); return; }
    tf[i].buf = gm_read_all(AS(argc, a, 0), &tf[i].len);
    if (!tf[i].buf) { ret_real(ret, -1); return; }
    /* the runner skips a UTF-8 byte order mark (Notepad adds one) */
    tf[i].pos = (tf[i].len >= 3 && !memcmp(tf[i].buf, "\xEF\xBB\xBF", 3)) ? 3 : 0;
    tf[i].used = 1;
    tf[i].write = 0;
    tf[i].f = NULL;
    ret_real(ret, i);
}
static int tf_open_w(const char *name, const char *mode) {
    int i = tf_alloc(), rw = !strcmp(mode, "wb");
    long oldlen = 0;
    FILE *f;
    if (i < 0) return -1;
    if (!rw) { char path[300]; dos_name(name, path); fc_drop(path); }       /* (append) */
    f = rw ? gm_fopen_rewrite(name, &oldlen) : gm_fopen(name, mode);
    if (!f) return -1;
    tf[i].used = 1;
    tf[i].write = 1;
    tf[i].rewrite = rw;
    tf[i].oldlen = oldlen;
    tf[i].f = f;
    tf[i].buf = NULL;
    return i;
}
BI(file_text_open_write) { ret_real(ret, tf_open_w(AS(argc, a, 0), "wb")); }
BI(file_text_open_append) { ret_real(ret, tf_open_w(AS(argc, a, 0), "ab")); }
BI(file_text_close) {
    int i = AI(argc, a, 0);
    UNUSED;
    if (i <= 0 || i >= MAXTF || !tf[i].used) return;
    if (tf[i].f) { if (tf[i].rewrite) gm_fclose_rewrite(tf[i].f, tf[i].oldlen); else fclose(tf[i].f); }
    free(tf[i].buf);
    memset(&tf[i], 0, sizeof(TFile));
}
static TFile *tfr(int argc, RValue *a) {
    int i = AI(argc, a, 0);
    if (i <= 0 || i >= MAXTF || !tf[i].used || tf[i].write) return NULL;
    return &tf[i];
}
static TFile *tfw(int argc, RValue *a) {
    int i = AI(argc, a, 0);
    if (i <= 0 || i >= MAXTF || !tf[i].used || !tf[i].write) return NULL;
    return &tf[i];
}
BI(file_text_eof) { TFile *t = tfr(argc, a); ret_real(ret, !t || t->pos >= t->len); }
BI(file_text_read_string) {
    TFile *t = tfr(argc, a);
    long s;
    if (!t) { ret_cstr(ret, ""); return; }
    s = t->pos;
    while (t->pos < t->len && t->buf[t->pos] != '\n' && t->buf[t->pos] != '\r') t->pos++;
    ret_str(ret, str_new(t->buf + s, (int)(t->pos - s)));
}
BI(file_text_read_real) {
    TFile *t = tfr(argc, a);
    char *end, *p;
    double v;
    if (!t) { ret_real(ret, 0); return; }
    while (t->pos < t->len && isspace((unsigned char)t->buf[t->pos])) t->pos++;   /* as the runner */
    p = t->buf + t->pos;
    v = strtod(p, &end);
    if (*end == ',' && isdigit((unsigned char)end[1])) {
        /* written on a comma-decimal locale (the Linux original can do that): "1,23457e+06" */
        char tmp[64], *e2;
        size_t n = 0;
        double v2;
        while (n < sizeof tmp - 1 && p[n] && !isspace((unsigned char)p[n])) {
            tmp[n] = p[n] == ',' ? '.' : p[n];
            n++;
        }
        tmp[n] = 0;
        v2 = strtod(tmp, &e2);
        if (e2 - tmp > end - p) {
            v = v2;
            end = p + (e2 - tmp);
        }
    }
    t->pos = end - t->buf;
    ret_real(ret, v);
}
BI(file_text_readln) {
    TFile *t = tfr(argc, a);
    long s;
    if (!t) { ret_cstr(ret, ""); return; }
    s = t->pos;
    while (t->pos < t->len && t->buf[t->pos] != '\n') t->pos++;
    if (t->pos < t->len) t->pos++;
    ret_str(ret, str_new(t->buf + s, (int)(t->pos - s)));
}
BI(file_text_write_string) {
    TFile *t = tfw(argc, a);
    UNUSED;
    if (t && argc > 1) { GMStr *s = rv_tostr(&a[1]); fwrite(s->s, 1, s->len, t->f); str_unref(s); }
}
BI(file_text_write_real) {
    TFile *t = tfw(argc, a);
    char buf[64];
    double v = AN(argc, a, 1);
    UNUSED;
    if (!t) return;
    sprintf(buf, "%g ", v);   /* exactly what the GameMaker runner writes */
    fputs(buf, t->f);
}
BI(file_text_writeln) { TFile *t = tfw(argc, a); UNUSED; if (t) fputs("\r\n", t->f); }

/* ---------------------------------------------------------------- ini */
typedef struct IniKey { char *sec, *key, *val; } IniKey;
static IniKey *ik;
static int nik, capik, ini_open_flag, ini_dirty;
static char ini_name[256];

static char *sdup(const char *s, int n) {
    char *r = (char *)xmalloc(n + 1);
    memcpy(r, s, n);
    r[n] = 0;
    return r;
}
static void ini_free(void) {
    int i;
    for (i = 0; i < nik; i++) { free(ik[i].sec); free(ik[i].key); free(ik[i].val); }
    nik = 0;
}
static void ini_parse(const char *s) {
    char *sec = sdup("", 0);
    if (!memcmp(s, "\xEF\xBB\xBF", 3)) s += 3;   /* UTF-8 byte order mark */
    while (*s) {
        const char *e = s, *ls;
        int n;
        while (*e && *e != '\n') e++;
        ls = s;
        while (ls < e && (*ls == ' ' || *ls == '\t')) ls++;
        n = (int)(e - ls);
        while (n > 0 && (ls[n - 1] == '\r' || ls[n - 1] == ' ')) n--;
        if (n > 0 && ls[0] == '[') {
            const char *c = memchr(ls, ']', n);
            free(sec);
            sec = sdup(ls + 1, c ? (int)(c - ls - 1) : n - 1);
        } else if (n > 0 && ls[0] != ';') {
            const char *eq = memchr(ls, '=', n);
            if (eq) {
                int kl = (int)(eq - ls), vl;
                const char *v = eq + 1;
                while (kl > 0 && ls[kl - 1] == ' ') kl--;
                vl = (int)(ls + n - v);
                while (vl > 0 && *v == ' ') { v++; vl--; }
                if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') { v++; vl -= 2; }
                if (nik == capik) { capik = capik ? capik * 2 : 64; ik = (IniKey *)xrealloc(ik, sizeof(IniKey) * capik); }
                ik[nik].sec = sdup(sec, (int)strlen(sec));
                ik[nik].key = sdup(ls, kl);
                ik[nik].val = sdup(v, vl);
                nik++;
            }
        }
        s = *e ? e + 1 : e;
    }
    free(sec);
}
static int ini_find(const char *sec, const char *key) {
    int i;
    for (i = 0; i < nik; i++)
        if (!strcmp(ik[i].sec, sec) && !strcmp(ik[i].key, key)) return i;
    return -1;
}
static char *ini_serialize(void) {
    size_t cap = 64, len = 0;
    char *out;
    int i, j;
    for (i = 0; i < nik; i++) cap += strlen(ik[i].sec) + strlen(ik[i].key) + strlen(ik[i].val) + 16;
    out = (char *)xmalloc(cap);
    out[0] = 0;
    for (i = 0; i < nik; i++) {
        int first = 1;
        for (j = 0; j < i; j++) if (!strcmp(ik[j].sec, ik[i].sec)) { first = 0; break; }
        if (!first) continue;
        len += sprintf(out + len, "[%s]\r\n", ik[i].sec);
        for (j = i; j < nik; j++)
            if (!strcmp(ik[j].sec, ik[i].sec)) len += sprintf(out + len, "%s=\"%s\"\r\n", ik[j].key, ik[j].val);
    }
    return out;
}
BI(ini_open) {
    UNUSED;
    ini_free();
    strncpy(ini_name, AS(argc, a, 0), 255);
    ini_name[255] = 0;
    ini_open_flag = 1;
    ini_dirty = 0;
    {
        long n;
        char *b = gm_read_all(ini_name, &n);
        if (b) { ini_parse(b); free(b); }
    }
}
BI(ini_open_from_string) {
    UNUSED;
    ini_free();
    ini_name[0] = 0;
    ini_open_flag = 1;
    ini_dirty = 0;
    ini_parse(AS(argc, a, 0));
}
BI(ini_close) {
    char *s = ini_serialize();
    if (ini_open_flag && ini_name[0] && ini_dirty) {
        long oldlen;
        FILE *f = gm_fopen_rewrite(ini_name, &oldlen);
        if (f) { fputs(s, f); gm_fclose_rewrite(f, oldlen); }
    }
    ret_cstr(ret, s);
    free(s);
    ini_free();
    ini_open_flag = 0;
    UNUSED;
}
BI(ini_read_string) {
    int i = ini_find(AS(argc, a, 0), AS(argc, a, 1));
    if (i >= 0) ret_cstr(ret, ik[i].val);
    else if (argc > 2) ret_str(ret, rv_tostr(&a[2]));
    else ret_cstr(ret, "");
}
BI(ini_read_real) {
    int i = ini_find(AS(argc, a, 0), AS(argc, a, 1));
    if (i >= 0) {
        char *end;
        double v = strtod(ik[i].val, &end);
        if (end == ik[i].val) v = AN(argc, a, 2);
        ret_real(ret, v);
    } else ret_real(ret, AN(argc, a, 2));
}
static void ini_set(const char *sec, const char *key, const char *val) {
    int i = ini_find(sec, key);
    ini_dirty = 1;
    if (i >= 0) { free(ik[i].val); ik[i].val = sdup(val, (int)strlen(val)); return; }
    if (nik == capik) { capik = capik ? capik * 2 : 64; ik = (IniKey *)xrealloc(ik, sizeof(IniKey) * capik); }
    ik[nik].sec = sdup(sec, (int)strlen(sec));
    ik[nik].key = sdup(key, (int)strlen(key));
    ik[nik].val = sdup(val, (int)strlen(val));
    nik++;
}
BI(ini_write_string) {
    GMStr *v = argc > 2 ? rv_tostr(&a[2]) : NULL;
    UNUSED;
    ini_set(AS(argc, a, 0), AS(argc, a, 1), v ? v->s : "");
    if (v) str_unref(v);
}
BI(ini_write_real) {
    char buf[320];       /* any double in "%f" (64 overflowed from ~1e57) */
    double v = AN(argc, a, 2);
    UNUSED;
    sprintf(buf, "%f", v);
    ini_set(AS(argc, a, 0), AS(argc, a, 1), buf);
}
BI(ini_section_exists) {
    int i;
    const char *s = AS(argc, a, 0);
    ret_real(ret, 0);
    for (i = 0; i < nik; i++) if (!strcmp(ik[i].sec, s)) { ret_real(ret, 1); return; }
}
BI(ini_key_exists) { ret_real(ret, ini_find(AS(argc, a, 0), AS(argc, a, 1)) >= 0); }
BI(ini_key_delete) {
    int i = ini_find(AS(argc, a, 0), AS(argc, a, 1));
    UNUSED;
    if (i < 0) return;
    free(ik[i].sec); free(ik[i].key); free(ik[i].val);
    memmove(&ik[i], &ik[i + 1], sizeof(IniKey) * (nik - i - 1));
    nik--;
    ini_dirty = 1;
}

/* ------------------------------------------------------------- buffers */
#define MAXBUF 16
typedef struct Buf { int used; uint8_t *d; int size, pos; } Buf;
static Buf bufs[MAXBUF];
BI(buffer_create) {
    int i, sz = AI(argc, a, 0);
    for (i = 1; i < MAXBUF; i++)
        if (!bufs[i].used) {
            bufs[i].used = 1;
            bufs[i].size = sz > 0 ? sz : 1;
            bufs[i].d = (uint8_t *)xcalloc(bufs[i].size, 1);
            bufs[i].pos = 0;
            ret_real(ret, i);
            return;
        }
    ret_real(ret, -1);
}
static Buf *getbuf(int argc, RValue *a) {
    int i = AI(argc, a, 0);
    return (i > 0 && i < MAXBUF && bufs[i].used) ? &bufs[i] : NULL;
}
BI(buffer_delete) { Buf *b = getbuf(argc, a); UNUSED; if (b) { free(b->d); memset(b, 0, sizeof(*b)); } }
BI(buffer_get_size) { Buf *b = getbuf(argc, a); ret_real(ret, b ? b->size : 0); }
BI(buffer_write) {
    Buf *b = getbuf(argc, a);
    UNUSED;
    if (!b || argc < 3) return;
    if (a[2].type == VT_STR) {
        int n = a[2].s->len + 1;
        if (b->pos + n > b->size) { b->size = (b->pos + n) * 2; b->d = (uint8_t *)xrealloc(b->d, b->size); }
        memcpy(b->d + b->pos, a[2].s->s, n);
        b->pos += n;
    } else {
        double v = rv_num(&a[2]);
        if (b->pos + 8 > b->size) { b->size = (b->pos + 8) * 2; b->d = (uint8_t *)xrealloc(b->d, b->size); }
        memcpy(b->d + b->pos, &v, 8);
        b->pos += 8;
    }
}
BI(buffer_read) {
    Buf *b = getbuf(argc, a);
    if (!b) { ret_real(ret, 0); return; }
    if (AI(argc, a, 1) == 11) {
        int s = b->pos;
        while (b->pos < b->size && b->d[b->pos]) b->pos++;
        ret_str(ret, str_new((char *)b->d + s, b->pos - s));
        if (b->pos < b->size) b->pos++;
    } else {
        double v = 0;
        if (b->pos + 8 <= b->size) memcpy(&v, b->d + b->pos, 8);
        b->pos += 8;
        ret_real(ret, v);
    }
}
BI(buffer_save_async) { UNUSED; ret_real(ret, -1); }
BI(buffer_load_async) { UNUSED; ret_real(ret, -1); }
BI(buffer_async_group_begin) { UNUSED; }
BI(buffer_async_group_end) { UNUSED; ret_real(ret, -1); }
BI(buffer_async_group_option) { UNUSED; }

const BiEntry bi_file[] = {
    REG(file_exists), REG(file_delete), REG(file_rename),
    REG(file_text_open_read), REG(file_text_open_write), REG(file_text_open_append), REG(file_text_close),
    REG(file_text_eof), REG(file_text_read_string), REG(file_text_read_real), REG(file_text_readln),
    REG(file_text_write_string), REG(file_text_write_real), REG(file_text_writeln),
    REG(ini_open), REG(ini_open_from_string), REG(ini_close), REG(ini_read_string), REG(ini_read_real),
    REG(ini_write_string), REG(ini_write_real), REG(ini_section_exists), REG(ini_key_exists), REG(ini_key_delete),
    REG(buffer_create), REG(buffer_delete), REG(buffer_get_size), REG(buffer_write), REG(buffer_read),
    REG(buffer_save_async), REG(buffer_load_async), REG(buffer_async_group_begin), REG(buffer_async_group_end),
    REG(buffer_async_group_option),
    {NULL, NULL}
};
