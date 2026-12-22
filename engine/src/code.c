/* Code pages: the game's byte code stays in GAME.DAT and is loaded page by page when first run.
 *
 * A page (conv/codegen.py: build_pages) holds a few consecutive code entries and the string
 * literals they use.  Loaded pages are kept up to a memory budget; the least recently used one
 * that is not being executed goes first.  String literals become ordinary reference counted
 * strings the first time they are pushed, so a value outlives the page it came from.
 */
#include "gm.h"
#include "opcodes.h"

static uint32_t cpag_off;            /* file offset of the page data */
static uint32_t cnam_off, cnam_size;
static size_t code_bytes;            /* held by loaded pages */
static size_t code_budget = 768u * 1024;
static unsigned long st_loads, st_evicts;
/* One bit per loaded page. Scan in page order so ties still pick the lowest
 * page index, without visiting the whole directory for every eviction. */
static uint32_t *resident;
static int resident_words;

void code_set_budget(size_t bytes) { code_budget = bytes; }
/* main.c mem_guard: the budget down by what the guard had the cache give back (not below 128 KB) */
void code_lower_budget(size_t by) {
    size_t floor = 128u * 1024;
    code_budget = code_budget > floor + by ? code_budget - by : (code_budget > floor ? floor : code_budget);
}
size_t code_mem_used(void) { return code_bytes; }

void code_load_tables(void) {
    uint32_t off, size, hdr[4], i;
    game_section("CODE", &off, &size);
    game_read_into(hdr, off, 16);
    if (hdr[3] != OP_SIGNATURE)
        fatal("GAME.DAT was made for another version of this program (run the converter again)");
    G.ncode = (int)hdr[0];
    G.npages = (int)hdr[1];
    G.code_depth = (int)hdr[2];
    if (size != 16 + (uint32_t)G.ncode * sizeof(CodeEnt) + (uint32_t)G.npages * 8) fatal("GAME.DAT: bad CODE section");
    G.code = (CodeEnt *)xmalloc(sizeof(CodeEnt) * (G.ncode + 1));
    game_read_into(G.code, off + 16, (uint32_t)G.ncode * sizeof(CodeEnt));
    resident_words = (G.npages + 31) / 32;
    resident = (uint32_t *)xcalloc(resident_words, sizeof *resident);
    G.page = (PageRef *)xmalloc(sizeof(PageRef) * (G.npages + 1));
    {
        uint32_t *dir = (uint32_t *)game_read(off + 16 + (uint32_t)G.ncode * sizeof(CodeEnt), (uint32_t)G.npages * 8);
        for (i = 0; i < (uint32_t)G.npages; i++) {
            G.page[i].p = NULL;
            G.page[i].off = dir[i * 2];
            G.page[i].size = dir[i * 2 + 1];
        }
        free(dir);
    }
    game_section("CPAG", &cpag_off, &size);
    game_section("CNAM", &cnam_off, &cnam_size);
}

/* what a literal made by code_string() takes: counted with the page that made it */
#define LITERAL_COST(len) ((size_t)sizeof(GMStr) + (len) + 1 + 16)
static void page_free(CodePage *pg) {
    const uint32_t *hdr = (const uint32_t *)(pg + 1);
    uint32_t i, n = hdr[1];
    vm_nskip_forget(pg);
    for (i = 0; i < n; i++) {
        GMStr *s = pg->strs[i];
        if ((uintptr_t)s & 1) continue;
        if (s != g_empty_str) code_bytes -= LITERAL_COST(s->len);
        str_unref(s);
    }
    if (sizeof(GMStr *) != 4) free(pg->strs);
    resident[pg->id >> 5] &= ~(1u << (pg->id & 31));
    G.page[pg->id].p = NULL;
    code_bytes -= pg->size;
    st_evicts++;
    free(pg);
}

/* make room: drop least recently used pages that are not running */
static CodePage *loading;
static void code_trim(size_t target) {
    while (code_bytes > target) {
        CodePage *best = NULL;
        int word;
        for (word = 0; word < resident_words; word++) {
            uint32_t bits = resident[word];
            while (bits) {
                int i = word * 32 + __builtin_ctz(bits);
                CodePage *pg = G.page[i].p;
                bits &= bits - 1;
                if (pg != loading && (!best || (int32_t)(pg->stamp - best->stamp) < 0) && !vm_page_in_use(pg))
                    best = pg;
            }
        }
        if (!best) break;
        page_free(best);
    }
}

size_t code_release(size_t bytes) {
    size_t before = code_bytes;
    code_trim(before > bytes ? before - bytes : 0);
    return before - code_bytes;
}

