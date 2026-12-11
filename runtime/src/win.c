#include "win.h"
#include "host.h"
#include "surf.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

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

/* PSP: only the board-sized screen (240x136) is kept as a 2x buffer; any other screen size (title, menus,
   codex: 320x180, intro: 480x272) is drawn natively and shown 1:1, centred */
int WIN_HIRES_BIG = 1;   /* 320x180 screens: 2x buffer shown through a panned 480x272 window (else 1x, centred) */
static int wants_hires(int w, int h)
{
    return GFX_HIRES && ((w == 240 && h == 136) || (WIN_HIRES_BIG && 2 * w <= 1024 && 2 * h <= 512 && w * h > 240 * 136));
}

int win_create(const char *title, int w, int h, double scale)
{
    char nm[160];
    snprintf(g_win.name, sizeof g_win.name, "%s", title);
    snprintf(nm, sizeof nm, "%s_screen", title);
    Surface *s = surf_create(nm, w, h);
    if (!s) return 0;
    s->protect = 1;
    if (wants_hires(w, h)) surf_enable_hires(s);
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
    if (wants_hires(w, h)) surf_enable_hires(old);
    else if (old->hpx) { free(old->hpx); old->hpx = NULL; old->hw = old->hh = 0; }
    if (ST->target == old) { gfx_half(0, 0, 0); gfx_set_target(old); }
}

void win_set_view(int w, int h)
{
    host_trace_arm("view");
    host_trace("view %dx%d", w, h);
    win_resize_screen(w, h);
    Surface *o = g_win.overlay;
    if (o && (o->w != 2 * w || o->h != 2 * h)) {
        Surface *n = surf_new(2 * w, 2 * h);   /* aligned buffer; swap it in so the overlay keeps its identity */
        uint8_t *t = o->px;
        o->px = n->px; o->w = n->w; o->h = n->h;
        n->px = t; surf_free(n);
        memset(o->px, g_win.overlay_key, (size_t)o->w * o->h);
    }
    g_win.pan_x = g_win.pan_y = 0;
}

int win_pan_window(uint8_t *dst, uint8_t *odst)
{
    Surface *s = g_win.screen, *o = g_win.overlay;
    if (!s->hpx || (s->hw <= 480 && s->hh <= 272)) return 0;
    int px = g_win.pan_x, py = g_win.pan_y;
    if (px > s->hw - 480) px = s->hw - 480;
    if (py > s->hh - 272) py = s->hh - 272;
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    for (int y = 0; y < 272; y++) memcpy(dst + (size_t)y * 512, s->hpx + (size_t)(y + py) * s->hw + px, 480);
    if (odst && o) {
        int ok = o->w == s->hw && o->h == s->hh;
        for (int y = 0; y < 272; y++) {
            if (ok) memcpy(odst + (size_t)y * 512, o->px + (size_t)(y + py) * o->w + px, 480);
            else memset(odst + (size_t)y * 512, g_win.overlay_key, 480);
        }
    }
    return 1;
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
    if (s->hpx && (s->hw > PSP_W || s->hh > PSP_H)) {   /* 2x buffer larger than the screen: panned window */
        static uint8_t win[512 * PSP_H], owin[512 * PSP_H];
        win_pan_window(win, o ? owin : NULL);
        for (int y = 0; y < PSP_H; y++) {
            uint8_t *p = rgb + (size_t)y * PSP_W * 3;
            for (int x = 0; x < PSP_W; x++, p += 3) {
                uint8_t c = win[y * 512 + x];
                if (o && owin[y * 512 + x] != g_win.overlay_key) c = owin[y * 512 + x];
                uint32_t v = lut[c];
                p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
            }
        }
        H = 0;
    } else if (s->hpx && s->hw == W) {          /* hi-res render path: already 480x270 */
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
    } else if (GFX_HIRES && !s->hpx && s->w <= PSP_W && s->h <= PSP_H) {   /* native screen, 1:1 centred */
        int ox = (PSP_W - s->w) / 2, oy = (PSP_H - s->h) / 2;
        uint32_t bg = g_win.bgcol >= 0 ? lut[g_win.bgcol & 255] : 0;
        for (int i = 0; i < PSP_W * PSP_H; i++) { rgb[3 * i] = (uint8_t)(bg >> 16); rgb[3 * i + 1] = (uint8_t)(bg >> 8); rgb[3 * i + 2] = (uint8_t)bg; }
        for (int y = 0; y < s->h; y++) {
            const uint8_t *srow = s->px + (size_t)y * s->w;
            const uint8_t *orow = o ? o->px + (size_t)(y * o->h / s->h) * o->w : NULL;
            uint8_t *p = rgb + ((size_t)(y + oy) * PSP_W + ox) * 3;
            for (int x = 0; x < s->w; x++, p += 3) {
                uint8_t c = srow[x];
                if (orow) { uint8_t oc = orow[x * o->w / s->w]; if (oc != g_win.overlay_key) c = oc; }
                uint32_t v = lut[c];
                p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v;
            }
        }
        H = 0;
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
