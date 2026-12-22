/* GAME.DAT loader */
#include "gm.h"

Game G;

typedef struct Rd { const uint8_t *p, *end; } Rd;
static uint32_t ru32(Rd *r) { uint32_t v; memcpy(&v, r->p, 4); r->p += 4; return v; }
static int32_t ri32(Rd *r) { int32_t v; memcpy(&v, r->p, 4); r->p += 4; return v; }
static float rf32(Rd *r) { float v; memcpy(&v, r->p, 4); r->p += 4; return v; }

static uint32_t nsec;
static uint8_t sectab[64 * 12];

IoStat g_io[4];
void game_read_into(void *dst, uint32_t off, uint32_t size) {
    uint32_t t0 = plat_time_ms();
    if (size && df_read(G.df, off, dst, size) != size) fatal("GAME.DAT read error");
    g_io[0].n++; g_io[0].bytes += size; g_io[0].ms += plat_time_ms() - t0;
}
void *game_read(uint32_t off, uint32_t size) {
    uint8_t *b = (uint8_t *)xmalloc(size ? size : 1);
    game_read_into(b, off, size);
    return b;
}
static int section_info(const char *id, uint32_t *off, uint32_t *size);
int game_section(const char *id, uint32_t *off, uint32_t *size) { return section_info(id, off, size); }
static int section_info(const char *id, uint32_t *off, uint32_t *size) {
    uint32_t i;
    for (i = 0; i < nsec; i++) {
        const uint8_t *e = sectab + 12 * i;
        if (!memcmp(e, id, 4)) {
            memcpy(off, e + 4, 4);
            memcpy(size, e + 8, 4);
            return 1;
        }
    }
    fatal("GAME.DAT: section %s missing", id);
    return 0;
}
static const uint8_t *last_sec;
static void free_section(void) {
    if (last_sec) free((void *)last_sec);
    last_sec = NULL;
}
/* load a whole section into memory (kept for the program's lifetime) */
static const uint8_t *find_section(const char *id, uint32_t *size) {
    uint32_t off, sz;
    section_info(id, &off, &sz);
    if (size) *size = sz;
    return (const uint8_t *)game_read(off, sz);
}

static GMStr *S(uint32_t id) { return id < (uint32_t)G.nstr ? G.str[id] : g_empty_str; }

/* a Japanese font's glyph table, at its first use (game_load) */
void font_glyphs_load(Font *fn) {
    uint8_t *b;
    Rd r;
    int k;
    if (fn->glyphs || fn->nglyphs <= 0 || !fn->glyph_off) return;
    b = (uint8_t *)game_read(fn->glyph_off, (uint32_t)fn->nglyphs * 28);
    r.p = b; r.end = b + (uint32_t)fn->nglyphs * 28;
    fn->glyphs = (Glyph *)xmalloc(sizeof(Glyph) * fn->nglyphs);
    for (k = 0; k < fn->nglyphs; k++) {
        Glyph *g = &fn->glyphs[k];
        g->ch = ri32(&r);
        g->x = ri32(&r);
        g->y = ri32(&r);
        g->w = ri32(&r);
        g->h = ri32(&r);
        g->shift = ri32(&r);
        g->offset = ri32(&r);
        if (g->ch < 256) fn->ascii[g->ch] = g;
    }
    free(b);
}

