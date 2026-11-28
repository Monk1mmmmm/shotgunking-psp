#include "win.h"
#include "surf.h"
#include <stdio.h>
#include <string.h>

Surface *g_screen;
static Window g_win;

void win_init(void)
{
    static Surface *def;
    def = surf_new(1, 1);
    snprintf(def->name, sizeof def->name, "_default");
    g_screen = def;
    g_win.screen = def;
    g_win.bgcol = -1;
    g_win.scale = 1;
    gfx_init(def);
}

Window *win_get(void) { return &g_win; }
Surface *win_screen(void) { return g_screen; }

int win_create(const char *title, int w, int h, double scale)
{
    char nm[160];
    snprintf(g_win.name, sizeof g_win.name, "%s", title);
    snprintf(nm, sizeof nm, "%s_screen", title);
    Surface *s = surf_create(nm, w, h);
    if (!s) return 0;
    s->protect = 1;
    g_win.screen = g_screen = s;
    g_win.scale = scale;
    g_win.win_w = (int)(w * scale);
    g_win.win_h = (int)(h * scale);
    g_win.created = 1;
    for (int i = 0; i < 256; i++) DISP_PAL[i] = (uint8_t)i;
    gfx_set_target(s);
    return 1;
}

void win_resize_screen(int w, int h)
{
    Surface *old = g_win.screen;
    if (!old || w <= 0 || h <= 0) return;
    Surface *n = surf_new(w, h);
    for (int y = 0; y < h && y < old->h; y++)
        memcpy(n->px + y * w, old->px + y * old->w, (size_t)(w < old->w ? w : old->w));
    /* swap buffers in place so the registered Surface keeps its identity */
    uint8_t *t = old->px;
    old->px = n->px; old->w = w; old->h = h;
    n->px = t;
    surf_free(n);
    if (ST->target == old) gfx_set_target(old);
}

void win_compose_rgb(uint8_t *rgb)
{
    Surface *s = g_win.screen;
    gfx_to_rgb(s, rgb);
    Surface *o = g_win.overlay;
    if (o) {
        uint32_t lut[256];
        for (int i = 0; i < 256; i++) lut[i] = PAL_RGB[DISP_PAL[i]];
        for (int y = 0; y < s->h; y++)
            for (int x = 0; x < s->w; x++) {
                /* overlay may be larger (hdtext 2x): sample its top-left subpixel; real engine blends at full res */
                int ox = x * o->w / s->w, oy = y * o->h / s->h;
                uint8_t c = o->px[oy * o->w + ox];
                if (c == g_win.overlay_key) continue;
                uint32_t v = lut[c];
                uint8_t *p = rgb + (y * s->w + x) * 3;
                p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
            }
    }
    if (g_win.flash > 0) {
        double k = 1 + g_win.flash;
        for (int i = 0; i < s->w * s->h * 3; i++) { double v = rgb[i] * k; rgb[i] = v > 255 ? 255 : (uint8_t)v; }
    }
}

void win_present(void) { plat_present(&g_win); }
