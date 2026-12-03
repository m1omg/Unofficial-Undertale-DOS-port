/* ega.h: the picture of the EGA mode (320x200 in 16 colours, BIOS mode 0Dh) - see ega.c */
#ifndef EGA_H
#define EGA_H
#include <stdint.h>

extern const uint8_t ega_rgb[16][3];     /* the 16 EGA colours of the 200-line modes (the CGA set, with brown) */
extern uint8_t ega_out[16][3];           /* the 16 colours the tables map to: ega_rgb, or VGA 640x480's own (pal16) */
extern uint8_t (*ega_cell)[256];         /* [((y & 3) << 2) | (x & 3)][palette index] -> colour 0-15 */
extern uint32_t (*ega_tab)[8][256];      /* [pattern row][bit k of a byte][index]: the pixel's bit in each plane's byte */
extern uint32_t (*ega_tab2)[4][256];     /* [pattern row][pixel j of 4][index]: its two screen pixels' bits */
extern int ega_ax, ega_ay;               /* ega_rgb_row: screen pixel (x, y) takes the pattern cell of (x + ax, y + ay) */

int ega_build(const uint8_t *pal768);    /* the tables for the game's palette in the EGA colours (again only when it
                                          * changed); 0: no memory */
/* VGA 640x480 in 16 colours: its own 16 colours for the frame shown (w x h palette indices); look 1: the periodic
 * dense look (else only when the frame shows worse).  1: they changed - the tables are made for them, the screen must
 * be written again and the DAC loaded from ega_out; 0: kept; -1: no memory */
int pal16_update(const uint8_t *pal768, const uint8_t *fb, int w, int h, int look);
void pal16_reset(void);
static inline int ega_pixel(int idx, int x, int y) { return ega_cell[((y & 3) << 2) | (x & 3)][idx]; }
/* screen row y: the bytes [g0, g1) of each of the four planes (8 pixels a byte, leftmost in bit 7) for the pixels
 * [8 * g0, 8 * g1) of a 320-pixel row of palette indices; p0..p3 point at the row's start in each plane */
void ega_planes(const uint8_t *row, int y, int g0, int g1, uint8_t *p0, uint8_t *p1, uint8_t *p2, uint8_t *p3);
/* the same for a 320-pixel row shown two pixels wide (VGA 640x480 in 16 colours): the output bytes [g0, g1) of screen
 * row y (each byte = 4 source pixels [4 * g0, 4 * g1), each two screen pixels with their own pattern cells) */
void ega_planes_x2(const uint8_t *row, int y, int g0, int g1, uint8_t *p0, uint8_t *p1, uint8_t *p2, uint8_t *p3);
/* screen row y as RGB (the frame dumps, the SDL build): w pixels, 3 bytes each */
void ega_rgb_row(const uint8_t *row, int y, int w, uint8_t *out);
#endif
