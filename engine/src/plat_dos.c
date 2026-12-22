/* MS-DOS platform layer (DJGPP + CWSDPMI)
 *  video : VESA 640x480x8 or 320x240x8 (linear or banked) | VGA mode X 320x240; optional page-flipped vsync;
 *          the 16-colour modes EGA 320x200 (0Dh) and VGA 640x480 (12h), planar, their picture from ega.c
 *  input : INT 9 keyboard handler
 *  sound : Sound Blaster 16 (16-bit stereo) / SB 2.0-Pro (8-bit mono), auto-init DMA,
 *          mixed from the main loop by polling the DMA position.
 */
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <dos.h>
#include <sys/movedata.h>
#include <sys/farptr.h>
#include <sys/segments.h>
#include <crt0.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "plat.h"
#include "gm.h"
#include "gfx.h"
#include "ega.h"

PlatOpts g_plat = {0, 0, 22050, 0, 0, 0, 0x220, 5, 1, 5, 2};

/* On compact builds let CWSDPMI page cold code and data. Lock the interrupt
 * routines and everything they touch before installing the vectors. */
#ifdef UT_COMPACT
int _crt0_startup_flags = 0;
#define LOCK_DATA(v) _go32_dpmi_lock_data((void *)&(v), sizeof(v))
#else
int _crt0_startup_flags = _CRT0_FLAG_LOCK_MEMORY;
#endif

/* ------------------------------------------------------------- big blocks: pages from the DPMI host
 * (2026-11-28) malloc never gives memory back to the DPMI host, and the game's big blocks - a room's tile list and
 * tile picture cache (130-150 KB each), its foreground layers, large images of the graphics cache - are given back and
 * asked for again at other sizes from room to room.  The holes they left filled with small blocks, the next big block
 * no longer fitted anywhere, and the heap grew again: on the PCem rig (386DX-40, 8 MB, no 387) 6.15's heap grew by
 * 530 KB in a Snowdin walk while 0.6-1.5 MB stood free inside it in pieces, until the host had no free page left and
 * CWSDPMI paged to its swap file (room changes slower and slower; with the disk nearly full, "Swap disk full!").
 *
 * Here a block of BIG_MIN bytes or more lies in one region of addresses taken at the first such block: a DPMI block
 * (0501h) whose pages are all made uncommitted at once (DPMI 1.0 0507h, which CWSDPMI has - its own null-pointer guard
 * uses it), so the region costs only its page tables (4 KB per 4 MB).  A block's pages get memory from the host
 * (0507h) the first time they are used; a freed block's pages keep it, for
 * the next block there (no DPMI call: walking from room to room the same pages serve again); and when the free memory
 * runs short (mem_shortfall, main.c) unused pages give back as much as is short (big_trim, from the region's top: the
 * low ones serve again first) before any cache is emptied.  The addresses can be cut up at will - one and a half times
 * the free memory of them, for the blocks in it - while the memory
 * is whole pages of the host's, good for any size.  (A DPMI block for each, 0501h/0502h, would not do: CWSDPMI never
 * uses a freed block's addresses again, and after ~10000 blocks its page tables ran out.  CWSDPMI has no 0504h.  Both
 * tried on the rig, tests/dpmitest*.c.)
 * The link wraps malloc, calloc, realloc and free (Makefile --wrap), so every caller, the game's and the C library's,
 * goes through here.  Blocks under BIG_MIN, a block that grows past it with realloc (it stays in the heap: growing
 * arrays settle at their largest size), and every block when the host refuses (no near pointers, no region, the region
 * full, no memory to commit) are malloc's as before.  Only where the memory lies changes, never a byte of what
 * the game sees. */
#include <sys/nearptr.h>
#define BIG_MIN (16u * 1024)
#define BIG_PAGES 8192u                     /* the region: at most 32 MB of addresses (1.5 x the free memory) */
#define PG_FREE 0                           /* no memory */
#define PG_USED 1                           /* a block's */
#define PG_KEPT 2                           /* free, with memory */
static __dpmi_meminfo big_reg;
static unsigned long big_lin;               /* the region's linear address */
static unsigned big_np;                     /* its pages */
static unsigned char *big_p0;               /* ... as a near pointer */
static uint16_t big_len[BIG_PAGES];         /* at a block's first page: its pages (0: not the start of a block) */
static uint8_t big_st[BIG_PAGES];
static unsigned big_low;                    /* every page below it is used */
static int big_state;                       /* 0 not tried, 1 on, -1 off */
static unsigned short big_attr[256];
unsigned long g_big_used, g_big_kept, g_big_peak, g_big_allocs, g_big_refused, g_big_trims;   /* bytes; (debug) */
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t m);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
/* pages [pg, pg + n): committed read/write (9) or uncommitted (0) */
static int big_attrs(unsigned pg, unsigned n, unsigned short a) {
    unsigned k, c;
    for (k = 0; k < 256; k++) big_attr[k] = a;
    while (n) {
        __dpmi_meminfo m;
        c = n > 256 ? 256 : n;
        m.handle = big_reg.handle; m.address = pg * 4096ul; m.size = c;
        if (__dpmi_set_page_attributes(&m, (short *)big_attr)) return -1;
        pg += c; n -= c;
    }
    return 0;
}
/* memory for pages [pg, pg + n) (all PG_FREE); 0 when the host refuses (then they stay as they were).  Not locked: no
 * interrupt handler reads a big block (the keyboard's and the Sound Blaster's touch only their own static buffers and
 * the DMA ring, in conventional memory), and on the rig a lock cost as much again as the commit (52 us a page on the
 * 386DX-40, unlock 17 us more), most of what the dust's memory turns cost (tests/dpmitest4.c) */
static int big_commit(unsigned pg, unsigned n) {
    if (big_attrs(pg, n, 9)) { big_attrs(pg, n, 0); return 0; }
    return 1;
}
static void big_uncommit(unsigned pg, unsigned n) {
    big_attrs(pg, n, 0);
}
/* kept pages outside [skip0, skip1) give their memory back to the host, from the top, until want bytes have gone back
 * (or all of them); bytes given back */
unsigned long big_trim_but(unsigned long want, unsigned skip0, unsigned skip1) {
    unsigned e = big_np, b, need;
    unsigned long done = 0;
    if (big_state <= 0 || !g_big_kept) return 0;
    while (e > 0 && done < want) {
        if (big_st[e - 1] != PG_KEPT || (e - 1 >= skip0 && e - 1 < skip1)) { e--; continue; }
        need = want - done >= 0xFFFF000ul ? 0xFFFFu : (unsigned)((want - done + 4095) / 4096);
        for (b = e; b > 0 && big_st[b - 1] == PG_KEPT && !(b - 1 >= skip0 && b - 1 < skip1) && e - b < need; b--) ;
        big_uncommit(b, e - b);
        memset(big_st + b, PG_FREE, e - b);
        done += (e - b) * 4096ul;
        e = b;
    }
    g_big_kept -= done;
    if (done) g_big_trims++;
    return done;
}
unsigned long big_trim(unsigned long want) { return big_trim_but(want, 0, 0); }
/* pages [a, a + n), none used: the free ones get memory (trimming the kept ones elsewhere when the host has none) */
static int big_take(unsigned a, unsigned n) {
    unsigned q, e, tried = 0;
    for (;;) {
        int ok = 1;
        for (q = a; q < a + n && ok; q = e) {
            if (big_st[q] != PG_FREE) { e = q + 1; continue; }
            for (e = q; e < a + n && big_st[e] == PG_FREE; e++) ;
            if (big_commit(q, e - q)) memset(big_st + q, PG_KEPT, e - q), g_big_kept += (e - q) * 4096ul;
            else ok = 0;
        }
        if (ok) break;
        if (tried++ || !big_trim_but(n * 4096ul, a, a + n)) return 0;   /* (pages it committed stay kept: trimmed later) */
    }
    memset(big_st + a, PG_USED, n);
    g_big_kept -= n * 4096ul;
    g_big_used += n * 4096ul;
    if (g_big_used > g_big_peak) g_big_peak = g_big_used;
    while (big_low < big_np && big_st[big_low] == PG_USED) big_low++;
    return 1;
}
static void *big_alloc(size_t bytes) {
    unsigned n = (unsigned)((bytes + 4095) / 4096), a, q;
    if (big_state == 0) {
        extern unsigned long plat_mem_free(void);
        unsigned want = (unsigned)(plat_mem_free() / 4096 * 3 / 2);
        int t;
        big_state = -1;
        if (want > BIG_PAGES) want = BIG_PAGES;
        if (want < 1024) want = 1024;
        if (__djgpp_nearptr_enable())
            for (t = 0; t < 3; t++, want /= 2) {
                big_reg.size = want * 4096ul; big_reg.address = 0;
                if (__dpmi_allocate_memory(&big_reg)) continue;
                big_np = want;
                if (big_attrs(0, big_np, 0)) { __dpmi_free_memory(big_reg.handle); break; }   /* (no 0507h: none) */
                big_lin = big_reg.address;
                big_p0 = (unsigned char *)(big_lin - __djgpp_base_address);
                big_state = 1;
                break;
            }
    }
    if (big_state < 0 || n > big_np) { g_big_refused++; return NULL; }
    /* first fit among the pages not used (kept or free) */
    for (a = big_low; a + n <= big_np; a++) {
        if (big_st[a] == PG_USED) continue;
        for (q = 1; q < n && big_st[a + q] != PG_USED; q++) ;
        if (q == n) break;
        a += q;
    }
    if (a + n > big_np || !big_take(a, n)) { g_big_refused++; return NULL; }
    big_len[a] = (uint16_t)n;
    g_big_allocs++;
    return big_p0 + a * 4096ul;
}
/* the first page of the block that starts at p, or -1 (the page test lets nearly every malloc block through) */
static int big_find(const void *p) {
    unsigned long o;
    if (big_state <= 0) return -1;
    o = (unsigned long)((const unsigned char *)p - big_p0);
    if (o >= big_np * 4096ul || (o & 4095) || !big_len[o >> 12]) return -1;
    return (int)(o >> 12);
}
static void big_release(unsigned a) {
    unsigned n = big_len[a];
    memset(big_st + a, PG_KEPT, n);
    big_len[a] = 0;
    if (a < big_low) big_low = a;
    g_big_used -= n * 4096ul;
    g_big_kept += n * 4096ul;
}
void *__wrap_malloc(size_t n) {
    void *p;
    if (n >= BIG_MIN && (p = big_alloc(n))) return p;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t n, size_t m) {
    void *p;
    if (m && n >= BIG_MIN / m && n <= 0xFFFFFFFFu / m && (p = big_alloc(n * m))) { memset(p, 0, n * m); return p; }
    return __real_calloc(n, m);
}
void __wrap_free(void *p) {
    int a = big_find(p);
    if (a >= 0) big_release((unsigned)a);
    else __real_free(p);
}
void *__wrap_realloc(void *p, size_t n) {
    int a;
    unsigned have, want, q;
    void *r;
    if (!p) return __wrap_malloc(n);
    if ((a = big_find(p)) < 0) return __real_realloc(p, n);
    have = big_len[a];
    want = (unsigned)((n + 4095) / 4096);
    if (want <= have) return p;                         /* (its pages hold it already) */
    /* the pages after it not used: the block grows where it is */
    if ((unsigned)a + want <= big_np) {
        for (q = have; q < want && big_st[a + q] != PG_USED; q++) ;
        if (q == want && big_take(a + have, want - have)) { big_len[a] = (uint16_t)want; return p; }
    }
    if (!(r = __wrap_malloc(n))) return NULL;
    memcpy(r, p, have * 4096ul);
    big_release((unsigned)a);
    return r;
}

/* ------------------------------------------------------------- video
 * Output modes: VGA mode X 320x240 (planar), VESA 320x240x8 or 640x480x8 (linear or banked), and the
 * 320x200 ones (mode 13h, mode Y, VESA 320x200).
 * Optional vsync (F11 in game): page flipping between two pages of video memory.
 *  - mode X / mode Y: page 1 starts at a 16 KB boundary, so the flip is one CRTC register (0Ch);
 *  - VESA: page 1 starts at the beginning of a scan line, so the display start given to 4F07 is
 *    column 0 (VBE 1.2 BIOSes may ignore the column): the first line from line H on whose offset is
 *    a multiple of 1 KB, so that with the start address counted in 4-byte units (the usual unit in
 *    256 colours) its low byte stays 0 and of the VGA registers only 0Ch changes (vesa_pages);
 *  - the flip is issued during active display, so the next blanking interval latches it;
 *  - the wait for that latch is deferred to the next present (first retrace seen, or one
 *    refresh period elapsed), which costs nothing at the game's 30 fps.
 * (The VESA details follow a review of END ROLL's copy of this code - endroll_dos/NOTES_ENDROLL.md.) */
enum { VID_NONE, VID_VESA, VID_MODEX, VID_13H, VID_MODEY, VID_EGA, VID_VGA16 };
static int vid_mode = VID_NONE;
static int span_mode;      /* write only the changed columns of rows (slow ISA cards): measure_vram */
static int sharp_base = -1;   /* sharp text switched the screen to 640x480 from this mode (-1: no) */
int g_hz200 = 70;             /* refresh of VGA 320x200 (13h, mode Y): 70, or 60 letterboxed (timing_60hz) */
unsigned long g_st_sharprows, g_st_rowsent;   /* debug: rows sent again for sharp text / rows sent */
static int vesa_lfb;
static int vbe_major;
static int scr_w = 640, scr_h = 480;
static int lfb_sel = -1;
static unsigned long lfb_map_phys, lfb_map_lin, lfb_map_size;   /* the one LFB mapping we make */
static int pitch = 640;
static int win_num = 0, win_seg = 0xA000;        /* window used for banked writes */
static unsigned long win_gran_b = 65536, win_size_b = 65536;
static int cur_bank = -1;
static unsigned long vram_bytes;
static unsigned long page_off[2];               /* byte offset of each page (VESA) */
static int npages = 1;          /* pages available for flipping */
static int flip_ok = -1;        /* page 1 can be shown: -1 untested */
/* the flip test's result for each mode (VIDEO_*), kept across mode sets: sharp text switches to 640x480 for every
 * 640x480 room (each battle) and back, and the test (which clears page 1 first) need not run again for a mode */
static int flip_known[VIDEO_NMODES] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static int flipping;            /* page flipping active */
static int back_page;           /* page written by the next present */
static int shown_page;
static int flip_pending;
static uclock_t flip_t, refresh_uc;
static uint8_t rowbuf[1280 + 16];
static uint8_t (*planes)[320 * 240 / 4];   /* mode X and mode Y only (77 KB), made by modex_init / modey_init */
static unsigned plane_page = 19200;          /* mode X / Y / EGA: bytes per plane from one page to the next */
static uint8_t (*egap)[8000];   /* EGA: the four planes of the rows being sent (32 KB), made by ega_init */
/* mode Y's scrolling ring (present200_ring, below) */
#define RING_N (4u * 65536u)
#define RING_MASK (RING_N - 1)
#define RING_GAP 32          /* differing stretches closer than this are written as one (a span costs ~4 x 250 clocks
                              * of set-up across the planes, a pixel of gap ~20: rig, Waterfall -0.4 ms against 8) */
#define RING_SPANS 1024
static uint8_t *ring;
static int ring_unsync;      /* the card's memory was written past the ring since its copy was made (two-page flipping
                              * with vsync): the card and the copy are cleared at the ring's next present */
static uint32_t ring_o;
static int ring_ok, ring_start, ring_pan;           /* the ring holds the screen; start address and panning set */
static int ring_hx, ring_hy, ring_hok;              /* the picture's position at the previous present */
static uint32_t ring_sa[RING_SPANS];                /* spans to write: chunky start, length */
static uint16_t ring_sn[RING_SPANS];
static int ring_ns;
/* cell rows to write (the retained frame's changed cells): the ring index of 8 pixels in a row that differed from what
 * the page holds (already copied into the ring) - written as one 16-bit store of each plane's two pixels */
#define RING_CROWS 4096
static uint32_t ring_cr[RING_CROWS];
static int ring_ncr;
int g_ring_opt = 1;          /* main.c: -noscroll */
/* Two pages in the ring, 128 KB apart: each present writes the page that is not shown (its picture is two presents
 * old, moved to the new position), then points the CRTC at it.  With one page the changed stretches were written
 * into the shown page at the new position while the card still showed the old start address until the next
 * vertical retrace: for up to a refresh the new spans appeared displaced by the scroll ("ghosts").  The page last
 * shown is written again only after a retrace latched the flip (wait_flip_done; frames take longer than a refresh
 * on the machines this mode serves, so it seldom waits).  g_ring_pages 1 (-ring1): the single page as before. */
int g_ring_pages = 2;
static int ring_pg;                                 /* page shown (written by the last present) */
static int rp_seen[2], rp_hx[2], rp_hy[2], rp_hok[2];
static uint32_t rp_org[2];
/* the 16-colour modes' scrolling ring (present_pring, below) */
static uint8_t *pr_ring;             /* palette index of each ring pixel: what the card holds there */
static size_t pr_ring_sz;
static uint32_t pr_n, pr_mask;       /* ring pixels: 64 KB of a plane x pixels a byte */
static int pr_ppb, pr_rows, pr_for;  /* pixels a byte (8 EGA, 4 VGA), rows shown (200, 240); the mode it is set up for */
static int pr_sh;                    /* log2 pr_ppb (a 386's div costs ~38 clocks: two of them were 15% of pr_span) */
static int pr_ok, pr_unsync, pr_ds;  /* a picture in it; the card written past it (both cleared first); VGA rows twice */
static int pr_full;                  /* presents still to write whole (new colours: both pages) */
static int pr_norefresh;             /* no retrace signal: not used */
static int pr_pg, pr_seen[2], pr_hx[2], pr_hy[2], pr_hok[2];
static uint32_t pr_org[2];
static int pr_start = -1, pr_pan = -1;   /* CRTC start address and panning set */
static uint32_t pr_corg;             /* this present's origin, and its pattern row of screen row 0 */
static int pr_chy;
#define PR_RUNS 2048
#define PR_BYTES 20480               /* a whole VGA page: 19200 bytes a plane */
static uint8_t (*pr_pl)[PR_BYTES];   /* the listed bytes, a plane each */
static uint32_t pr_ra[PR_RUNS];      /* runs of card bytes to write: first byte (plane address), count */
static uint16_t pr_rn[PR_RUNS];
static int16_t pr_rr[PR_RUNS], pr_rc[PR_RUNS];   /* the run's first pixel's row and column from the picture's origin */
static int pr_nr, pr_nb;
static int dac_pending;              /* VGA 640x480: new colours (pal16) to load at the next retrace */
static int p16_now = 1;              /* VGA 640x480: look at the frame's colours at the next present */
static const uint8_t *pv_fb;         /* the last frame presented (-vramdump's EXPECT.PPM) */
static int pv_w, pv_h, pv_pr, pv_osd;

/* Keep this in sync with stubedit's minstack in the Makefile. Scripts use a separate VM stack.
 * The largest C stack use seen with -stackcheck in the battle tests was 29 KB. */
unsigned int _stklen = 128 * 1024;

static uint8_t *shadow[2];
static size_t shadow_sz[2];
static int force_full[2] = {1, 1};
/* a page's copy of what is on screen: 320x240 bytes unless a 640x480 frame is shown on a
 * 640x480 screen (the 386/486 profile never needs the 300 KB size) */
static int ensure_shadow(int page, size_t need) {
    if (shadow_sz[page] >= need) return 1;
    {
        uint8_t *p = (uint8_t *)realloc(shadow[page], need);
        if (!p) return 0;
        shadow[page] = p;
        shadow_sz[page] = need;
        force_full[page] = 1;
    }
    return 1;
}
static int last_w = -1;
static uclock_t osd_until;      /* on-screen message visible until */
static int osd_on;              /* message visible in the current present */

/* Index of the first different 4-byte word, or n if all n words match.
 * The count alone cannot distinguish equality from a change at the last
 * word. Use the zero flag from the final comparison in both cases. */
static inline int row_first(const void *a, const void *b, int n) {
    int same, left = n;
    __asm__ __volatile__("cld\n\trepe cmpsl"
                         : "=@cce"(same), "+c"(left), "+S"(a), "+D"(b)
                         : : "memory");
    return same ? n : n - left - 1;
}
/* The 4-byte words [*x0, *x1) enclosing every difference. Rows are 320 or
 * 640 bytes. Outside the span the shadow page already holds the right bytes. */
static int row_span(const uint8_t *a, const uint8_t *b, int len, int *x0, int *x1) {
    int n = len >> 2, i = row_first(a, b, n), left;
    if (i == n) return 0;
    /* Include the known mismatch at i. The backward compare must stop
     * there or sooner. Restore forward string direction before returning. */
    left = n - i;
    a += len - 4;
    b += len - 4;
    __asm__ __volatile__("std\n\trepe cmpsl\n\tcld"
                         : "+c"(left), "+S"(a), "+D"(b) : : "cc", "memory");
    *x0 = i * 4;
    *x1 = (i + left + 1) * 4;
    return 1;
}
static int row_differs(const void *a, const void *b, int len) {
    return row_first(a, b, len >> 2) != (len >> 2);
}
static inline void shadow_span(uint8_t *d, const uint8_t *s, int x0, int x1) {
    unsigned n = (x1 - x0) >> 2;
    d += x0;
    s += x0;
    __asm__ __volatile__("cld\n\trep movsl" : "+c"(n), "+D"(d), "+S"(s) : : "memory");
}

const char *plat_name(void) {
    static char buf[64];
    if (vid_mode == VID_MODEX) sprintf(buf, "VGA mode X 320x240%s%s", flipping ? ", vsync" : "", span_mode ? ", changes only" : "");
    else if (vid_mode == VID_13H)
        sprintf(buf, "VGA 320x200 mode 13h%s%s%s", g_hz200 == 60 ? " 60 Hz" : "", g_plat.vsync ? ", vsync" : "", span_mode ? ", changes only" : "");
    else if (vid_mode == VID_MODEY)
        sprintf(buf, "VGA 320x200 mode Y%s%s%s%s", g_hz200 == 60 ? " 60 Hz" : "", flipping ? ", vsync" : "",
                !flipping && g_ring_opt && ring ? ", scrolling" : "", span_mode ? ", changes only" : "");
    else if (vid_mode == VID_EGA)
        sprintf(buf, "EGA 320x200 16 colours%s%s%s%s", g_hz200 == 60 ? " 60 Hz" : "", flipping ? ", vsync" : "",
                pr_for == VID_EGA && pr_ring && g_ring_opt ? ", scrolling" : "", span_mode ? ", changes only" : "");
    else if (vid_mode == VID_VGA16)
        sprintf(buf, "VGA 640x480 16 colours%s%s%s", g_plat.vsync ? ", vsync" : "",
                pr_for == VID_VGA16 && pr_ring && g_ring_opt ? ", scrolling" : "", span_mode ? ", changes only" : "");
    else if (vid_mode == VID_VESA)
        sprintf(buf, "SVGA %dx%d %s%s%s", scr_w, scr_h, vesa_lfb ? "LFB" : "banked", flipping ? ", vsync" : "",
                span_mode ? ", changes only" : "");
    else strcpy(buf, "none");
    return buf;
}

/* VBE controller info plus a copy of the mode list (VBE 2 BIOSes may keep the list inside
 * the info block, which the 4F01 calls below would overwrite) */
static int vesa_modes(uint8_t *info, int *modes, int max) {
    __dpmi_regs r;
    uint32_t modeptr;
    int n = 0;
    memset(info, 0, 512);
    memcpy(info, "VBE2", 4);
    dosmemput(info, 512, __tb);
    memset(&r, 0, sizeof r);
    r.x.ax = 0x4F00;
    r.x.es = __tb >> 4;
    r.x.di = __tb & 15;
    __dpmi_int(0x10, &r);
    if (r.x.ax != 0x004F) return -1;
    dosmemget(__tb, 512, info);
    if (memcmp(info, "VESA", 4)) return -1;
    vbe_major = info[5];
    vram_bytes = (unsigned long)(info[18] | (info[19] << 8)) * 65536ul;
    memcpy(&modeptr, info + 14, 4);
    while (n < max) {
        int mode = _farpeekw(_dos_ds, ((modeptr >> 16) << 4) + (modeptr & 0xFFFF) + n * 2);
        if (mode == 0xFFFF) break;
        modes[n++] = mode;
    }
    return n;
}
static int vesa_mode_info(int mode, uint8_t *mi) {
    __dpmi_regs r;
    memset(mi, 0, 256);
    dosmemput(mi, 256, __tb);   /* fields an old BIOS does not fill must read as 0 */
    memset(&r, 0, sizeof r);
    r.x.ax = 0x4F01;
    r.x.cx = mode;
    r.x.es = __tb >> 4;
    r.x.di = __tb & 15;
    __dpmi_int(0x10, &r);
    if (r.x.ax != 0x004F) return 0;
    dosmemget(__tb, 256, mi);
    return 1;
}
/* a W x H x 256 mode the card supports: mode number or -1.  Not a mode marked "not VGA compatible"
 * (attribute bit 5): its DAC (3C8h/3C9h) and retrace bit (3DAh) need not answer, and this code uses them */
static int vesa_find(int W, int H, uint8_t *mi) {
    uint8_t info[512];
    int modes[256], n, i;
    n = vesa_modes(info, modes, 256);
    if (n < 0) return -1;
    for (i = 0; i < n; i++) {
        if (!vesa_mode_info(modes[i], mi)) continue;
        if ((mi[0] & 1) && !(mi[0] & 0x20) && (mi[18] | (mi[19] << 8)) == W && (mi[20] | (mi[21] << 8)) == H &&
            mi[25] == 8 && (mi[27] == 4 || mi[27] == 0))
            return modes[i];
    }
    return -1;
}
int plat_vesa_has(int W, int H) {
    uint8_t mi[256];
    return vesa_find(W, H, mi) >= 0;
}

/* the two pages of an H-line VESA mode at the current pitch (see the top of this section): page 1 at the
 * first scan line from H on (within 64 lines) whose offset is a multiple of 1 KB, else at line H; two
 * pages when the card has the memory and the BIOS counts at least one image page more */