int game_load(const char *path) {
    uint32_t font_sec, font_sz;
    Rd r;
    int *frame_pool;
    uint32_t i, n, sz;
    const uint8_t *p;
    uint8_t hdr[12];
    G.df = df_open(path, 3);   /* code pages, literals, room data: three regions at once */
    if (!G.df) return 0;
    if (df_read(G.df, 0, hdr, 12) != 12 || memcmp(hdr, "UTDOSGM2", 8))
        fatal("%s: not a GAME.DAT of this version (run the converter again)", path);
    memcpy(&nsec, hdr + 8, 4);
    if (nsec > 64) fatal("GAME.DAT: too many sections");
    if (df_read(G.df, 12, sectab, 12 * nsec) != 12 * nsec) fatal("GAME.DAT: bad section table");
    g_empty_str = str_newz("");
    g_empty_str->ref = -1;

    /* strings */
    p = find_section("STRG", &sz);
    r.p = p;
    n = ru32(&r);
    G.nstr = n;
    /* On DOS a pointer fits the 32-bit file offset it replaces. The string
     * blob and its directory remain resident for the same lifetime. */
#if UINTPTR_MAX == UINT32_MAX
    G.str = (GMStr **)(p + 4);
#else
    G.str = (GMStr **)xmalloc(sizeof(GMStr *) * n);
#endif
    {
        const uint8_t *blob = p + 4 + 4 * n;
        for (i = 0; i < n; i++) {
            uint32_t off;
            memcpy(&off, p + 4 + 4 * i, sizeof off);
            G.str[i] = (GMStr *)(blob + off);
        }
    }

    mem_note("strings");
    /* code: tables only, the pages are loaded when first run */
    code_load_tables();
    p = find_section("CNST", &sz);
    r.p = p;
    G.nconst = ru32(&r);
    G.consts = (const double *)r.p;

    mem_note("code");
    /* builtin name tables */
    free_section();
    p = find_section("BINS", &sz);
    last_sec = p;
    r.p = p;
    G.nbifn = ru32(&r);
    G.bifn = (BuiltinFn *)xmalloc(sizeof(BuiltinFn) * G.nbifn);
    G.bifn_names = (GMStr **)xmalloc(sizeof(GMStr *) * G.nbifn);
    for (i = 0; i < (uint32_t)G.nbifn; i++) {
        G.bifn_names[i] = S(ru32(&r));
        G.bifn[i] = builtin_lookup(G.bifn_names[i]->s);
    }
    G.nbivar = ru32(&r);
    G.bivar_map = (int *)xmalloc(sizeof(int) * G.nbivar);
    for (i = 0; i < (uint32_t)G.nbivar; i++) {
        GMStr *nm = S(ru32(&r));
        int id = bvar_lookup(nm->s);
        if (id < 0) {
            fprintf(stderr, "warning: unknown builtin variable %s\n", nm->s);
            id = BV_UNKNOWN;
        }
        G.bivar_map[i] = id;
    }

    free_section();
    p = find_section("VARS", &sz);
    last_sec = p;
    r.p = p;
    G.nslots = ru32(&r);

    free_section();
    p = find_section("SCPT", &sz);
    last_sec = p;
    r.p = p;
    G.nscripts = ru32(&r);
    G.script_code = (int *)xmalloc(sizeof(int) * G.nscripts);
    G.script_names = (GMStr **)xmalloc(sizeof(GMStr *) * G.nscripts);
    for (i = 0; i < (uint32_t)G.nscripts; i++) {
        G.script_names[i] = S(ru32(&r));
        G.script_code[i] = ri32(&r);
    }

    /* objects: tables as the converter laid them out (events resolved through the parents) */
    {
        uint32_t ooff, osz, hdr[5], nev, nsub, ncodes, pos;
        uint32_t *evtab;
        SubEv *subtab;
        uint8_t *recs;
        enum { REC = 88 };
        section_info("OBJT", &ooff, &osz);
        game_read_into(hdr, ooff, 20);
        G.nobj = (int)hdr[0];
        G.nhandlers = (int)hdr[1];
        nev = hdr[2];
        nsub = hdr[3];
        ncodes = hdr[4];
        if (osz != 20 + (uint32_t)G.nobj * REC + (uint32_t)G.nhandlers * sizeof(Handler) + nev * 4 + nsub * 8 + ncodes * 4)
            fatal("GAME.DAT: bad OBJT section");
        G.obj = (Object *)xcalloc(G.nobj + 1, sizeof(Object));
        G.handlers = (Handler *)xmalloc(sizeof(Handler) * (G.nhandlers + 1));
        evtab = (uint32_t *)xmalloc(4 * (nev + 1));
        subtab = (SubEv *)xmalloc(sizeof(SubEv) * (nsub + 1));
        G.hcodes = (const int32_t *)xmalloc(4 * (ncodes + 1));
        pos = ooff + 20 + (uint32_t)G.nobj * REC;
        game_read_into(G.handlers, pos, (uint32_t)G.nhandlers * sizeof(Handler));
        pos += (uint32_t)G.nhandlers * sizeof(Handler);
        game_read_into(evtab, pos, nev * 4);
        pos += nev * 4;
        game_read_into(subtab, pos, nsub * 8);
        pos += nsub * 8;
        game_read_into((void *)G.hcodes, pos, ncodes * 4);
        recs = (uint8_t *)game_read(ooff + 20, (uint32_t)G.nobj * REC);
        for (i = 0; i < (uint32_t)G.nobj; i++) {
            Object *o = &G.obj[i];
            const uint8_t *q = recs + i * REC;
            uint32_t w[17];
            int16_t h3[3];
            int k;
            memcpy(w, q, 8);
            memcpy(h3, q + 8, 6);
            o->name = S(w[0]);
            o->depth = (int32_t)w[1];
            o->sprite = h3[0];
            o->mask = h3[1];
            o->parent = h3[2];
            o->visible = q[14];
            o->solid = q[15];
            o->persistent = q[16];
            memcpy(w, q + 20, 68);
            o->pre = (int32_t)w[0];
            o->post = (int32_t)w[1];
            o->evmask[0] = w[2];
            o->evmask[1] = w[3];
            o->evmask[2] = w[4];
            o->ev = evtab + w[5];
            o->nev = (uint8_t)w[6];
            for (k = 0; k < SUB_KINDS; k++) {
                o->sub[k] = subtab + w[7 + k];
                o->nsub[k] = (uint16_t)w[12 + k];
            }
        }
        free(recs);
        inst_init();
    }
    mem_note("objects");
    /* rooms: the list; views, instances and tiles are read on room entry */
    {
        uint32_t roff, rsz;
        section_info("ROOM", &roff, &rsz);
        p = find_section("RDIR", &sz);
        r.p = p;
        G.nroom = ru32(&r);
        G.room = (Room *)xcalloc(G.nroom + 1, sizeof(Room));
        for (i = 0; i < (uint32_t)G.nroom; i++) {
            Room *m = &G.room[i];
            m->name = S(ru32(&r));
            m->caption = S(ru32(&r));
            m->w = ri32(&r);
            m->h = ri32(&r);
            m->speed = ri32(&r);
            m->persistent = ri32(&r);
            m->bgcolor = ru32(&r);
            m->draw_bgcolor = ri32(&r);
            m->code = ri32(&r);
            m->flags = ri32(&r);
            m->view_off = roff + ru32(&r);
            m->ninst = ri32(&r);
            m->ntile = ri32(&r);
            m->inst_off = m->view_off + 8 * sizeof(RoomView) + 8 * sizeof(RoomBg);
            m->tile_off = m->inst_off + sizeof(RoomInst) * m->ninst;
        }
        n = ru32(&r);
        G.nroomorder = n;
        G.roomorder = (int *)xmalloc(sizeof(int) * (G.nroomorder ? G.nroomorder : 1));
        for (i = 0; i < n; i++) G.roomorder[i] = ri32(&r);
        free((void *)p);
    }

    mem_note("rooms");
    /* sprites (collision masks stay on disk until needed) */
    {
        uint32_t moff_sec, msz;
        section_info("MASK", &moff_sec, &msz);
        G.mask_base = moff_sec;
    }
    free_section();
    p = find_section("SPRT", &sz);
    last_sec = p;
    r.p = p;
    G.nspr = ru32(&r);
    G.spr = (Sprite *)xcalloc(G.nspr + 256, sizeof(Sprite));
    {
        /* room for sprites the game creates at runtime (sprite_create_from_surface) */
        extern int g_spr_static, g_spr_cap;
        g_spr_static = G.nspr;
        g_spr_cap = G.nspr + 256;
    }
    {
        /* the frame lists of all sprites share one block */
        Rd q = r;
        uint32_t total = 0;
        for (i = 0; i < (uint32_t)G.nspr; i++) {
            int nf;
            q.p += 11 * 4;
            nf = ri32(&q);
            total += nf > 0 ? nf : 0;
            q.p += (nf > 0 ? nf : 0) * 4 + 8;
        }
        frame_pool = (int *)xmalloc(sizeof(int) * (total + 1));
    }
    for (i = 0; i < (uint32_t)G.nspr; i++) {
        Sprite *s = &G.spr[i];
        int k;
        uint32_t moff;
        s->name = S(ru32(&r));
        s->w = ri32(&r);
        s->h = ri32(&r);
        s->ox = ri32(&r);
        s->oy = ri32(&r);
        s->bl = ri32(&r);
        s->br = ri32(&r);
        s->bb = ri32(&r);
        s->bt = ri32(&r);
        s->bbox_mode = ri32(&r);
        s->sep_masks = ri32(&r);
        s->nframes = ri32(&r);
        s->frames = frame_pool;
        for (k = 0; k < s->nframes; k++) s->frames[k] = ri32(&r);
        frame_pool += s->nframes > 0 ? s->nframes : 0;
        s->nmasks = ri32(&r);
        moff = ru32(&r);
        s->masks = NULL;
        s->mask_off = G.mask_base + moff;
    }

    mem_note("sprites");
    free_section();
    p = find_section("BGND", &sz);
    last_sec = p;
    r.p = p;
    G.nbg = ru32(&r);
    G.bg = (Background *)xcalloc(G.nbg + 1, sizeof(Background));
    for (i = 0; i < (uint32_t)G.nbg; i++) {
        G.bg[i].name = S(ru32(&r));
        G.bg[i].w = ri32(&r);
        G.bg[i].h = ri32(&r);
        G.bg[i].gfx = ri32(&r);
    }

    free_section();
    p = find_section("FONT", &sz);
    last_sec = p;
    r.p = p;
    G.nfont = ru32(&r);
    G.font = (Font *)xcalloc(G.nfont + 1, sizeof(Font));
    /* The nine Japanese fonts (fnt_ja_*, 5909 glyphs, 165 KB of tables) are only drawn with when the game is played in
     * Japanese: their glyph tables are read from GAME.DAT the first time one is used (cur_font, text_box), and until
     * then only the line height, worked out here as below, is known.  The tables then are the same as read here. */
    section_info("FONT", &font_sec, &font_sz);
    for (i = 0; i < (uint32_t)G.nfont; i++) {
        Font *fn = &G.font[i];
        int k;
        fn->name = S(ru32(&r));
        fn->size = ri32(&r);
        fn->bold = ri32(&r);
        fn->italic = ri32(&r);
        fn->first = ri32(&r);
        fn->last = ri32(&r);
        fn->sx = rf32(&r);
        fn->sy = rf32(&r);
        fn->gfx = ri32(&r);
        fn->nglyphs = ri32(&r);
        if (fn->nglyphs > 0 && fn->name && !strncmp(fn->name->s, "fnt_ja_", 7)) {
            int mh = -1;
            fn->glyph_off = font_sec + (uint32_t)(r.p - p);
            for (k = 0; k < fn->nglyphs; k++) {
                int ch = ri32(&r), h;
                r.p += 12;                  /* x, y, w */
                h = ri32(&r);
                r.p += 8;                   /* shift, offset */
                if (h > fn->line_h) fn->line_h = h;
                if (ch == 'M') mh = h;      /* (the last glyph of 'M' wins, as ascii['M'] below) */
            }
            if (mh >= 0) fn->line_h = mh;
            continue;
        }
        fn->glyphs = (Glyph *)xmalloc(sizeof(Glyph) * (fn->nglyphs ? fn->nglyphs : 1));
        for (k = 0; k < fn->nglyphs; k++) {
            Glyph *g = &fn->glyphs[k];
            g->ch = ri32(&r);
            g->x = ri32(&r);
            g->y = ri32(&r);
            g->w = ri32(&r);
            g->h = ri32(&r);
            g->shift = ri32(&r);
            g->offset = ri32(&r);
            if (g->ch < 256) fn->ascii[g->ch] = g;
            if (g->h > fn->line_h) fn->line_h = g->h;
        }
        if (fn->ascii['M']) fn->line_h = fn->ascii['M']->h;
    }

    free_section();
    p = find_section("PATH", &sz);
    last_sec = p;
    r.p = p;
    G.npath = ru32(&r);
    G.path = (Path *)xcalloc(G.npath + 1, sizeof(Path));
    for (i = 0; i < (uint32_t)G.npath; i++) {
        Path *pa = &G.path[i];
        int k;
        pa->name = S(ru32(&r));
        pa->smooth = ri32(&r);
        pa->closed = ri32(&r);
        pa->precision = ri32(&r);
        pa->npts = ri32(&r);
        pa->pts = (PathPt *)xmalloc(sizeof(PathPt) * (pa->npts ? pa->npts : 1));
        for (k = 0; k < pa->npts; k++) {
            pa->pts[k].x = rf32(&r);
            pa->pts[k].y = rf32(&r);
            pa->pts[k].speed = rf32(&r);
        }
    }

    free_section();
    p = find_section("SOND", &sz);
    last_sec = p;
    r.p = p;
    G.nsnd = ru32(&r);
    G.snd = (Sound *)xcalloc(G.nsnd + 1, sizeof(Sound));
    for (i = 0; i < (uint32_t)G.nsnd; i++) {
        Sound *s = &G.snd[i];
        s->name = S(ru32(&r));
        s->kind = ru32(&r);
        s->volume = rf32(&r);
        s->pitch = rf32(&r);
        s->offset = ru32(&r);
        s->length = ru32(&r);
        s->rate = ru32(&r);
        s->bits = ru32(&r);
        s->loop_start = ru32(&r);
        s->samples = ru32(&r);
        s->gain = 1.0;
        s->apitch = 1.0;
    }

    free_section();
    p = find_section("PALT", &sz);
    memcpy(G.pal, p, 768);
    G.inv565 = p + 768;

    free_section();
    p = find_section("GEN8", &sz);
    last_sec = p;
    r.p = p;
    G.name = S(ru32(&r));
    G.win_w = ri32(&r);
    G.win_h = ri32(&r);
    G.last_obj_id = ri32(&r);
    free_section();
    return 1;
}

