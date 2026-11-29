/* Sugar graphics core. Every algorithm follows docs/api/graphics.md (section refs in comments). */
#include "gfx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static DrawState g_state;
static uint8_t g_blend[65536];
DrawState *ST = &g_state;
uint32_t PAL_RGB[256];
int PAL_N;
uint8_t DISP_PAL[256];
int PAL_DARK, PAL_BRIGHT;

/* 1.2 boot palette */
static const uint32_t BOOT_PAL[34] = {
    0x000000, 0x4c006b, 0x1600ff, 0x0000e2, 0x002429, 0x002000, 0x2d0400, 0x830000, 0x8d0000,
    0xea0bff, 0x004bff, 0x00b7ff, 0x00eb52, 0x2cae00, 0xff3a00, 0xff0000, 0xff009e, 0xedc2ff,
    0x07ffff, 0x00ffff, 0x1fff6b, 0xffff00, 0xffaa01, 0xff7690, 0xff84ff, 0xccfcff, 0x84ffff,
    0x83ffff, 0xcdffa3, 0xfffa80, 0xffd8a1, 0xffcdfc, 0xffdbff, 0xffffff};

Surface *surf_new(int w, int h)
{
    Surface *s = calloc(1, sizeof *s);
    s->w = w; s->h = h;
    s->px = calloc((size_t)(w > 0 ? w : 1) * (size_t)(h > 0 ? h : 1), 1);
    return s;
}

void surf_free(Surface *s)
{
    if (!s) return;
    free(s->px);
    free(s->hpx);
    if (s->hi) surf_free(s->hi);
    while (s->ovr) { HiOvr *n = s->ovr->next; surf_free(s->ovr->img); free(s->ovr); s->ovr = n; }
    free(s);
}

int GFX_HIRES;
void surf_enable_hires(Surface *s)
{
    free(s->hpx);
    s->hw = H0(s->w); s->hh = H0(s->h);
    s->hpx = calloc((size_t)s->hw * s->hh, 1);
}

static const HiOvr *find_ovr(const Surface *sh, int x0, int y0, int x1, int y1)
{
    for (const HiOvr *o = sh->ovr; o; o = o->next)
        if (o->x == x0 && o->y == y0 && o->x + o->w == x1 && o->y + o->h == y1) return o;
    return NULL;
}

/* override: whole source rect replaced by a hand-made image; dest covers floor(1.5*x0)..ceil(1.5*(x1+1)) */
static void ovr_blit(const HiOvr *o, int x0, int y0, int x1, int y1, HiMap map, const void *ctx)
{
    Surface *T = ST->target, *I = o->img;
    int hx0 = H0(x0), hx1 = (3 * (x1 + 1) + 1) >> 1, hy0 = H0(y0), hy1 = (3 * (y1 + 1) + 1) >> 1;
    int cx1 = H0(ST->cx1 + 1), cy1 = H0(ST->cy1 + 1);
    if (hx1 > cx1) hx1 = cx1;
    if (hy1 > cy1) hy1 = cy1;
    if (hx0 < H0(ST->cx0)) hx0 = H0(ST->cx0);
    if (hy0 < H0(ST->cy0)) hy0 = H0(ST->cy0);
    /* map the dest span onto the image span: corners of the dest rect -> source rect corners */
    double ax, ay, bx, by;
    map(ctx, x0, y0, &ax, &ay);                 /* source at dest top-left corner */
    map(ctx, x1 + 1, y1 + 1, &bx, &by);         /* source at dest bottom-right corner */
    int dw = ((3 * (x1 + 1) + 1) >> 1) - H0(x0), dh = ((3 * (y1 + 1) + 1) >> 1) - H0(y0);
    for (int hy = hy0; hy < hy1; hy++) {
        double fy = (hy - H0(y0) + 0.5) / dh;    /* 0..1 across the dest rect */
        double sy = ay + (by - ay) * fy;         /* source coordinate (handles flips) */
        int iy = (int)floor((sy - o->y) / o->h * I->h);
        if (iy < 0) iy = 0;
        if (iy >= I->h) iy = I->h - 1;
        uint8_t *row = T->hpx + (size_t)hy * T->hw;
        int ny = (2 * hy) / 3;
        for (int hx = hx0; hx < hx1; hx++) {
            double fx = (hx - H0(x0) + 0.5) / dw;
            double sx = ax + (bx - ax) * fx;
            int ix = (int)floor((sx - o->x) / o->w * I->w);
            if (ix < 0) ix = 0;
            if (ix >= I->w) ix = I->w - 1;
            int c = gfx_sprite_color((2 * hx) / 3, ny, I->px[iy * I->w + ix]);
            if (c < 0) continue;
            row[hx] = ST->blend[(row[hx] << 8) | c];
        }
    }
}