static void vesa_pages(int H, int images) {
    unsigned long psize = (unsigned long)pitch * H, k;
    page_off[0] = 0;
    page_off[1] = psize;
    for (k = (unsigned long)H; k < (unsigned long)H + 64; k++)
        if (k * pitch % 1024 == 0) {
            if (vram_bytes >= (k + H) * pitch) page_off[1] = k * pitch;
            break;
        }
    npages = vram_bytes >= page_off[1] + psize && images >= 1 ? 2 : 1;
}
/* the BIOS may report a linear frame buffer the board does not decode (e.g. a VLB card whose aperture is
 * off): write a pattern at both ends of what is used and read it back */
static int lfb_works(unsigned long size) {
    unsigned long a, b;
    _farpokel(lfb_sel, 0, 0x5AA5C33Cul);
    _farpokel(lfb_sel, size - 4, 0xA55A3CC3ul);
    a = _farpeekl(lfb_sel, 0);
    b = _farpeekl(lfb_sel, size - 4);
    _farpokel(lfb_sel, 0, 0);
    _farpokel(lfb_sel, size - 4, 0);
    return a == 0x5AA5C33Cul && b == 0xA55A3CC3ul;
}
/* set a W x H x 256 VESA mode; returns 1 on success */
static int vesa_init(int W, int H) {
    __dpmi_regs r;
    uint8_t mi[256];
    uint32_t phys = 0;
    unsigned long psize;
    int mode, attr, wa, wb, gran, wsize, banked_ok;
    mode = vesa_find(W, H, mi);
    if (mode < 0) {
        uint8_t info[512];
        int dummy[1];
        /* old BIOSes may not list 101h (the standard 640x480x256 number) */
        if (W != 640 || H != 480 || vesa_modes(info, dummy, 1) < 0) return 0;
        mode = 0x101;
        if (!vesa_mode_info(mode, mi)) memset(mi, 0, 256);
        else if (mi[0] & 0x20) return 0;   /* listed, and not VGA compatible (vesa_find) */
    }
    attr = mi[0] | (mi[1] << 8);
    memcpy(&phys, mi + 40, 4);
    pitch = mi[16] | (mi[17] << 8);
    if (pitch < W) pitch = W;
    /* banked access: use the window the BIOS marks as writable (A or B), with its real size */
    wa = mi[2];
    wb = mi[3];
    gran = mi[4] | (mi[5] << 8);
    wsize = mi[6] | (mi[7] << 8);
    if (!gran) gran = 64;
    if (!wsize) wsize = 64;
    if ((wa & 5) == 5 || ((wa | wb) == 0)) { win_num = 0; win_seg = mi[8] | (mi[9] << 8); }
    else { win_num = 1; win_seg = mi[10] | (mi[11] << 8); }
    if (!win_seg) win_seg = 0xA000;
    win_gran_b = (unsigned long)gran * 1024;
    win_size_b = (unsigned long)wsize * 1024;
    banked_ok = ((wa & 5) == 5 || (wb & 5) == 5 || (wa | wb) == 0) && gran <= wsize && !(attr & 0x40);
    scr_w = W;
    scr_h = H;
    cur_bank = -1;
    psize = (unsigned long)pitch * H;
    vesa_pages(H, mi[29]);
    if (vbe_major >= 2 && (attr & 0x80) && phys && !g_plat.nolfb) {
        unsigned long size;
        if (vbe_major >= 3) {
            /* VBE 3: the linear mode's own pitch and image page count (LinBytesPerScanLine, LinNumberOfImagePages) */
            int lp = mi[50] | (mi[51] << 8);
            if (lp >= W) pitch = lp;
            psize = (unsigned long)pitch * H;
            vesa_pages(H, mi[53] ? mi[53] : mi[29]);
        }
        size = (npages == 2 ? page_off[1] : 0) + psize;
        /* CWSDPMI cannot unmap, so map all of video memory once and reuse it on mode switches */
        if (!(lfb_map_lin && lfb_map_phys == phys && lfb_map_size >= size)) {
            __dpmi_meminfo m;
            unsigned long want = vram_bytes > size ? vram_bytes : size;
            int mapped;
            m.address = phys;
            m.size = want;
            mapped = __dpmi_physical_address_mapping(&m) == 0;
            if (!mapped && want > size) {    /* all of video memory did not fit: map what we need */
                want = size + 4096;
                m.address = phys;
                m.size = want;
                mapped = __dpmi_physical_address_mapping(&m) == 0;
            }
            if (mapped) {
                lfb_map_phys = phys;
                lfb_map_lin = m.address;
                lfb_map_size = want;
            }
        }
        if (lfb_map_lin && lfb_map_phys == phys && lfb_map_size >= size) {
            if (lfb_sel < 0) lfb_sel = __dpmi_allocate_ldt_descriptors(1);
            if (lfb_sel >= 0) {
                __dpmi_set_segment_base_address(lfb_sel, lfb_map_lin);
                __dpmi_set_segment_limit(lfb_sel, (lfb_map_size - 1) | 0xFFF);
                memset(&r, 0, sizeof r);
                r.x.ax = 0x4F02;
                r.x.bx = mode | 0x4000;
                __dpmi_int(0x10, &r);
                if (r.x.ax == 0x004F && lfb_works(size)) { vid_mode = VID_VESA; vesa_lfb = 1; return 1; }
            }
        }
        /* LFB failed: back to the banked pitch/page layout */
        pitch = mi[16] | (mi[17] << 8);
        if (pitch < W) pitch = W;
        vesa_pages(H, mi[29]);
    }
    if (!banked_ok) return 0;
    memset(&r, 0, sizeof r);
    r.x.ax = 0x4F02;
    r.x.bx = mode;
    __dpmi_int(0x10, &r);
    if (r.x.ax != 0x004F) return 0;
    vid_mode = VID_VESA;
    vesa_lfb = 0;
    return 1;
}

/* debug: list the 8-bit VESA modes the BIOS offers */
void plat_list_modes(void) {
    uint8_t info[512], mi[256];
    int modes[256], n, i;
    n = vesa_modes(info, modes, 256);
    if (n < 0) { printf("no VESA BIOS\n"); return; }
    printf("VBE %d.%d, %d KB video memory\n", info[5], info[4], (info[18] | (info[19] << 8)) * 64);
    for (i = 0; i < n; i++) {
        if (!vesa_mode_info(modes[i], mi) || mi[25] != 8) continue;
        printf("  mode %03Xh %4dx%-4d pitch %4d %s, window %s %dK/%dK, %d extra pages\n", modes[i],
               mi[18] | (mi[19] << 8), mi[20] | (mi[21] << 8), mi[16] | (mi[17] << 8),
               (mi[0] | (mi[1] << 8)) & 0x80 ? "LFB" : "banked", (mi[2] & 5) == 5 ? "A" : (mi[3] & 5) == 5 ? "B" : "-",
               mi[4] | (mi[5] << 8), mi[6] | (mi[7] << 8), mi[29]);
    }
}

static void set_bank(int b) {
    __dpmi_regs r;
    if (b == cur_bank) return;
    cur_bank = b;
    memset(&r, 0, sizeof r);
    r.x.ax = 0x4F05;
    r.x.bx = win_num;
    r.x.dx = b;   /* in granularity units */
    __dpmi_int(0x10, &r);
}
/* map video memory offset `off` into the bank window: returns the window offset and the
 * number of bytes (at most n) reachable from there.  The window keeps its bank while the bytes stay
 * inside it; a new bank starts the window at `off` (rounded down to the granularity), so that it covers
 * as much of what follows as it can (a card with 4 KB granularity: a bank call every ~60 KB, not one for
 * every row or run - each is a real-mode INT 10h, ~0.1-0.3 ms on a 386) */
static int bank_map(unsigned long off, int n, unsigned long *o) {
    unsigned long room;
    if (cur_bank < 0 || off < (unsigned long)cur_bank * win_gran_b || off >= (unsigned long)cur_bank * win_gran_b + win_size_b)
        set_bank((int)(off / win_gran_b));
    *o = off - (unsigned long)cur_bank * win_gran_b;
    room = win_size_b - *o;
    return (unsigned long)n < room ? n : (int)room;
}

static void modex_init(void) {
    if (!planes) planes = (uint8_t (*)[320 * 240 / 4])xmalloc(4 * (320 * 240 / 4));
    __dpmi_regs r;
    static const unsigned short crtc[] = {0x0D06, 0x3E07, 0x4109, 0xEA10, 0xAC11, 0xDF12, 0x0014, 0xE715, 0x0616, 0xE317};
    unsigned i;
    memset(&r, 0, sizeof r);
    r.x.ax = 0x0013;
    __dpmi_int(0x10, &r);
    outportw(0x3C4, 0x0604);
    outportw(0x3C4, 0x0100);
    outportb(0x3C2, 0xE3);
    outportw(0x3C4, 0x0300);
    outportb(0x3D4, 0x11);
    outportb(0x3D5, inportb(0x3D5) & 0x7F);
    for (i = 0; i < sizeof crtc / sizeof crtc[0]; i++) outportw(0x3D4, crtc[i]);
    outportw(0x3C4, 0x0F02);
    for (i = 0; i < 0x10000; i += 4) _farpokel(_dos_ds, 0xA0000 + i, 0);
    vid_mode = VID_MODEX;
    scr_w = 320;
    scr_h = 240;
    pitch = 80;
    npages = 2;   /* page 1 at 19200 per plane: start address 4B00h, only CRTC 0Ch changes */
    plane_page = 19200;
}
/* 320x200 at 60 Hz (-hz200 60, hz200=60 in UNDERTAL.CFG): mode X's 480-line timing (the sync of
 * 640x480, 60 Hz) with 400 of the lines shown, in the middle: black bands above and below, square
 * pixels (at 70 Hz the 200 rows fill the height, 1.2 times as tall as wide), and at 30 frames a
 * second every frame stays up for two refreshes.  Only the CRTC timing changes. */
/* a VGA (or better)?  The VGA BIOS answers int 10h AX=1A00h (display combination) with AL=1Ah; an EGA BIOS does not
 * know the call.  On an EGA card (PCem's IBM EGA, DOSBox machine=ega) only the EGA mode is offered and used, whatever
 * UNDERTAL.CFG says - the others need a VGA - and nothing VGA-only is touched (the 60 Hz timing, the DAC's ports are
 * not decoded there anyway) */
static int is_vga = -1;
int plat_is_vga(void) {
    if (is_vga < 0) {
        __dpmi_regs r;
        memset(&r, 0, sizeof r);
        r.x.ax = 0x1A00;
        __dpmi_int(0x10, &r);
        is_vga = r.h.al == 0x1A;
    }
    return is_vga;
}
static void timing_60hz(void) {
    static const unsigned short crtc[] = {
        0x0D06,          /* vertical total 20Dh, as mode X */
        0x3E07,          /* overflow, as mode X (the values below keep its bits) */
        0xC210, 0xA411,  /* vertical sync 1C2h-1C4h: mode X's, 40 lines earlier (the picture is centred) */
        0x8F12,          /* vertical display end 18Fh: 400 lines */
        0xBF15, 0xDE16}; /* vertical blank 1BFh-1DEh */
    unsigned i;
    outportb(0x3C2, 0xE3);    /* 25 MHz, the sync polarity of 480 lines */
    outportb(0x3D4, 0x11);
    outportb(0x3D5, inportb(0x3D5) & 0x7F);
    for (i = 0; i < sizeof crtc / sizeof crtc[0]; i++) outportw(0x3D4, crtc[i]);
}
/* 320x200 (win200.c picks the rows).  Mode 13h: one linear page at A000:0000, every VGA */
static void m13_init(void) {
    __dpmi_regs r;
    memset(&r, 0, sizeof r);
    r.x.ax = 0x0013;
    __dpmi_int(0x10, &r);
    if (g_hz200 == 60) timing_60hz();
    vid_mode = VID_13H;
    scr_w = 320;
    scr_h = 200;
    pitch = 320;
    npages = 1;
}
/* mode Y: mode 13h unchained, planar like mode X with the 200-line timing kept.  16000 bytes per
 * plane a page, pages at 16 KB steps: page 1 starts at 4000h, only CRTC 0Ch changes on a flip */
static void modey_init(void) {
    __dpmi_regs r;
    unsigned i;
    if (!planes) planes = (uint8_t (*)[320 * 240 / 4])xmalloc(4 * (320 * 240 / 4));
    memset(&r, 0, sizeof r);
    r.x.ax = 0x0013;
    __dpmi_int(0x10, &r);
    outportw(0x3C4, 0x0604);   /* memory mode: chain-4 off */
    outportw(0x3D4, 0x0014);   /* underline location: doubleword mode off */
    outportw(0x3D4, 0xE317);   /* mode control: byte mode */
    if (g_hz200 == 60) timing_60hz();
    outportw(0x3C4, 0x0F02);
    for (i = 0; i < 0x10000; i += 4) _farpokel(_dos_ds, 0xA0000 + i, 0);
    vid_mode = VID_MODEY;
    scr_w = 320;
    scr_h = 200;
    pitch = 80;
    npages = 2;
    plane_page = 16384;
    if (!ring && g_ring_opt) ring = (uint8_t *)malloc(RING_N);   /* scrolling without vsync (present200_ring) */
    /* the ring's copy of the card's memory, which was just cleared: present200_ring writes only the pixels that differ
     * from the copy, so a copy left from an earlier mode Y (a switch in the F1 menu, a battle's sharp text) or memory
     * another program left behind gave black dots and patches wherever the new picture equalled it (2026-11-18) */
    if (ring) memset(ring, 0, RING_N);
    ring_unsync = 0;
    ring_ok = 0; ring_o = 0; ring_start = 0; ring_pan = 0; ring_hok = 0;
    ring_pg = 0; rp_seen[0] = rp_seen[1] = 0; rp_org[0] = rp_org[1] = 0;
}

/* ---- the 16-colour modes (the picture: ega.c): EGA 320x200 (BIOS mode 0Dh) and VGA 640x480 (12h), planar - a pixel
 * is one bit in each of four planes, 8 pixels a byte, the leftmost in bit 7.  The attribute controller gets colour
 * i -> DAC entry i (0-7) or i + 8 (8-15), the values an EGA BIOS sets for 200 lines (an EGA card would show the same
 * colours); plat_set_palette puts the 16 EGA colours into those DAC entries. */
static int planar16_set(int bios_mode) {
    static uint8_t attr[17] = {0, 1, 2, 3, 4, 5, 6, 7, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0};
    __dpmi_regs r;
    unsigned i;
    if (!ega_build(G.pal)) return 0;     /* (no memory for the tables: set_mode falls back) */
    /* VGA 640x480 picks its own 16 colours (pal16; slot 0 need not be black): the border shows DAC entry 8, black */
    attr[16] = bios_mode == 0x12 ? 8 : 0;
    pal16_reset();
    memset(&r, 0, sizeof r);
    r.x.ax = bios_mode;
    __dpmi_int(0x10, &r);
    dosmemput(attr, sizeof attr, __tb);
    memset(&r, 0, sizeof r);
    r.x.ax = 0x1002;                     /* set all palette registers (ES:DX: 16 + the border) */
    r.x.es = __tb >> 4;
    r.x.dx = __tb & 15;
    __dpmi_int(0x10, &r);
    outportw(0x3C4, 0x0F02);
    for (i = 0; i < 0x10000; i += 4) _farpokel(_dos_ds, 0xA0000 + i, 0);
    return 1;
}
/* EGA 320x200: 40 bytes a row, 8000 a page in each plane; page 1 at 8 KB (start address 2000h: only CRTC 0Ch
 * changes on a flip).  win200.c picks the 200 rows, as for the other 320x200 modes; 60 Hz as theirs */
/* the card's memory in KB (EGA BIOS int 10h AH=12h BL=10h: BL 0-3 = 64-256 KB; a BIOS without the call leaves BL) */
static int ega_mem_kb(void) {
    __dpmi_regs r;
    memset(&r, 0, sizeof r);
    r.h.ah = 0x12;
    r.h.bl = 0x10;
    __dpmi_int(0x10, &r);
    return r.h.bl <= 3 ? 64 * (r.h.bl + 1) : 64;
}
/* the scrolling ring for the mode just set (ppb pixels a byte, rows shown): its copy of the card, cleared with it */
static void pr_setup(int mode, int ppb, int rows) {
    size_t need = (size_t)65536 * ppb;
    pr_for = 0;
    if (!g_ring_opt) return;
    if (!pr_pl) pr_pl = (uint8_t (*)[PR_BYTES])malloc(4 * PR_BYTES);
    if (pr_ring_sz < need) { free(pr_ring); pr_ring = (uint8_t *)malloc(need); pr_ring_sz = pr_ring ? need : 0; }
    if (!pr_ring || !pr_pl) return;
    memset(pr_ring, 0, need);            /* (planar16_set cleared the card) */
    pr_for = mode;
    pr_ppb = ppb;
    pr_sh = ppb == 8 ? 3 : 2;
    pr_rows = rows;
    pr_n = (uint32_t)need;
    pr_mask = pr_n - 1;
    pr_ok = 0; pr_unsync = 0; pr_ds = 0; pr_full = 0; pr_norefresh = 0;
    pr_pg = 0; pr_seen[0] = pr_seen[1] = 0;
    pr_start = pr_pan = -1;
}
static int ega_init(void) {
    if (!egap && !(egap = (uint8_t (*)[8000])malloc(4 * 8000))) return 0;
    if (!planar16_set(0x0D)) return 0;
    if (g_hz200 == 60 && plat_is_vga()) timing_60hz();
    vid_mode = VID_EGA;
    scr_w = 320;
    scr_h = 200;
    pitch = 40;
    npages = 2;
    plane_page = 8192;
    /* scrolling: the ring is all of a plane's 64 KB (two pages half of it apart) - an EGA card needs its 256 KB */
    if (plat_is_vga() || ega_mem_kb() >= 256) pr_setup(VID_EGA, 8, 200);
    return 1;
}
/* VGA 640x480: 80 bytes a row, 38400 in each plane - one page (two would need 75 KB of a plane's 64 KB).  A 320x240
 * frame without sharp text has each row scanned twice by the CRTC instead (present_pring): 19200 bytes a page */
static int vga16_init(void) {
    if (!planar16_set(0x12)) return 0;
    vid_mode = VID_VGA16;
    scr_w = 640;
    scr_h = 480;
    pitch = 80;
    npages = 1;
    pr_setup(VID_VGA16, 4, 240);
    return 1;
}

static void text_mode(void) {
    __dpmi_regs r;
    memset(&r, 0, sizeof r);
    r.x.ax = 0x0003;
    __dpmi_int(0x10, &r);
}

/* The game has one fixed palette (fades and flashes are drawn into the frames): it goes to the DAC at
 * start and after every mode set, while the screen is blank - in a vertical retrace (old RAMDACs can
 * show "snow" when written while the beam draws) */
static int wait_retrace_start(uclock_t limit);
/* the 16 colours of the tables (ega_out) into the DAC entries the attribute controller points at (0-7, 16-23), and
 * VGA 640x480's border entry (8) black */
static void dac16_load(void) {
    int i;
    for (i = 0; i < 16; i++) {
        outportb(0x3C8, i < 8 ? i : i + 8);
        outportb(0x3C9, ega_out[i][0] >> 2);
        outportb(0x3C9, ega_out[i][1] >> 2);
        outportb(0x3C9, ega_out[i][2] >> 2);
    }
    if (vid_mode == VID_VGA16) { outportb(0x3C8, 8); outportb(0x3C9, 0); outportb(0x3C9, 0); outportb(0x3C9, 0); }
}
int plat_palfade_ok(void) { return vid_mode != VID_NONE && vid_mode != VID_EGA && vid_mode != VID_VGA16; }
void plat_set_palette(const uint8_t *p) {
    int i;
    if (vid_mode != VID_NONE) wait_retrace_start(refresh_uc ? refresh_uc * 2 : UCLOCKS_PER_SEC / 20);
    if (vid_mode == VID_EGA || vid_mode == VID_VGA16) {
        /* the 16-colour modes: their 16 colours in the DAC entries planar16_set points at (EGA: the EGA set; VGA
         * 640x480: its own, chosen at the next present - until then the EGA set); the game's palette only makes
         * ega.c's tables */
        if (vid_mode == VID_EGA) ega_build(p);
        else { pal16_reset(); dac_pending = 0; p16_now = 1; }
        dac16_load();
        return;
    }
    outportb(0x3C8, 0);
    for (i = 0; i < 768; i++) outportb(0x3C9, p[i] >> 2);
}

/* write n bytes starting at row y of page `page` (VESA); n may cover several rows */
static void put_row(int page, int y, const uint8_t *src, int n) {
    unsigned long off = page_off[page] + (unsigned long)y * pitch;
    if (vesa_lfb) {
        movedata(_my_ds(), (unsigned)src, lfb_sel, off, n);
    } else {
        while (n > 0) {
            unsigned long o;
            int chunk = bank_map(off, n, &o);
            movedata(_my_ds(), (unsigned)src, _dos_ds, (unsigned long)win_seg * 16 + o, chunk);
            src += chunk;
            off += chunk;
            n -= chunk;
        }
    }
}
/* Writing only the changed columns of a row (span mode) pays off where a byte to the card costs
 * much more than a byte to memory (ISA cards: about a microsecond).  Where it does not (DOSBox,
 * VLB/PCI cards) the per-row calls cost more than the bytes they save, so it is only used when
 * a test write at mode set finds the card at least 4x slower than memory.  -isa / -noisa force it. */
int g_span_opt;            /* 0 = test the card, 1 = on, -1 = off (main.c) */
static void put_rows(int page, int y0, int y1, const uint8_t *img, int W);
static void measure_vram(void) {
    enum { NB = 32000 };
    uint8_t *ram = (uint8_t *)malloc(NB * 2);
    uclock_t tv = 0, tr = 0;
    int k, p;
    span_mode = g_span_opt > 0;
    if (g_span_opt || !ram) { free(ram); return; }
    memset(ram, 0, NB * 2);
    for (k = 0; k < 2; k++) {
        uclock_t t0 = uclock(), t1, t2;
        if (vid_mode == VID_MODEX || vid_mode == VID_MODEY || vid_mode == VID_EGA || vid_mode == VID_VGA16)
            for (p = 0; p < 4; p++) {
                outportw(0x3C4, ((1 << p) << 8) | 0x02);
                movedata(_my_ds(), (unsigned)ram, _dos_ds, 0xA0000, NB / 4);
            }
        else if (vid_mode == VID_13H) movedata(_my_ds(), (unsigned)ram, _dos_ds, 0xA0000, NB);
        else put_rows(0, 0, NB / scr_w, ram, scr_w);
        t1 = uclock();
        memcpy(ram + NB, ram, NB);
        t2 = uclock();
        if (!k || t1 - t0 < tv) tv = t1 - t0;
        if (!k || t2 - t1 < tr) tr = t2 - t1;
    }
    free(ram);
    span_mode = tv > 4 * (tr ? tr : 1);
}
/* n bytes from x of row y */
static void put_span(int page, int y, int x, const uint8_t *src, int n) {
    unsigned long off = page_off[page] + (unsigned long)y * pitch + x;
    if (vesa_lfb) {
        movedata(_my_ds(), (unsigned)src, lfb_sel, off, n);
    } else {
        while (n > 0) {
            unsigned long o;
            int chunk = bank_map(off, n, &o);
            movedata(_my_ds(), (unsigned)src, _dos_ds, (unsigned long)win_seg * 16 + o, chunk);
            src += chunk;
            off += chunk;
            n -= chunk;
        }
    }
}
/* rows [y0, y1) of a W-wide image */
static void put_rows(int page, int y0, int y1, const uint8_t *img, int W) {
    int k;
    if (pitch == W) put_row(page, y0, img + y0 * W, (y1 - y0) * W);
    else
        for (k = y0; k < y1; k++) put_row(page, k, img + k * W, W);
}

/* ---- retrace / page flipping */
static int in_retrace(void) { return inportb(0x3DA) & 8; }
/* wait for the start of a vertical retrace; gives up after `limit` */
static int wait_retrace_start(uclock_t limit) {
    uclock_t t0 = uclock();
    while (in_retrace())
        if (uclock() - t0 > limit) return 0;
    while (!in_retrace())
        if (uclock() - t0 > limit) return 0;
    return 1;
}
/* wait until the beam is drawing visible lines (not in blanking); at most a few ms */
static void wait_display_active(void) {
    uclock_t t0 = uclock();
    while ((inportb(0x3DA) & 1) && uclock() - t0 < UCLOCKS_PER_SEC / 200) ;
}
static int measure_refresh(void) {
    uclock_t t0, t1, lim = UCLOCKS_PER_SEC / 20;
    int i;
    if (!wait_retrace_start(lim)) return 0;
    t0 = uclock();
    for (i = 0; i < 4; i++)
        if (!wait_retrace_start(lim)) return 0;
    t1 = uclock();
    refresh_uc = (t1 - t0) / 4 + UCLOCKS_PER_SEC / 1000;   /* one refresh + 1 ms margin */
    if (g_debug) printf("[video] %s: refresh %lu.%lu Hz\n", plat_name(), (unsigned long)(UCLOCKS_PER_SEC * 40 / (t1 - t0)) / 10,
                        (unsigned long)(UCLOCKS_PER_SEC * 40 / (t1 - t0)) % 10);
    return 1;
}
static int show_page(int page) {
    if (vid_mode == VID_MODEX || vid_mode == VID_MODEY || vid_mode == VID_EGA) {
        unsigned a = page * plane_page;
        outportw(0x3D4, 0x0C | (a & 0xFF00));
        outportw(0x3D4, 0x0D | ((a & 0xFF) << 8));
    } else if (vid_mode == VID_VESA) {
        __dpmi_regs r;
        memset(&r, 0, sizeof r);
        r.x.ax = 0x4F07;
        r.x.bx = 0;
        r.x.cx = (int)(page_off[page] % pitch);
        r.x.dx = (int)(page_off[page] / pitch);
        __dpmi_int(0x10, &r);
        if (r.x.ax != 0x004F) return 0;
    } else if (page) return 0;   /* mode 13h: one page */
    shown_page = page;
    return 1;
}
/* can page 1 be shown?  set it, read it back (4F07 BL=1) and return to page 0.  Page 1 is cleared
 * first: a mode set may clear page 0 only, and the test can show page 1 for a refresh */