/* Variable names are needed only by the few functions that take a variable name as a string:
 * the table (44 KB) is read from GAME.DAT when such a call comes and kept to the end of that frame
 * (game_vars_release): the native scripts look up their variables in batches - 129 lookups at start-up
 * read it 129 times, 10 s on a 386 with an IDE disk. */
static const uint8_t *vars_tab;
void game_vars_release(void) {
    if (vars_tab) { free((void *)vars_tab); vars_tab = NULL; }
}
int game_var_slot(const char *name) {
    uint32_t sz, n, i;
    const uint8_t *p = vars_tab ? vars_tab : (vars_tab = find_section("VARS", &sz));
    const uint32_t *offs = (const uint32_t *)(p + 4);
    const char *chars;
    int found = -1;
    memcpy(&n, p, 4);
    chars = (const char *)(p + 4 + 4 * (n + 1));
    for (i = 0; i < n; i++)
        if (!strcmp(chars + offs[i], name)) { found = (int)i; break; }
    return found;
}
/* The slots of several names in one pass over the table (natives.c, at start-up): names[0 .. n - 1] in strcmp
 * order; slots[i][0 .. 2] = the first three slots named names[i], -1 where there is none. */
void game_var_slots(const char *const *names, int n, int (*slots)[3]) {
    uint32_t sz, cnt, i;
    const uint8_t *p = vars_tab ? vars_tab : (vars_tab = find_section("VARS", &sz));
    const uint32_t *offs = (const uint32_t *)(p + 4);
    const char *chars;
    int k;
    memcpy(&cnt, p, 4);
    chars = (const char *)(p + 4 + 4 * (cnt + 1));
    for (k = 0; k < n; k++) slots[k][0] = slots[k][1] = slots[k][2] = -1;
    for (i = 0; i < cnt; i++) {
        const char *nm = chars + offs[i];
        int lo = 0, hi = n - 1;
        while (lo <= hi) {
            int m = (lo + hi) >> 1, c = strcmp(nm, names[m]);
            if (!c) {
                for (k = 0; k < 3; k++) if (slots[m][k] < 0) { slots[m][k] = (int)i; break; }
                break;
            }
            if (c < 0) hi = m - 1; else lo = m + 1;
        }
    }
}
int game_var_slot_n(const char *name, int n) {
    uint32_t sz, cnt, i;
    const uint8_t *p = vars_tab ? vars_tab : (vars_tab = find_section("VARS", &sz));
    const uint32_t *offs = (const uint32_t *)(p + 4);
    const char *chars;
    memcpy(&cnt, p, 4);
    chars = (const char *)(p + 4 + 4 * (cnt + 1));
    for (i = 0; i < cnt; i++)
        if (!strcmp(chars + offs[i], name) && n-- == 0) return (int)i;
    return -1;
}
const char *game_var_name(int slot) {
    static char buf[64];
    uint32_t sz, n;
    const uint8_t *p;
    buf[0] = 0;
    if (!G.df || slot < 0 || slot >= G.nslots) return "?";
    p = find_section("VARS", &sz);
    memcpy(&n, p, 4);
    strncpy(buf, (const char *)(p + 4 + 4 * (n + 1)) + ((const uint32_t *)(p + 4))[slot], sizeof buf - 1);
    buf[sizeof buf - 1] = 0;
    free((void *)p);
    return buf;
}

int find_object(const char *name) {
    int i;
    for (i = 0; i < G.nobj; i++)
        if (!strcmp(G.obj[i].name->s, name)) return i;
    return -1;
}

const uint8_t *sprite_masks(Sprite *s) {
    if (!s->masks && s->nmasks && !s->dynamic)
        s->masks = (const uint8_t *)game_read(s->mask_off, (uint32_t)s->nmasks * ((s->w + 7) / 8) * s->h);
    return s->masks;
}
