#ifndef PLAT_H
#define PLAT_H
#include <stdint.h>

typedef struct PlatOpts {
    int headless;       /* no window (SDL build only) */
    int nosound;
    int rate;           /* audio rate */
    int vga;            /* (old) force VGA */
    int video;          /* VIDEO_* */
    int vsync;
    int sb_port, sb_irq, sb_dma, sb_hdma;
    int scale;          /* SDL window scale */
    int nolfb;          /* DOS: never use the VESA linear frame buffer */
    int video_auto;     /* the mode was picked automatically (DOS: with vsync, a VESA 320-wide mode that
                         * cannot flip pages gives way to mode X / mode Y) */
} PlatOpts;
extern PlatOpts g_plat;
enum { VIDEO_AUTO = 0, VIDEO_VGA = 1, VIDEO_SVGA640 = 2, VIDEO_SVGA320 = 3,
       /* 320x200, 200 of the frame's 240 rows (win200.c): the best one for the card, or mode 13h, unchained
        * mode 13h ("mode Y", page flipping), a VESA 320x200 mode */
       VIDEO_V200 = 4, VIDEO_13H = 5, VIDEO_MODEY = 6, VIDEO_VESA200 = 7,
       /* EGA 320x200 in 16 colours (BIOS mode 0Dh, ega.c): 200 of the 240 rows as the modes above */
       VIDEO_EGA = 8,
       /* VGA 640x480 in 16 colours (BIOS mode 12h): the EGA colours and pattern at 640x480, one page */
       VIDEO_VGA16 = 9, VIDEO_NMODES = 10 };
#define VIDEO_IS200(v) (((v) >= VIDEO_V200 && (v) <= VIDEO_VESA200) || (v) == VIDEO_EGA)
void plat_set_vsync(int on);
/* in-game settings menu (F1) */
int plat_menu_requested(void);       /* F1 was pressed since the last call (the game never sees it) */
int plat_video_mode(void);
int plat_video_chosen(void);          /* the mode chosen: plat_video_mode, but the mode before sharp battle text's 640x480 */           /* VIDEO_* actually in use (VIDEO_AUTO: not selectable here) */
int plat_video_available(int video);
int plat_set_video(int video);       /* switch now; returns 0 if it fell back to VGA */
int plat_output_width(void);         /* 320 or 640 */
int plat_set_sound(int on);          /* returns the new state */
int plat_sound_active(void);         /* a sound device is playing */
int plat_set_rate(int rate);         /* returns the rate in use */

int plat_init(void);
void plat_shutdown(void);
int plat_palfade_ok(void);        /* the screen shows the 256 colours of plat_set_palette (gfx.c: -lite fades by it) */
void plat_set_palette(const uint8_t *pal768);
void plat_present(const uint8_t *fb, int w, int h, int flowey_low);
void plat_poll(void);
int plat_key(int vk);
const uint8_t *plat_keys(void);   /* the 256 key states plat_key reads (input_frame's word-at-a-time pass) */
int plat_quit_requested(void);
uint32_t plat_time_ms(void);
void plat_idle(void);
void plat_rig_prof(int on);   /* test (-rigprof): the PCem rig's sampling profiler on/off (port 0x502) */
int plat_audio_needed(void);
void plat_audio_submit(const int16_t *buf, int frames);
uint32_t plat_seed(void);
const char *plat_name(void);
int plat_audio_stereo(void);
#endif