int g_test_noflip;   /* test (-testnoflip): as if the VESA BIOS would not move the display start */
static int test_flip(void) {
    static const uint8_t zero[640];
    __dpmi_regs r;
    int y;
    if (vid_mode == VID_MODEX || vid_mode == VID_MODEY || vid_mode == VID_EGA) return 1;
    if (vid_mode != VID_VESA || g_test_noflip) return 0;
    for (y = 0; y < scr_h; y++) put_row(1, y, zero, scr_w);
    if (!show_page(1)) { show_page(0); return 0; }
    memset(&r, 0, sizeof r);
    r.x.ax = 0x4F07;
    r.x.bx = 1;
    __dpmi_int(0x10, &r);
    show_page(0);
    if (r.x.ax == 0x004F && (r.x.cx != (int)(page_off[1] % pitch) || r.x.dx != (int)(page_off[1] / pitch)))
        return 0;   /* BIOS clamped or ignored the start address */
    return 1;
}
/* the page shown before the last flip may only be overwritten once a blanking interval has
 * latched the new start address: certain after one refresh period, or when a retrace is seen
 * (the flip itself was issued during active display) */
static void wait_flip_done(void) {
    uclock_t lim = flip_t + refresh_uc;
    if (!flip_pending) return;
    flip_pending = 0;
    while (uclock() < lim)
        if (in_retrace()) return;
}

static void set_vsync(int on, int osd);
static void ring_leave(void);
static void flowey_low_leave(void);
static int ring_active(void);
void plat_set_vsync(int on) { set_vsync(on, 0); }
void plat_toggle_vsync_key(void) { set_vsync(!g_plat.vsync, 1); }   /* same as pressing F11 */
static void set_vsync(int on, int osd) {
    if (vid_mode == VID_NONE) { g_plat.vsync = on; return; }
    flowey_low_leave();
    if (on && !refresh_uc && !measure_refresh()) on = 0;   /* no retrace signal: leave it off */
    g_plat.vsync = on;
    flip_pending = 0;
    if (vid_mode == VID_EGA && pr_for == VID_EGA && !pr_norefresh) {
        /* the scrolling ring writes a hidden page and points the CRTC at it in every present: tear-free either way,
         * so vsync changes nothing there (no page flipping of the old copy) */
        if (shown_page) show_page(0);
        flipping = 0;
        back_page = 0;
        if (osd) osd_until = uclock() + 2 * UCLOCKS_PER_SEC;
        return;
    }
    if (on && npages >= 2 && !shadow[1]) ensure_shadow(1, shadow_sz[0] ? shadow_sz[0] : 320 * 240);
    if (on && npages >= 2 && shadow[1] && flip_ok < 0) flip_known[plat_video_mode()] = flip_ok = test_flip();
    if (on && npages >= 2 && shadow[1] && flip_ok > 0) {
        if (ring_active()) {
            /* mode Y with the ring: the two flipping pages hold what the ring wrote, not what their shadows say, and
             * the flipping writes the card past the ring's copy */
            ring_unsync = 1;
            force_full[0] = force_full[1] = 1;
        }
        ring_leave();             /* mode Y: back to start address 0 for the two pages */
        flipping = 1;
        back_page = shown_page ^ 1;
        force_full[back_page] = 1;
    } else {
        if (shown_page) show_page(0);
        flipping = 0;
        back_page = 0;
        force_full[shown_page] = 1;   /* (page 1 if the BIOS would not go back to page 0: it is written from then on) */
    }
    if (osd) osd_until = uclock() + 2 * UCLOCKS_PER_SEC;
}

/* ---- on-screen message (vsync on/off), drawn with the BIOS 8x8 font */
static uint8_t bios_font[128 * 8];
static int font_ok;
static void osd_init(void) {
    __dpmi_regs r;
    memset(&r, 0, sizeof r);
    r.x.ax = 0x1130;
    r.h.bh = 3;
    __dpmi_int(0x10, &r);
    dosmemget(r.x.es * 16 + r.x.bp, sizeof bios_font, bios_font);
    font_ok = 1;
}
/* is row y of a W-wide image inside the message band? */
static int osd_band(int y, int W) {
    int sc = W >= 640 ? 2 : 1;
    return osd_on && y >= 3 * sc && y < 13 * sc;
}
/* draw the message pixels of row y into a W-wide row buffer */
static void osd_row(uint8_t *row, int y, int W) {
    static uint8_t fg, bg;
    const char *msg;
    int sc = W >= 640 ? 2 : 1, x0 = 4 * sc, y0 = 4 * sc, gy, i, b;
    if (!osd_band(y, W)) return;
    if (!font_ok) osd_init();
    if (!fg) { fg = rgb_index(255, 255, 255); bg = rgb_index(0, 0, 0); }
    msg = g_plat.vsync ? (flipping ? "VSYNC ON" : "VSYNC ON (NO PAGE FLIP)") : "VSYNC OFF";
    gy = (y - y0 + sc) / sc - 1;   /* -1 = margin row above the text */
    for (i = 0; msg[i]; i++) {
        int bits = gy >= 0 && gy < 8 ? bios_font[(msg[i] & 127) * 8 + gy] : 0;
        for (b = -1; b < 9; b++) {
            int on = b >= 0 && b < 8 && (bits & (0x80 >> b));
            int x = x0 + (i * 8 + b) * sc, k;
            for (k = 0; k < sc; k++)
                if (x + k >= 0 && x + k < W) row[x + k] = on ? fg : bg;
        }
    }
}

/* Split one 320-pixel row into four VGA planes. Each pair of dwords contains
 * 0,1,2,3 and 4,5,6,7. Exchanging AH and DL pairs 0,4 and 1,5 for two word
 * stores. The upper halves give 2,6 and 3,7 the same way. All stores are to
 * the staging planes in RAM. The transfers to the card are unchanged. */
static void split_planes(int row, const uint8_t *src, int x0, int x1) {
    uint8_t *dst = planes[0] + row * 80;
    int x;
    /* 32 pixels per iteration. Rounding the edges out is safe here: these
     * are complete 320-byte shadow rows and only the requested span is sent. */
    for (x = (x0 & ~31) >> 2; 4 * x < x1; x += 8) {
#define PLANE_PAIR(S, D) \
        "movl " #S "(%0,%1,4), %%eax\n\t" \
        "movl " #S "+4(%0,%1,4), %%edx\n\t" \
        "xchgb %%ah, %%dl\n\t" \
        "movw %%ax, " #D "(%2,%1)\n\t" \
        "movw %%dx, " #D "+%c3(%2,%1)\n\t" \
        "shrl $16, %%eax\n\t" \
        "shrl $16, %%edx\n\t" \
        "xchgb %%ah, %%dl\n\t" \
        "movw %%ax, " #D "+%c4(%2,%1)\n\t" \
        "movw %%dx, " #D "+%c5(%2,%1)\n\t"
        __asm__ __volatile__(PLANE_PAIR(0, 0) PLANE_PAIR(8, 2) PLANE_PAIR(16, 4) PLANE_PAIR(24, 6)
            : : "r"(src), "r"(x), "r"(dst), "i"(sizeof *planes),
                "i"(2 * sizeof *planes), "i"(3 * sizeof *planes)
            : "eax", "edx", "cc", "memory");
#undef PLANE_PAIR
    }
}

/* plat_present's copy for slow (ISA) cards, span_mode: the changed rows go in runs, and a run whose
 * changes stay in a narrow band of columns sends only that band (the same picture: checked by
 * -vramdump in every mode).  The 320-wide frame on a 640x480 screen keeps the plain copy. */
static void present_spans(int page, const uint8_t *fb, int w, uint8_t *sh, int full) {
    int y, x;
    if (vid_mode == VID_MODEX || scr_w == 320) {
        /* 320x240 output; 640-wide frames are reduced 2:1.  Changed rows are written in runs;
         * a run whose changes stay in a narrow band of columns sends only that band (ux0, ux1) */
        int run0 = -1, p, ux0 = 320, ux1 = 0;
        for (y = 0; y <= 240; y++) {
            int dirty = 0, x0 = 0, x1 = 320;
            if (y < 240) {
                const uint8_t *s;
                uint8_t *d = sh + y * 320;
                if (w == 320) s = fb + y * 320;
                else {
                    const uint8_t *q = fb + (y * 2) * 640;
                    for (x = 0; x < 320; x++) rowbuf[x] = q[x * 2];
                    s = rowbuf;
                }
                dirty = full || osd_band(y, 320) || row_span(d, s, 320, &x0, &x1);
                if (dirty) {
                    if (x0 < ux0) ux0 = x0;
                    if (x1 > ux1) ux1 = x1;
                    shadow_span(d, s, x0, x1);
                    if (osd_on) osd_row(d, y, 320);
                }
            }
            if (dirty && run0 < 0) run0 = y;
            if (!dirty && run0 >= 0) {
                int wide = ux1 - ux0 >= 240, r;
                if (vid_mode == VID_MODEX) {
                    unsigned base = 0xA0000 + page * 19200u + run0 * 80;
                    int b0 = ux0 >> 2, nb = (ux1 - ux0) >> 2;
                    for (r = run0; r < y; r++)
                        split_planes(r, sh + r * 320, wide ? 0 : ux0, wide ? 320 : ux1);
                    for (p = 0; p < 4; p++) {
                        outportw(0x3C4, ((1 << p) << 8) | 0x02);
                        if (wide) movedata(_my_ds(), (unsigned)(planes[p] + run0 * 80), _dos_ds, base, (y - run0) * 80);
                        else
                            for (r = run0; r < y; r++)
                                movedata(_my_ds(), (unsigned)(planes[p] + r * 80 + b0), _dos_ds, base + (r - run0) * 80 + b0, nb);
                    }
                } else if (wide) put_rows(page, run0, y, sh, 320);
                else
                    for (r = run0; r < y; r++) put_span(page, r, ux0, sh + r * 320 + ux0, ux1 - ux0);
                run0 = -1;
                ux0 = 320;
                ux1 = 0;
            }
        }
    } else {
        int run0 = -1, ux0 = 640, ux1 = 0;
        for (y = 0; y <= 480; y++) {
            int dirty = 0, x0 = 0, x1 = 640;
            if (y < 480) {
                const uint8_t *s = fb + y * 640;
                uint8_t *d = sh + y * 640;
                dirty = full || osd_band(y, 640) || row_span(d, s, 640, &x0, &x1);
                if (dirty) {
                    if (x0 < ux0) ux0 = x0;
                    if (x1 > ux1) ux1 = x1;
                    shadow_span(d, s, x0, x1);
                    if (osd_on) osd_row(d, y, 640);
                }
            }
            if (dirty && run0 < 0) run0 = y;
            if (!dirty && run0 >= 0) {
                int r;
                if (ux1 - ux0 >= 480) put_rows(page, run0, y, sh, 640);
                else
                    for (r = run0; r < y; r++) put_span(page, r, ux0, sh + r * 640 + ux0, ux1 - ux0);
                run0 = -1;
                ux0 = 640;
                ux1 = 0;
            }
        }
    }
}
/* ---- 320x200 modes: the 200 screen rows of a 320x240 frame are chosen by win200.c; a 320x200
 * frame (the F1 menu) is shown as it is.  Changed rows go in runs, and on slow (ISA) cards a run
 * whose changes stay in a narrow band of columns sends only that band, as present_spans does. */
unsigned long g_st_vbytes;   /* debug: bytes written to video memory by the 320x200 copy */
unsigned long g_st_vspans; static unsigned long g_st_vfull;   /* debug: mode Y ring spans, presents that rewrote everything */
static const uint8_t *row200(const uint8_t *fb, int w, int h, int o) {
    int x;
    if (w == 320 && h == 200) return fb + o * 320;
    if (w == 320) return w200_active() ? w200_row(o, rowbuf) : fb + (o + 20) * 320;
    {
        /* a 640x480 frame (the F1 menu just after a switch from 640x480): every second pixel */
        const uint8_t *q = fb + ((o + 20) * 2) * 640;
        for (x = 0; x < 320; x++) rowbuf[x] = q[x * 2];
        return rowbuf;
    }
}
/* ---- mode Y without page flipping: the 4 x 64 KB of video memory as a ring that scrolls with the picture.
 * Undertale's scrolling rooms rewrite nearly the whole screen every frame (ruins1 ~23 KB, tundra_town ~32 KB a frame
 * with the ISA column bands).  Here the CRTC start address and the pel panning register follow the picture (hint:
 * draw.c's g_pic_xo/yo and the 200-line window's offset), and only what differs from the moved old picture is
 * written (~0.5 KB a frame in those rooms).  ring[] is the chunky copy of video memory: pixel c is byte
 * (c >> 2) & 0xFFFF of plane c & 3; screen pixel (x, y) is ring[(ring_o + 320 * y + x) & RING_MASK].  Every row
 * is still compared with what the card holds, so a wrong guess of the move costs bytes, never the picture.  With
 * vsync (page flipping) mode Y works as before.  -noscroll: the old copy. */
extern int g_pic_want, g_pic_xo, g_pic_yo, g_pic_ok;
int w200_battle_map(void);
static int ring_active(void) { return vid_mode == VID_MODEY && !flipping && g_ring_opt && ring; }
/* the first index from i on where a and b differ (n if none): repe cmpsl over whole words, then bytes */
static int first_diff(const uint8_t *a, const uint8_t *b, int i, int n) {
    int nd = (n - i) >> 2, left;
    const uint8_t *sa = a + i, *sb = b + i;
    if (nd > 0) {
        __asm__ __volatile__("cld\n\trepe cmpsl" : "=c"(left), "+S"(sa), "+D"(sb) : "0"(nd) : "cc", "memory");
        if (left || ((const uint32_t *)sa)[-1] != ((const uint32_t *)sb)[-1]) { sa -= 4; sb -= 4; }
    }
    i = (int)(sa - a);
    while (i < n && a[i] == b[i]) i++;
    return i;
}
/* the first index from i on, in steps of 4, where a 4-byte word of a and b is the same (repne cmpsl); n if none
 * (then the 0-3 bytes after the last whole word count as differing) */
static int first_same(const uint8_t *a, const uint8_t *b, int i, int n) {
    int nd = (n - i) >> 2, left;
    const uint8_t *sa = a + i, *sb = b + i;
    if (nd <= 0) return n;
    __asm__ __volatile__("cld\n\trepne cmpsl" : "=c"(left), "+S"(sa), "+D"(sb) : "0"(nd) : "cc", "memory");
    if (left || ((const uint32_t *)sa)[-1] == ((const uint32_t *)sb)[-1]) return (int)(sa - a) - 4;
    return n;
}
/* the planes' bytes of the listed spans to the card: one map-mask write per plane, the bytes as far stores (a movedata
 * call each cost ~150 clocks: a sideways scroll leaves a strip of 1-3 pixels in every row) */
/* four pixels of one plane (ring bytes q[0], q[4], q[8], q[12]) as the dword the card's plane holds at four
 * consecutive addresses: byte loads into al / ah / dl / dh (a 386 charges 6 clocks for each movzbl and 3 a shift) */
static inline uint32_t plane4(const uint8_t *q) {
    uint32_t a, d;
    __asm__("xorl %%eax, %%eax\n\tmovb (%2), %%al\n\tmovb 4(%2), %%ah\n\tmovb 8(%2), %%dl\n\tmovb 12(%2), %%dh\n\t"
            "shll $16, %%edx\n\torl %%edx, %%eax" : "=&a"(a), "=&d"(d) : "r"(q) : "cc");
    return a;
}
static void wait_flip_done(void);
static int ring_nowait;          /* this present writes the page the last flip shows (a still picture) */
extern int g_flite_col;           /* ffast.c enables it only in the Lite fight */
/* The spans and cell rows go to the card a band of screen rows at a time (RING_BAND ring pixels: 8 rows), each band's four
 * planes one after the other.  A picture that stands still is written into the page on show (a battle, the Flowey
 * fight, a dialogue box): written a plane at a time for the whole frame, the screen showed for up to a refresh what
 * moved with one, two or three of its four planes new - 4-pixel vertical stripes over everything that moved (the
 * user, PCem ET4000, 6.27).  A band's planes follow each other within a fraction of a millisecond, so at most the
 * rows the beam passes meanwhile tear, as in mode 13h.  (The same bytes at the same addresses; 4 map-mask writes a
 * band.) */
#define RING_BAND (8u * 320u)
static void ring_write_spans(const uint8_t *copy, int k0, int k1, int lite) {
    int p, k;
    for (p = 0; p < 4; p++) {
        outportw(0x3C4, ((1 << p) << 8) | 0x02);
        for (k = k0; k < k1; k++) {
            uint32_t a = ring_sa[k], b = a + ring_sn[k], first = a + ((uint32_t)(p - (int)a) & 3), n, j;
            unsigned long va;
            const uint8_t *q;
            if (first >= b) continue;
            /* the plane's bytes of the span: ring[first], ring[first + 4], ... (b - first + 3) / 4 of them, written
             * to the card as dwords (the same bytes at the same addresses; there used to be a byte loop into a buffer
             * and a movedata call: ~4% of a Waterfall frame on the rig) */
            va = 0xA0000 + (first >> 2);
            q = copy + first;
            if (b - first <= 32 && lite) {
                /* Send pairs at even VGA addresses, where a 16-bit ISA transfer can carry both bytes. */
                n = (b - first + 3) >> 2;
                j = 0;
                if (va & 1) { _farnspokeb(va++, *q); q += 4; j++; }
                for (; j + 2 <= n; j += 2, q += 8, va += 2)
                    _farnspokew(va, (uint16_t)(q[0] | (q[4] << 8)));
                if (j < n) _farnspokeb(va, *q);
            } else if (b - first <= 32) {
                /* a short piece (a sideways scroll leaves 1-3 pixels in every row): byte stores, the least set-up */
                uint32_t c;
                for (n = 0, c = first; c < b; c += 4, va++, n++) _farnspokeb(va, copy[c]);
            } else {
                n = (b - first + 3) >> 2;
                for (j = 0; j < n && (va & 3); j++, q += 4, va++) _farnspokeb(va, *q);   /* dwords on 4-byte addresses */
                for (; j + 4 <= n; j += 4, q += 16, va += 4) _farnspokel(va, plane4(q));
                for (; j < n; j++, q += 4, va++) _farnspokeb(va, *q);
            }
            g_st_vbytes += (unsigned long)n;
        }
    }
}
static void ring_write_cells(const uint8_t *copy, int c0, int c1) {
    int p, k;
    for (p = 0; p < 4; p++) {
        outportw(0x3C4, ((1 << p) << 8) | 0x02);
        for (k = c0; k < c1; k++) {
            /* (the plane's two pixels of the cell row: e + q and e + q + 4, at consecutive addresses) */
            uint32_t e = ring_cr[k] + ((uint32_t)(p - (int)ring_cr[k]) & 3);
            _farnspokew(0xA0000 + (e >> 2), (uint16_t)(copy[e] | (copy[e + 4] << 8)));
        }
    }
}
int g_ring_band = 1;             /* -noringband (test): each plane for the whole list, as before 6.29 */
static void ring_flush_from(const uint8_t *copy) {
    int lite = g_flite_col, k0, k1;
    if (flip_pending && !ring_nowait) wait_flip_done();   /* (two pages: the page written may be shown until the last flip latched) */
    _farsetsel(_dos_ds);
    /* spans and cell rows each in bands: a band ends where the list goes past RING_BAND pixels from its first entry
     * (or back: the ring wrapped, or another page) */
    for (k0 = 0; k0 < ring_ns; k0 = k1) {
        uint32_t a0 = ring_sa[k0];
        for (k1 = k0 + 1; k1 < ring_ns && g_ring_band && ring_sa[k1] >= a0 && ring_sa[k1] - a0 < RING_BAND; k1++) ;
        if (!g_ring_band) k1 = ring_ns;
        ring_write_spans(copy, k0, k1, lite);
    }
    for (k0 = 0; k0 < ring_ncr; k0 = k1) {
        uint32_t a0 = ring_cr[k0];
        for (k1 = k0 + 1; k1 < ring_ncr && g_ring_band && ring_cr[k1] >= a0 && ring_cr[k1] - a0 < RING_BAND; k1++) ;
        if (!g_ring_band) k1 = ring_ncr;
        ring_write_cells(copy, k0, k1);
    }
    g_st_vbytes += (unsigned long)ring_ncr * 8;
    g_st_vspans += (unsigned long)ring_ns;
    ring_ns = 0;
    ring_ncr = 0;
}
static void ring_flush(void) { ring_flush_from(ring); }
/* pixels [x0, x1) of a screen row at chunky offset c into the ring and the span list (split at the ring's end) */
static void ring_span_from(uint8_t *copy, const uint8_t *s, uint32_t c, int x0, int x1) {
    while (x0 < x1) {
        uint32_t a = (c + (uint32_t)x0) & RING_MASK;
        int n = x1 - x0;
        if (a + (uint32_t)n > RING_N) n = (int)(RING_N - a);
        memcpy(copy + a, s + x0, n);
        if (ring_ns && ring_sa[ring_ns - 1] + ring_sn[ring_ns - 1] == a && ring_sn[ring_ns - 1] + n <= 16000)
            ring_sn[ring_ns - 1] = (uint16_t)(ring_sn[ring_ns - 1] + n);   /* continues the last one (whole rows) */
        else {
            if (ring_ns == RING_SPANS) ring_flush_from(copy);
            ring_sa[ring_ns] = a;
            ring_sn[ring_ns] = (uint16_t)n;
            ring_ns++;
        }
        x0 += n;
    }
}
static void ring_span(const uint8_t *s, uint32_t c, int x0, int x1) {
    ring_span_from(ring, s, c, x0, x1);
}
/* the CRTC follows: the start address (latched at the next vertical retrace) and the pel panning (which takes effect
 * at once).  Without vsync (the only case this mode serves) they are written right away, as 13h copies into the shown
 * page: a frame whose panning changed can show the rest of that refresh shifted by a pixel or two, as a copy into a
 * shown page can tear.  Waiting for the retrace instead cost half a refresh on average in every frame that scrolls
 * sideways (rig, ruins1: present 10.05 ms with the wait, 13h 12.17). */
static void ring_show(uint32_t o) {
    int start = (int)((o >> 2) & 0xFFFF), pan = (int)(o & 3);
    if (start != ring_start) {
        outportw(0x3D4, 0x0C | (start & 0xFF00));
        outportw(0x3D4, 0x0D | ((start & 0xFF) << 8));
        ring_start = start;
    }
    if (pan != ring_pan) {
        inportb(0x3DA);
        outportb(0x3C0, 0x33);              /* attribute controller: horizontal pel panning (palette on) */
        outportb(0x3C0, pan * 2);           /* 256 colours: 2 per pixel */
        ring_pan = pan;
    }
}
/* back to start address 0 and no panning (vsync turned on, mode change) */
static void ring_leave(void) {
    if (vid_mode == VID_MODEY && (ring_start || ring_pan)) {
        ring_pan = 1;
        ring_start = 1;
        ring_show(0);
    }
    ring_ok = 0;
    ring_o = 0;
    ring_hok = 0;
    ring_pg = 0; rp_seen[0] = rp_seen[1] = 0; rp_org[0] = rp_org[1] = 0;
    g_pic_want = 0;
}
/* The retained frame (dr.c) knows which 8x8 cells of the frame changed since the last drawn frame (dr_pres_mask, with
 * its scroll; dr_pres_ok).  A page written at the present before last is brought up to date with this frame's cells and
 * the last present's (moved by this frame's scroll), a single page with this frame's; its present compares only those
 * columns (and every column of a screen row the page did not show before: the 320x200 window moved).  Without them
 * (pq_ok 0) every row is compared, as before. */
extern int dr_pres_ok, dr_pres_sx, dr_pres_sy, dr_pres_x0, dr_pres_x1;
extern uint64_t dr_pres_mask[30];
static uint64_t pm1[30];                    /* the last present's cells (its frame's coordinates) */
static int pm1_ok;
static int pm1_x0, pm1_x1, pm1_sx;          /* and its strip (the columns its scroll uncovered) and sideways scroll */
/* columns [x0, x1) of screen rows [o0, o1) as the frame has them (frame row y0 + o), straight to the ring and the card:
 * the columns a sideways scroll uncovered, new in every row - not compared (a compare and a span in each of 200 rows
 * cost a 386 more than the bytes).  A column's plane is the same in every row (a row is 80 bytes of each plane). */
