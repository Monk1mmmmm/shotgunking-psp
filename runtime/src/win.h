/* Single game window: screen surface + optional overlay; presentation via platform layer. */
#ifndef WIN_H
#define WIN_H
#include "gfx.h"

typedef struct Window {
    char name[128];
    Surface *screen, *overlay;
    int overlay_key, bgcol;
    double scale, flash;
    int win_w, win_h;
    int created;
    int pan_x, pan_y;   /* PSP: top-left of the 480x272 window shown from a larger 2x buffer (buffer px) */
} Window;

extern Surface *g_screen;  /* current screen (window's or 1x1 default) */
void win_init(void);
int  win_create(const char *title, int w, int h, double scale);
Window *win_get(void);
Surface *win_screen(void);
void win_resize_screen(int w, int h);
/* PSP view switch: screen w x h (2x buffer if WIN_HIRES_BIG or board size), overlay resized to 2w x 2h */
extern int WIN_HIRES_BIG;
void win_set_view(int w, int h);
/* PSP: the 480x272 window of the screen's 2x buffer at the current pan, copied to dst (stride 512);
   also the overlay's window (key colour where absent) if odst. Returns 0 if the buffer fits as is. */
int win_pan_window(uint8_t *dst, uint8_t *odst);
void win_present(void);
/* compose window to RGB888 at screen resolution (overlay downsampled nearest), applies flash */
void win_compose_rgb(uint8_t *rgb);
extern int WIN_PSP, WIN_PSP_NEAREST;  /* present as PSP 480x272 (sharp-bilinear + 1:1 overlay) */
void win_compose_size(int *w, int *h);
void win_compose_rgb_at(uint8_t *rgb, int w, int h);

/* platform hooks */
void plat_present(Window *w);
#endif
