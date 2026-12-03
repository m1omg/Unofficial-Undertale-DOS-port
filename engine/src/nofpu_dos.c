/* nofpu_dos.c: the parts of DJGPP's start-up and C library that UTNOFPU.EXE replaces, so that
 * the program neither contains nor runs a 387 instruction.
 *
 *  - _npxsetup: the library's version looks for a co-processor (387 instructions), asks the
 *    DPMI host for emulation and tries to load EMU387.DXE when there is none.  This program
 *    does all arithmetic in integer code (softfp.c, softfp_386.S), so start-up has nothing to
 *    set up.
 *  - _control87, _clear87, _status87, _fpreset: called by the library's exception code; no-ops.
 *  - _doprnt: every printf of the C library ends here; it goes to pfmt.c (the library's own
 *    version formats floating point with 387 code).
 *  - uclock: the library's version has a branch for Windows NT that scales the Pentium's time
 *    stamp counter with 387 code.  The version here is the method the library uses everywhere
 *    else: the BIOS tick count and the 8254 timer's counter (1193180 Hz).
 *  - _doscan, _doscan_low: the library's scanf (387 code, and it pulls in strtod); nothing in
 *    the program reads with scanf.
 */
#if defined(__DJGPP__) && defined(UT_NOFPU)
#include <stdio.h>
#include <stdarg.h>
#include <libc/file.h>
#include <libc/bss.h>
#include <errno.h>
#include <time.h>
#include <pc.h>
#include <go32.h>
#include <dpmi.h>
#include <sys/farptr.h>
#include "pfmt.h"

int _8087 = 0;
/* crt0.o refers to this only to bring the library's _npxsetup into the program */
int __emu387_load_hook = 0;
void _npxsetup(char *argv0) { (void)argv0; }
unsigned int _control87(unsigned int newcw, unsigned int mask) { (void)newcw; (void)mask; return 0x033F; }
unsigned int _clear87(void) { return 0; }
unsigned int _status87(void) { return 0; }
void _fpreset(void) { }

static int uclock_bss = -1;
uclock_t uclock(void) {
    static uclock_t base;
    static unsigned long last_tics;
    unsigned char lsb, msb;
    unsigned long tics, otics;
    uclock_t rv;
    _farsetsel(_dos_ds);
    if (uclock_bss != __bss_count) {
        /* first call: timer 0 to mode 2 (it then counts down by one), and wait for the BIOS tick
         * so that the tick count and the counter start in step */
        int e = errno;
        outportb(0x43, 0x34);
        outportb(0x40, 0xff);
        outportb(0x40, 0xff);
        base = 0;
        last_tics = 0;
        uclock_bss = __bss_count;
        otics = _farnspeekl(0x46c);
        do {
            errno = 0;
            __dpmi_yield();
        } while (errno == 0 && otics == _farnspeekl(0x46c));
        errno = e;
    }
    do {
        otics = _farnspeekl(0x46c);
        outportb(0x43, 0x00);
        lsb = inportb(0x40);
        msb = inportb(0x40);
        tics = _farnspeekl(0x46c);
    } while (otics != tics);
    msb ^= 0xff;
    lsb ^= 0xff;
    rv = ((uclock_t)tics << 16) | ((unsigned)msb << 8) | lsb;
    if (base == 0) base = rv;
    if (last_tics > tics) base -= 0x1800b00000LL;       /* midnight: the tick count started again */
    last_tics = tics;
    return rv - base;
}

static void put_file(void *ctx, const char *s, size_t n) {
    FILE *f = (FILE *)ctx;
    while (n--) __putc(*s++, f);
}
int _doprnt(const char *fmt, va_list args, FILE *f) { return pf_vcbprintf(put_file, f, fmt, args); }
/* conio.o (the text mode set-up screen uses its screen functions) also holds cscanf, which
 * would bring in the library's scanf, strtod and strtold: not used, cut off here */
int _doscan_low(FILE *f, int (*get)(FILE *), int (*unget)(int, FILE *), const char *fmt, va_list args) {
    (void)f; (void)get; (void)unget; (void)fmt; (void)args;
    return -1;
}
int _doscan(FILE *f, const char *fmt, va_list args) { (void)f; (void)fmt; (void)args; return -1; }
#else
typedef int nofpu_dos_unused;
#endif