static void ring_cols(const uint8_t *fb, int y0, uint32_t org, int x0, int x1, int o0, int o1) {
    int p, x;
    if (x0 < 0) x0 = 0;
    if (x1 > 320) x1 = 320;
    if (x0 >= x1 || o0 >= o1) return;
    _farsetsel(_dos_ds);
    for (p = 0; p < 4; p++) {
        int xs = x0 + (int)(((uint32_t)p - (org + (uint32_t)x0)) & 3);
        if (xs >= x1) continue;
        outportw(0x3C4, ((1 << p) << 8) | 0x02);
        for (x = xs; x < x1; x += 4) {
            const uint8_t *s = fb + (y0 + o0) * 320 + x;
            uint32_t c = (org + 320u * (uint32_t)o0 + (uint32_t)x) & RING_MASK;
            int left = o1 - o0;
            g_st_vbytes += (unsigned long)left;
            while (left > 0) {
                /* the rows before the ring's end, then on from its start: a store to the ring and one to the card a
                 * row, the addresses only added to */
                int n = (int)((RING_N - 1 - c) / 320u) + 1;
                uint8_t *q = ring + c;
                unsigned long va = 0xA0000 + (c >> 2);
                if (n > left) n = left;
                left -= n;
                c = (c + 320u * (uint32_t)n) & RING_MASK;
                do {
                    uint8_t v = *s;
                    *q = v;
                    _farnspokeb(va, v);
                    s += 320; q += 320; va += 80;
                } while (--n);
            }
        }
    }
}
static unsigned pq_n = 16;                  /* presents so far */
static unsigned pq_wr[2];                   /* present number each page was last written at */
static int pq_osd, dr_pres_ok_saved;
/* runs of set bits of a 40-cell row mask: [ra[k], rb[k]) (32-bit scans with bsf: a 386 has no 64-bit shifts) */
static inline int nbit_set(const uint32_t *w, int c) {
    if (c < 32) { uint32_t v = w[0] >> c; if (v) return c + __builtin_ctz(v); c = 32; }
    if (c < 64) { uint32_t v = w[1] >> (c - 32); if (v) return c + __builtin_ctz(v); }
    return 64;
}
static inline int nbit_clear(const uint32_t *w, int c) {
    if (c < 32) { uint32_t v = ~w[0] >> c; if (v) return c + __builtin_ctz(v); c = 32; }
    if (c < 64) { uint32_t v = ~w[1] >> (c - 32); if (v) return c + __builtin_ctz(v); }
    return 64;
}
static int cell_runs(uint64_t m, int *ra, int *rb) {
    uint32_t w[2];
    int n = 0, c = 0;
    w[0] = (uint32_t)m;
    w[1] = (uint32_t)(m >> 32) & 0xFFu;
    while (n < 20) {
        int a = nbit_set(w, c), b;
        if (a >= 40) break;
        b = nbit_clear(w, a);
        if (b > 40) b = 40;
        ra[n] = a;
        rb[n] = b;
        n++;
        c = b;
        if (c >= 40) break;
    }
    return n;
}
/* cell mask m moved right by dx pixels (cells it reaches, widened when dx is not a multiple of 8), 40 cells */
static uint64_t cells_moved(uint64_t m, int dx) {
    int q, r;
    uint64_t a;
    if (!dx || !m) return m;
    if (dx >= 320 || dx <= -320) return 0;
    q = dx >= 0 ? dx >> 3 : -((-dx) >> 3);
    r = dx - q * 8;                          /* -7 .. 7 */
    a = q >= 0 ? m << q : m >> -q;
    if (r > 0) a |= q + 1 >= 0 ? m << (q + 1) : m >> -(q + 1);
    else if (r < 0) a |= q - 1 >= 0 ? m << (q - 1) : m >> -(q - 1);
    return a & ((1ull << 40) - 1);
}
/* a span whose bytes are in the ring already (no wrap): to the span list, joined to the last one if it continues it */
static void ring_span_done(uint32_t a, int n) {
    if (ring_ns && ring_sa[ring_ns - 1] + ring_sn[ring_ns - 1] == a && ring_sn[ring_ns - 1] + n <= 16000)
        ring_sn[ring_ns - 1] = (uint16_t)(ring_sn[ring_ns - 1] + n);
    else {
        if (ring_ns == RING_SPANS) ring_flush();
        ring_sa[ring_ns] = a;
        ring_sn[ring_ns] = (uint16_t)n;
        ring_ns++;
    }
}
/* the stretches of [lo, hi) of a screen row (frame row s, the ring's pixels rg, chunky offset c; no wrap) that differ
 * from what the page holds, merged over gaps under RING_GAP, to the ring and the span list */
static void ring_diff_spans_from(uint8_t *copy, const uint8_t *s, uint32_t c, int lo, int hi) {
    const uint8_t *rg = copy + c;
    int x = first_diff(s, rg, lo, hi);
    while (x < hi) {
        int x1 = first_same(s, rg, x, hi), nx = x1 < hi ? first_diff(s, rg, x1, hi) : hi;
        while (nx < hi && nx - x1 < RING_GAP) {
            x1 = first_same(s, rg, nx, hi);
            nx = x1 < hi ? first_diff(s, rg, x1, hi) : hi;
        }
        ring_span_from(copy, s, c, x, x1);
        x = nx;
    }
}
int g_ring_cells = 1;                       /* -noringcells: the changed cells' rows as exact stretches, as before */
/* A window (64000 pixels and the bytes it touches) may not run past the end of the planes' 64 KB: a 256 KB VGA wraps
 * its address there, but an SVGA card with more memory shows the next 64 KB instead - on the ET4000 (the PCem
 * launchers' 386 card since 2026-11-19) a band of garbage wherever the scrolled window reached the end ("movement
 * artefacts", the user).  A move that would take it there places the page anew (compared whole): low in the ring when
 * the picture moves to higher addresses, high when to lower ones, clear of the other page. */
#define RY_WIN (64000u + 8u)
static int ry_clear(uint32_t a, uint32_t b) { uint32_t d = a > b ? a - b : b - a; return d >= RY_WIN + 64; }
int g_ring_top;                      /* test (-ringtop): the rings' first page at the top of the 64 KB */
/* Where a ring's page goes when placed anew (n ring pixels, win a window's): the first one so that the pair sits in
 * the middle; one that ran into an end just behind the other page (behind: on the side the picture moves away from),
 * 8 rows of slack more than a window apart - the hidden page is two presents old, the shown one one, so one frame's
 * move must not bring them together (placed right next to it, they met at every step: a page written whole each time).
 * A long scroll then moves a page across every ~250 rows (VGA 640x480), 200 (mode Y), 1400 (EGA). */
static uint32_t ring_place(uint32_t n, uint32_t win, int other_seen, uint32_t q, int32_t dir) {
    uint32_t gap = win + 8u * 320u + 64u, lo = 8, hi = n - win - 8;
    if (!other_seen) return g_ring_top ? hi : ((n - win - gap) / 2) & ~7u;
    if (dir == 0) dir = q - lo > hi - q ? 1 : -1;          /* (the side with more room) */
    if (dir > 0) return q >= lo + gap ? q - gap : q + gap <= hi ? q + gap : lo;
    return q + gap <= hi ? q + gap : q >= lo + gap ? q - gap : hi;
}
static uint32_t ry_place(int other_seen, uint32_t q, int32_t dir) { return ring_place(RING_N, RY_WIN, other_seen, q, dir); }
static int ry_fits(int32_t o) { return o >= 8 && (uint32_t)o <= RING_N - RY_WIN - 8; }
int g_ring_still = 1;    /* main.c -ringflip (test): every present writes the hidden page and flips, as before */
int g_ring_check;        /* main.c -ringcheck (test): after every present, the shown page's rows in the ring = the frame's
                          * and the card's memory = the ring, in both pages */
static unsigned long rc_n, rc_bad, rc_still, rc_flip;
static void rc_report(void) { printf("ringcheck: %lu presents, %lu bad (two pages: %lu flips, %lu still)\n", rc_n, rc_bad, rc_flip, rc_still); }
static unsigned long rc_card(const uint8_t *copy, uint32_t org, int height) {
    unsigned long bad = 0;
    int p, o, x;
    for (p = 0; p < 4; p++) {
        outportw(0x3CE, (p << 8) | 0x04);    /* graphics controller: read map select */
        for (o = 0; o < height; o++) {
            uint32_t c0 = org + 320u * (uint32_t)o;
            for (x = (int)(((uint32_t)p - c0) & 3); x < 320; x += 4) {
                uint32_t c = (c0 + (uint32_t)x) & RING_MASK;
                if (_farpeekb(_dos_ds, 0xA0000 + (c >> 2)) != copy[c]) bad++;
            }
        }
    }
    return bad;
}
static void ring_check(const uint8_t *fb, int w, int h, int direct, const uint8_t *map, int y0, uint32_t org) {
    static int reg;
    int o, x, rows = 0;
    unsigned long card;
    if (!reg) { atexit(rc_report); reg = 1; }
    rc_n++;
    for (o = 0; o < 200; o++) {
        const uint8_t *s = direct ? fb + (map ? map[o] : y0 + o) * 320 : row200(fb, w, h, o);
        if (osd_on && osd_band(o, 320)) continue;
        for (x = 0; x < 320; x++)
            if (ring[(org + 320u * (uint32_t)o + (uint32_t)x) & RING_MASK] != s[x]) break;
        if (x < 320) rows++;
    }
    card = rc_card(ring, org, 200);
    if (g_ring_pages == 2 && rp_seen[ring_pg ^ 1]) card += rc_card(ring, rp_org[ring_pg ^ 1], 200);
    if (rows || card) {
        rc_bad++;
        if (rc_bad <= 20)
            printf("ringcheck: present %u (page %d at %lu): %d rows differ from the frame, %lu card bytes from the ring\n",
                   pq_n, ring_pg, (unsigned long)org, rows, card);
    }
}
extern int g_lcell_pres;                    /* ffast.c: dr_pres_mask holds Lite's cells */
static uint8_t lc_map[200];
static int lc_map_ok;
static void present200_ring(const uint8_t *fb, int w, int h, int full) {
    int o, y0 = 0, direct = 0, hx = 0, hy = 0, hok = 0, usedr, pg = 0, pgbad = 0, phx = 0, phy = 0, two = 0, dxo = 0, dyo = 0;
    int ncol = 0, colx0[3], colx1[3], cl = 0, cr = 320;
    const uint8_t *map = NULL;
    uint32_t org = ring_o;
    uint64_t m1s[30];
    if (ring_unsync) {
        /* the card was written past the ring (vsync's two-page flipping, switched off again): all its memory and the
         * copy cleared - the screen is black until this present's page is shown - and the pages started over */
        unsigned i;
        outportw(0x3C4, 0x0F02);
        for (i = 0; i < 0x10000; i += 4) _farpokel(_dos_ds, 0xA0000 + i, 0);
        memset(ring, 0, RING_N);
        ring_unsync = 0;
        ring_ok = 0; ring_hok = 0;
        ring_pg = 0; rp_seen[0] = rp_seen[1] = 0; rp_org[0] = rp_org[1] = 0;
    }
    if (w == 320 && h == 200) direct = 1;
    else if (w == 320) {
        direct = w200_active() ? w200_rows(&y0, &map) : 1;
        if (!w200_active()) y0 = 20;
        if (direct && !map && g_pic_ok) { hx = g_pic_xo; hy = g_pic_yo - y0; hok = 1; }
        /* a battle's rows through its map (fixed in the room): the picture stays where it is while the frame does not
         * move (dr.c: no scroll) - its changed cells then hold for the rows the map shows */
        else if (direct && map && w200_battle_map() && dr_pres_ok && !dr_pres_sx && !dr_pres_sy) { hx = 0; hy = 0; hok = 2; }
        /* (Lite's Flowey fight: its cells, ffast.c, through the fight's squashed rows - while the map is the one the
         * last present used) */
        else if (direct && map && g_lcell_pres && dr_pres_ok && !dr_pres_sx && !dr_pres_sy && lc_map_ok && !memcmp(lc_map, map, 200)) {
            hx = 0; hy = 0; hok = 2;
        }
        if (map) { memcpy(lc_map, map, 200); lc_map_ok = 1; } else lc_map_ok = 0;
        g_lcell_pres = 0;
    }
    /* this frame's changed cells (dr.c): usable when the rows go out as they are */
    usedr = dr_pres_ok && direct && (map ? hok == 2 : hok) && w == 320 && h == 240 && !osd_on && !pq_osd && !full && ring_ok;
    dr_pres_ok_saved = usedr;
    dr_pres_ok = 0;
    pq_osd = osd_on ? 3 : pq_osd > 0 ? pq_osd - 1 : 0;
    g_pic_want = 1;
    if (g_ring_pages == 2 && !refresh_uc && !measure_refresh()) g_ring_pages = 1;   /* no retrace signal */
    if (g_ring_pages == 2) {
        /* the hidden page: as it was two presents ago, moved; a page not used yet (or one the move would put over
         * the shown page) lies 128 KB from the shown one.  But a picture that has not moved since the shown page was
         * written (a fade, a dialogue box, a battle) goes into that page, as with one page: its start address stays,
         * so none of the displaced spans the second page is there for, and each change reaches the card once instead
         * of once in each page (the user's room changes: a fade wrote 10.7 KB every frame against 13h's 5.3 a frame).
         * The page not shown catches up when the picture moves again: its rows are then compared whole (pq_wr). */
        int still = g_ring_still && ring_ok && !full && rp_seen[ring_pg] &&
                    (hok ? rp_hok[ring_pg] == hok && hx == rp_hx[ring_pg] && hy == rp_hy[ring_pg] : !rp_hok[ring_pg]);
        int p = still ? ring_pg : ring_pg ^ 1;
        pg = p;
        two = !still;
        ring_nowait = still;   /* (the page written is the one the last flip shows: no need to wait for it to latch) */
        if (still) rc_still++; else rc_flip++;
        phx = rp_hx[p]; phy = rp_hy[p];
        if (!rp_seen[p]) { org = ry_place(rp_seen[p ^ 1], rp_org[p ^ 1], 0); pgbad = 1; }
        else {
            int32_t mv = 0, o2;
            if (hok && rp_hok[p] == hok) mv = -(hx - rp_hx[p]) - 320 * (hy - rp_hy[p]);
            else pgbad = 1;
            o2 = (int32_t)rp_org[p] + mv;
            /* (past either end of the 64 KB, or over the shown page: placed anew) */
            if (!ry_fits(o2) || (rp_seen[p ^ 1] && !ry_clear((uint32_t)o2, rp_org[p ^ 1]))) { org = ry_place(rp_seen[p ^ 1], rp_org[p ^ 1], mv); pgbad = 1; }
            else org = (uint32_t)o2;
        }
        if (full || !ring_ok) { full = 1; g_st_vfull++; }
        rp_hx[p] = hx; rp_hy[p] = hy; rp_hok[p] = hok;
        /* (page p may still be shown until a retrace has latched the last flip: ring_flush waits for that before it
         * writes the card - the compare and the copy into the ring's memory before it go on meanwhile) */
    } else if (full || !ring_ok) { full = 1; g_st_vfull++; }
    else if (hok && ring_hok == hok) {
        /* the picture moved by (hx - ring_hx, hy - ring_hy): its pixels are now where the moved origin puts them (unless
         * that runs past the end of the 64 KB: then the page starts over at the other end) */
        int32_t o2 = (int32_t)ring_o - (hx - ring_hx) - 320 * (hy - ring_hy);
        if (ry_fits(o2)) org = (uint32_t)o2;
        else { org = ry_place(0, 0, o2 < 8 ? -1 : 1); pgbad = 1; }
        phx = ring_hx; phy = ring_hy;
    } else pgbad = 1;
    /* The page holds the frame of its last write (one present ago with one page, two with two pages), moved by
     * (hx - phx, hy - phy) on the screen: what differs is this frame's cells, and with two pages the last present's,
     * moved by this frame's scroll - unless a present without cells came between (pq_wr) */
    if (usedr && !pgbad && !full && (two ? (pq_wr[pg] + 2 == pq_n && pm1_ok) : pq_wr[pg] + 1 == pq_n) &&
        hx - phx == dr_pres_sx + (two ? pm1_sx : 0)) {
        /* (the page moved as the frames did: the cells hold) */
        int r, a[3], b[3], n = 0, i, j;
        dxo = hx - phx; dyo = hy - phy;
        for (r = 0; r < 30; r++) m1s[r] = two ? cells_moved(pm1[r], dr_pres_sx) : 0;
        /* the columns written as they are, in every row the page showed: those the page did not show (its move), this
         * frame's strip and, with two pages, the last one's (moved by this frame's scroll) */
        if (dxo > 0) { a[n] = 0; b[n] = dxo; n++; }
        else if (dxo < 0) { a[n] = 320 + dxo; b[n] = 320; n++; }
        if (dr_pres_x1 > dr_pres_x0) { a[n] = dr_pres_x0; b[n] = dr_pres_x1; n++; }
        if (two && pm1_x1 > pm1_x0) { a[n] = pm1_x0 + dr_pres_sx; b[n] = pm1_x1 + dr_pres_sx; n++; }
        for (i = 0; i < n; i++) {
            if (a[i] < 0) a[i] = 0;
            if (b[i] > 320) b[i] = 320;
        }
        /* (merged: sorted by start, overlapping or touching ones joined) */
        for (i = 1; i < n; i++)
            for (j = i; j > 0 && a[j] < a[j - 1]; j--) { int t = a[j]; a[j] = a[j - 1]; a[j - 1] = t; t = b[j]; b[j] = b[j - 1]; b[j - 1] = t; }
        for (i = 0; i < n; i++) {
            if (a[i] >= b[i]) continue;
            if (ncol && a[i] <= colx1[ncol - 1]) { if (b[i] > colx1[ncol - 1]) colx1[ncol - 1] = b[i]; }
            else { colx0[ncol] = a[i]; colx1[ncol] = b[i]; ncol++; }
        }
        /* (the cells' compare leaves out the written columns at the edges) */
        for (i = 0; i < ncol; i++) {
            if (colx0[i] == 0) cl = colx1[i];
            if (colx1[i] == 320) cr = colx0[i];
        }
        if (cr < cl) cr = cl;
    } else usedr = 0;
    ring_hx = hx; ring_hy = hy; ring_hok = hok;
    ring_ns = 0;
    if (usedr && map) {
        /* a battle: each screen row shows frame row map[o]; that row's cells, and with two pages the last present's
         * (no scroll in either: hok 2) */
        int ra[20], rb[20], nr = 0, prev_band = -1;
        for (o = 0; o < 200; o++) {
            int fr = map[o], band = fr >> 3, ri;
            const uint8_t *s = fb + fr * 320;
            /* ry_place and ry_fits keep the entire page inside the ring. */
            uint32_t c = org + 320u * (uint32_t)o;
            if (band != prev_band) {
                uint64_t cm = dr_pres_mask[band] | (two ? pm1[band] : 0);
                nr = cm ? cell_runs(cm, ra, rb) : 0;
                if (nr == 20) rb[19] = 40;
                prev_band = band;
            }
            for (ri = 0; ri < nr; ri++)
                ring_diff_spans_from(ring, s, c, ra[ri] * 8, rb[ri] * 8);
        }
    } else if (usedr) {
        /* With the retained frame's cells (direct rows, no OSD, not full): the rows go in batches that share their
         * cells - the frame's cell row, the last present's, and whether the page showed the row before change only
         * every few rows - so the masks and their runs are found once a batch and a batch without cells costs
         * nothing (the same spans, in the same order, as row by row) */
        int nr = 0, ra[20], rb[20];
        o = 0;
        while (o < 200) {
            int fr = y0 + o, op = o - dyo, f1 = fr - dr_pres_sy, oe = o + 8 - (fr & 7), all = 0;
            if (two) {
                if (f1 >= 0 && f1 < 240) { int e = o + 8 - (f1 & 7); if (e < oe) oe = e; }
                else if (f1 < 0 && o - f1 < oe) oe = o - f1;
            }
            if (op < 0) { all = 1; if (dyo < oe) oe = dyo; }       /* (op reaches 0 at o = dyo) */
            else if (op >= 200) all = 1;
            else if (200 + dyo < oe) oe = 200 + dyo;               /* (op reaches 200 at o = 200 + dyo) */
            if (oe > 200) oe = 200;
            if (!all) {
                /* a screen row the page showed: this frame's cells, the columns the page did not show, and with two
                 * pages the last present's cells moved by this frame's scroll */
                uint64_t cm = dr_pres_mask[fr >> 3];
                if (two && f1 >= 0 && f1 < 240) cm |= m1s[f1 >> 3];
                if (!cm) { o = oe; continue; }
                nr = cell_runs(cm, ra, rb);
                /* (more than 20 runs: the rest of the row from the last one on) */
                if (nr == 20) rb[19] = 40;
            } else { nr = 1; ra[0] = 0; rb[0] = 40; }   /* (a row the page did not show: every column) */
            for (; o < oe; o++) {
                const uint8_t *s = fb + (y0 + o) * 320;
                uint32_t c = (org + 320u * (uint32_t)o) & RING_MASK;
                int n1 = c + 320u > RING_N ? (int)(RING_N - c) : 320, part, ri;
                for (ri = 0; ri < nr; ri++) {
                    int xa = ra[ri] * 8, xb = rb[ri] * 8;
                    if (!all) {
                        if (xa < cl) xa = cl;
                        if (xb > cr) xb = cr;
                        if (g_ring_cells && xb > xa && xb - xa < 128 && c + (uint32_t)xb <= RING_N) {
                            /* whole cells of a narrow run of a row the page showed: 8 pixels compared as two words, a
                             * cell row that differs copied to the ring and listed (ring_flush: a 16-bit store a plane) -
                             * the exact stretches' search and spans cost more there (Waterfall's falls, the player).
                             * Wide runs (Hotland's lava, all the row) keep the exact stretches: there much of a changed
                             * cell is as it was, and each store to the card costs the same whatever its width (rig:
                             * cells 12.1 ms against 10.5 a frame) */
                            int a8 = (xa + 7) & ~7, b8 = xb & ~7, x;
                            const uint8_t *rg = ring + c;
                            if (a8 > xb) a8 = xb;
                            if (b8 < a8) b8 = a8;
                            if (xa < a8) ring_diff_spans_from(ring, s, c, xa, a8);
                            for (x = a8; x < b8; x += 8) {
                                uint32_t f0, f1, g0, g1;
                                memcpy(&f0, s + x, 4); memcpy(&f1, s + x + 4, 4);
                                memcpy(&g0, rg + x, 4); memcpy(&g1, rg + x + 4, 4);
                                if (f0 == g0 && f1 == g1) continue;
                                memcpy((uint8_t *)rg + x, &f0, 4); memcpy((uint8_t *)rg + x + 4, &f1, 4);
                                if (ring_ncr == RING_CROWS) ring_flush();
                                ring_cr[ring_ncr++] = c + (uint32_t)x;
                            }
                            if (b8 < xb) ring_diff_spans_from(ring, s, c, b8, xb);
                            continue;
                        }
                    }
                    for (part = 0; part < 2; part++) {
                        int lo = part ? n1 : 0, hi = part ? 320 : n1, x;
                        const uint8_t *rg = part ? ring - n1 : ring + c;   /* rg[x] is the ring's pixel for column x */
                        if (lo < xa) lo = xa;
                        if (hi > xb) hi = xb;
                        if (lo >= hi) continue;
                        x = first_diff(s, rg, lo, hi);
                        while (x < hi) {
                            int x1 = first_same(s, rg, x, hi), nx = x1 < hi ? first_diff(s, rg, x1, hi) : hi;
                            while (nx < hi && nx - x1 < RING_GAP) {
                                x1 = first_same(s, rg, nx, hi);
                                nx = x1 < hi ? first_diff(s, rg, x1, hi) : hi;
                            }
                            ring_span(s, c, x, x1);
                            x = nx;
                        }
                    }
                }
            }
        }
    } else
    for (o = 0; o < 200; o++) {
        const uint8_t *s = direct ? fb + (map ? map[o] : y0 + o) * 320 : row200(fb, w, h, o);
        uint32_t c = (org + 320u * (uint32_t)o) & RING_MASK;
        if (osd_on && osd_band(o, 320)) {
            if (s != rowbuf) memcpy(rowbuf, s, 320);
            osd_row(rowbuf, o, 320);
            s = rowbuf;
        }
        if (full) { ring_span(s, c, 0, 320); continue; }
        {
            /* the row's two pieces in the ring (it may run past the end) */
            int n1 = c + 320u > RING_N ? (int)(RING_N - c) : 320, part;
            for (part = 0; part < 2; part++) {
                int lo = part ? n1 : 0, hi = part ? 320 : n1, x;
                const uint8_t *rg = part ? ring - n1 : ring + c;   /* rg[x] is the ring's pixel for column x */
                if (lo >= hi) continue;
                /* stretches found a 4-byte word at a time (repe / repne cmpsl; a byte loop cost ~15 clocks a byte
                 * on a 386), merged over gaps shorter than RING_GAP */
                x = first_diff(s, rg, lo, hi);
                while (x < hi) {
                    int x1 = first_same(s, rg, x, hi), nx = x1 < hi ? first_diff(s, rg, x1, hi) : hi;
                    while (nx < hi && nx - x1 < RING_GAP) {
                        x1 = first_same(s, rg, nx, hi);
                        nx = x1 < hi ? first_diff(s, rg, x1, hi) : hi;
                    }
                    ring_span(s, c, x, x1);
                    x = nx;
                }
            }
        }
    }
    ring_flush();
    if (ncol) {
        /* the columns the scroll uncovered, in the rows the page showed (rows it did not show went whole above) */
        int i, o0 = dyo > 0 ? dyo : 0, o1 = dyo < 0 ? 200 + dyo : 200;
        for (i = 0; i < ncol; i++) ring_cols(fb, y0, org, colx0[i], colx1[i], o0, o1);
    }
    ring_ok = 1;
    ring_o = org;
    /* this present's cells for the next one (with two pages: the other page needs them) */
    pq_wr[pg] = pq_n;
    pm1_ok = dr_pres_ok_saved;
    if (pm1_ok) { memcpy(pm1, dr_pres_mask, sizeof pm1); pm1_x0 = dr_pres_x0; pm1_x1 = dr_pres_x1; pm1_sx = dr_pres_sx; }
    pq_n++;
    ring_nowait = 0;
    if (g_ring_pages == 2) {
        rp_org[pg] = org;
        rp_seen[pg] = 1;
        if (pg != ring_pg) {
            ring_pg = pg;
            /* start address and panning during active display: both are then taken at the next retrace, for the
             * same refresh (PCem: start address at vertical sync, panning at the frame's start) */
            wait_display_active();
            ring_show(org);
            flip_pending = 1;
            flip_t = uclock();
        }
        else ring_show(org);   /* (a still picture: the shown page written, its start address and panning kept) */
    } else ring_show(org);
    if (g_ring_check) ring_check(fb, w, h, direct, map, y0, org);
}
/* ---- the 16-colour modes' scrolling ring: mode Y's trick (present200_ring) for EGA 320x200 and for VGA 640x480 showing
 * a 320x240 frame two pixels wide with each row scanned twice by the CRTC (max scan line 1).  A plane's 64 KB is a ring
 * of 8 pixels a byte (EGA: 512K pixels) or 4 (VGA, each pixel two screen pixels: 256K); the CRTC start address and the
 * pel panning (EGA 1 per pixel, VGA 2) follow the picture (draw.c's hint) and only what differs from the moved old
 * picture is written - on an EGA card (8-bit ISA, ~1 MB/s) a sideways scroll's strips instead of 32 KB a frame.  Two
 * pages half a ring apart as mode Y's: each present writes the hidden one (its picture two presents old, moved) and
 * points the CRTC at it, so the picture is never shown half written.
 * The patterns (ega.c) are anchored to the room, not the screen - screen pixel (x, y) takes the cell of room point
 * (x - hx, y - hy) - as hardware scrolling needs (a scrolled pixel keeps its bits), which lets the ring's copy hold
 * palette indices.  Every row is compared with the copy, except the strips the page did not show before (its move
 * uncovered them: written as they are), so a position is only ever compared under the anchoring it was written with;
 * the page's origin keeps (origin + hx + 320 hy) a multiple of 4, the cells' x phase. */
