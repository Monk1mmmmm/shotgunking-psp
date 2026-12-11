#include <stdint.h>
#include "surf.h"
#include "img.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SURF 256
static Surface *g_surf[MAX_SURF];
static int g_autoname;

Surface *surf_find(const char *name)
{
    for (int i = 0; i < MAX_SURF; i++)
        if (g_surf[i] && !strcmp(g_surf[i]->name, name)) return g_surf[i];
    return NULL;
}

void grid_compute(Grid *g, int W, int H, int ox, int oy, int cw, int ch, int cols)
{
    if (cw == 0) { fprintf(stderr, "[warn] sprgrid cell width cannot be 0.\n"); cw = 8; }
    if (ch == 0) { fprintf(stderr, "[warn] sprgrid cell height cannot be 0.\n"); ch = cw; }
    if (cols < 1) cols = (int)((unsigned)(W - ox) / (unsigned)cw);
    int rows = (int)((unsigned)(H - oy) / (unsigned)ch);
    *g = (Grid){cw, ch, ox, oy, cols, rows, rows * cols};
}

static void reg(Surface *s)
{
    for (int i = 0; i < MAX_SURF; i++)
        if (!g_surf[i]) { g_surf[i] = s; return; }
    fprintf(stderr, "[error] too many surfaces\n");
}

Surface *surf_create(const char *name, int w, int h)
{
    if (w == 0 || h == 0) { fprintf(stderr, "[warn] Cannot create a surface with width or height 0.\n"); return NULL; }
    Surface *old = surf_find(name);
    if (old) surf_delete(name);
    Surface *s = surf_new(w, h);
    snprintf(s->name, sizeof s->name, "%s", name);
    int cw = ST->sheet_grid.cw ? ST->sheet_grid.cw : 8, ch = ST->sheet_grid.ch ? ST->sheet_grid.ch : 8;
    grid_compute(&s->grid, w, h, 0, 0, cw, ch, 0);
    reg(s);
    return s;
}

static void map_to_palette(Surface *s, const uint8_t *rgb, int w, int h)
{
    if (PAL_N <= 0) return;
    for (int i = 0; i < w * h; i++) {
        int r = rgb[i * 3], g = rgb[i * 3 + 1], b = rgb[i * 3 + 2], best = 0;
        long bd = -1;
        for (int k = 0; k < PAL_N; k++) {
            int dr = r - (int)((PAL_RGB[k] >> 16) & 255), dg = g - (int)((PAL_RGB[k] >> 8) & 255), db = b - (int)(PAL_RGB[k] & 255);
            long d = (long)dr * dr + (long)dg * dg + (long)db * db;
            if (bd < 0 || d < bd) { bd = d; best = k; if (!d) break; }
        }
        s->px[i] = (uint8_t)best;
    }
}

Surface *surf_load_png(const char *name, const char *path)
{
    int w, h;
    uint8_t *rgb = img_load_rgb(path, &w, &h);
    if (!rgb) { fprintf(stderr, "[warn] Couldn't load '%s'\n", path); return NULL; }
    Surface *s = surf_create(name, w, h);
    if (s) map_to_palette(s, rgb, w, h);
    free(rgb);
    return s;
}

int surf_delete(const char *name)
{
    for (int i = 0; i < MAX_SURF; i++)
        if (g_surf[i] && !strcmp(g_surf[i]->name, name)) {
            if (g_surf[i]->protect) { fprintf(stderr, "[error] Cannot delete protected surface '%s'\n", name); return 0; }
            if (ST->sheet == g_surf[i]) ST->sheet = NULL;
            Surface *s = g_surf[i];
            g_surf[i] = NULL;
            if (ST->target == s) { extern Surface *g_screen; gfx_set_target(g_screen); }
            surf_free(s);
            return 1;
        }
    fprintf(stderr, "[error] Could not delete inexistant surface '%s'\n", name);
    return 0;
}

const char *surf_autoname(void)
{
    static char nm[32];
    do snprintf(nm, sizeof nm, "srf%d", ++g_autoname); while (surf_find(nm));
    return nm;
}