void gfx_hires_blit(int x0, int y0, int x1, int y1, HiMap map, const void *ctx, int srx0, int sry0, int srx1, int sry1)
{
    const HiOvr *o = ST->sheet->ovr ? find_ovr(ST->sheet, srx0, sry0, srx1, sry1) : NULL;
    double t0, t1;
    if (o && map(ctx, x0, y0, &t0, &t1) && map(ctx, x1 + 1, y1 + 1, &t0, &t1)) {   /* not for rotations */
        ovr_blit(o, x0, y0, x1, y1, map, ctx);
        return;
    }
    if (!ST->sheet->hi) return;
    Surface *T = ST->target, *H = ST->sheet->hi;
    int hx0 = H0(x0), hx1 = H0(x1 + 1), hy0 = H0(y0), hy1 = H0(y1 + 1);
    int lx0 = H0(srx0), lx1 = H0(srx1) - 1, ly0 = H0(sry0), ly1 = H0(sry1) - 1;   /* hi src clamp */
    if (lx0 < 0) lx0 = 0;
    if (ly0 < 0) ly0 = 0;
    if (lx1 >= H->w) lx1 = H->w - 1;
    if (ly1 >= H->h) ly1 = H->h - 1;
    for (int hy = hy0; hy < hy1; hy++) {
        double v = (hy + 0.5) / 1.5;
        int ny = (2 * hy) / 3;
        uint8_t *row = T->hpx + (size_t)hy * T->hw;
        for (int hx = hx0; hx < hx1; hx++) {
            double sx, sy;
            if (!map(ctx, (hx + 0.5) / 1.5, v, &sx, &sy)) continue;
            int ix = (int)floor(sx * 1.5), iy = (int)floor(sy * 1.5);
            if (ix < lx0) ix = lx0;
            if (ix > lx1) ix = lx1;
            if (iy < ly0) iy = ly0;
            if (iy > ly1) iy = ly1;
            int c = gfx_sprite_color((2 * hx) / 3, ny, H->px[iy * H->w + ix]);
            if (c < 0) continue;
            row[hx] = ST->blend[(row[hx] << 8) | c];
        }
    }
}

static double oklab_L(uint32_t c)
{
    double r = ((c >> 16) & 255) / 255.0, g = ((c >> 8) & 255) / 255.0, b = (c & 255) / 255.0;
    double l = .4122 * r + .5363 * g + .0515 * b, m = .2119 * r + .6807 * g + .1074 * b,
           s = .0883 * r + .2818 * g + .6303 * b;
    return .2104542553 * cbrt(l) + .7936177850 * cbrt(m) - .0040720468 * cbrt(s);
}

void gfx_set_palette(const uint32_t *rgb, int n)
{
    if (n <= 0) return;
    if (n > 256) n = 256;
    for (int i = 0; i < 256; i++) PAL_RGB[i] = rgb[i % n] | 0xff000000u;
    PAL_N = n;
    double lo = 1e9, hi = -1e9;
    for (int i = 0; i < n; i++) {
        double L = oklab_L(rgb[i]);
        if (L < lo) { lo = L; PAL_DARK = i; }
        if (L > hi) { hi = L; PAL_BRIGHT = i; }
    }
}

void gfx_pal_reset(void)
{
    for (int i = 0; i < 256; i++) { DISP_PAL[i] = (uint8_t)i; ST->drawpal[i] = (uint8_t)i; ST->palt[i] = 0; }
    ST->palt[0] = 1;
}