/* the 8 (EGA) or 4 (VGA 640x480) ring pixels at q as their bits in each plane's byte, through the pattern row's tables
 * t[k][index], to d[0], d[PR_BYTES], d[2 PR_BYTES], d[3 PR_BYTES]: byte loads into a zeroed register (a 386 charges
 * 4 clocks, movzbl 6) and the planes' bytes stored from al / ah (gcc's code had 7 instructions for the 4 stores) */
static inline void pr_conv8(const uint8_t *q, const uint32_t (*t)[256], uint8_t *d) {
    uint32_t v, x;
    __asm__ __volatile__(
        "xorl %1, %1\n\t"
        "movb (%2), %b1\n\t"  "movl (%3,%1,4), %0\n\t"
        "movb 1(%2), %b1\n\t" "orl 1024(%3,%1,4), %0\n\t"
        "movb 2(%2), %b1\n\t" "orl 2048(%3,%1,4), %0\n\t"
        "movb 3(%2), %b1\n\t" "orl 3072(%3,%1,4), %0\n\t"
        "movb 4(%2), %b1\n\t" "orl 4096(%3,%1,4), %0\n\t"
        "movb 5(%2), %b1\n\t" "orl 5120(%3,%1,4), %0\n\t"
        "movb 6(%2), %b1\n\t" "orl 6144(%3,%1,4), %0\n\t"
        "movb 7(%2), %b1\n\t" "orl 7168(%3,%1,4), %0\n\t"
        "movb %b0, (%4)\n\t"
        "movb %h0, %c5(%4)\n\t"
        "shrl $16, %0\n\t"
        "movb %b0, %c6(%4)\n\t"
        "movb %h0, %c7(%4)"
        : "=&Q"(v), "=&q"(x)
        : "r"(q), "r"(t), "r"(d), "i"(PR_BYTES), "i"(2 * PR_BYTES), "i"(3 * PR_BYTES)
        : "cc", "memory");
}
static inline void pr_conv4(const uint8_t *q, const uint32_t (*t)[256], uint8_t *d) {
    uint32_t v, x;
    __asm__ __volatile__(
        "xorl %1, %1\n\t"
        "movb (%2), %b1\n\t"  "movl (%3,%1,4), %0\n\t"
        "movb 1(%2), %b1\n\t" "orl 1024(%3,%1,4), %0\n\t"
        "movb 2(%2), %b1\n\t" "orl 2048(%3,%1,4), %0\n\t"
        "movb 3(%2), %b1\n\t" "orl 3072(%3,%1,4), %0\n\t"
        "movb %b0, (%4)\n\t"
        "movb %h0, %c5(%4)\n\t"
        "shrl $16, %0\n\t"
        "movb %b0, %c6(%4)\n\t"
        "movb %h0, %c7(%4)"
        : "=&Q"(v), "=&q"(x)
        : "r"(q), "r"(t), "r"(d), "i"(PR_BYTES), "i"(2 * PR_BYTES), "i"(3 * PR_BYTES)
        : "cc", "memory");
}
static inline void pr_put4(uint8_t *d, uint32_t v) {
    d[0] = (uint8_t)v;
    d[PR_BYTES] = (uint8_t)(v >> 8);
    d[2 * PR_BYTES] = (uint8_t)(v >> 16);
    d[3 * PR_BYTES] = (uint8_t)(v >> 24);
}
/* one plane's listed bytes to the card (its map mask set): run r's pr_rn[r] bytes, in order from src, at 0xA0000 +
 * pr_ra[r].  es = the DOS selector for the whole pass (movedata loaded ds and es for each run: ~150 clocks) and a
 * rep movsb a run - most runs are a byte or two (a cell's row, a sideways scroll's strip): the C loop's set-up was
 * ~14 instructions and two taken jumps a run and plane; long runs (rows written whole) in dwords from a 4-byte address.
 * (The interrupt handlers' wrappers load their own segment registers.) */
static void pr_put_plane(const uint8_t *src, const uint32_t *ra, const uint16_t *rn, int nr) {
    const uint32_t *re = ra + nr;
    int d0, d1, d2, d3;
    __asm__ __volatile__(
        "movw %[sel], %%di\n\t"
        "pushl %%es\n\t"
        "movw %%di, %%es\n"
        "1:\n\t"
        "movl (%%ebx), %%edi\n\t"
        "movzwl (%%edx), %%ecx\n\t"
        "addl $0xA0000, %%edi\n\t"
        "cmpl $16, %%ecx\n\t"
        "jae 4f\n\t"
        "rep movsb\n"
        "2:\n\t"
        "addl $4, %%ebx\n\t"
        "addl $2, %%edx\n\t"
        "cmpl %%eax, %%ebx\n\t"
        "jb 1b\n\t"
        "jmp 9f\n"
        "4:\n\t"
        "pushl %%ecx\n\t"
        "movl %%edi, %%ecx\n\t"
        "negl %%ecx\n\t"
        "andl $3, %%ecx\n\t"
        "subl %%ecx, (%%esp)\n\t"
        "rep movsb\n\t"
        "movl (%%esp), %%ecx\n\t"
        "shrl $2, %%ecx\n\t"
        "rep movsl\n\t"
        "popl %%ecx\n\t"
        "andl $3, %%ecx\n\t"
        "rep movsb\n\t"
        "jmp 2b\n"
        "9:\n\t"
        "popl %%es"
        : "=S"(d0), "=b"(d1), "=d"(d2), "=a"(d3)
        : "0"(src), "1"(ra), "2"(rn), "3"(re), [sel] "m"(_dos_ds)
        : "ecx", "edi", "cc", "memory");
}
static void pr_flush(void) {
    int r, p, k;
    const uint8_t *ring = pr_ring;
    uint8_t *dk = pr_pl[0];
    const int chy = pr_chy;
    if (!pr_nr) return;
    /* each run from its first byte's place (pr_bytes): s = the byte's pixels still in its row, the pattern row's tables
     * t, the next row's from the byte that reaches the row's end on */
    if (pr_ppb == 8) {
        const uint32_t (*tab)[8][256] = ega_tab;
        for (r = 0; r < pr_nr; r++) {
            int n = pr_rn[r], row = pr_rr[r], s = 320 - pr_rc[r];
            const uint8_t *q = ring + (pr_ra[r] << 3);
            const uint32_t (*t)[256] = tab[(row + chy) & 3];
            do {
                if (__builtin_expect(s >= 8, 1)) pr_conv8(q, t, dk);
                else {
                    /* a byte across two rows (once a row when the picture's origin is not on a byte): pixels < s
                     * through this row's table, the rest the next row's - unrolled (the loop's table choice per pixel
                     * was ~16% of pr_flush on the 386) */
                    const uint32_t (*u)[256] = tab[(row + 1 + chy) & 3];
                    uint32_t v;
                    int i;
                    switch (s) {
                    case 1: v = t[0][q[0]] | u[1][q[1]] | u[2][q[2]] | u[3][q[3]] | u[4][q[4]] | u[5][q[5]] | u[6][q[6]] | u[7][q[7]]; break;
                    case 2: v = t[0][q[0]] | t[1][q[1]] | u[2][q[2]] | u[3][q[3]] | u[4][q[4]] | u[5][q[5]] | u[6][q[6]] | u[7][q[7]]; break;
                    case 3: v = t[0][q[0]] | t[1][q[1]] | t[2][q[2]] | u[3][q[3]] | u[4][q[4]] | u[5][q[5]] | u[6][q[6]] | u[7][q[7]]; break;
                    case 4: v = t[0][q[0]] | t[1][q[1]] | t[2][q[2]] | t[3][q[3]] | u[4][q[4]] | u[5][q[5]] | u[6][q[6]] | u[7][q[7]]; break;
                    case 5: v = t[0][q[0]] | t[1][q[1]] | t[2][q[2]] | t[3][q[3]] | t[4][q[4]] | u[5][q[5]] | u[6][q[6]] | u[7][q[7]]; break;
                    case 6: v = t[0][q[0]] | t[1][q[1]] | t[2][q[2]] | t[3][q[3]] | t[4][q[4]] | t[5][q[5]] | u[6][q[6]] | u[7][q[7]]; break;
                    case 7: v = t[0][q[0]] | t[1][q[1]] | t[2][q[2]] | t[3][q[3]] | t[4][q[4]] | t[5][q[5]] | t[6][q[6]] | u[7][q[7]]; break;
                    default: for (v = 0, i = 0; i < 8; i++) v |= (i < s ? t : u)[i][q[i]];
                    }
                    pr_put4(dk, v);
                }
                dk++;
                q += 8;
                if (__builtin_expect((s -= 8) <= 0, 0)) { s += 320; row++; t = tab[(row + chy) & 3]; }
            } while (--n);
        }
    } else {
        const uint32_t (*tab)[4][256] = ega_tab2;
        for (r = 0; r < pr_nr; r++) {
            int n = pr_rn[r], row = pr_rr[r], s = 320 - pr_rc[r];
            const uint8_t *q = ring + (pr_ra[r] << 2);
            const uint32_t (*t)[256] = tab[(row + chy) & 3];
            do {
                if (__builtin_expect(s >= 4, 1)) pr_conv4(q, t, dk);
                else {
                    const uint32_t (*u)[256] = tab[(row + 1 + chy) & 3];
                    uint32_t v;
                    int i;
                    switch (s) {
                    case 1: v = t[0][q[0]] | u[1][q[1]] | u[2][q[2]] | u[3][q[3]]; break;
                    case 2: v = t[0][q[0]] | t[1][q[1]] | u[2][q[2]] | u[3][q[3]]; break;
                    case 3: v = t[0][q[0]] | t[1][q[1]] | t[2][q[2]] | u[3][q[3]]; break;
                    default: for (v = 0, i = 0; i < 4; i++) v |= (i < s ? t : u)[i][q[i]];
                    }
                    pr_put4(dk, v);
                }
                dk++;
                q += 4;
                if (__builtin_expect((s -= 4) <= 0, 0)) { s += 320; row++; t = tab[(row + chy) & 3]; }
            } while (--n);
        }
    }
    k = (int)(dk - pr_pl[0]);
    /* (the bytes made first: the hidden page was shown until the last flip latched, and a CPU faster than the refresh
     * would otherwise wait for that with nothing done) */
    if (flip_pending) wait_flip_done();
    for (p = 0; p < 4; p++) {
        outportw(0x3C4, ((1 << p) << 8) | 0x02);
        pr_put_plane(pr_pl[p], pr_ra, pr_rn, pr_nr);
    }
    g_st_vbytes += (unsigned long)k * 4;
    g_st_vspans += (unsigned long)pr_nr;
    pr_nr = pr_nb = 0;
}
/* the card bytes of ring pixels [c, c + n) (no wrap) to the list, joined to the last run where they continue it.  Ring
 * pixel c is screen row o's column x: a new run keeps its first byte's first pixel's place for pr_flush (it may lie in
 * the row above) - there was a division by 320 for each run there */
static void pr_bytes(uint32_t c, int n, int o, int x) {
    uint32_t b0 = c >> pr_sh, b1 = ((c + (uint32_t)n - 1) >> pr_sh) + 1;
    if (pr_nr) {
        uint32_t a = pr_ra[pr_nr - 1], e = a + pr_rn[pr_nr - 1];
        if (b0 >= a && b0 <= e && pr_nb + (int)(b1 > e ? b1 - e : 0) <= PR_BYTES) {
            if (b1 > e) { pr_rn[pr_nr - 1] = (uint16_t)(b1 - a); pr_nb += (int)(b1 - e); }
            return;
        }
    }
    if (pr_nr == PR_RUNS || pr_nb + (int)(b1 - b0) > PR_BYTES) pr_flush();
    x -= (int)(c & (uint32_t)(pr_ppb - 1));
    if (x < 0) { x += 320; o--; }
    pr_ra[pr_nr] = b0;
    pr_rn[pr_nr] = (uint16_t)(b1 - b0);
    pr_rr[pr_nr] = (int16_t)o;
    pr_rc[pr_nr] = (int16_t)x;
    pr_nr++;
    pr_nb += (int)(b1 - b0);
}
/* pixels [x0, x1) of screen row o (frame row s, ring offset c) into the ring and the list (split at the ring's end) */
static void pr_span(const uint8_t *s, uint32_t c, int o, int x0, int x1) {
    while (x0 < x1) {
        uint32_t a = (c + (uint32_t)x0) & pr_mask;
        int n = x1 - x0;
        if (a + (uint32_t)n > pr_n) n = (int)(pr_n - a);
        memcpy(pr_ring + a, s + x0, n);
        pr_bytes(a, n, o, x0);
        x0 += n;
    }
}
/* columns [lo, hi) of screen row o compared with the ring: the stretches that differ, merged over gaps of 2 bytes */
static void pr_cmp(const uint8_t *s, uint32_t c, int o, int lo, int hi) {
    int n1 = c + 320u > pr_n ? (int)(pr_n - c) : 320, part, gap = 2 * pr_ppb;
    for (part = 0; part < 2; part++) {
        int a = part ? n1 : 0, b = part ? 320 : n1, x;
        const uint8_t *rg = part ? pr_ring - n1 : pr_ring + c;   /* rg[x]: the ring's pixel for column x */
        if (a < lo) a = lo;
        if (b > hi) b = hi;
        if (a >= b) continue;
        x = first_diff(s, rg, a, b);
        while (x < b) {
            int x1 = first_same(s, rg, x, b), nx = x1 < b ? first_diff(s, rg, x1, b) : b;
            while (nx < b && nx - x1 < gap) {
                x1 = first_same(s, rg, nx, b);
                nx = x1 < b ? first_diff(s, rg, x1, b) : b;
            }
            pr_span(s, c, o, x, x1);
            x = nx;
        }
    }
}
static void pr_show(uint32_t org) {
    int start = (int)((org / (uint32_t)pr_ppb) & 0xFFFF), pan = (int)(org % (uint32_t)pr_ppb) * (pr_ppb == 8 ? 1 : 2);
    if (start != pr_start) {
        outportw(0x3D4, 0x0C | (start & 0xFF00));
        outportw(0x3D4, 0x0D | ((start & 0xFF) << 8));
        pr_start = start;
    }
    if (pan != pr_pan) {
        inportb(0x3DA);
        outportb(0x3C0, 0x33);              /* attribute controller: horizontal pel panning (palette on) */
        outportb(0x3C0, pan);               /* 16 colours: 1 per pixel */
        pr_pan = pan;
    }
}
/* VGA 640x480: each row scanned twice (the ring's layout) or once (present_vga16's) - CRTC 09h, max scan line */
static void pr_double(int on) {
    int v;
    outportb(0x3D4, 0x09);
    v = inportb(0x3D5);
    outportb(0x3D5, (v & 0xE0) | (on ? 1 : 0));
    pr_ds = on;
}
/* back to start address 0, no panning, rows once: the other copy writes the card from here on */
static void pr_leave(void) {
    if (!pr_for) return;
    if (pr_start != 0 || pr_pan != 0) { pr_start = pr_pan = -1; pr_show(0); }
    if (pr_ds) pr_double(0);
    pr_ok = 0;
    pr_seen[0] = pr_seen[1] = 0;
    pr_unsync = 1;
}
/* A page's window may not run past the end of the planes' 64 KB.  A 256 KB VGA (and an EGA) wraps its address there,
 * but an SVGA card with more memory shows the next 64 KB instead (PCem's ET4000 with 1 MB: a screen of garbage in the
 * EGA mode at the rig) - so a move that would take a window past the end places the page anew (written whole): as
 * low in the ring as possible when the picture moves to higher addresses, as high as possible when to lower ones,
 * clear of the other page.  pr_win: a window's pixels with the bytes it touches at both ends. */
static uint32_t pr_win(void) { return 320u * (uint32_t)pr_rows + 2u * (uint32_t)pr_ppb; }
static int pr_clear_of(uint32_t a, uint32_t b) { uint32_t d = a > b ? a - b : b - a; return d >= pr_win() + 64; }
static uint32_t pr_place(int p, int32_t dir) { return ring_place(pr_n, pr_win(), pr_seen[p ^ 1], pr_org[p ^ 1], dir); }
/* can this frame go through the ring? */
static int pr_use(int w) {
    if (!pr_for || pr_for != vid_mode || pr_norefresh || flipping || !g_ring_opt) return 0;
    if (vid_mode == VID_VGA16 && (w != 320 || gfx_sharp_sigs())) return 0;
    if (!refresh_uc && !measure_refresh()) { pr_norefresh = 1; return 0; }   /* (no retrace: flips cannot be timed) */
    return 1;
}
static int pr_lhx, pr_lhy;                 /* the last present's picture position (EXPECT.PPM) */
/* the retained frame's changed cells (dr.c), as mode Y's ring takes them: the hidden page is two presents old, so what
 * differs is this frame's cells and the last present's moved by this frame's scroll, plus the strips the scrolls
 * uncovered - only those cells are compared (Snowdin's falling snow and the player, not 64000 pixels) */
static uint64_t pr_m1[30];                 /* the last present's cells, strip and sideways scroll */
static int pr_m1_ok, pr_m1_x0, pr_m1_x1, pr_m1_sx;
static unsigned pr_pn = 16, pr_wr[2];      /* presents so far; the present each page was last written at */
static int pr_osdn;                        /* presents left with the on-screen message's rows (no cells there) */
static void present_pring(const uint8_t *fb, int w, int h, int full) {
    int o, y0 = 0, direct = 1, hx = 0, hy = 0, hok = 0, p, pgbad = 0, dxo = 0, dyo = 0, rows = pr_rows;
    int usedr, saved, ncol = 0, colx0[3], colx1[3], cl = 0, cr = 320;
    const uint8_t *map = NULL;
    uint32_t org = 0;
    uint64_t m1s[30];
    if (pr_unsync) {
        /* the card was written past the ring (EGA's old copy, VGA's rows once): all of it and the copy cleared */
        unsigned i;
        outportw(0x3C4, 0x0F02);
        for (i = 0; i < 0x10000; i += 4) _farpokel(_dos_ds, 0xA0000 + i, 0);
        memset(pr_ring, 0, pr_n);
        pr_unsync = 0;
        pr_ok = 0;
        pr_seen[0] = pr_seen[1] = 0;
    }
    if (vid_mode == VID_VGA16) {
        if (!pr_ds) pr_double(1);
        if (g_pic_ok) { hx = g_pic_xo; hy = g_pic_yo; hok = 1; }
    } else if (w == 320 && h != 200) {
        direct = w200_active() ? w200_rows(&y0, &map) : 1;
        if (!w200_active()) y0 = 20;
        if (direct && !map && g_pic_ok) { hx = g_pic_xo; hy = g_pic_yo - y0; hok = 1; }
    } else if (w != 320) direct = 0;
    g_pic_want = 1;
    /* the hidden page: as it was two presents ago, moved by the picture's move since (hok 0 both times: not moved) */
    p = pr_pg ^ 1;
    {
        int32_t mv = 0;                                    /* the move's direction in the ring */
        if (!pr_seen[p] || hok != pr_hok[p]) pgbad = 1;
        else {
            int32_t o2;
            dxo = hx - pr_hx[p];
            dyo = hy - pr_hy[p];
            mv = -dxo - 320 * dyo;
            o2 = (int32_t)pr_org[p] + mv;
            org = (uint32_t)o2;
            /* (past either end of the 64 KB, or over the shown page: placed anew) */
            if (o2 < 8 || (uint32_t)o2 > pr_n - pr_win() - 8 || (pr_seen[p ^ 1] && !pr_clear_of(org, pr_org[p ^ 1]))) pgbad = 1;
        }
        if (pgbad) {
            org = pr_place(p, mv);
            /* (the room's pattern cells: origin + hx + 320 hy a multiple of 4, as for the other page) */
            org += (4u - ((org + (uint32_t)hx + 320u * (uint32_t)hy) & 3)) & 3;
            dxo = dyo = 0;
        }
    }
    if (pgbad || !pr_ok || pr_full > 0) { full = 1; g_st_vfull++; }
    if (pr_full > 0) pr_full--;
    /* this frame's changed cells: usable when the rows go out as they are */
    usedr = dr_pres_ok && direct && !map && hok && w == 320 && h == 240 && !osd_on && !pr_osdn && !full;
    saved = usedr;
    dr_pres_ok = 0;
    pr_osdn = osd_on ? 3 : pr_osdn > 0 ? pr_osdn - 1 : 0;
    if (usedr && pr_wr[p] + 2 == pr_pn && pr_m1_ok && dxo == dr_pres_sx + pr_m1_sx) {
        /* (the page moved as the frames did: the cells hold) - the columns written as they are, in every row the page
         * showed: those it did not show (its move), this frame's strip and the last one's moved by this frame's scroll */
        int r, a[3], b[3], n = 0, i, j;
        for (r = 0; r < 30; r++) m1s[r] = cells_moved(pr_m1[r], dr_pres_sx);
        if (dxo > 0) { a[n] = 0; b[n] = dxo; n++; }
        else if (dxo < 0) { a[n] = 320 + dxo; b[n] = 320; n++; }
        if (dr_pres_x1 > dr_pres_x0) { a[n] = dr_pres_x0; b[n] = dr_pres_x1; n++; }
        if (pr_m1_x1 > pr_m1_x0) { a[n] = pr_m1_x0 + dr_pres_sx; b[n] = pr_m1_x1 + dr_pres_sx; n++; }
        for (i = 0; i < n; i++) {
            if (a[i] < 0) a[i] = 0;
            if (b[i] > 320) b[i] = 320;
        }
        for (i = 1; i < n; i++)
            for (j = i; j > 0 && a[j] < a[j - 1]; j--) { int t = a[j]; a[j] = a[j - 1]; a[j - 1] = t; t = b[j]; b[j] = b[j - 1]; b[j - 1] = t; }
        for (i = 0; i < n; i++) {
            if (a[i] >= b[i]) continue;
            if (ncol && a[i] <= colx1[ncol - 1]) { if (b[i] > colx1[ncol - 1]) colx1[ncol - 1] = b[i]; }
            else { colx0[ncol] = a[i]; colx1[ncol] = b[i]; ncol++; }
        }
        for (i = 0; i < ncol; i++) {
            if (colx0[i] == 0) cl = colx1[i];
            if (colx1[i] == 320) cr = colx0[i];
        }
        if (cr < cl) cr = cl;
    } else usedr = 0;
    pr_hx[p] = hx; pr_hy[p] = hy; pr_hok[p] = hok;
    pr_lhx = hx; pr_lhy = hy;
    pr_corg = org;
    pr_chy = -hy;
    ega_ax = -hx;
    ega_ay = -hy;
    pr_nr = pr_nb = 0;
    if (usedr) {
        /* rows in batches that share their cell rows (this frame's, the last present's, whether the page showed the
         * row), as mode Y's ring */
        int nr = 0, ra[20], rb[20], i, o0 = dyo > 0 ? dyo : 0, o1 = dyo < 0 ? rows + dyo : rows;
        o = 0;
        while (o < rows) {
            int fr = y0 + o, op = o - dyo, f1 = fr - dr_pres_sy, oe = o + 8 - (fr & 7), all = 0;
            if (f1 >= 0 && f1 < 240) { int e = o + 8 - (f1 & 7); if (e < oe) oe = e; }
            else if (f1 < 0 && o - f1 < oe) oe = o - f1;
            if (op < 0) { all = 1; if (dyo < oe) oe = dyo; }        /* (op reaches 0 at o = dyo) */
            else if (op >= rows) all = 1;
            else if (rows + dyo < oe) oe = rows + dyo;             /* (op reaches rows at o = rows + dyo) */
            if (oe > rows) oe = rows;
            if (!all) {
                uint64_t cm = dr_pres_mask[fr >> 3];
                if (f1 >= 0 && f1 < 240) cm |= m1s[f1 >> 3];
                if (!cm) { o = oe; continue; }
                nr = cell_runs(cm, ra, rb);
                if (nr == 20) rb[19] = 40;                         /* (more runs: the rest of the row) */
            }
            for (; o < oe; o++) {
                const uint8_t *s = fb + (y0 + o) * 320;
                uint32_t c = (org + 320u * (uint32_t)o) & pr_mask;
                int ri;
                if (all) { pr_span(s, c, o, 0, 320); continue; }
                for (ri = 0; ri < nr; ri++) {
                    int xa = ra[ri] * 8, xb = rb[ri] * 8;
                    if (xa < cl) xa = cl;
                    if (xb > cr) xb = cr;
                    if (xa < xb) pr_cmp(s, c, o, xa, xb);
                }
            }
        }
        for (i = 0; i < ncol; i++)
            for (o = o0; o < o1; o++) pr_span(fb + (y0 + o) * 320, (org + 320u * (uint32_t)o) & pr_mask, o, colx0[i], colx1[i]);
    } else
    for (o = 0; o < rows; o++) {
        const uint8_t *s = direct ? fb + (map ? map[o] : y0 + o) * 320 : row200(fb, w, h, o);
        uint32_t c = (org + 320u * (uint32_t)o) & pr_mask;
        int op = o - dyo, lo, hi;
        if (osd_on && osd_band(o, 320)) {
            if (s != rowbuf) memcpy(rowbuf, s, 320);
            osd_row(rowbuf, o, 320);
            s = rowbuf;
        }
        lo = dxo > 0 ? dxo : 0;
        hi = dxo < 0 ? 320 + dxo : 320;
        if (full || op < 0 || op >= rows || lo >= hi) { pr_span(s, c, o, 0, 320); continue; }
        if (lo > 0) pr_span(s, c, o, 0, lo);
        pr_cmp(s, c, o, lo, hi);
        if (hi < 320) pr_span(s, c, o, hi, 320);
    }
    pr_flush();
    pr_ok = 1;
    pr_org[p] = org;
    pr_seen[p] = 1;
    pr_pg = p;
    /* this present's cells for the next one (the other page needs them) */
    pr_wr[p] = pr_pn;
    pr_m1_ok = saved;
    if (saved) { memcpy(pr_m1, dr_pres_mask, sizeof pr_m1); pr_m1_x0 = dr_pres_x0; pr_m1_x1 = dr_pres_x1; pr_m1_sx = dr_pres_sx; }
    pr_pn++;
    /* start address and panning during active display: both taken at the next retrace, for the same refresh */
    wait_display_active();
    pr_show(org);
    flip_pending = 1;
    flip_t = uclock();
}
static void present200(int page, const uint8_t *fb, int w, int h, uint8_t *sh, int full) {
    int o, run0 = -1, ux0 = 320, ux1 = 0, p, r, y0 = 0, direct = 0;
    const uint8_t *map = NULL;
    if (ring_active()) { present200_ring(fb, w, h, full); return; }
    ega_ax = ega_ay = 0;
    /* the common case: every screen row is a frame row (no box or glyph to put together) */
    if (w == 320 && h == 200) direct = 1;
    else if (w == 320) {
        direct = w200_active() ? w200_rows(&y0, &map) : 1;
        if (!w200_active()) y0 = 20;
    }
    for (o = 0; o <= 200; o++) {
        int dirty = 0, x0 = 0, x1 = 320;
        if (o < 200) {
            const uint8_t *s = direct ? fb + (map ? map[o] : y0 + o) * 320 : row200(fb, w, h, o);
            uint8_t *d = sh + o * 320;
            if (span_mode) dirty = full || osd_band(o, 320) || row_span(d, s, 320, &x0, &x1);
            else dirty = full || osd_band(o, 320) || row_differs(d, s, 320);
            if (dirty) {
                if (x0 < ux0) ux0 = x0;
                if (x1 > ux1) ux1 = x1;
                shadow_span(d, s, x0, x1);
                if (osd_on) osd_row(d, o, 320);
            }
        }
        if (dirty && run0 < 0) run0 = o;
        if (!dirty && run0 >= 0) {
            int wide = !span_mode || ux1 - ux0 >= 240, n = wide ? 320 : ux1 - ux0, a = wide ? 0 : ux0;
            g_st_vbytes += (unsigned long)(o - run0) * (vid_mode == VID_EGA ? (((a + n + 7) >> 3) - (a >> 3)) * 4 : n);
            if (vid_mode == VID_13H) {
                if (wide) movedata(_my_ds(), (unsigned)(sh + run0 * 320), _dos_ds, 0xA0000 + run0 * 320, (o - run0) * 320);
                else
                    for (r = run0; r < o; r++) movedata(_my_ds(), (unsigned)(sh + r * 320 + a), _dos_ds, 0xA0000 + r * 320 + a, n);
            } else if (vid_mode == VID_MODEY) {
                unsigned base = 0xA0000 + page * plane_page + run0 * 80;
                int b0 = a >> 2, nb = n >> 2;
                for (r = run0; r < o; r++) split_planes(r, sh + r * 320, a, a + n);
                for (p = 0; p < 4; p++) {
                    outportw(0x3C4, ((1 << p) << 8) | 0x02);
                    if (wide) movedata(_my_ds(), (unsigned)(planes[p] + run0 * 80), _dos_ds, base, (o - run0) * 80);
                    else
                        for (r = run0; r < o; r++)
                            movedata(_my_ds(), (unsigned)(planes[p] + r * 80 + b0), _dos_ds, base + (r - run0) * 80 + b0, nb);
                }
            } else if (vid_mode == VID_EGA) {
                /* the run's rows from the page's copy into the four planes - only the bytes sent (8 pixels a byte) */
                unsigned base = 0xA0000 + page * plane_page + run0 * 40;
                int b0 = a >> 3, nb = ((a + n + 7) >> 3) - b0;
                for (r = run0; r < o; r++)
                    ega_planes(sh + r * 320, r, b0, b0 + nb, egap[0] + r * 40, egap[1] + r * 40, egap[2] + r * 40, egap[3] + r * 40);
                for (p = 0; p < 4; p++) {
                    outportw(0x3C4, ((1 << p) << 8) | 0x02);
                    if (wide) movedata(_my_ds(), (unsigned)(egap[p] + run0 * 40), _dos_ds, base, (o - run0) * 40);
                    else
                        for (r = run0; r < o; r++)
                            movedata(_my_ds(), (unsigned)(egap[p] + r * 40 + b0), _dos_ds, base + (r - run0) * 40 + b0, nb);
                }
            } else if (wide) put_rows(page, run0, o, sh, 320);
            else
                for (r = run0; r < o; r++) put_span(page, r, a, sh + r * 320 + a, n);
            run0 = -1;
            ux0 = 320;
            ux1 = 0;
        }
    }
}
/* ---- VGA 640x480 in 16 colours (mode 12h): one page of four planes, 80 bytes a row.  A 320-wide frame is shown two
 * pixels wide and two rows high (the pattern at the screen's own resolution: ega_planes_x2), with the sharp text of
 * 640x480 rooms over it as on SVGA 640x480; a 640-wide frame as it is.  Only each row's changed bytes are made and
 * sent (a byte: 8 screen pixels of a plane) - the most work of any mode for a whole new screen (150 KB). */
