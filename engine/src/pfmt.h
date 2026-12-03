/* pfmt.h: printf-style formatting and strtod without floating point arithmetic (pfmt.c) */
#ifndef PFMT_H
#define PFMT_H
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

int pf_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int pf_vsprintf(char *buf, const char *fmt, va_list ap);
int pf_snprintf(char *buf, size_t n, const char *fmt, ...) __attribute__((__format__(__printf__, 3, 4)));
int pf_sprintf(char *buf, const char *fmt, ...) __attribute__((__format__(__printf__, 2, 3)));
int pf_vfprintf(FILE *f, const char *fmt, va_list ap);
int pf_fprintf(FILE *f, const char *fmt, ...) __attribute__((__format__(__printf__, 2, 3)));
int pf_vprintf(const char *fmt, va_list ap);
int pf_printf(const char *fmt, ...) __attribute__((__format__(__printf__, 1, 2)));
int pf_vcbprintf(void (*fn)(void *ctx, const char *s, size_t n), void *ctx, const char *fmt, va_list ap);
double pf_strtod(const char *s, char **end);
double pf_atof(const char *s);
#endif