void gfx_blend_reset(void)
{
    for (int i = 0; i < 65536; i++) ST->blend[i] = (uint8_t)i;
    ST->blend_identity = 1;
}

void gfx_sfillp_reset(void)
{
    for (int i = 0; i < 256; i++) ST->sfillp[i] = (uint32_t)i;
}

void gfx_set_color(int pair)
{
    ST->col1 = (uint8_t)(pair & 0xff);
    ST->col2 = (uint8_t)((pair >> 8) & 0xff);
}

void gfx_set_target(Surface *s)
{
    ST->target = s;
    ST->cx0 = 0; ST->cy0 = 0;
    ST->cx1 = s->w - 1; ST->cy1 = s->h - 1;
}

void gfx_init(Surface *screen)
{
    memset(ST, 0, sizeof *ST);
    ST->blend = g_blend;
    gfx_set_palette(BOOT_PAL, 34);
    gfx_set_target(screen);
    gfx_pal_reset();
    ST->fillp = 0; ST->fillp_twocolor = 1;
    gfx_sfillp_reset();
    gfx_blend_reset();
}

/* 1.4 per-pixel write */
void gfx_plot(int x, int y)
{
    int bit = (ST->fillp >> (((y & 3) << 2) | (x & 3))) & 1;
    uint8_t c;
    if (bit) {
        if (!ST->fillp_twocolor) return;
        c = ST->drawpal[ST->col2];
    } else c = ST->drawpal[ST->col1];
    Surface *T = ST->target;
    if (T->hpx) {
        for (int yy = H0(y); yy < H0(y + 1); yy++)
            for (int xx = H0(x); xx < H0(x + 1); xx++) { uint8_t *p = &T->hpx[yy * T->hw + xx]; *p = ST->blend[(*p << 8) | c]; }
        return;
    }
    uint8_t *p = &T->px[y * T->w + x];
    *p = ST->blend[(*p << 8) | c];
}

static inline int inclip(int x, int y) { return x >= ST->cx0 && x <= ST->cx1 && y >= ST->cy0 && y <= ST->cy1; }
static inline void P(int x, int y) { if (inclip(x, y)) gfx_plot(x, y); }

void gfx_hline(int y, int x0, int x1)
{
    if (y < ST->cy0 || y > ST->cy1) return;
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (x0 < ST->cx0) x0 = ST->cx0;
    if (x1 > ST->cx1) x1 = ST->cx1;
    if (x0 > x1) return;
    if (ST->fillp == 0 && ST->blend_identity) {
        Surface *T = ST->target;
        if (T->hpx) {
            for (int yy = H0(y); yy < H0(y + 1); yy++)
                memset(&T->hpx[yy * T->hw + H0(x0)], ST->drawpal[ST->col1], (size_t)(H0(x1 + 1) - H0(x0)));
            return;
        }
        memset(&T->px[y * T->w + x0], ST->drawpal[ST->col1], (size_t)(x1 - x0 + 1));
        return;
    }
    for (int x = x0; x <= x1; x++) gfx_plot(x, y);
}

void gfx_vline(int x, int y0, int y1)
{
    if (x < ST->cx0 || x > ST->cx1) return;
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (y0 < ST->cy0) y0 = ST->cy0;
    if (y1 > ST->cy1) y1 = ST->cy1;
    for (int y = y0; y <= y1; y++) gfx_plot(x, y);
}

void gfx_cls(int c)
{
    Surface *T = ST->target;
    if (T->hpx) memset(T->hpx, c & 0xff, (size_t)T->hw * T->hh);
    memset(T->px, c & 0xff, (size_t)T->w * T->h);
}

void gfx_pset(int x, int y) { P(x - ST->camx, y - ST->camy); }

int gfx_pget(int x, int y)
{
    x -= ST->camx; y -= ST->camy;
    if (!inclip(x, y)) return 0;
    Surface *T = ST->target;
    return T->hpx ? T->hpx[H0(y) * T->hw + H0(x)] : T->px[y * T->w + x];
}