static uint8_t vga16_st[4][2][80];
static void vga16_send(int y, int nrows, int b0, int b1) {
    int p, r;
    for (p = 0; p < 4; p++) {
        outportw(0x3C4, ((1 << p) << 8) | 0x02);
        for (r = 0; r < nrows; r++)
            movedata(_my_ds(), (unsigned)(vga16_st[p][r] + b0), _dos_ds, 0xA0000 + (y + r) * 80 + b0, b1 - b0);
    }
    g_st_vbytes += (unsigned long)nrows * (b1 - b0) * 4;
}
static void present_vga16(const uint8_t *fb, int w, uint8_t *sh, int full) {
    int y, x;
    ega_ax = ega_ay = 0;
    if (w == 320) {
        static uint32_t vsig[240];        /* the sharp glyphs each row shows */
        const uint32_t *sigs = gfx_sharp_sigs();
        for (y = 0; y < 240; y++) {
            const uint8_t *s = fb + y * 320;
            uint8_t *d = sh + y * 320;
            uint32_t sig = sigs ? sigs[y] : 0;
            int x0 = 0, x1 = 320;
            if (!full && sig == vsig[y] && !osd_band(y, 320) && !row_span(d, s, 320, &x0, &x1)) continue;
            if (full || sig != vsig[y] || osd_band(y, 320)) { x0 = 0; x1 = 320; }
            vsig[y] = sig;
            shadow_span(d, s, x0, x1);
            if (osd_on) osd_row(d, y, 320);
            if (sig) {
                for (x = 0; x < 320; x++) rowbuf[2 * x] = rowbuf[2 * x + 1] = d[x];
                memcpy(rowbuf + 640, rowbuf, 640);
                gfx_sharp_apply(y, rowbuf, rowbuf + 640);
                ega_planes(rowbuf, 2 * y, x0 >> 2, x1 >> 2, vga16_st[0][0], vga16_st[1][0], vga16_st[2][0], vga16_st[3][0]);
                ega_planes(rowbuf + 640, 2 * y + 1, x0 >> 2, x1 >> 2, vga16_st[0][1], vga16_st[1][1], vga16_st[2][1], vga16_st[3][1]);
            } else {
                ega_planes_x2(d, 2 * y, x0 >> 2, x1 >> 2, vga16_st[0][0], vga16_st[1][0], vga16_st[2][0], vga16_st[3][0]);
                ega_planes_x2(d, 2 * y + 1, x0 >> 2, x1 >> 2, vga16_st[0][1], vga16_st[1][1], vga16_st[2][1], vga16_st[3][1]);
            }
            vga16_send(2 * y, 2, x0 >> 2, x1 >> 2);
        }
    } else {
        for (y = 0; y < 480; y++) {
            const uint8_t *s = fb + y * 640;
            uint8_t *d = sh + y * 640;
            int x0 = 0, x1 = 640;
            if (!full && !osd_band(y, 640) && !row_span(d, s, 640, &x0, &x1)) continue;
            if (full || osd_band(y, 640)) { x0 = 0; x1 = 640; }
            shadow_span(d, s, x0, x1);
            if (osd_on) osd_row(d, y, 640);
            ega_planes(d, y, x0 >> 3, (x1 + 7) >> 3, vga16_st[0][0], vga16_st[1][0], vga16_st[2][0], vga16_st[3][0]);
            vga16_send(y, 1, x0 >> 3, (x1 + 7) >> 3);
        }
    }
}
/* Mode Y still has 400 active scanlines. The fight uses page zero with 100 rows
 * of 80 bytes per plane, and the CRTC scans each row four times. */
enum { FLOWEY_VGA_ROWS = 100 };
static int flowey_low_active;
static uint8_t flowey_scan_saved;
static unsigned long flowey_low_checked, flowey_low_restored, flowey_low_bad;
static uint8_t crtc_read(unsigned reg) {
    outportb(0x3D4, reg);
    return inportb(0x3D5);
}
static void flowey_low_report(void) {
    printf("lowcheck: %lu presents, %lu restores, %lu bad\n",
           flowey_low_checked, flowey_low_restored, flowey_low_bad);
}
static void flowey_low_leave(void) {
    if (!flowey_low_active) return;
    outportw(0x3D4, (flowey_scan_saved << 8) | 9);
    if (g_ring_check) {
        flowey_low_restored++;
        if (crtc_read(9) != flowey_scan_saved) flowey_low_bad++;
    }
    flowey_low_active = 0;
    ring_leave();
    g_pic_ok = 0;
    force_full[0] = force_full[1] = 1;
}
static void present200_flowey_low(const uint8_t *fb) {
    int o, entering = !flowey_low_active;
    unsigned scan;
    uint8_t *copy = ring ? ring : (uint8_t *)planes;   /* reuse mode Y's RAM when the scrolling ring is off */
    if (entering) {
        wait_flip_done();
        ring_leave();
        flowey_scan_saved = crtc_read(9);
        g_st_vfull++;
    }
    /* Keep both overflow bits and clear the separate double-scan bit. */
    scan = (flowey_scan_saved & 0x60) | 3;
    if (g_plat.vsync) wait_retrace_start(refresh_uc * 2);
    for (o = 0; o < FLOWEY_VGA_ROWS; o++) {
        unsigned offset = (unsigned)o * 320;
        const uint8_t *src = fb + w200_flowey_row(o) * 320;
        if (osd_on && osd_band(2 * o, 320)) {
            memcpy(rowbuf, src, 320);
            osd_row(rowbuf, 2 * o, 320);
            src = rowbuf;
        }
        if (entering) ring_span_from(copy, src, offset, 0, 320);
        else ring_diff_spans_from(copy, src, offset, 0, 320);
    }
    if (ring_ns) ring_flush_from(copy);
    if (entering) {
        ring_start = ring_pan = -1;  /* also override the start of a vsync page */
        ring_show(0);
        shown_page = 0;
        back_page = flipping ? 1 : 0;
        outportw(0x3D4, (scan << 8) | 9);
        flowey_low_active = 1;
    }
    dr_pres_ok = dr_pres_ok_saved = g_lcell_pres = g_pic_want = 0;
    if (g_ring_check) {
        if (!flowey_low_checked) atexit(flowey_low_report);
        flowey_low_checked++;
        if (crtc_read(9) != scan ||
            crtc_read(0x0C) || crtc_read(0x0D) || rc_card(copy, 0, FLOWEY_VGA_ROWS))
            flowey_low_bad++;
    }
}
static void ring_stall_test(void);
void plat_present(const uint8_t *fb, int w, int h, int flowey_low) {
    int page, full, y, x, use_pr;
    uint8_t *sh;
    (void)h;
    ring_stall_test();
    if (vid_mode == VID_NONE) return;
    if (w != last_w) { force_full[0] = force_full[1] = 1; last_w = w; }
    osd_on = 0;
    if (osd_until) {
        if (uclock() < osd_until) osd_on = 1;
        else osd_until = 0;
    }
    pv_fb = fb; pv_w = w; pv_h = h; pv_osd = osd_on;
    use_pr = pr_use(w);
    pv_pr = use_pr;
    if (flowey_low && vid_mode == VID_MODEY && w == 320 && h == 240) {
        present200_flowey_low(fb);
        return;
    }
    flowey_low_leave();
    if (vid_mode == VID_VGA16) {
        /* VGA 640x480's own 16 colours for this frame: new ones are written everywhere (both ring pages) and go to
         * the DAC at the retrace that shows the first picture made with them */
        /* (a quick look every 4th present, or the next one after a present that wrote much - over 32 KB, most of a
         * page: a new scene, a fade; Waterfall's water writes 16 KB a frame - counting the colours of each frame cost 3 ms
         * on a 386 even sparse; a dense look every 256th: small details) */
        static unsigned n16;
        static unsigned long vb16;
        static int forced;                     /* the last present was a forced whole write (new colours, a mode set) */
        int ch = 0, big = g_st_vbytes - vb16 > 32768 && !forced;
        forced = pr_full > 0 || force_full[0];
        ++n16;
        /* (a present that wrote much because the colours changed - both pages written whole - is no reason to look) */
        if (p16_now || big || !(n16 & 3)) { ch = pal16_update(G.pal, fb, w, h, p16_now || !(n16 & 255)); p16_now = 0; }
        vb16 = g_st_vbytes;
        if (ch > 0) { force_full[0] = force_full[1] = 1; pr_full = 2; dac_pending = 1; }
        if (!use_pr && pr_ds) { pr_leave(); force_full[0] = force_full[1] = 1; }   /* (sharp text, a 640 frame) */
    }
    if (use_pr) {
        present_pring(fb, w, h, force_full[0]);
        force_full[0] = force_full[1] = 0;
        if (dac_pending) { wait_retrace_start(refresh_uc * 2); dac16_load(); dac_pending = 0; }
        return;
    }
    if (flipping) wait_flip_done();                              /* back page must be off screen */
    else if (g_plat.vsync) wait_retrace_start(refresh_uc * 2);   /* one page: start behind the beam */
    page = flipping ? back_page : shown_page;   /* (not flipping: page 0, unless the BIOS kept page 1 shown) */
    /* (mode Y's ring is its own copy of the card: no shadow page) */
    if (!(scr_h == 200 && ring_active()) &&
        !ensure_shadow(page, (vid_mode == VID_MODEX || scr_w == 320 || w == 320) ? 320 * 240 : 640 * 480)) return;
    sh = shadow[page];
    full = force_full[page];
    if (scr_h == 200) present200(page, fb, w, h, sh, full);
    else if (vid_mode == VID_VGA16) present_vga16(fb, w, sh, full);
    else if (span_mode && (vid_mode == VID_MODEX || scr_w == 320 || w != 320)) present_spans(page, fb, w, sh, full);
    else if (vid_mode == VID_MODEX || scr_w == 320) {
        /* 320x240 output; 640-wide frames are reduced 2:1 */
        int run0 = -1, p;
        for (y = 0; y <= 240; y++) {
            int dirty = 0;
            if (y < 240) {
                const uint8_t *s;
                uint8_t *d = sh + y * 320;
                if (w == 320) s = fb + y * 320;
                else {
                    const uint8_t *q = fb + (y * 2) * 640;
                    for (x = 0; x < 320; x++) rowbuf[x] = q[x * 2];
                    s = rowbuf;
                }
                dirty = full || osd_band(y, 320) || row_differs(d, s, 320);
                if (dirty) {
                    memcpy(d, s, 320);
                    if (osd_on) osd_row(d, y, 320);
                    if (vid_mode == VID_MODEX) split_planes(y, d, 0, 320);
                }
            }
            if (dirty && run0 < 0) run0 = y;
            if (!dirty && run0 >= 0) {
                if (vid_mode == VID_MODEX) {
                    unsigned base = 0xA0000 + page * 19200u + run0 * 80;
                    for (p = 0; p < 4; p++) {
                        outportw(0x3C4, ((1 << p) << 8) | 0x02);
                        movedata(_my_ds(), (unsigned)(planes[p] + run0 * 80), _dos_ds, base, (y - run0) * 80);
                    }
                } else put_rows(page, run0, y, sh, 320);
                run0 = -1;
            }
        }
    } else if (w == 320) {
        /* 320x240 frame on a 640x480 screen: pixel doubling (and sharp text over it) */
        static uint32_t shsig[2][240];   /* the sharp glyphs each row of each page shows */
        const uint32_t *sigs = gfx_sharp_sigs();
        for (y = 0; y < 240; y++) {
            const uint8_t *s = fb + y * 320;
            uint8_t *d = sh + y * 320;
            uint32_t *o = (uint32_t *)rowbuf, sig = sigs ? sigs[y] : 0;
            int mark = sig != shsig[page][y];
            if (!full && !mark && !osd_band(y, 320) && !row_differs(d, s, 320)) continue;
            g_st_sharprows += mark;
            shsig[page][y] = sig;
            memcpy(d, s, 320);
            if (osd_on) osd_row(d, y, 320);
            for (x = 0; x < 320; x += 4) {
                uint32_t a = d[x], b = d[x + 1], c = d[x + 2], e = d[x + 3];
                o[0] = a | (a << 8) | (b << 16) | (b << 24);
                o[1] = c | (c << 8) | (e << 16) | (e << 24);
                o += 2;
            }
            memcpy(rowbuf + 640, rowbuf, 640);
            g_st_rowsent++;
            if (sig) gfx_sharp_apply(y, rowbuf, rowbuf + 640);
            if (pitch == 640) put_row(page, y * 2, rowbuf, 1280);
            else { put_row(page, y * 2, rowbuf, 640); put_row(page, y * 2 + 1, rowbuf, 640); }
        }
    } else {
        int run0 = -1;
        for (y = 0; y <= 480; y++) {
            int dirty = 0;
            if (y < 480) {
                const uint8_t *s = fb + y * 640;
                uint8_t *d = sh + y * 640;
                dirty = full || osd_band(y, 640) || row_differs(d, s, 640);
                if (dirty) {
                    memcpy(d, s, 640);
                    if (osd_on) osd_row(d, y, 640);
                }
            }
            if (dirty && run0 < 0) run0 = y;
            if (!dirty && run0 >= 0) {
                put_rows(page, run0, y, sh, 640);
                run0 = -1;
            }
        }
    }
    force_full[page] = 0;
    if (vid_mode == VID_EGA || vid_mode == VID_VGA16) pr_unsync = 1;   /* (the card written past the ring: it starts over) */
    if (dac_pending) { wait_retrace_start(refresh_uc ? refresh_uc * 2 : UCLOCKS_PER_SEC / 20); dac16_load(); dac_pending = 0; }
    if (flipping) {
        uclock_t t0;
        wait_display_active();   /* a blanking interval must follow the start address write */
        t0 = uclock();
        if (show_page(page)) {
            flip_t = uclock();
            /* a BIOS that waited for the retrace inside 4F07 has had the flip latched already: the next
             * present need not wait for another one */
            flip_pending = flip_t - t0 < UCLOCKS_PER_SEC / 500;
            back_page = page ^ 1;
        } else {
            /* the BIOS refused the flip: carry on with one page */
            flip_known[plat_video_mode()] = flip_ok = 0;
            flipping = 0;
            back_page = 0;
            if (shown_page) show_page(0);
            force_full[shown_page] = 1;
        }
    }
}

/* ---- sharp text (gfx.c): 640x480 rooms drawn at 320x240 get a 640x480 screen for their text */
int plat_sharp_possible(void) {
    if (vid_mode == VID_EGA) return 0;   /* (EGA stays 320x200 in its 16 colours; VGA 640x480 has the width) */
    return sharp_base >= 0 || scr_w == 640 || plat_video_available(VIDEO_SVGA640);
}
/* the frames are shown in 200 lines (win200.c): a 320x200 mode, also while sharp text has the
 * screen at 640x480 for a while (the frames between are still drawn for the 320x200 mode) */
static void w200_sync(void) { g_w200 = scr_h == 200 || (sharp_base >= 0 && VIDEO_IS200(sharp_base)); }
void plat_sharp_forget(void) { sharp_base = -1; w200_sync(); }
/* the mode the player chose: under sharp battle text the screen is 640x480 for the text, the mode stays the one before */
int plat_video_chosen(void) { return sharp_base >= 0 ? sharp_base : plat_video_mode(); }
/* called before each shown frame: switch to 640x480 while a frame has sharp text, back after */
void plat_sharp_screen(int want) {
    if (want && sharp_base < 0 && scr_w == 320 && vid_mode != VID_EGA) {
        int base = plat_video_mode();
        if (plat_set_video(VIDEO_SVGA640) && scr_w == 640) sharp_base = base;
        else plat_set_video(base);
        w200_sync();
    } else if (!want && sharp_base >= 0) {
        int base = sharp_base;
        sharp_base = -1;
        plat_set_video(base);
    }
}

/* ---- runtime mode switch (settings menu) */
int plat_output_width(void) { return scr_w; }
int plat_video_mode(void) {
    if (vid_mode == VID_MODEX) return VIDEO_VGA;
    if (vid_mode == VID_13H) return VIDEO_13H;
    if (vid_mode == VID_MODEY) return VIDEO_MODEY;
    if (vid_mode == VID_EGA) return VIDEO_EGA;
    if (vid_mode == VID_VGA16) return VIDEO_VGA16;
    if (scr_h == 200) return VIDEO_VESA200;
    return scr_w == 640 ? VIDEO_SVGA640 : VIDEO_SVGA320;
}
static void sb_pause(int p);
static int vid_has[VIDEO_NMODES] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
int plat_video_available(int video) {
    if (!plat_is_vga()) return video == VIDEO_EGA;   /* an EGA card */
    if (video == VIDEO_VGA || video == VIDEO_13H || video == VIDEO_MODEY || video == VIDEO_V200 ||
        video == VIDEO_EGA || video == VIDEO_VGA16 ||
        (vid_mode != VID_NONE && video == plat_video_mode())) return 1;
    if (video != VIDEO_SVGA320 && video != VIDEO_SVGA640 && video != VIDEO_VESA200) return 0;
    if (vid_has[video] < 0)
        vid_has[video] = video == VIDEO_SVGA640 ? plat_vesa_has(640, 480) :
                         video == VIDEO_VESA200 ? plat_vesa_has(320, 200) : plat_vesa_has(320, 240);
    return vid_has[video];
}
/* "320x200": with vsync a mode with two pages (a VESA 320x200 mode: a linear copy, else mode Y: four
 * plane passes), without it mode 13h (one linear copy, the fewest port writes) */
static int v200_choice(void) {
    if (!g_plat.vsync) return VIDEO_13H;
    return plat_video_available(VIDEO_VESA200) ? VIDEO_VESA200 : VIDEO_MODEY;
}
/* set a mode; a 320x200 one that cannot be had falls back to 13h (the "320x200" choice with vsync: to
 * mode Y, which has two pages), the others to mode X */
static int set_mode(int video) {
    if (!plat_is_vga()) video = VIDEO_EGA;   /* an EGA card: its one mode (ega_init; 13h as the fallback would fail too) */
    int ok, automatic = video == VIDEO_V200;
    if (video == VIDEO_V200) video = v200_choice();
    if (video == VIDEO_SVGA640) ok = vesa_init(640, 480);
    else if (video == VIDEO_SVGA320) ok = vesa_init(320, 240);
    else if (video == VIDEO_VESA200) ok = vesa_init(320, 200);
    else if (video == VIDEO_13H) { m13_init(); ok = 1; }
    else if (video == VIDEO_MODEY) { modey_init(); ok = 1; }
    else if (video == VIDEO_EGA) ok = ega_init();
    else if (video == VIDEO_VGA16) ok = vga16_init();
    else ok = video == VIDEO_VGA;
    if (vid_mode == VID_NONE) {
        if (VIDEO_IS200(video)) { if (automatic && g_plat.vsync) modey_init(); else m13_init(); }
        else modex_init();
    }
    if (!ok && video != VIDEO_VGA) vid_has[video] = 0;   /* do not offer it again */
    return ok;
}
int plat_set_video(int video) {
    int ok, want_vsync = g_plat.vsync;
    flowey_low_leave();
    ring_leave();
    pr_for = 0;             /* (ega_init / vga16_init set the 16-colour ring up again; the BIOS resets the CRTC) */
    pr_ds = 0;
    pr_start = pr_pan = -1;
    dac_pending = 0;
    if (shown_page && vid_mode != VID_NONE) show_page(0);
    flipping = 0;
    flip_pending = 0;
    sb_pause(1);              /* a BIOS mode set can take a second: do not loop the sound ring */
    vid_mode = VID_NONE;
    vesa_lfb = 0;
    cur_bank = -1;
    npages = 1;
    flip_ok = -1;
    refresh_uc = 0;           /* the new mode may refresh at another rate */
    shown_page = back_page = 0;
    page_off[1] = 0;
    ok = set_mode(video);
    flip_ok = flip_known[plat_video_mode()];
    g_plat.video = plat_video_mode();
    w200_sync();
    force_full[0] = force_full[1] = 1;
    last_w = -1;
    { extern const uint8_t *gfx_pal_now(void); plat_set_palette(gfx_pal_now()); }  /* a mode set resets the DAC */
    measure_vram();
    set_vsync(want_vsync, 0);
    sb_pause(0);
    return ok;
}

/* debug (-vramdump, the 16-colour modes): EXPECT.PPM, the picture the screen should show for the last frame presented,
 * made the plain way - rows as the presenter takes them, each pixel through the tables with the anchoring it used -
 * against which VRAM.PPM (what the card holds) is compared */