CodePage *code_page_load(int page) {
    PageRef *pr = &G.page[page];
    CodePage *pg;
    uint32_t *hdr;
    if (page < 0 || page >= G.npages) fatal("bad code page %d", page);
    pg = (CodePage *)xmalloc(sizeof(CodePage) + pr->size);
    hdr = (uint32_t *)(pg + 1);
    game_read_into(hdr, cpag_off + pr->off, pr->size);
    if (pr->size < 8 || hdr[0] > pr->size || 8 + hdr[0] + (uint64_t)hdr[1] * 4 > pr->size) fatal("GAME.DAT: bad code page %d", page);
    pg->stamp = 0;
    pg->size = (uint32_t)sizeof(CodePage) + pr->size;
    pg->id = page;
    pg->code = (const uint8_t *)(hdr + 2);
    /* the string slots of the file (32-bit) are the pointer table itself on a 32-bit machine */
    if (sizeof(GMStr *) == 4) pg->strs = (GMStr **)((uint8_t *)(hdr + 2) + hdr[0]);
    else {
        const uint32_t *slot = (const uint32_t *)((uint8_t *)(hdr + 2) + hdr[0]);
        uint32_t i;
        pg->strs = (GMStr **)xmalloc(sizeof(GMStr *) * (hdr[1] + 1));
        for (i = 0; i < hdr[1]; i++) pg->strs[i] = (GMStr *)(uintptr_t)slot[i];
    }
    resident[page >> 5] |= 1u << (page & 31);
    pr->p = pg;
    code_bytes += pg->size;
    pg->big = pg->size > code_budget / 2;
    st_loads++;
    loading = pg;
    code_trim(code_budget);
    loading = NULL;
    return pg;
}

/* a page that takes a large share of the budget, or a piece of a long entry cut into pages, is
 * not worth keeping (one-off initialisation scripts): free it as soon as it has finished */
void code_page_done(CodePage *pg) {
    if (!vm_page_in_use(pg)) page_free(pg);
}

GMStr *code_string(CodePage *pg, int idx) {
    uintptr_t v = (uintptr_t)pg->strs[idx];
    if (v & 1) {
        const uint8_t *rec = (const uint8_t *)(pg + 1) + (v >> 1);
        int len = rec[0] | (rec[1] << 8);
        GMStr *s = g_empty_str;
        if (len) {
            s = str_new((const char *)rec + 2, len);
            s->src = cpag_off + G.page[pg->id].off + (uint32_t)(v >> 1);
            code_bytes += LITERAL_COST(len);
        }
        pg->strs[idx] = s;
        return s;
    }
    return pg->strs[idx];
}

/* A literal by its place in GAME.DAT (record: u16 length, bytes).  The last ones read are kept:
 * text that is looked up every frame does not go to the disk every frame. */
#define LIT_CACHE 64
/* two ways a set, the set from a hash of the place: with one way and (src / 2) % 64, two literals 128 bytes
 * apart that a dialogue box shows every frame took turns in one slot, 2-4 disk reads every frame */
static GMStr *lit_cache[LIT_CACHE][2];
static uint8_t lit_last[LIT_CACHE];
GMStr *code_literal(uint32_t src) {
    unsigned set = ((src * 2654435761u) >> 26) & (LIT_CACHE - 1);
    GMStr **slot, *s;
    uint8_t hdr[2];
    uint32_t t0;
    if ((s = lit_cache[set][0]) && s->src == src) { lit_last[set] = 0; str_ref(s); return s; }
    if ((s = lit_cache[set][1]) && s->src == src) { lit_last[set] = 1; str_ref(s); return s; }
    lit_last[set] ^= 1;                  /* the way not used last is replaced */
    slot = &lit_cache[set][lit_last[set]];
    t0 = plat_time_ms();
    if (df_read(G.df, src, hdr, 2) != 2) fatal("GAME.DAT read error");
    s = str_alloc(hdr[0] | (hdr[1] << 8));
    if (s->len && df_read(G.df, src + 2, s->s, (uint32_t)s->len) != (uint32_t)s->len) fatal("GAME.DAT read error");
    g_io[0].n++; g_io[0].bytes += 2 + s->len; g_io[0].ms += plat_time_ms() - t0;
    s->src = src;
    if (*slot) str_unref(*slot);
    *slot = s;
    str_ref(s);
    return s;
}

const char *code_name(int ci) {
    static char buf[96];
    uint32_t o[2];
    buf[0] = 0;
    if (!G.df || !cnam_size || ci < 0 || ci >= G.ncode) return "?";
    if (df_read(G.df, cnam_off + 4 * (uint32_t)ci, o, 8) == 8 && o[1] > o[0]) {
        uint32_t n = o[1] - o[0];
        if (n > sizeof buf - 1) n = sizeof buf - 1;
        n = df_read(G.df, cnam_off + 4 * (uint32_t)(G.ncode + 1) + o[0], buf, n);
        buf[n] = 0;
    }
    return buf;
}

void code_debug_stats(void) {
    int i, n = 0;
    for (i = 0; i < G.npages; i++) if (G.page[i].p) n++;
    printf("code pages: %d of %d loaded (%u KB of %u KB budget), %lu loads, %lu dropped\n", n, G.npages,
           (unsigned)(code_bytes / 1024), (unsigned)(code_budget / 1024), st_loads, st_evicts);
}
