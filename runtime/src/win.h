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
} Window;

extern Surface *g_screen;  /* current screen (window's or 1x1 default) */
void win_init(void);
int  win_create(const char *title, int w, int h, double scale);
Window *win_get(void);
Surface *win_screen(void);
void win_resize_screen(int w, int h);
void win_present(void);
/* compose window to RGB888 at screen resolution (overlay downsampled nearest), applies flash */
void win_compose_rgb(uint8_t *rgb);
extern int WIN_PSP, WIN_PSP_NEAREST;  /* present as PSP 480x272 (sharp-bilinear + 1:1 overlay) */
void win_compose_size(int *w, int *h);
void win_compose_rgb_at(uint8_t *rgb, int w, int h);

/* platform hooks */
void plat_present(Window *w);
#endif