static void expect16_dump(void) {
    int W = scr_w, H = scr_h, x, y, y0 = 0, direct = 1;
    const uint8_t *map = NULL;
    uint8_t *out;
    FILE *f;
    if (!pv_fb || !ega_cell) return;
    out = (uint8_t *)malloc((size_t)W * H * 3);
    if (!out) return;
    if (vid_mode == VID_EGA && pv_w == 320 && pv_h != 200) {
        direct = w200_active() ? w200_rows(&y0, &map) : 1;
        if (!w200_active()) y0 = 20;
    } else if (vid_mode == VID_EGA && pv_w != 320) direct = 0;
    for (y = 0; y < H; y++) {
        uint8_t *o = out + (size_t)y * W * 3;
        const uint8_t *s;
        static uint8_t t[640];
        int ay = pv_pr ? -pr_lhy : 0, ax = pv_pr ? -pr_lhx : 0, gy = vid_mode == VID_EGA ? y : y >> 1;
        if (vid_mode == VID_EGA) {
            s = direct ? pv_fb + (map ? map[y] : y0 + y) * 320 : row200(pv_fb, pv_w, pv_h, y);
            if (pv_osd && osd_band(y, 320)) { memcpy(t, s, 320); osd_row(t, y, 320); s = t; }   /* (F11's message) */
            for (x = 0; x < 320; x++) memcpy(o + x * 3, ega_out[ega_cell[(((y + ay) & 3) << 2) | ((x + ax) & 3)][s[x]]], 3);
        } else if (pv_pr) {
            /* the ring: each pixel two wide, each row scanned twice, the cells of the room (x phase in screen pixels) */
            s = pv_fb + gy * 320;
            if (pv_osd && osd_band(gy, 320)) { memcpy(t, s, 320); osd_row(t, gy, 320); s = t; }
            for (x = 0; x < 640; x++) memcpy(o + x * 3, ega_out[ega_cell[(((gy + ay) & 3) << 2) | ((x + 2 * ax) & 3)][s[x >> 1]]], 3);
        } else {
            /* rows once: a 320-wide frame two pixels wide and two rows high with the sharp text over it, or 640 wide */
            const uint32_t *sigs = gfx_sharp_sigs();
            if (pv_w == 320) {
                s = pv_fb + gy * 320;
                if (pv_osd && osd_band(gy, 320)) { memcpy(t, s, 320); osd_row(t, gy, 320); s = t; }
                for (x = 0; x < 320; x++) rowbuf[2 * x] = rowbuf[2 * x + 1] = s[x];
                memcpy(rowbuf + 640, rowbuf, 640);
                if (sigs && sigs[y >> 1]) gfx_sharp_apply(y >> 1, rowbuf, rowbuf + 640);
                s = rowbuf + (y & 1) * 640;
            } else {
                s = pv_fb + y * 640;
                if (pv_osd && osd_band(y, 640)) { memcpy(t, s, 640); osd_row(t, y, 640); s = t; }
            }
            for (x = 0; x < 640; x++) memcpy(o + x * 3, ega_out[ega_cell[((y & 3) << 2) | (x & 3)][s[x]]], 3);
        }
    }
    f = fopen("EXPECT.PPM", "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", W, H);
        fwrite(out, 1, (size_t)W * H * 3, f);
        fclose(f);
    }
    free(out);
}
/* debug: read the visible picture back from video memory and save it as PPM */
void plat_vram_dump(const char *path) {
    uint8_t *buf = (uint8_t *)malloc(640 * 480);   /* debug only: not kept (was 300 KB of BSS) */
    int page = shown_page;
    int w = scr_w, h = scr_h, y, p, i, ega16 = 0;   /* ega16: buf holds EGA colours, not palette indices */
    FILE *f;
    if (!buf) return;
    if (flowey_low_active) {
        uint8_t pl[FLOWEY_VGA_ROWS * 80];
        for (p = 0; p < 4; p++) {
            outportw(0x3CE, (p << 8) | 4);
            movedata(_dos_ds, 0xA0000, _my_ds(), (unsigned)pl, sizeof pl);
            for (i = 0; i < (int)sizeof pl; i++) buf[i * 4 + p] = pl[i];
        }
        for (y = FLOWEY_VGA_ROWS - 1; y >= 0; y--) {
            memmove(buf + 2 * y * 320, buf + y * 320, 320);
            memcpy(buf + (2 * y + 1) * 320, buf + 2 * y * 320, 320);
        }
    } else if (ring_active() && ring_ok) {
        /* scrolling mode Y: the 200 rows from the ring's origin, read from all four planes */
        uint8_t *all = (uint8_t *)malloc(RING_N);
        if (all) {
            for (p = 0; p < 4; p++) {
                uint8_t *pl = all + p * 65536;
                outportb(0x3CE, 4);
                outportb(0x3CF, p);
                movedata(_dos_ds, 0xA0000, _my_ds(), (unsigned)pl, 32768);
                movedata(_dos_ds, 0xA8000, _my_ds(), (unsigned)(pl + 32768), 32768);
            }
            {
                /* the origin from the card's own registers: CRTC start address and the pel panning (VGA: 2 per
                 * pixel in 256 colours), i.e. what the next refresh shows */
                uint32_t st, pan, org;
                outportb(0x3D4, 0x0C); st = (uint32_t)inportb(0x3D5) << 8;
                outportb(0x3D4, 0x0D); st |= inportb(0x3D5);
                inportb(0x3DA); outportb(0x3C0, 0x33); pan = inportb(0x3C1); inportb(0x3DA); outportb(0x3C0, 0x20);
                org = st * 4 + ((pan >> 1) & 3);
                for (i = 0; i < 320 * h; i++) {
                    uint32_t c = (org + (uint32_t)(i / 320) * 320u + (uint32_t)(i % 320)) & RING_MASK;
                    buf[i] = all[(c & 3) * 65536 + (c >> 2)];
                }
            }
            free(all);
        }
    } else if (vid_mode == VID_MODEX || vid_mode == VID_MODEY) {
        uint8_t pl[320 * 240 / 4];
        int n = 320 * h / 4;
        for (p = 0; p < 4; p++) {
            outportb(0x3CE, 4);
            outportb(0x3CF, p);
            movedata(_dos_ds, 0xA0000 + page * plane_page, _my_ds(), (unsigned)pl, n);
            for (i = 0; i < n; i++) buf[i * 4 + p] = pl[i];
        }
    } else if (vid_mode == VID_13H) {
        movedata(_dos_ds, 0xA0000, _my_ds(), (unsigned)buf, 320 * 200);
    } else if ((vid_mode == VID_EGA || vid_mode == VID_VGA16) && pv_pr && pr_ok) {
        /* the 16-colour ring: the window from the origin set last (start address, panning), all four planes read */
        uint8_t *all = (uint8_t *)malloc(4 * 65536);
        uint32_t org = (uint32_t)pr_start * (uint32_t)pr_ppb + (uint32_t)(pr_ppb == 8 ? pr_pan : pr_pan / 2);
        if (!all) { free(buf); return; }
        for (p = 0; p < 4; p++) {
            outportb(0x3CE, 4);
            outportb(0x3CF, p);
            movedata(_dos_ds, 0xA0000, _my_ds(), (unsigned)(all + p * 65536), 32768);
            movedata(_dos_ds, 0xA8000, _my_ds(), (unsigned)(all + p * 65536 + 32768), 32768);
        }
        for (i = 0; i < w * h; i++) {
            int x = i % w, yy = i / w, c = 0, bit;
            uint32_t q;
            if (pr_ppb == 8) { q = (org + (uint32_t)yy * 320u + (uint32_t)x) & pr_mask; bit = 7 - (int)(q & 7); q >>= 3; }
            else { q = (org + (uint32_t)(yy >> 1) * 320u + (uint32_t)(x >> 1)) & pr_mask; bit = 7 - (int)((q & 3) * 2 + (x & 1)); q >>= 2; }
            for (p = 0; p < 4; p++) c |= ((all[p * 65536 + q] >> bit) & 1) << p;
            buf[i] = (uint8_t)c;
        }
        free(all);
        ega16 = 1;
    } else if (vid_mode == VID_EGA || vid_mode == VID_VGA16) {
        /* the shown page's four planes: a pixel's colour is its bit in each plane (the leftmost pixel in bit 7) */
        int bpr = w / 8, n = bpr * h;
        unsigned off = vid_mode == VID_EGA ? page * plane_page : 0;
        uint8_t *pl = (uint8_t *)malloc(4 * n);
        if (!pl) { free(buf); return; }
        for (p = 0; p < 4; p++) {
            outportb(0x3CE, 4);
            outportb(0x3CF, p);
            movedata(_dos_ds, 0xA0000 + off, _my_ds(), (unsigned)(pl + p * n), n);
        }
        for (i = 0; i < w * h; i++) {
            int g = (i / w) * bpr + (i % w) / 8, b = 7 - (i & 7), c = 0;
            for (p = 0; p < 4; p++) c |= ((pl[p * n + g] >> b) & 1) << p;
            buf[i] = (uint8_t)c;
        }
        free(pl);
        ega16 = 1;
    } else if (vid_mode == VID_VESA) {
        /* from the display start the BIOS reports (4F07 BL=1): the page the card shows */
        unsigned long start = page_off[page];
        __dpmi_regs r;
        memset(&r, 0, sizeof r);
        r.x.ax = 0x4F07;
        r.x.bx = 1;
        __dpmi_int(0x10, &r);
        if (r.x.ax == 0x004F) start = (unsigned long)r.x.dx * pitch + r.x.cx;
        for (y = 0; y < h; y++) {
            unsigned long off = start + (unsigned long)y * pitch;
            if (vesa_lfb) movedata(lfb_sel, off, _my_ds(), (unsigned)(buf + y * w), w);
            else {
                int n = w;
                uint8_t *d = buf + y * w;
                while (n > 0) {
                    unsigned long o;
                    int chunk = bank_map(off, n, &o);
                    movedata(_dos_ds, (unsigned long)win_seg * 16 + o, _my_ds(), (unsigned)d, chunk);
                    d += chunk;
                    off += chunk;
                    n -= chunk;
                }
            }
        }
    } else { free(buf); return; }
    f = fopen(path, "wb");
    if (!f) { free(buf); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    if (ega16) {
        /* the colours the card shows: the DAC entries the attribute controller points at, read back (an EGA card has
         * no DAC: the colours set) */
        uint8_t dac[16][3];
        int k;
        for (k = 0; k < 16; k++) {
            if (plat_is_vga()) {
                outportb(0x3C7, k < 8 ? k : k + 8);
                for (p = 0; p < 3; p++) { int v = inportb(0x3C9) & 63; dac[k][p] = (uint8_t)((v << 2) | (v >> 4)); }
            } else memcpy(dac[k], ega_out[k], 3);
        }
        for (i = 0; i < w * h; i++) fwrite(dac[buf[i] & 15], 1, 3, f);
        fclose(f);
        free(buf);
        expect16_dump();
        return;
    }
    for (i = 0; i < w * h; i++) {
        fputc(G.pal[buf[i] * 3], f);
        fputc(G.pal[buf[i] * 3 + 1], f);
        fputc(G.pal[buf[i] * 3 + 2], f);
    }
    fclose(f);
    free(buf);
}

/* ------------------------------------------------------------ keyboard */
/* per scan code (E0 codes | 80h): bit 0 = held; bit 1 = pressed afresh (down after being up) since the game last
 * looked - the keyboard's own repeats while a key is held do not set it.  plat_poll consumes bit 1.  (A union: the
 * zero test reads four codes at once without breaking C's aliasing rules) */
static volatile union { uint32_t w[64]; uint8_t b[256]; } scan_u;
#define scan_state (scan_u.b)
static volatile int e0_flag, e1_left;
static _go32_dpmi_seginfo old_kb, new_kb;
static int kb_installed;

static void kb_isr(void) {
    uint8_t sc = inportb(0x60);
    /* Pause/Break sends E1 1D 45 E1 9D C5: no key of its own (its 1D would be a Left Ctrl press) */
    if (e1_left > 0) e1_left--;
    else if (sc == 0xE1) e1_left = 2;
    else if (sc == 0xE0) e0_flag = 1;
    else {
        int code = (sc & 0x7F) | (e0_flag ? 0x80 : 0);
        /* (a tap shorter than a game step - a slow PC's step can take 100 ms and more - is kept by bit 1 until the
         * game has seen it: menus, chests and dialogue no longer lose quick presses) */
        if (sc & 0x80) scan_state[code] &= 2;
        else if (!(scan_state[code] & 1)) scan_state[code] = 3;
        e0_flag = 0;
    }
    outportb(0x20, 0x20);
}

static uint8_t vk_of_scan[256];
static void build_keymap(void) {
    static const char row1[] = "QWERTYUIOP", row2[] = "ASDFGHJKL", row3[] = "ZXCVBNM";
    int i;
    for (i = 0; i < 10; i++) vk_of_scan[0x10 + i] = row1[i];
    for (i = 0; i < 9; i++) vk_of_scan[0x1E + i] = row2[i];
    for (i = 0; i < 7; i++) vk_of_scan[0x2C + i] = row3[i];
    for (i = 0; i < 9; i++) vk_of_scan[0x02 + i] = '1' + i;
    vk_of_scan[0x0B] = '0';
    for (i = 0; i < 10; i++) vk_of_scan[0x3B + i] = 112 + i;
    vk_of_scan[0x57] = 122;
    vk_of_scan[0x58] = 123;
    vk_of_scan[0x01] = 27;
    vk_of_scan[0x1C] = 13;
    vk_of_scan[0x9C] = 13;
    vk_of_scan[0x39] = 32;
    vk_of_scan[0x0E] = 8;
    vk_of_scan[0x0F] = 9;
    vk_of_scan[0x2A] = 160;
    vk_of_scan[0x36] = 161;
    vk_of_scan[0x1D] = 162;
    vk_of_scan[0x9D] = 163;
    vk_of_scan[0x38] = 164;
    vk_of_scan[0xB8] = 165;
    vk_of_scan[0xC8] = 38; vk_of_scan[0x48] = 38;
    vk_of_scan[0xD0] = 40; vk_of_scan[0x50] = 40;
    vk_of_scan[0xCB] = 37; vk_of_scan[0x4B] = 37;
    vk_of_scan[0xCD] = 39; vk_of_scan[0x4D] = 39;
    vk_of_scan[0xD3] = 46;
    vk_of_scan[0xD2] = 45;
    vk_of_scan[0xC7] = 36;
    vk_of_scan[0xCF] = 35;
    vk_of_scan[0xC9] = 33;
    vk_of_scan[0xD1] = 34;
}

/* Some BIOSes hand over with the keyboard controller's own interrupt (or its scancode translation) off - PCem's Intel
 * Advanced/EV (Pentium) board leaves its command byte at 00 - and then a program's own int 9 handler gets nothing: the
 * game stood at its first text, waiting for a key that never came (2026-11-19).  They are switched on here; a controller
 * whose keyboard interrupt is on (45 on the 386 rig, 07 in DOSBox) is not written. */
static int kbc_wait(int bit, int want) {        /* port 0x64 status bit (1 output full, 2 input full) to be want */
    long i;
    for (i = 0; i < 200000L; i++) if (((inportb(0x64) & bit) != 0) == want) return 1;
    return 0;
}
static void kbc_fix(void) {
    int cmd, n, ie = disable();
    for (n = 0; n < 16 && (inportb(0x64) & 1); n++) inportb(0x60);   /* (a byte left waiting would read as the answer) */
    if (kbc_wait(2, 0)) {
        outportb(0x64, 0x20);                   /* read the command byte */
        if (kbc_wait(1, 1)) {
            cmd = inportb(0x60);
            /* only a controller whose keyboard interrupt is off (or the keyboard disabled) - then with translation, as
             * the Pentium board needs; DOSBox reports 07 (translation "off" while it sends set 1 codes all the same) and
             * is left as it is, as is every PC that set the interrupt */
            if (!(cmd & 0x01) || (cmd & 0x10)) {
                if (kbc_wait(2, 0)) {
                    outportb(0x64, 0x60);
                    if (kbc_wait(2, 0)) outportb(0x60, (cmd | 0x41) & ~0x10);
                }
            }
        }
    }
    if (ie) enable();
}
static void kb_install(void) {
#ifdef UT_COMPACT
    if (_go32_dpmi_lock_code(kb_isr, 1024) || LOCK_DATA(scan_u) || LOCK_DATA(e0_flag) || LOCK_DATA(e1_left))
        fatal("Cannot lock keyboard interrupt");
#endif
    kbc_fix();
    build_keymap();
    _go32_dpmi_get_protected_mode_interrupt_vector(9, &old_kb);
    new_kb.pm_offset = (unsigned long)kb_isr;
    new_kb.pm_selector = _go32_my_cs();
    if (_go32_dpmi_allocate_iret_wrapper(&new_kb)) fatal("Cannot allocate keyboard interrupt wrapper");
    _go32_dpmi_set_protected_mode_interrupt_vector(9, &new_kb);
    kb_installed = 1;
}
static void kb_remove(void) {
    if (!kb_installed) return;
    _go32_dpmi_set_protected_mode_interrupt_vector(9, &old_kb);
    _go32_dpmi_free_iret_wrapper(&new_kb);
    kb_installed = 0;
}

static uint8_t vk_state[256];
int plat_key(int vk) { return vk > 0 && vk < 256 && vk_state[vk]; }
const uint8_t *plat_keys(void) { return vk_state; }
static int quit_flag;
static int menu_req;
int plat_menu_requested(void) {
    int r = menu_req;
    menu_req = 0;
    return r;
}
int g_keylatch = 1, g_keylog;           /* main.c: -nokeylatch, -keylog (tests: each key change with its step) */
void plat_poll(void) {
    int s, k, ie;
    static union { uint32_t w[64]; uint8_t b[256]; } su, ru;   /* this step's / the last step's reported states */
    uint8_t *st = su.b, *rp = ru.b;
    memset(vk_state, 0, sizeof vk_state);
    ru = su;
    /* what the game sees this step, per scan code, decided with the keyboard's interrupt held off (a press arriving
     * between the decision and the clearing of bit 1 would be lost): down while held or pressed since the last step;
     * but a fresh press of a key reported down last step is shown after one step up - the game sees a press only as
     * a change from up to down - and keeps its bit 1 for the next step (so a tap a step, or two taps in one step,
     * are none of them lost; at most one waits).  Four codes at once where none is down or was (nearly always) */
    ie = disable();
    for (s = 0; s < 64; s++) {
        uint32_t w = scan_u.w[s];
        if (!w) { su.w[s] = 0; continue; }
        for (k = 4 * s; k < 4 * s + 4; k++) {
            uint8_t v = scan_state[k];
            if (!g_keylatch) { st[k] = v & 1; scan_state[k] = v & 1; }          /* (-nokeylatch: as before) */
            else if ((v & 2) && rp[k]) st[k] = 0;
            else { st[k] = (v & 3) != 0; if (v & 2) scan_state[k] = v & 1; }
        }
    }
    if (ie) enable();
    for (s = 0; s < 64; s++) {
        if (!su.w[s]) continue;
        for (k = 4 * s; k < 4 * s + 4; k++)
            if (st[k] && vk_of_scan[k]) vk_state[vk_of_scan[k]] = 1;
    }
    /* F11: vsync on/off (reserved by the port, not passed to the game) - on a change from up to down, as the game */
    if (st[0x57] && !rp[0x57]) {
        extern int g_vsync_keyed;
        set_vsync(!g_plat.vsync, 1);
        g_vsync_keyed = 1;           /* (kept for the next start: options.c) */
    }
    vk_state[122] = 0;
    /* F1: the port's settings menu */
    if (st[0x3B] && !rp[0x3B]) menu_req = 1;
    vk_state[112] = 0;
    /* Ctrl+Alt+End = emergency exit */
    if ((st[0x1D] || st[0x9D]) && (st[0x38] || st[0xB8]) && st[0xCF]) quit_flag = 1;
    if (g_keylog) {
        static uint8_t was[256];
        int k;
        for (k = 1; k < 256; k++)
            if (vk_state[k] != was[k]) { printf("KEY %u %d %d\n", (unsigned)g_frame, k, vk_state[k]); fflush(stdout); was[k] = vk_state[k]; }
    }
}
int plat_quit_requested(void) { return quit_flag; }

/* ------------------------------------------------------------ cpu detect */
static int has_cpuid(void) {
    unsigned long a, b;
    __asm__ __volatile__(
        "pushfl\n\t"
        "popl %0\n\t"
        "movl %0, %1\n\t"
        "xorl $0x200000, %0\n\t"
        "pushl %0\n\t"
        "popfl\n\t"
        "pushfl\n\t"
        "popl %0\n\t"
        "pushl %1\n\t"
        "popfl"
        : "=&r"(a), "=&r"(b) : : "cc");
    return ((a ^ b) & 0x200000) != 0;
}
static void do_cpuid(unsigned leaf, unsigned r[4]) {
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf));
}
static unsigned long long rdtsc(void) {
    unsigned long lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}
/* family: 3/4 = 386/486 (no or old CPUID), 5 = Pentium, 6+ = PPro and later; mhz 0 if unknown */
void plat_cpu_info(int *family, int *mhz) {
    unsigned r[4];
    *family = 4;
    *mhz = 0;
    if (!has_cpuid()) return;
    do_cpuid(0, r);
    if (r[0] < 1) return;
    do_cpuid(1, r);
    *family = (r[0] >> 8) & 15;
    if (*family == 15) *family = 6;
    if (r[3] & 16) {
        uclock_t t0, t1;
        unsigned long long c0, c1;
        t0 = uclock();
        while (uclock() == t0) ;
        t0 = uclock();
        c0 = rdtsc();
        while ((t1 = uclock()) - t0 < UCLOCKS_PER_SEC / 20) ;
        c1 = rdtsc();
        if (t1 > t0) *mhz = (int)((double)(c1 - c0) / ((double)(t1 - t0) * 1e6 / UCLOCKS_PER_SEC) + 0.5);
    }
}

/* --------------------------------------------------------------- timer */
uint32_t plat_time_ms(void) { return (uint32_t)(uclock() / (UCLOCKS_PER_SEC / 1000)); }
/* profiler clock: raw PIT ticks (the old microsecond conversion was a 64-bit division per call,
 * which on a 386 made -prof charge its own cost to whatever it measured) */
uint32_t plat_ticks_us(void) { return (uint32_t)uclock(); }
uint32_t plat_ticks_per_s(void) { return UCLOCKS_PER_SEC; }
void plat_idle(void) { }
/* -rigprof (test): the PCem rig's profiler (dos_port_rig, RIG_PROF=clocks:g) samples while this is on */
void plat_rig_prof(int on) { outportw(0x502, on ? 1 : 0); }
uint32_t plat_seed(void) { return (uint32_t)uclock() ^ (uint32_t)time(NULL); }

/* ------------------------------------------------------------ sound blaster */
static int sb_base, sb_irq, sb_dma8, sb_dma16, sb_ver, sb_16bit, sb_on;
static int dma_ch;
static int dos_seg, dos_sel;
static uint32_t dma_phys;
static int buf_frames = 4096;        /* ring size in sample frames (8192 above 11025 Hz) */
static int frame_bytes;
static volatile uint32_t write_pos;  /* in frames */
/* ring_silence_stale: sound may have been written only in the sil_dirty frames from sil_start on (the rest of the
 * ring holds silence); sil_dirty >= buf_frames: not known (all but the queue is made silence then) */
static volatile uint32_t sil_start, sil_dirty;
static volatile int in_submit;       /* plat_audio_submit is writing into the ring */
static volatile unsigned needed_calls, isr_seen_calls;   /* plat_audio_needed calls: is the game alive */
static uclock_t needed_last;         /* time of the last plat_audio_needed call */
static int sb_lead;                  /* frames kept queued ahead of the play cursor (~166 ms) */
/* While frames are slow the lead grows (plat_audio_needed): cur_lead is the one in use (the IRQ reads it), prev_lead
 * the one the previous call filled to; gap_max the longest gap between calls in the current 3 s window */
static volatile int cur_lead;
static int prev_lead;
static uclock_t gap_max, gap_t0, gap_prev_max;
static int gap_long, gap_prev_long;  /* gaps the base lead could not cover, in this window and the one before */
static unsigned long sb_drains;      /* debug: times the queue ran dry */
static int sb_fixed_lead;            /* test hook (SET UTSNDOLD=1): no adaptive lead, no pumping inside a frame */
extern int g_audio_mid_ms;           /* main.c: pump from inside a slow frame after this many ms */
extern int g_audio_slow;             /* main.c: the previous frame was slow and loaded nothing */
static uint8_t ring_quiet[1024];     /* silence in the ring's sample format */
static _go32_dpmi_seginfo old_sb, new_sb;
static int sb_irq_installed, sb_pic_was_masked;
static uint8_t outtmp[4096];   /* 8-bit output: one byte per frame */

int plat_audio_stereo(void) { return sb_16bit ? 1 : 0; }

static int dsp_reset(void) {
    int i;
    outportb(sb_base + 6, 1);
    for (i = 0; i < 100; i++) inportb(sb_base + 6);
    outportb(sb_base + 6, 0);
    for (i = 0; i < 20000; i++)
        if ((inportb(sb_base + 0xE) & 0x80) && inportb(sb_base + 0xA) == 0xAA) return 1;
    return 0;
}
/* waits are time based: a DSP 1.x-3.x can stay busy for about 100 ms after speaker on */
static void dsp_write(int v) {
    uclock_t t0 = uclock();
    while ((inportb(sb_base + 0xC) & 0x80) && uclock() - t0 < UCLOCKS_PER_SEC * 3 / 10) ;
    outportb(sb_base + 0xC, v);
}
static int dsp_read(void) {
    uclock_t t0 = uclock();
    while (!(inportb(sb_base + 0xE) & 0x80) && uclock() - t0 < UCLOCKS_PER_SEC * 3 / 10) ;
    return inportb(sb_base + 0xA);
}
/* stop / resume the DMA output (around slow BIOS calls, so the ring does not loop audibly) */
static void sb_pause(int p) {
    if (!sb_on) return;
    if (sb_16bit) dsp_write(p ? 0xD5 : 0xD6);
    else dsp_write(p ? 0xD0 : 0xD4);
}

#ifdef UT_COMPACT
#define IRQ_HELPER static inline __attribute__((always_inline))
#else
#define IRQ_HELPER static
#endif
IRQ_HELPER void ring_silence_stale(void);
static void sb_isr(void) {
    __asm__ __volatile__("cld");   /* the string copies below must not run backwards (iret restores it) */
    if (sb_16bit) inportb(sb_base + 0xF);
    else inportb(sb_base + 0xE);
    if (sb_on && !in_submit) ring_silence_stale();
    if (sb_irq >= 8) outportb(0xA0, 0x20);
    outportb(0x20, 0x20);
}