void sheet_set(Surface *s)
{
    ST->sheet = s;
    ST->sheet_grid = s->grid;
    ST->grid = s->grid;
}

static inline void plot_s(int x, int y, uint8_t s) { gfx_sprite_px(x, y, s); }

/* a clipped run of sprite pixels src[0], src[step], ... to target (tx..tx+n-1, ty). 2x buffer fast path: colours
   through a per-run cache (sfillp without pattern -> palt -> drawpal), then whole 2x2 blocks; else per pixel */
static void blit_run(const uint8_t *src, int step, int n, int tx, int ty)
{
    Surface *T = ST->target;
    static int16_t lut[256];
    static uint8_t seen[256];
    static uint8_t gen;
#ifdef __PSP__
    if (T->gpu) {
        if (!ST->sfillp_npat && ST->blend_identity) {   /* the GE maps colours through a CLUT of this state */
            int bx = HX(tx), by = HY(ty), sc = HS_HALF ? 1 : 2;
            int a = 0, b = n;                            /* keep inside the buffer */
            if (bx < 0) a = (-bx + sc - 1) / sc;
            if (bx + n * sc > T->hw) b = (T->hw - bx) / sc;
            if (by < 0 || by + sc > T->hh || b <= a) { for (int i = 0; i < n; i++) plot_s(tx + i, ty, src[i * step]); return; }
            gpu_run(src + a * step, step, b - a, bx + a * sc, by, sc);
            return;
        }
        for (int i = 0; i < n; i++, src += step) plot_s(tx + i, ty, *src);
        return;
    }
#endif
    if (T->hpx && HS_HALF) {   /* half mode (1x art in the 2x buffer): one buffer pixel per sprite pixel */
        int hx = tx + HS_AX, hy = ty + HS_AY;
        if (hx < 0 || hy < 0 || hx + n > T->hw || hy >= T->hh) {
            for (int i = 0; i < n; i++, src += step) plot_s(tx + i, ty, *src);
            return;
        }
        if (++gen == 0) { memset(seen, 0, sizeof seen); gen = 1; }
        const uint8_t *bl = ST->blend;
        int ident = ST->blend_identity;
        uint8_t *p = T->hpx + (size_t)hy * T->hw + hx;
        for (int i = 0; i < n; i++, src += step, p++) {
            uint8_t sc = *src;
            int c;
            if (seen[sc] == gen) c = lut[sc];
            else {
                uint32_t e = ST->sfillp[sc];
                if (e >> 16) { c = gfx_sprite_color(tx + i, ty, sc); }
                else { c = ST->palt[(uint8_t)e] ? -1 : ST->drawpal[(uint8_t)e]; seen[sc] = gen; lut[sc] = (int16_t)c; }
            }
            if (c < 0) continue;
            *p = ident ? (uint8_t)c : bl[(*p << 8) | c];
        }
        return;
    }
    if (!T->hpx || tx < 0 || ty < 0 || 2 * (tx + n) > T->hw || 2 * ty + 2 > T->hh) {
        for (int i = 0; i < n; i++, src += step) plot_s(tx + i, ty, *src);
        return;
    }
    if (++gen == 0) { memset(seen, 0, sizeof seen); gen = 1; }
    const uint8_t *bl = ST->blend;
    int ident = ST->blend_identity, hw = T->hw;
    uint8_t *p = T->hpx + (size_t)(2 * ty) * hw + 2 * tx;
    for (int i = 0; i < n; i++, src += step, p += 2) {
        uint8_t sc = *src;
        int c;
        if (seen[sc] == gen) c = lut[sc];
        else {
            uint32_t e = ST->sfillp[sc];
            if (e >> 16) { c = gfx_sprite_color(tx + i, ty, sc); }      /* patterned: position dependent */
            else { c = ST->palt[(uint8_t)e] ? -1 : ST->drawpal[(uint8_t)e]; seen[sc] = gen; lut[sc] = (int16_t)c; }
        }
        if (c < 0) continue;
        uint8_t *q = p + hw;
        if (ident) { p[0] = p[1] = q[0] = q[1] = (uint8_t)c; }
        else {
            p[0] = bl[(p[0] << 8) | c]; p[1] = bl[(p[1] << 8) | c];
            q[0] = bl[(q[0] << 8) | c]; q[1] = bl[(q[1] << 8) | c];
        }
    }
}

