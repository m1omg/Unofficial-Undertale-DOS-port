/* datacheck.h - "Check the game files": the five data files against the verified set (sizes and CRC-32) */
#ifndef DATACHECK_H
#define DATACHECK_H
#include <stdint.h>

enum { DC_NFILES = 5 };
enum { DC_OK, DC_MISSING, DC_SIZE, DC_CRC, DC_READ, DC_CANCEL, DC_NOMEM };

typedef struct { const char *name; uint32_t size, crc; } DataRef;
extern const DataRef g_dataref[DC_NFILES];

/* called after each block read; a non-zero return cancels the check */
typedef int (*DcProgress)(int file, uint32_t done, uint32_t total, void *ctx);

/* checks g_dataref[file] in dir (ending in a slash, or empty); one of DC_* */
int datacheck_file(const char *dir, int file, DcProgress progress, void *ctx);
const char *datacheck_word(int result);     /* "OK", "MISSING", ... */
const char *datacheck_why(int result);      /* a line for the player */

/* -checkdata: checks the five files in dir, prints the results; returns the number of files not as installed */
int datacheck_cli(const char *dir);

#endif
