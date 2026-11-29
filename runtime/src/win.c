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
    if (GFX_HIRES) surf_enable_hires(s);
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
    if (old->hpx) surf_enable_hires(old);
    if (ST->target == old) gfx_set_target(old);
}

/* ---- PSP presentation: 480x272, game image sharp-bilinear (2x nearest -> bilinear 0.75), overlay 1:1 ---- */
int WIN_PSP, WIN_PSP_NEAREST;
#define PSP_W 480
#define PSP_H 272

typedef struct { int s0, s1, t; } Tap;   /* src indices, weight of s1 in 0..256 */
static void taps(Tap *tp, int out, int src)
{
    for (int i = 0; i < out; i++) {
        double u = (i + 0.5) * (2.0 * src) / out - 0.5;   /* position in the 2x-nearest image */
        if (u < 0) u = 0;
        int i0 = (int)u, i1 = i0 + 1 < 2 * src ? i0 + 1 : i0;
        tp[i].s0 = i0 >> 1; tp[i].s1 = i1 >> 1; tp[i].t = (int)((u - i0) * 256 + 0.5);
        if (WIN_PSP_NEAREST) { tp[i].s0 = tp[i].s1 = i * src / out; tp[i].t = 0; }
    }
}

static void compose_psp(uint8_t *rgb)
{
    Surface *s = g_win.screen, *o = g_win.overlay;
    int W = PSP_W, H = s->h * PSP_W / s->w;          /* 16:9 -> 480x270 */
    if (H > PSP_H) H = PSP_H;
    int oy0 = (PSP_H - H) / 2;
    static Tap tx[PSP_W], ty[PSP_H];
    taps(tx, W, s->w); taps(ty, H, s->h);
    uint32_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = PAL_RGB[DISP_PAL[i]];
    memset(rgb, 0, (size_t)PSP_W * PSP_H * 3);
    if (s->hpx && s->hw == W) {          /* hi-res render path: already 480x270 */
        H = s->hh; oy0 = (PSP_H - H) / 2;
        for (int y = 0; y < H; y++) {
            const uint8_t *srow = s->hpx + (size_t)y * s->hw;
            const uint8_t *orow = o ? o->px + (size_t)(y * o->h / H) * o->w : NULL;
            uint8_t *p = rgb + (size_t)(y + oy0) * PSP_W * 3;
            for (int x = 0; x < W; x++, p += 3) {
                uint8_t c = srow[x];
                if (orow) { uint8_t oc = orow[x * o->w / W]; if (oc != g_win.overlay_key) c = oc; }
                uint32_t v = lut[c];
                p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
            }
        }
        H = 0;   /* skip the scaler below */
    }
    for (int y = 0; y < H; y++) {
        const uint8_t *r0 = s->px + (size_t)ty[y].s0 * s->w, *r1 = s->px + (size_t)ty[y].s1 * s->w;
        int wy = ty[y].t;
        const uint8_t *orow = o ? o->px + (size_t)(y * o->h / H) * o->w : NULL;
        uint8_t *p = rgb + (size_t)(y + oy0) * PSP_W * 3;
        for (int x = 0; x < W; x++, p += 3) {
            if (orow) {
                uint8_t oc = orow[x * o->w / W];
                if (oc != g_win.overlay_key) { uint32_t v = lut[oc]; p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v; continue; }
            }
            int wx = tx[x].t;
            uint32_t a = lut[r0[tx[x].s0]], b = lut[r0[tx[x].s1]], c = lut[r1[tx[x].s0]], d = lut[r1[tx[x].s1]];
            for (int k = 0; k < 3; k++) {
                int sh = 16 - 8 * k;
                int top = ((a >> sh) & 255) * (256 - wx) + ((b >> sh) & 255) * wx;
                int bot = ((c >> sh) & 255) * (256 - wx) + ((d >> sh) & 255) * wx;
                p[k] = (uint8_t)((top * (256 - wy) + bot * wy + (1 << 15)) >> 16);
            }
        }
    }
    if (g_win.flash > 0) {
        double k = 1 + g_win.flash;
        for (size_t i = 0; i < (size_t)PSP_W * PSP_H * 3; i++) { double v = rgb[i] * k; rgb[i] = v > 255 ? 255 : (uint8_t)v; }
    }
}

/* output size: PSP 480x272, or the overlay's if it is larger (hdtext = 2x), else the screen's */
void win_compose_size(int *w, int *h)
{
    if (WIN_PSP) { *w = PSP_W; *h = PSP_H; return; }
    Surface *s = g_win.screen, *o = g_win.overlay;
    *w = s->w; *h = s->h;
    if (o && o->w > s->w && o->h > s->h) { *w = o->w; *h = o->h; }
}

/* screen + overlay (key = transparent) at W x H, nearest; then flash */
void win_compose_rgb_at(uint8_t *rgb, int W, int H)
{
    if (WIN_PSP) { compose_psp(rgb); return; }
    Surface *s = g_win.screen, *o = g_win.overlay;
    uint32_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = PAL_RGB[DISP_PAL[i]];
    for (int y = 0; y < H; y++) {
        const uint8_t *srow = s->px + (size_t)(y * s->h / H) * s->w;
        const uint8_t *orow = o ? o->px + (size_t)(y * o->h / H) * o->w : NULL;
        for (int x = 0; x < W; x++) {
            uint8_t c = srow[x * s->w / W];
            if (orow) { uint8_t oc = orow[x * o->w / W]; if (oc != g_win.overlay_key) c = oc; }
            uint32_t v = lut[c];
            uint8_t *p = rgb + ((size_t)y * W + x) * 3;
            p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
        }
    }
    if (g_win.flash > 0) {
        double k = 1 + g_win.flash;
        for (size_t i = 0; i < (size_t)W * H * 3; i++) { double v = rgb[i] * k; rgb[i] = v > 255 ? 255 : (uint8_t)v; }
    }
}

void win_compose_rgb(uint8_t *rgb) { win_compose_rgb_at(rgb, g_win.screen->w, g_win.screen->h); }

void win_present(void) { plat_present(&g_win); }