/* spr 3-arg: one cell, clip clamp only */
void spr_cell(unsigned n, int x, int y)
{
    Surface *sh = ST->sheet;
    if (!sh) { fprintf(stderr, "[warn] Attempting to draw from inexistant spritesheet.\n"); return; }
    Grid *G = &ST->grid;
    if (n > (unsigned)G->count || G->cols <= 0) return;
    x -= ST->camx; y -= ST->camy;
    if (x > ST->cx1 || y > ST->cy1) return;
    int sx = (int)(n % (unsigned)G->cols) * G->cw + G->ox, sy = G->oy + (int)(n / (unsigned)G->cols) * G->ch;
    int pw = G->cw, ph = G->ch;
    if (x + pw <= ST->cx0 || y + ph <= ST->cy0) return;
    if (x < ST->cx0) { pw -= ST->cx0 - x; sx += ST->cx0 - x; x = ST->cx0; }
    if (y < ST->cy0) { ph -= ST->cy0 - y; sy += ST->cy0 - y; y = ST->cy0; }
    if (x + pw > ST->cx1 + 1) pw = ST->cx1 + 1 - x;
    if (y + ph > ST->cy1 + 1) ph = ST->cy1 + 1 - y;
#ifdef __PSP__
    if (ST->target->gpu && gpu_rect(sx, sy, pw, ph, 0, 0, x, y)) return;
#endif
    int i0 = sx < 0 ? -sx : 0, i1 = sx + pw > sh->w ? sh->w - sx : pw;
    for (int j = 0; j < ph; j++) {
        int srow = sy + j;
        if (srow < 0 || srow >= sh->h) continue;
        if (i1 > i0) blit_run(sh->px + srow * sh->w + sx + i0, 1, i1 - i0, x + i0, y + j);
    }
}

void spr_ext(unsigned n, int x, int y, double w, double h, int fx, int fy)
{
    Surface *sh = ST->sheet;
    if (!sh) { fprintf(stderr, "[warn] Attempting to draw from inexistant spritesheet.\n"); return; }
    Grid *G = &ST->grid;
    if (!(w > 0 && h > 0) || n > (unsigned)G->count || G->cols <= 0) return;
    x -= ST->camx; y -= ST->camy;
    if (x > ST->cx1 || y > ST->cy1) return;
    int sx = (int)(n % (unsigned)G->cols) * G->cw + G->ox, sy = G->oy + (int)(n / (unsigned)G->cols) * G->ch;
    int pw = (int)(G->cw * w), ph = (int)(G->ch * h);
    if (sx + pw > sh->w) pw = sh->w - sx;
    if (sy + ph > sh->h) ph = sh->h - sy;
    if (pw <= 0 || ph <= 0) return;
    if (x + pw <= ST->cx0 || y + ph <= ST->cy0) return;
    if (x < ST->cx0) { pw -= ST->cx0 - x; if (!fx) sx += ST->cx0 - x; x = ST->cx0; }
    if (y < ST->cy0) { ph -= ST->cy0 - y; if (!fy) sy += ST->cy0 - y; y = ST->cy0; }
    if (x + pw > ST->cx1 + 1) { if (fx) sx += (x + pw) - (ST->cx1 + 1); pw = ST->cx1 + 1 - x; }
    if (y + ph > ST->cy1 + 1) { if (fy) sy += (y + pw) - (ST->cy1 + 1); ph = ST->cy1 + 1 - y; } /* original bug: pw */
#ifdef __PSP__
    if (ST->target->gpu && gpu_rect(sx, sy, pw, ph, fx, fy, x, y)) return;
#endif
    /* columns i whose source column is inside the sheet form one contiguous range */
    int i0 = 0, i1 = pw;
    if (!fx) { if (sx < 0) i0 = -sx; if (sx + pw > sh->w) i1 = sh->w - sx; }
    else { if (sx + pw > sh->w) i0 = sx + pw - sh->w; if (sx < 0) i1 = pw + sx; }
    for (int j = 0; j < ph; j++) {
        int srow = fy ? sy + ph - 1 - j : sy + j;
        if (srow < 0 || srow >= sh->h || i1 <= i0) continue;
        const uint8_t *row = sh->px + srow * sh->w;
        if (fx) blit_run(row + sx + pw - 1 - i0, -1, i1 - i0, x + i0, y + j);
        else blit_run(row + sx + i0, 1, i1 - i0, x + i0, y + j);
    }
}