static void parse_blaster(void) {
    const char *b = getenv("BLASTER");
    sb_base = 0x220; sb_irq = 5; sb_dma8 = 1; sb_dma16 = 5;
    if (!b) return;
    while (*b) {
        while (*b == ' ') b++;
        switch (*b) {
        case 'A': case 'a': sb_base = (int)strtol(b + 1, NULL, 16); break;
        case 'I': case 'i': sb_irq = atoi(b + 1); break;
        case 'D': case 'd': sb_dma8 = atoi(b + 1); break;
        case 'H': case 'h': sb_dma16 = atoi(b + 1); break;
        }
        while (*b && *b != ' ') b++;
    }
}

static void dma_program(void) {
    uint32_t bytes = (uint32_t)buf_frames * frame_bytes;
    if (!sb_16bit) {
        static const int page_port[4] = {0x87, 0x83, 0x81, 0x82};
        int c = dma_ch;
        outportb(0x0A, 4 | c);
        outportb(0x0C, 0);
        outportb(0x0B, 0x58 | c);                 /* single, auto-init, read */
        outportb(c * 2, dma_phys & 0xFF);
        outportb(c * 2, (dma_phys >> 8) & 0xFF);
        outportb(page_port[c], (dma_phys >> 16) & 0xFF);
        outportb(c * 2 + 1, (bytes - 1) & 0xFF);
        outportb(c * 2 + 1, ((bytes - 1) >> 8) & 0xFF);
        outportb(0x0A, c);
    } else {
        static const int page_port[4] = {0x8F, 0x8B, 0x89, 0x8A};
        int c = dma_ch - 4;
        uint32_t words = bytes / 2;
        uint32_t waddr = (dma_phys >> 1) & 0xFFFF;
        outportb(0xD4, 4 | c);
        outportb(0xD8, 0);
        outportb(0xD6, 0x58 | c);
        outportb(0xC0 + c * 4, waddr & 0xFF);
        outportb(0xC0 + c * 4, (waddr >> 8) & 0xFF);
        outportb(page_port[c], (dma_phys >> 16) & 0xFE);
        outportb(0xC2 + c * 4, (words - 1) & 0xFF);
        outportb(0xC2 + c * 4, ((words - 1) >> 8) & 0xFF);
        outportb(0xD4, c);
    }
}

/* current DMA playback position in frames */
IRQ_HELPER uint32_t dma_pos(void) {
    int lo, hi, count, count2;
    uint32_t bytes = (uint32_t)buf_frames * frame_bytes;
    if (!sb_16bit) {
        int c = dma_ch;
        do {
            outportb(0x0C, 0);
            lo = inportb(c * 2 + 1); hi = inportb(c * 2 + 1);
            count = lo | (hi << 8);
            outportb(0x0C, 0);
            lo = inportb(c * 2 + 1); hi = inportb(c * 2 + 1);
            count2 = lo | (hi << 8);
        } while (abs(count - count2) > 64);
        return (uint32_t)((bytes - 1 - count) % bytes) / frame_bytes;
    } else {
        int c = dma_ch - 4;
        do {
            outportb(0xD8, 0);
            lo = inportb(0xC2 + c * 4); hi = inportb(0xC2 + c * 4);
            count = lo | (hi << 8);
            outportb(0xD8, 0);
            lo = inportb(0xC2 + c * 4); hi = inportb(0xC2 + c * 4);
            count2 = lo | (hi << 8);
        } while (abs(count - count2) > 64);
        return (uint32_t)(((bytes / 2) - 1 - count) % (bytes / 2)) * 2 / frame_bytes;
    }
}
/* dma_pos() outside the interrupt handler, which reads the DMA count too: interrupts are held
 * off so it cannot flip the controller's byte flip-flop between our two reads */
static uint32_t dma_pos_main(void) {
    int ie = disable();
    uint32_t p = dma_pos();
    if (ie) enable();
    return p;
}
/* Run by the card's interrupt, at the end of each half of the ring: everything the card has
 * played that holds nothing new becomes silence.  When the game stalls for longer than the
 * queued sound (a slow room load), the card then plays silence - the sound pauses - instead of
 * going round the ring again and repeating old sound.  Skipped while plat_audio_submit writes.
 * (sb_lead <= half the ring, so a half played since the last interrupt holds no new sound.) */
IRQ_HELPER void ring_silence_stale(void) {
    uint32_t play = dma_pos(), ahead = (write_pos + buf_frames - play) % buf_frames, a, n;
    if (ahead > (uint32_t)cur_lead + 1024) ahead = 0;  /* the card has passed everything written */
    /* not asked for sound since the last interrupt (half a ring ago, more than is ever queued):
     * all of it has been played (the position test above can alias on long stalls) */
    if (needed_calls == isr_seen_calls) ahead = 0;
    isr_seen_calls = needed_calls;
    a = (play + ahead) % buf_frames;
    n = (uint32_t)buf_frames - ahead;
    /* Only the frames written since the last pass can hold sound: of those, the ones outside the queue (the
     * ring outside the queue is then silence, as before; ~half the bytes of making all of it silence) */
    if (sil_dirty < (uint32_t)buf_frames && ahead <= sil_dirty && (sil_start + sil_dirty) % buf_frames == write_pos) {
        a = sil_start;
        n = sil_dirty - ahead;
    }
    sil_start = play;
    sil_dirty = ahead;
    if (!ahead) sil_start = write_pos;
    while (n > 0) {
        uint32_t k = (uint32_t)buf_frames - a, bytes, o;
        if (k > n) k = n;
        bytes = k * frame_bytes;
#ifdef UT_COMPACT
        /* No calls into pageable libc from the interrupt. The ring is in
         * conventional memory. Preserve ES for the DJGPP interrupt wrapper. */
        o = dma_phys + a * frame_bytes;
        __asm__ __volatile__("push %%es\n\tmovw %w3, %%es\n\trep stosb\n\tpop %%es"
                             : "+D"(o), "+c"(bytes)
                             : "a"(ring_quiet[0]), "r"(_dos_ds)
                             : "memory");
#else
        for (o = 0; o < bytes; o += sizeof ring_quiet)
            dosmemput(ring_quiet, bytes - o < sizeof ring_quiet ? bytes - o : sizeof ring_quiet,
                      dma_phys + a * frame_bytes + o);
#endif
        a = (a + k) % buf_frames;
        n -= k;
    }
}

static int sb_init(void) {
    int maj, min, rate = g_plat.rate;
    uint32_t bytes;
    int paras, seg, sel;
    parse_blaster();
    if (!dsp_reset()) return 0;
#ifdef UT_COMPACT
    {
        static int locked;
        if (!locked) {
            /* The wrapper locks its own code and stack. The DMA and silence
             * helpers are inlined into the handler in this build. */
            if (_go32_dpmi_lock_code(sb_isr, 2048) || LOCK_DATA(sb_base) || LOCK_DATA(sb_irq) ||
                LOCK_DATA(sb_16bit) || LOCK_DATA(sb_on) || LOCK_DATA(in_submit) || LOCK_DATA(dma_ch) ||
                LOCK_DATA(buf_frames) || LOCK_DATA(frame_bytes) || LOCK_DATA(dma_phys) || LOCK_DATA(write_pos) ||
                LOCK_DATA(cur_lead) || LOCK_DATA(needed_calls) || LOCK_DATA(isr_seen_calls) ||
                LOCK_DATA(sil_start) || LOCK_DATA(sil_dirty) || LOCK_DATA(ring_quiet) || LOCK_DATA(_dos_ds))
                return 0;
            locked = 1;
        }
    }
#endif
    dsp_write(0xE1);
    maj = dsp_read();
    min = dsp_read();
    sb_ver = (maj << 8) | min;
    if (maj < 2) return 0;   /* need auto-init DMA */
    sb_16bit = maj >= 4;
    if (!sb_16bit && rate > 22050) rate = 22050;
    g_plat.rate = rate;
    frame_bytes = sb_16bit ? 4 : 1;
    dma_ch = sb_16bit ? sb_dma16 : sb_dma8;
    /* the queued sound must fit in half the ring (see ring_silence_stale).  The lead is computed as it always was
     * (for the ring of 4096 / 8192 frames), so that at normal frame rates the card gets the same sound; the ring is
     * 16384 frames, so that the lead can grow while frames are slow (0.74 s at 11025 Hz, 0.37 s at 22050) */
    buf_frames = rate > 11025 ? 8192 : 4096;
    sb_lead = rate / 6;
    if (sb_lead > buf_frames / 2 - 256) sb_lead = buf_frames / 2 - 256;
    buf_frames = 16384;
    cur_lead = prev_lead = sb_lead;
    gap_max = gap_prev_max = 0;
    gap_long = gap_prev_long = 0;
    gap_t0 = 0;
    memset(ring_quiet, sb_16bit ? 0 : 0x80, sizeof ring_quiet);
    in_submit = 0;
    needed_last = 0;
    bytes = (uint32_t)buf_frames * frame_bytes;
    /* allocate twice the size in conventional memory; use a half that does not cross a 64K page */
    paras = (int)((bytes * 2 + 15) / 16);
    seg = __dpmi_allocate_dos_memory(paras, &sel);
    if (seg < 0) {
        /* not enough conventional memory for the big ring: the old size (no room for a longer lead) */
        buf_frames = rate > 11025 ? 8192 : 4096;
        bytes = (uint32_t)buf_frames * frame_bytes;
        paras = (int)((bytes * 2 + 15) / 16);
        seg = __dpmi_allocate_dos_memory(paras, &sel);
        if (seg < 0) return 0;
    }
    dos_seg = seg;
    dos_sel = sel;
    dma_phys = (uint32_t)seg * 16;
    if ((dma_phys >> 16) != ((dma_phys + bytes - 1) >> 16)) dma_phys = (dma_phys + 0xFFFF) & ~0xFFFFu;
    if (sb_16bit && ((dma_phys >> 17) != ((dma_phys + bytes - 1) >> 17))) dma_phys = (dma_phys + 0x1FFFF) & ~0x1FFFFu;
    {
        /* silence the DMA buffer, 1 KB at a time */
        uint32_t o;
        for (o = 0; o < bytes; o += sizeof ring_quiet)
            dosmemput(ring_quiet, bytes - o < sizeof ring_quiet ? bytes - o : sizeof ring_quiet, dma_phys + o);
    }
    /* IRQ handler (acknowledge only) */
    {
        int vec = sb_irq < 8 ? 8 + sb_irq : 0x70 + sb_irq - 8;
        _go32_dpmi_get_protected_mode_interrupt_vector(vec, &old_sb);
        new_sb.pm_offset = (unsigned long)sb_isr;
        new_sb.pm_selector = _go32_my_cs();
        if (_go32_dpmi_allocate_iret_wrapper(&new_sb)) {
            __dpmi_free_dos_memory(dos_sel);
            return 0;
        }
        _go32_dpmi_set_protected_mode_interrupt_vector(vec, &new_sb);
        if (sb_irq < 8) {
            sb_pic_was_masked = (inportb(0x21) >> sb_irq) & 1;
            outportb(0x21, inportb(0x21) & ~(1 << sb_irq));
        } else {
            sb_pic_was_masked = (inportb(0xA1) >> (sb_irq - 8)) & 1;
            outportb(0xA1, inportb(0xA1) & ~(1 << (sb_irq - 8)));
            outportb(0x21, inportb(0x21) & ~4);
        }
        sb_irq_installed = 1;
    }
    dma_program();
    if (sb_16bit) {
        uint32_t blk = (uint32_t)buf_frames / 2 * 2 - 1;  /* samples per block (stereo pairs counted as 2) */
        dsp_write(0x41);
        dsp_write((rate >> 8) & 0xFF);
        dsp_write(rate & 0xFF);
        dsp_write(0xB6);          /* 16-bit, auto-init, FIFO */
        dsp_write(0x30);          /* signed stereo */
        dsp_write(blk & 0xFF);
        dsp_write((blk >> 8) & 0xFF);
    } else {
        int tc = 256 - 1000000 / rate;
        uint32_t blk = (uint32_t)buf_frames / 2 - 1;
        dsp_write(0xD1);          /* speaker on */
        dsp_write(0x40);
        dsp_write(tc & 0xFF);
        dsp_write(0x48);
        dsp_write(blk & 0xFF);
        dsp_write((blk >> 8) & 0xFF);
        dsp_write(0x1C);          /* 8-bit auto-init output */
    }
    write_pos = (dma_pos_main() + 512) % buf_frames;
    sil_start = write_pos;
    sil_dirty = 0;                /* the ring was made silence above */
    sb_on = 1;
    sb_fixed_lead = getenv("UTSNDOLD") != NULL;
    g_audio_mid_ms = sb_fixed_lead ? 0 : sb_lead * 1000 / rate / 2;   /* half the queue */
    return 1;
}

static void sb_shutdown(void) {
    if (!sb_on) return;
    g_audio_mid_ms = 0;
    if (sb_16bit) { dsp_write(0xD5); dsp_write(0xD9); dsp_write(0xD5); }
    else { dsp_write(0xD0); dsp_write(0xDA); dsp_write(0xD0); dsp_write(0xD3); }
    dsp_reset();
    if (!sb_16bit) outportb(0x0A, 4 | dma_ch);
    else outportb(0xD4, 4 | (dma_ch - 4));
    if (sb_irq_installed) {
        int vec = sb_irq < 8 ? 8 + sb_irq : 0x70 + sb_irq - 8;
        if (sb_pic_was_masked) {
            if (sb_irq < 8) outportb(0x21, inportb(0x21) | (1 << sb_irq));
            else outportb(0xA1, inportb(0xA1) | (1 << (sb_irq - 8)));
        }
        _go32_dpmi_set_protected_mode_interrupt_vector(vec, &old_sb);
        _go32_dpmi_free_iret_wrapper(&new_sb);
        sb_irq_installed = 0;
    }
    __dpmi_free_dos_memory(dos_sel);
    sb_on = 0;
}

/* how many frames should be mixed now: keep `lead` frames ahead of the play cursor */
int plat_audio_needed(void) {
    uint32_t play, ahead;
    int lead = sb_lead;          /* ~166 ms */
    uclock_t now;
    int drained;
    if (!sb_on) return 0;
    play = dma_pos_main();
    ahead = (write_pos + buf_frames - play) % buf_frames;
    now = uclock();
    /* adaptive lead: while the drawing is slow (main.c: the previous frame took longer than half the queue and
     * loaded nothing) and at least two gaps between calls in this 3 s window and the one before were not covered by the base
     * lead (one stall such as a load does not count), 1.25 times the longest of those
     * windows' gaps, so that the queue lasts until the next call; at most half the ring.  Otherwise sb_lead, as
     * before, so that at normal frame rates the card gets exactly the same sound.  Sound effects come that much
     * later only while the game is slow anyway. */
    if (!g_audio_slow || sb_fixed_lead) {
        gap_max = gap_prev_max = 0;          /* loads and normal frames do not count */
        gap_long = gap_prev_long = 0;
        gap_t0 = now;
    } else if (needed_last) {
        uclock_t gap = now - needed_last, m;
        long want;
        if (now - gap_t0 >= 3 * (uclock_t)UCLOCKS_PER_SEC) {
            gap_t0 = now;
            gap_prev_max = gap_max; gap_prev_long = gap_long;
            gap_max = 0; gap_long = 0;
        }
        if (gap > gap_max) gap_max = gap;
        if (gap * 5 / 4 * (uclock_t)g_plat.rate >= (uclock_t)sb_lead * UCLOCKS_PER_SEC) gap_long++;
        if (gap_long + gap_prev_long >= 2) {
            m = gap_max > gap_prev_max ? gap_max : gap_prev_max;
            want = (long)(m * 5 / 4 * (uclock_t)g_plat.rate / UCLOCKS_PER_SEC);
            if (want > buf_frames / 2 - 256) want = buf_frames / 2 - 256;
            if (want > lead) lead = (int)want;
        }
    }
    /* longer since the last call than the queue lasted: it ran dry (on a long stall the position
     * test alone can alias) */
    drained = needed_last && (now - needed_last) * (uclock_t)g_plat.rate >= (uclock_t)prev_lead * UCLOCKS_PER_SEC;
    needed_last = now;
    needed_calls++;
    if (ahead > (uint32_t)(prev_lead > lead ? prev_lead : lead) + 1024 || drained) {
        /* we fell behind (write cursor got lapped): restart just ahead of the play cursor */
        sil_dirty = (uint32_t)buf_frames;     /* (first: the written stretches are not one any more) */
        write_pos = (play + 64) % buf_frames;
        ahead = 64;
        sb_drains++;
    }
    prev_lead = lead;
    cur_lead = lead;
    if (ahead >= (uint32_t)lead) return 0;
    return lead - (int)ahead;
}

const char *g_audio_log;               /* debug: file for everything handed to the card */
static int16_t *alog;
static size_t alog_n, alog_cap;
static uint32_t *alog_fr;              /* [2 * 20000], made with the log (160 KB an 8 MB PC needs for its caches) */
static int alog_fn;
static void alog_add(const int16_t *buf, int samples) {
    if (!g_audio_log) return;
    if (alog_n + (size_t)samples > alog_cap) {
        size_t nc = alog_cap ? alog_cap * 2 : 1 << 20;
        int16_t *p;
        while (nc < alog_n + (size_t)samples) nc *= 2;
        p = (int16_t *)realloc(alog, nc * sizeof(int16_t));
        if (!p) { g_audio_log = NULL; return; }
        alog = p;
        alog_cap = nc;
    }
    memcpy(alog + alog_n, buf, (size_t)samples * sizeof(int16_t));
    alog_n += (size_t)samples;
    if (!alog_fr && !(alog_fr = (uint32_t *)calloc(2 * 20000, sizeof(uint32_t)))) { g_audio_log = NULL; return; }
    if (alog_fn < 20000) {
        alog_fr[2 * alog_fn] = (uint32_t)alog_n;        /* samples so far, game frame */
        alog_fr[2 * alog_fn + 1] = g_frame;
        alog_fn++;
    }
}
static void alog_write(void) {
    FILE *f;
    if (!g_audio_log || !alog_n) return;
    f = fopen(g_audio_log, "wb");
    if (!f) return;
    fwrite(alog, sizeof(int16_t), alog_n, f);
    fclose(f);
    {
        char p2[300];
        size_t l = strlen(g_audio_log);
        strcpy(p2, g_audio_log);
        if (l > 3) strcpy(p2 + l - 3, "FRM");
        f = fopen(p2, "wb");
        if (f) { fwrite(alog_fr, sizeof(uint32_t), 2 * (size_t)alog_fn, f); fclose(f); }
    }
}
void plat_audio_submit(const int16_t *buf, int frames) {
    int i;
    if (!sb_on) return;
    alog_add(buf, frames * (sb_16bit ? 2 : 1));
    in_submit = 1;
    while (frames > 0) {
        int n = buf_frames - (int)write_pos;
        if (n > frames) n = frames;
        if (!sb_16bit && n > (int)sizeof outtmp) n = (int)sizeof outtmp;
        if (sb_16bit) {
            dosmemput(buf, n * 4, dma_phys + write_pos * 4);
            buf += n * 2;
        } else {
            for (i = 0; i < n; i++) outtmp[i] = (uint8_t)((buf[i] >> 8) + 128);
            dosmemput(outtmp, n, dma_phys + write_pos);
            buf += n;
        }
        write_pos = (write_pos + n) % buf_frames;
        sil_dirty += (uint32_t)n;
        frames -= n;
    }
    in_submit = 0;
}

/* test hook: SET UTSTALL=frame:ms makes that frame stall for ms milliseconds without feeding
 * the card (like a slow room load), then writes the DMA ring as it is, preceded by the play and
 * write positions, to RINGDUMP.BIN (the card must be playing silence by then) */
static void ring_stall_test(void) {
    static int frame = -2, ms;
    uclock_t t0;
    FILE *f;
    if (frame == -2) {
        const char *e = getenv("UTSTALL"), *c = e ? strchr(e, ':') : NULL;
        frame = -1;
        if (e && c) { frame = atoi(e); ms = atoi(c + 1); }
    }
    if (frame < 0 || (int)g_frame < frame || !sb_on) return;
    frame = -1;                    /* once, at the first frame shown from then on */
    t0 = uclock();
    while (uclock() - t0 < (uclock_t)ms * UCLOCKS_PER_SEC / 1000) ;
    f = fopen("RINGDUMP.BIN", "wb");
    if (f) {
        uint32_t hdr[4], bytes = (uint32_t)buf_frames * frame_bytes, o;
        uint8_t tmp[1024];
        hdr[0] = dma_pos_main(); hdr[1] = write_pos; hdr[2] = (uint32_t)buf_frames; hdr[3] = (uint32_t)frame_bytes;
        fwrite(hdr, sizeof hdr, 1, f);
        for (o = 0; o < bytes; o += sizeof tmp) {
            uint32_t k = bytes - o < sizeof tmp ? bytes - o : sizeof tmp;
            dosmemget(dma_phys + o, k, tmp);
            fwrite(tmp, 1, k, f);
        }
        fclose(f);
    }
}

/* free PHYSICAL memory.  _go32_dpmi_remaining_physical_memory() reports it only until it runs
 * out: then it falls back to the largest free block, which with CWSDPMI's swap file is ~130 MB,
 * and the caches were sized for a big machine on a 4-6 MB PC.  The DPMI free-pages count stays
 * physical (measured in DOSBox at 4 MB). */
unsigned long plat_mem_free(void) {
    __dpmi_free_mem_info i;
    if (__dpmi_get_free_memory_information(&i) == 0 && i.total_number_of_free_pages != 0xFFFFFFFFul)
        return i.total_number_of_free_pages * 4096ul;
    return _go32_dpmi_remaining_physical_memory();
}

/* sound on/off and sample rate at runtime (settings menu) */
void audio_set_output(int rate, int stereo);
int plat_set_sound(int on) {
    if (on && !sb_on) {
        g_plat.nosound = 0;
        if (sb_init()) audio_set_output(g_plat.rate, plat_audio_stereo());
        else g_plat.nosound = 1;
    } else if (!on && sb_on) {
        sb_shutdown();
        g_plat.nosound = 1;
    }
    return sb_on;
}
int plat_sound_active(void) { return sb_on; }
int plat_set_rate(int rate) {
    g_plat.rate = rate;
    if (sb_on) {
        sb_shutdown();
        if (!sb_init()) g_plat.nosound = 1;
    }
    audio_set_output(g_plat.rate, plat_audio_stereo());
    return g_plat.rate;
}

/* debug: report DMA progress */
void plat_audio_debug(void) {
    {
        static unsigned long vb, vs, vf;
        printf("video: %lu bytes, %lu ring spans, %lu full in 30 frames\n", g_st_vbytes - vb, g_st_vspans - vs, g_st_vfull - vf);
        vb = g_st_vbytes; vs = g_st_vspans; vf = g_st_vfull;
    }
    if (sb_on) printf("SB DSP %d.%02d %s, port %X irq %d dma %d, rate %d, dma pos %u, ring %d, lead %d, ran dry %lu\n",
                      sb_ver >> 8, sb_ver & 255, sb_16bit ? "16-bit stereo" : "8-bit mono", sb_base, sb_irq, dma_ch, g_plat.rate,
                      (unsigned)dma_pos_main(), buf_frames, cur_lead, sb_drains);
    else printf("no sound\n");
}

/* ------------------------------------------------------------- init */
static int inited;
int plat_init(void) {
    int ok = 0;
    extern int g_lores_all;
    /* (the copy of the shown page: made by the modes that use it - mode Y's ring keeps its own: 75 KB an 8 MB PC can
     * give its caches) */
    if (g_plat.video != VIDEO_MODEY || !g_ring_opt) ensure_shadow(0, 320 * 240);
    if (!plat_is_vga()) g_plat.video = VIDEO_EGA;   /* an EGA card: the EGA mode, whatever the settings say */
    if (VIDEO_IS200(g_plat.video)) set_mode(g_plat.video);
    else if (g_plat.video == VIDEO_SVGA640) ok = vesa_init(640, 480);
    else if (g_plat.video == VIDEO_SVGA320) ok = vesa_init(320, 240);
    else if (g_plat.video == VIDEO_VGA16) ok = set_mode(VIDEO_VGA16);
    if (vid_mode == VID_NONE && !ok) modex_init();
    w200_sync();
    if (scr_w == 320) g_lores_all = 1;
    measure_vram();
    plat_set_vsync(g_plat.vsync);
    /* vsync wanted and the mode picked automatically (the "320x200" choice, or SVGA 320x240 for the
     * 386/486 profiles): a VESA mode that cannot flip pages (no room for two, or a BIOS that will not
     * move the display start) gives way to mode Y / mode X, which always can - the same picture */
    if ((g_plat.video == VIDEO_V200 || g_plat.video_auto) && g_plat.vsync && !flipping && vid_mode == VID_VESA && scr_w == 320)
        plat_set_video(scr_h == 200 ? VIDEO_MODEY : VIDEO_VGA);
    kb_install();
    if (!g_plat.nosound && !sb_init()) {
        fprintf(stderr, "Sound Blaster not found - no sound\n");
        g_plat.nosound = 1;
    }
    inited = 1;
    return 1;
}
void plat_shutdown(void) {
    alog_write();
    if (!inited) return;
    inited = 0;
    flowey_low_leave();
    sb_shutdown();
    kb_remove();
    text_mode();
}
void plat_last_frame_rgb(const uint8_t *fb, int w, int h, uint8_t *out) {
    int i;
    /* the 16-colour modes: the picture as the card shows it (EGA: the 200 rows; VGA 640x480: 640-wide frames - a
     * 320-wide one is doubled on the screen, so its dump keeps the game's colours) */
    if (ega_cell && ((vid_mode == VID_EGA && w == 320 && h == 200) || (vid_mode == VID_VGA16 && w == 640 && h == 480))) {
        for (i = 0; i < h; i++) ega_rgb_row(fb + i * w, i, w, out + i * w * 3);
        return;
    }
    {
        extern const uint8_t *gfx_pal_now(void);
        const uint8_t *pal = gfx_pal_now();
        for (i = 0; i < w * h; i++) {
            out[i * 3] = pal[fb[i] * 3];
            out[i * 3 + 1] = pal[fb[i] * 3 + 1];
            out[i * 3 + 2] = pal[fb[i] * 3 + 2];
        }
    }
}