void gfx_line(int x0, int y0, int x1, int y1)
{
    x0 -= ST->camx; x1 -= ST->camx; y0 -= ST->camy; y1 -= ST->camy;
    if ((x0 < ST->cx0 && x1 < ST->cx0) || (x0 > ST->cx1 && x1 > ST->cx1) ||
        (y0 < ST->cy0 && y1 < ST->cy0) || (y0 > ST->cy1 && y1 > ST->cy1)) return;
    int dx = x1 - x0, dy = y1 - y0;
    if (dx == 0) { gfx_vline(x0, y0, y1); return; }
    if (dy == 0) { gfx_hline(y0, x0, x1); return; }
    if (x0 > x1 && (dx == dy || dx == -dy || abs(dy) < abs(dx))) {
        int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dx = -dx; dy = -dy;
    }
    if (dx == dy) { for (int x = x0, y = y0; x <= x1; x++, y++) P(x, y); return; }
    if (dx == -dy) { for (int x = x0, y = y0; x <= x1; x++, y--) P(x, y); return; }
    int adx = abs(dx), ady = abs(dy);
    if (ady < adx) {
        int s = (y1 - y0) >= 0 ? 1 : -1, e = adx >> 1, y = y0;
        for (int x = x0; x <= x1; x++) {
            P(x, y);
            e += ady;
            if (e >= adx) { e -= adx; y += s; }
        }
    } else {
        if (y0 > y1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
        int s = (x1 - x0) >= 0 ? 1 : -1, e = ady >> 1, x = x0;
        for (int y = y0; y <= y1; y++) {
            P(x, y);
            e += adx;
            if (e >= ady) { e -= ady; x += s; }
        }
    }
}

static int sort_cam_reject(int *x0, int *y0, int *x1, int *y1)
{
    *x0 -= ST->camx; *x1 -= ST->camx; *y0 -= ST->camy; *y1 -= ST->camy;
    if (*x0 > *x1) { int t = *x0; *x0 = *x1; *x1 = t; }
    if (*y0 > *y1) { int t = *y0; *y0 = *y1; *y1 = t; }
    return *x1 < ST->cx0 || *x0 > ST->cx1 || *y1 < ST->cy0 || *y0 > ST->cy1;
}

void gfx_rect(int x0, int y0, int x1, int y1)
{
    if (sort_cam_reject(&x0, &y0, &x1, &y1)) return;
    int xl = x0 > ST->cx0 ? x0 : ST->cx0, xr = x1 < ST->cx1 ? x1 : ST->cx1;
    if (y0 >= ST->cy0) gfx_hline(y0, xl, xr);
    if (y1 <= ST->cy1) gfx_hline(y1, xl, xr);
    int ya = (y0 > ST->cy0 ? y0 : ST->cy0) + 1, yb = (y1 < ST->cy1 ? y1 : ST->cy1) - 1;
    if (ya > yb) return;
    if (x0 >= ST->cx0) gfx_vline(x0, ya, yb);
    if (x1 <= ST->cx1) gfx_vline(x1, ya, yb);
}

void gfx_rectfill(int x0, int y0, int x1, int y1)
{
    if (sort_cam_reject(&x0, &y0, &x1, &y1)) return;
    if (y0 < ST->cy0) y0 = ST->cy0;
    if (y1 > ST->cy1) y1 = ST->cy1;
    for (int y = y0; y <= y1; y++) gfx_hline(y, x0, x1);
}

/* circ/circfill: x,y already floored world coords; r double (spec 2. circ) */
void gfx_circ(int cx, int cy, double r, int fill)
{
    int d = (int)(r + r);
    if (d < 0) return;
    int R = d >> 1;
    cx -= ST->camx; cy -= ST->camy;
#define H(yy, a, b) gfx_hline((yy), (a), (b))
    if (!(d & 1)) {
        if (fill) {
            H(cy, cx - R, cx + R);
            if (R < 2) { if (R == 1) { P(cx, cy - 1); P(cx, cy + 1); } return; }
            int err = 4 - 2 * R, k = 1, x = R, y = 1;
            for (;;) {
                H(cy + y, cx - x, cx + x); H(cy - y, cx - x, cx + x);
                err += 2 * y + 1;
                if (err < 0) { if (y + 1 >= x) break; }
                else {
                    H(cy + x, cx - y, cx + y); H(cy - x, cx - y, cx + y);
                    k += 2; x--; err += k - (2 * R + 2);
                    if (x <= y + 1) break;
                }
                y++;
            }
            y++;
            if (x == y) { H(cy + y, cx - y, cx + y); H(cy - y, cx - y, cx + y); }
        } else {
            P(cx + R, cy); P(cx - R, cy); P(cx, cy - R); P(cx, cy + R);
            if (R < 2) { if (R == 1) { P(cx, cy - 1); P(cx, cy + 1); } return; }
            int y = 1, x = R, err = 4 - 2 * R, k = 1;
            for (;;) {
                P(cx + x, cy + y); P(cx - x, cy + y); P(cx + x, cy - y); P(cx - x, cy - y);
                P(cx + y, cy + x); P(cx - y, cy + x); P(cx + y, cy - x); P(cx - y, cy - x);
                err += 2 * y + 1; y++;
                if (err >= 0) { k += 2; x--; err += k - (2 * R + 2); }
                if (x <= y) break;
            }
            if (x == y) { P(cx + x, cy + x); P(cx - x, cy + x); P(cx + x, cy - x); P(cx - x, cy - x); }
        }
    } else {
        if (fill) {
            int err = 1 - 2 * R, k = 1, x = R, j = 0;
            if (R > 0) for (;;) {
                H(cy + j, cx - 1 - x, cx + x); H(cy - 1 - j, cx - 1 - x, cx + x);
                err += 2 * j + 1;
                if (err < 0) { if (x <= j + 1) break; }
                else {
                    H(cy + x, cx - 1 - j, cx + j); H(cy - 1 - x, cx - 1 - j, cx + j);
                    k += 2; x--; err += k - (2 * R + 2);
                    if (x <= j + 1) break;
                }
                j++;
            }
            if (R > 0) j++;
            if (x == j) { H(cy + j, cx - 1 - j, cx + j); H(cy - 1 - j, cx - 1 - j, cx + j); }
        } else {
            int j = 0, x = R, err = 1 - 2 * R, k = 1;
            for (;;) {
                P(cx + x, cy + j); P(cx - 1 - x, cy + j); P(cx + x, cy - 1 - j); P(cx - 1 - x, cy - 1 - j);
                P(cx + j, cy + x); P(cx - 1 - j, cy + x); P(cx + j, cy - 1 - x); P(cx - 1 - j, cy - 1 - x);
                err += 2 * j + 1; j++;
                if (err >= 0) { k += 2; x--; err += k - (2 * R + 2); }
                if (x <= j) break;
            }
            if (x == j) { P(cx + x, cy + x); P(cx - 1 - x, cy + x); P(cx + x, cy - 1 - x); P(cx - 1 - x, cy - 1 - x); }
        }
    }
#undef H
}

static int isgn(int v) { return v < 0 ? -1 : 1; }

void gfx_rrect(int x, int y, int w, int h, int r, int fill)
{
    if (w == 0 || h == 0) return;
    int x0 = x - ST->camx, y0 = y - ST->camy, x1 = x0 + w - isgn(w), y1 = y0 + h - isgn(h);
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x1 < ST->cx0 || x0 > ST->cx1 || y1 < ST->cy0 || y0 > ST->cy1) return;
    int rr = r + 1;
    if ((x1 - x0) >> 1 < rr) rr = (x1 - x0) >> 1;
    if ((y1 - y0) >> 1 < rr) rr = (y1 - y0) >> 1;
    int L = x0 + rr - 1, Rt = x1 - rr + 1, T = y0 + rr - 1, B = y1 - rr + 1, Rc = rr - 1;
    if (fill) {
        for (int yy = y0 + rr; yy <= y1 - rr; yy++) gfx_hline(yy, x0, x1);
        if (rr < 1) return;
        for (int i = 0; i < rr; i++) { gfx_hline(y0 + i, x0 + rr, x1 - rr); gfx_hline(y1 - i, x0 + rr, x1 - rr); }
        if (Rc == 0) { P(L, T); P(Rt, T); P(L, B); P(Rt, B); return; }
        int err = 4 - 2 * rr, k = 1, xx = Rc, j = 0;
        for (;;) {
            gfx_hline(T - j, L - xx, L); gfx_hline(T - j, Rt, Rt + xx);
            gfx_hline(B + j, L - xx, L); gfx_hline(B + j, Rt, Rt + xx);
            err += 2 * j + 3;
            if (err < 0) { if (j + 1 >= xx) break; }
            else {
                gfx_hline(T - xx, L - j, L); gfx_hline(T - xx, Rt, Rt + j);
                gfx_hline(B + xx, L - j, L); gfx_hline(B + xx, Rt, Rt + j);
                k += 2; xx--; err += k - (2 * rr + 2);
                if (xx <= j + 1) break;
            }
            j++;
        }
        j++;
        if (xx == j) {
            gfx_hline(T - j, L - j, L); gfx_hline(T - j, Rt, Rt + j);
            gfx_hline(B + j, L - j, L); gfx_hline(B + j, Rt, Rt + j);
        }
    } else {
        gfx_vline(x0, y0 + rr, y1 - rr); gfx_vline(x1, y0 + rr, y1 - rr);
        gfx_hline(y0, x0 + rr, x1 - rr); gfx_hline(y1, x0 + rr, x1 - rr);
        int err = 4 - 2 * rr, k = 1, xx = Rc, j = 0;
        while (j < xx) {
            P(L - xx, T - j); P(Rt + xx, T - j); P(Rt + xx, B + j); P(L - xx, B + j);
            P(L - j, T - xx); P(Rt + j, T - xx); P(Rt + j, B + xx); P(L - j, B + xx);
            err += 2 * j + 3; j++;
            if (err >= 0) { k += 2; xx--; err += k - (2 * rr + 2); }
        }
        if (j == xx) { P(L - xx, T - xx); P(Rt + xx, T - xx); P(Rt + xx, B + xx); P(L - xx, B + xx); }
    }
}