void sspr6(int sx, int sy, int sw, int sh_, int dx, int dy)
{
    Surface *sh = ST->sheet;
    if (!sh) return;
    dx -= ST->camx; dy -= ST->camy;
    if (dx > ST->cx1 || dy > ST->cy1 || dx + sw <= ST->cx0 || dy + sh_ <= ST->cy0) return;
    int w = sw, h = sh_;
    if (sh->w - sx < w) w = sh->w - sx;
    if (ST->cx1 - dx + 1 < w) w = ST->cx1 - dx + 1;
    if (sh->h - sy < h) h = sh->h - sy;
    if (ST->cy1 - dy + 1 < h) h = ST->cy1 - dy + 1;
    if (w <= 0 || h <= 0) return;
    if (dx < ST->cx0) { sx += ST->cx0 - dx; w -= ST->cx0 - dx; dx = ST->cx0; }
    if (dy < ST->cy0) { sy += ST->cy0 - dy; h -= ST->cy0 - dy; dy = ST->cy0; }
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
#ifdef __PSP__
    if (ST->target->gpu && gpu_rect(sx, sy, w, h, 0, 0, dx, dy)) return;
#endif
    for (int j = 0; j < h; j++) blit_run(sh->px + (sy + j) * sh->w + sx, 1, w, dx, dy + j);
}

void sspr8(int sx, int sy, int sw, int sh_, int dx, int dy, int dw, int dh)
{
    Surface *sh = ST->sheet;
    if (!sh) return;
    int SW = sh->w, SH = sh->h;
    if (sw < 1 || sh_ < 1 || dw == 0 || dh == 0) return;
    if (sx > SW || sy > SH || sx + sw < 1 || sy + sh_ < 1) return;
    dx -= ST->camx;
    if (sx < 0) { int k = (dw * sx) / sw; dw += k; dx -= k; sw += sx; sx = 0; }
    dy -= ST->camy;
    if (sy < 0) { int k = (dh * sy) / sh_; dh += k; dy -= k; sh_ += sy; sy = 0; }
    if (sx + sw > SW) { int o = sx + sw - SW; dw -= (dw * o) / sw; sw -= o; }
    if (sy + sh_ > SH) { int o = sy + sh_ - SH; dh -= (dh * o) / sh_; sh_ -= o; }
    if (dw == 0 || dh == 0 || sw <= 0 || sh_ <= 0) return;
    int nx = abs(dw), ny = abs(dh), i0, j0;
    if (dw < 0) { i0 = dx > ST->cx1 ? dx - ST->cx1 : 0; if (dx - nx < ST->cx0) nx = dx - ST->cx0 + 1; }
    else { i0 = dx < ST->cx0 ? ST->cx0 - dx : 0; if (dx + nx > ST->cx1) nx = ST->cx1 - dx + 1; }
    if (dh < 0) { j0 = dy > ST->cy1 ? dy - ST->cy1 : 0; if (dy - ny < ST->cy0) ny = dy - ST->cy0 + 1; }
    else { j0 = dy < ST->cy0 ? ST->cy0 - dy : 0; if (dy + ny > ST->cy1) ny = ST->cy1 - dy + 1; }
    double stx = fabs((double)sw / dw), sty = fabs((double)sh_ / dh);
    int gx = dw < 0 ? -1 : 1, gy = dh < 0 ? -1 : 1;
    double fy = sy + j0 * sty;
    for (int j = j0; j < ny; j++, fy += sty) {
        int ty = dy + gy * j;
        int iy = (int)fy;
        if (iy >= SH) break;
        double fx = sx + i0 * stx;
        if (stx == 1.0 && gx == 1) {   /* unscaled columns: one run */
            int ix0 = (int)fx, n = nx - i0;
            if (ix0 + n > SW) n = SW - ix0;
            if (n > 0) blit_run(sh->px + iy * SW + ix0, 1, n, dx + i0, ty);
            continue;
        }
        for (int i = i0; i < nx; i++, fx += stx) {
            int ix = (int)fx;
            if (ix >= SW) break;
            plot_s(dx + gx * i, ty, sh->px[iy * SW + ix]);
        }
    }
}

