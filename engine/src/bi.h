/* helpers for builtin function implementations */
#ifndef BI_H
#define BI_H
#include "gm.h"

typedef struct BiEntry { const char *name; BuiltinFn fn; } BiEntry;

#define BI(name) static void f_##name(RValue *ret, int argc, RValue *a)
#define REG(name) { #name, f_##name }

static inline double AN(int argc, RValue *a, int i) { return i < argc ? rv_num(&a[i]) : 0; }
static inline int AI(int argc, RValue *a, int i) {
    SELFCHECK(!(i < argc && a[i].type == VT_REAL) || dbl_trunc(&a[i].r) == (int)a[i].r, "AI");
    return i < argc && a[i].type == VT_REAL ? dbl_trunc(&a[i].r) : 0;      /* (int)value, 0 for a string */
}
static inline const char *AS(int argc, RValue *a, int i) { return i < argc ? rv_cstr(&a[i]) : ""; }
static inline int AISSTR(int argc, RValue *a, int i) { return i < argc && a[i].type == VT_STR; }

#define UNUSED (void)argc; (void)a; (void)ret

extern int g_relative;  /* D&D relative flag */
#endif