/* trifill: spec transcription (unverified vs game; see graphics.md 2. trifill) */
static int tri_init(int adx, int dy, int sx)
{
    return adx < dy ? -(dy & 1) - (dy >> 1) : (adx >> 1) - dy - (((adx & 1) == 0 && sx == 1) ? 1 : 0);
}

void gfx_trifill(int x0, int y0, int x1, int y1, int x2, int y2)
{
    x0 -= ST->camx; x1 -= ST->camx; x2 -= ST->camx;
    y0 -= ST->camy; y1 -= ST->camy; y2 -= ST->camy;
    int minx = x0, maxx = x0, miny = y0, maxy = y0;
    int xs[3] = {x0, x1, x2}, ys[3] = {y0, y1, y2};
    for (int i = 1; i < 3; i++) {
        if (xs[i] < minx) minx = xs[i];
        if (xs[i] > maxx) maxx = xs[i];
        if (ys[i] < miny) miny = ys[i];
        if (ys[i] > maxy) maxy = ys[i];
    }
    if (maxx < ST->cx0 || minx > ST->cx1 || maxy < ST->cy0 || miny > ST->cy1) return;
    if (miny == maxy) { gfx_hline(miny, minx, maxx); return; }
    /* sort */
    int Px, Py, Ox, Oy;
    if (y1 < y0) { Px = x1; Py = y1; Ox = x0; Oy = y0; } else { Px = x0; Py = y0; Ox = x1; Oy = y1; }
    int Tx, Ty, Ax, Ay, Bx, By; /* T top; remaining two: (Ax,Ay),(Bx,By) in order */
    if (y2 < Py) { Tx = x2; Ty = y2; Ax = Px; Ay = Py; Bx = Ox; By = Oy; }
    else { Tx = Px; Ty = Py; Ax = Ox; Ay = Oy; Bx = x2; By = y2; }
    int Mx, My, Btx, Bty;
    if (By >= Ay) { Btx = Bx; Bty = By; Mx = Ax; My = Ay; } else { Btx = Ax; Bty = Ay; Mx = Bx; My = By; }

    int dxA = Mx - Tx, dyA = My - Ty, sxA = isgn(dxA), adxA = sxA * dxA;
    int dxB = Btx - Tx, dyB = Bty - Ty, sxB = isgn(dxB), adxB = sxB * dxB;
    int eA = tri_init(adxA, dyA, sxA), eB = tri_init(adxB, dyB, sxB);
    int Aright = dxB * dyA < dxA * dyB;
    int As, Ae, Bs, Be, Cs = 0, Ce;
    int *left, *right;
    if (Aright) { left = (Tx <= Btx) ? &Bs : &Be; right = (Mx <= Tx) ? &As : &Ae; }
    else { left = (Tx <= Mx) ? &As : &Ae; right = (Tx < Btx) ? &Be : &Bs; }
    int xa = Tx, xb = Tx;
    Ae = Be = Tx; As = Bs = Tx;
    int y = Ty;
    for (; y < My;) {
        As = xa; Bs = xb;
        while (eA >= 0 && xa != Mx) { xa += sxA; eA -= dyA; }
        Ae = xa;
        while (eB >= 0 && xb != Btx) { xb += sxB; eB -= dyB; }
        Be = xb;
        gfx_hline(y, *left, *right);
        y++; eA += adxA; eB += adxB;
        if (eA >= 0) { xa += sxA; eA -= dyA; Ae = xa; }
        if (eB >= 0) { xb += sxB; eB -= dyB; Be = xb; }
    }
    int dxC = Btx - Mx, dyC = Bty - My, sxC = isgn(dxC), adxC = sxC * dxC, eC = tri_init(adxC, dyC, sxC);
    As = xa; Bs = xb; Ce = Mx;
    while (eB >= 0 && xb != Btx) { xb += sxB; eB -= dyB; }
    Be = xb;
    if (Aright) {
        if (Btx < Mx) { gfx_hline(y, *left, xa > Mx ? xa : Mx); right = &Cs; }
        else { gfx_hline(y, *left, Mx); right = &Ce; }
    } else {
        if (Mx < Btx) { gfx_hline(y, xa < Mx ? xa : Mx, *right); left = &Cs; }
        else { gfx_hline(y, Mx, *right); left = &Ce; }
    }
    eB += adxB; eC += adxC;
    if (eC >= 0) { Ce = Mx + sxC; eC -= dyC; }
    Cs = Ce; Bs = Be;
    if (eB >= 0) { Bs = Be + sxB; eB -= dyB; }
    for (y++; y <= Bty; y++) {
        Ce = Cs;
        while (eC >= 0 && Ce != Btx) { Ce += sxC; eC -= dyC; }
        Be = Bs;
        while (eB >= 0 && Be != Btx) { Be += sxB; eB -= dyB; }
        gfx_hline(y, *left, *right);
        eB += adxB; eC += adxC;
        if (eC >= 0) { Ce += sxC; eC -= dyC; }
        Cs = Ce; Bs = Be;
        if (eB >= 0) { Bs = Be + sxB; eB -= dyB; }
    }
}

/* oval: unused by game; standard midpoint ellipse in inclusive bbox (GUESS per spec) */
void gfx_oval(int x0, int y0, int x1, int y1, int fill)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0, rx = (x1 - x0) / 2.0 + .5, ry = (y1 - y0) / 2.0 + .5;
    for (int y = y0; y <= y1; y++) {
        double dy = (y - cy) / ry, t = 1 - dy * dy;
        if (t < 0) continue;
        int hw = (int)floor(rx * sqrt(t) - .5 + 1e-9);
        int a = (int)floor(cx - hw + .5), b = (int)floor(cx + hw + .5);
        if (fill) gfx_hline(y - ST->camy, a - ST->camx, b - ST->camx);
        else { gfx_pset(a, y); gfx_pset(b, y); }
    }
}

void gfx_to_rgb(const Surface *s, uint8_t *rgb)
{
    uint32_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = PAL_RGB[DISP_PAL[i]];
    size_t n = (size_t)s->w * s->h;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = lut[s->px[i]];
        rgb[i * 3] = (uint8_t)(c >> 16); rgb[i * 3 + 1] = (uint8_t)(c >> 8); rgb[i * 3 + 2] = (uint8_t)c;
    }
}