double cos_t(double a)
{
    float f = fabsf((float)a);
    float fr = (f < 16777216.0f) ? f - (float)(int)f : 0.0f;
    float t = fabsf(4.0f * fr - 2.0f) - 1.0f;
    double r = t * 1.5707963267948966 - t * 0.6458141179187321 * t * t + t * 0.07923925545277477 * t * t * t * t -
               t * 0.004221464328939106 * t * t * t * t * t * t;
    return r < -1 ? -1 : r > 1 ? 1 : r;
}
double sin_t(double a) { return cos_t(0.25 - a); }

/* inverse-mapped nearest rotated blit over the (clipped) bounding box of the rotated quad.
   GUESS-level parity: spec allows a 1-px fringe difference vs the exact 3-band raster. */
#define ROT_MAX 128
static void rotated_blit(int ssx, int ssy, double BW, double BH, int iw, int ih, int x, int y, double a,
                         double sx, double sy, double px, double py)
{
    Surface *sh = ST->sheet;
    const double hh = 0.5;
    double c = cos_t(a), s = sin_t(a);
    double ox = (x - ST->camx) - hh, oy = (y - ST->camy) - hh;
    double u0 = -(px - hh) * sx, u1 = (BW - px) * sx, v0 = -(py - hh) * sy, v1 = (BH - py) * sy;
    double us[4] = {u0, u1, u1, u0}, vs[4] = {v1, v1, v0, v0};
    double xmin = 1e9, xmax = -1e9, ymin = 1e9, ymax = -1e9;
    for (int k = 0; k < 4; k++) {
        double X = c * us[k] - s * vs[k] + ox, Y = s * us[k] + c * vs[k] + oy;
        if (X < xmin) xmin = X;
        if (X > xmax) xmax = X;
        if (Y < ymin) ymin = Y;
        if (Y > ymax) ymax = Y;
    }
    int y0 = (int)floor(ymin + 0.5), y1 = (int)floor(ymax), x0 = (int)floor(xmin + 0.5), x1 = (int)floor(xmax + 0.25);
    if (y0 < ST->cy0) y0 = ST->cy0;
    if (y1 > ST->cy1) y1 = ST->cy1;
    if (x0 < ST->cx0) x0 = ST->cx0;
    if (x1 > ST->cx1) x1 = ST->cx1;
    /* lx, ly are linear in X: per row, start values in double, then 32.32 fixed-point steps (the PSP has no
       double FPU: two soft-float divisions per pixel made a rotated 16x16 sprite cost ~1 ms) */
    const double FX = 4294967296.0;
    int64_t dlx = (int64_t)(c / sx * FX), dly = (int64_t)(-s / sy * FX);
#ifdef __PSP__
    /* GE renderer: the same texels into a small buffer, drawn as one texture (a quad per opaque run of each row)
       instead of a GE fill per pixel */
    if (ST->target->gpu && x1 >= x0 && y1 >= y0 && x1 - x0 < ROT_MAX && y1 - y0 < ROT_MAX) {
        static uint8_t buf[ROT_MAX * ROT_MAX], mask[ROT_MAX * ROT_MAX];
        int w = x1 - x0 + 1, h = y1 - y0 + 1;
        memset(mask, 0, (size_t)w * h);
        for (int Y = y0; Y <= y1; Y++) {
            double du = x0 - ox, dv = Y - oy;
            int64_t flx = (int64_t)(((c * du + s * dv) / sx + px + 0.25) * FX);
            int64_t fly = (int64_t)(((c * dv - s * du) / sy + py + 0.25) * FX);
            uint8_t *b = buf + (Y - y0) * w, *m = mask + (Y - y0) * w;
            for (int X = x0; X <= x1; X++, flx += dlx, fly += dly) {
                int lx = flx >= 0 ? (int)(flx >> 32) : -(int)((-flx) >> 32);
                int ly = fly >= 0 ? (int)(fly >> 32) : -(int)((-fly) >> 32);
                if (lx >= 0 && lx < iw && ly >= 0 && ly < ih) {
                    int gxp = ssx + lx, gyp = ssy + ly;
                    if (gxp >= 0 && gxp < sh->w && gyp >= 0 && gyp < sh->h) { b[X - x0] = sh->px[gyp * sh->w + gxp]; m[X - x0] = 1; }
                }
            }
        }
        if (gpu_rot(buf, mask, w, h, x0, y0)) return;
        for (int Y = 0; Y < h; Y++)
            for (int X = 0; X < w; X++) if (mask[Y * w + X]) plot_s(x0 + X, y0 + Y, buf[Y * w + X]);
        return;
    }
#endif
    for (int Y = y0; Y <= y1; Y++) {
        double du = x0 - ox, dv = Y - oy;
        int64_t flx = (int64_t)(((c * du + s * dv) / sx + px + 0.25) * FX);
        int64_t fly = (int64_t)(((c * dv - s * du) / sy + py + 0.25) * FX);
        for (int X = x0; X <= x1; X++, flx += dlx, fly += dly) {
            int lx = flx >= 0 ? (int)(flx >> 32) : -(int)((-flx) >> 32);   /* (int) truncates toward 0 */
            int ly = fly >= 0 ? (int)(fly >> 32) : -(int)((-fly) >> 32);
            if (lx >= 0 && lx < iw && ly >= 0 && ly < ih) {
                int gxp = ssx + lx, gyp = ssy + ly;
                if (gxp >= 0 && gxp < sh->w && gyp >= 0 && gyp < sh->h) plot_s(X, Y, sh->px[gyp * sh->w + gxp]);
            }
        }
    }
}

void aspr(unsigned n, int x, int y, double a, double w, double h, double sx, double sy, double px, double py)
{
    Surface *sh = ST->sheet;
    Grid *G = &ST->grid;
    if (!sh || G->cols <= 0) return;
    if (n > (unsigned)G->count || sx == 0 || sy == 0 || !(w > 0) || !(h > 0)) return;
    int col = (int)(n % (unsigned)G->cols), row = (int)(n / (unsigned)G->cols);
    if (col + w > G->cols) w -= (col + w) - G->cols;
    if (row + h >= G->rows) h -= (row + h) - G->rows;
    int ssx = col * G->cw + G->ox, ssy = row * G->ch + G->oy;
    double W = G->cw * w, H = G->ch * h;
    int iw = (int)W, ih = (int)H;
    if (a == 0) {
        sspr8(ssx, ssy, iw, ih, (int)(x - px * sx), (int)(y - py * sy), (int)(iw * sx), (int)(ih * sy));
        return;
    }
    rotated_blit(ssx, ssy, W, H, iw, ih, x, y, a, sx, sy, px, py);
}

void asspr(int ssx, int ssy, int sw, int sh_, int x, int y, double a, double sx, double sy, double px, double py)
{
    Surface *sh = ST->sheet;
    if (!sh) return;
    int SW = sh->w, SH = sh->h;
    if (sw <= 0 || sh_ <= 0 || ssx > SW || ssy > SH || ssx + sw <= 0 || ssy + sh_ <= 0) return;
    if (a == 0) {
        sspr8(ssx, ssy, sw, sh_, (int)(x - px * sx), (int)(y - py * sy), (int)(sw * sx), (int)(sh_ * sy));
        return;
    }
    if (ssx < 0) { px += ssx; sw += ssx; ssx = 0; }
    if (ssy < 0) { py += ssy; sh_ += ssy; ssy = 0; }
    if (ssx + sw > SW) sw = SW - ssx;
    if (ssy + sh_ > SH) sh_ = SH - ssy;
    rotated_blit(ssx, ssy, sw, sh_, sw, sh_, x, y, a, sx, sy, px, py);
}
