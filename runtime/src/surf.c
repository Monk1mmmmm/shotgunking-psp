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

const char *HIRES_DIR = "extracted/psp/hires";
/* 1.5x companion: <HIRES_DIR>/<file name>, must be exactly 1.5x the native size */
static void load_hi(Surface *s, const char *path)
{
    const char *b = path;
    for (const char *c = path; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    char hp[512];
    snprintf(hp, sizeof hp, "%s/%s", HIRES_DIR, b);
    FILE *f = fopen(hp, "rb");
    if (!f) return;
    fclose(f);
    int w, h;
    uint8_t *rgb = img_load_rgb_file(hp, &w, &h);
    if (!rgb) return;
    if (w != H0(s->w) || h != H0(s->h)) {
        fprintf(stderr, "[warn] hi-res sheet %s is %dx%d, expected %dx%d\n", hp, w, h, H0(s->w), H0(s->h));
        free(rgb);
        return;
    }
    s->hi = surf_new(w, h);
    map_to_palette(s->hi, rgb, w, h);
    free(rgb);
}

#include <dirent.h>
static void load_overrides(Surface *s, const char *path)
{
    const char *b = path;
    for (const char *c = path; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    char dir[512];
    snprintf(dir, sizeof dir, "%s/%.*s", HIRES_DIR, (int)(strlen(b) > 4 ? strlen(b) - 4 : strlen(b)), b);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        int x, y, w, h;
        if (sscanf(e->d_name, "%d_%d_%d_%d.png", &x, &y, &w, &h) != 4) continue;
        char fp[800];
        snprintf(fp, sizeof fp, "%s/%s", dir, e->d_name);
        int iw, ih;
        uint8_t *rgb = img_load_rgb_file(fp, &iw, &ih);
        if (!rgb) continue;
        HiOvr *o = calloc(1, sizeof *o);
        o->x = x; o->y = y; o->w = w; o->h = h;
        o->img = surf_new(iw, ih);
        map_to_palette(o->img, rgb, iw, ih);
        free(rgb);
        o->next = s->ovr; s->ovr = o;
    }
    closedir(d);
}

Surface *surf_load_png(const char *name, const char *path)
{
    int w, h;
    uint8_t *rgb = img_load_rgb(path, &w, &h);
    if (!rgb) { fprintf(stderr, "[warn] Couldn't load '%s'\n", path); return NULL; }
    Surface *s = surf_create(name, w, h);
    if (s) map_to_palette(s, rgb, w, h);
    if (s && GFX_HIRES) { load_hi(s, path); load_overrides(s, path); }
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

/* ---- hi-res maps (dest native float -> source native float) ---- */
typedef struct { double dx, dy, sx, sy, kx, ky; int fx, fy; double fw, fh; } LinMap;
/* s = sx + (u - dx) * kx, or mirrored: s = sx + fw - (u - dx) * kx */
static int lin_map(const void *c, double u, double v, double *sx, double *sy)
{
    const LinMap *m = c;
    double a = (u - m->dx) * m->kx, b = (v - m->dy) * m->ky;
    *sx = m->fx ? m->sx + m->fw - a : m->sx + a;
    *sy = m->fy ? m->sy + m->fh - b : m->sy + b;
    return 1;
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
    if (gfx_hires_ok() && pw > 0 && ph > 0) {
        LinMap m = {x, y, sx, sy, 1, 1, 0, 0, 0, 0};
        gfx_hires_blit(x, y, x + pw - 1, y + ph - 1, lin_map, &m, sx, sy, sx + pw, sy + ph);
        return;
    }
    for (int j = 0; j < ph; j++) {
        int srow = sy + j;
        if (srow < 0 || srow >= sh->h) continue;
        for (int i = 0; i < pw; i++) {
            int scol = sx + i;
            if (scol < 0 || scol >= sh->w) continue;
            plot_s(x + i, y + j, sh->px[srow * sh->w + scol]);
        }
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
    if (gfx_hires_ok() && pw > 0 && ph > 0) {
        LinMap m = {x, y, sx, sy, 1, 1, fx, fy, pw, ph};
        gfx_hires_blit(x, y, x + pw - 1, y + ph - 1, lin_map, &m, sx, sy, sx + pw, sy + ph);
        return;
    }
    for (int j = 0; j < ph; j++) {
        int srow = fy ? sy + ph - 1 - j : sy + j;
        if (srow < 0 || srow >= sh->h) continue;
        for (int i = 0; i < pw; i++) {
            int scol = fx ? sx + pw - 1 - i : sx + i;
            if (scol < 0 || scol >= sh->w) continue;
            plot_s(x + i, y + j, sh->px[srow * sh->w + scol]);
        }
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
    if (gfx_hires_ok() && w > 0 && h > 0) {
        LinMap m = {dx, dy, sx, sy, 1, 1, 0, 0, 0, 0};
        gfx_hires_blit(dx, dy, dx + w - 1, dy + h - 1, lin_map, &m, sx, sy, sx + w, sy + h);
        return;
    }
    for (int j = 0; j < h; j++) {
        const uint8_t *row = sh->px + (sy + j) * sh->w + sx;
        for (int i = 0; i < w; i++) plot_s(dx + i, dy + j, row[i]);
    }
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
    if (gfx_hires_ok() && nx > i0 && ny > j0) {
        /* dest pixels dx+gx*i, i in [i0,nx): source sx + i*stx */
        int ax = gx > 0 ? dx + i0 : dx - (nx - 1), bx = gx > 0 ? dx + nx - 1 : dx - i0;
        int ay = gy > 0 ? dy + j0 : dy - (ny - 1), by = gy > 0 ? dy + ny - 1 : dy - j0;
        LinMap m = {gx > 0 ? dx : dx + 1, gy > 0 ? dy : dy + 1, sx, sy, stx, sty, gx < 0, gy < 0, 0, 0};
        gfx_hires_blit(ax, ay, bx, by, lin_map, &m, sx, sy, sx + sw, sy + sh_);
        return;
    }
    double fy = sy + j0 * sty;
    for (int j = j0; j < ny; j++, fy += sty) {
        int ty = dy + gy * j;
        int iy = (int)fy;
        if (iy >= SH) break;
        double fx = sx + i0 * stx;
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
typedef struct { double ox, oy, c, s, sx, sy, px, py; int iw, ih, ssx, ssy; } RotMap;
static int rot_map(const void *ctx, double u, double v, double *sx, double *sy)
{
    const RotMap *m = ctx;
    double du = (u - 0.5) - m->ox, dv = (v - 0.5) - m->oy;
    double lx = (m->c * du + m->s * dv) / m->sx + m->px + 0.25, ly = (m->c * dv - m->s * du) / m->sy + m->py + 0.25;
    if (lx < 0 || lx >= m->iw || ly < 0 || ly >= m->ih) return 0;
    *sx = m->ssx + lx; *sy = m->ssy + ly;
    return 1;
}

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
    if (gfx_hires_ok() && x1 >= x0 && y1 >= y0) {
        RotMap m = {ox, oy, c, s, sx, sy, px, py, iw, ih, ssx, ssy};
        gfx_hires_blit(x0, y0, x1, y1, rot_map, &m, ssx, ssy, ssx + iw, ssy + ih);
        return;
    }
    for (int Y = y0; Y <= y1; Y++)
        for (int X = x0; X <= x1; X++) {
            double du = X - ox, dv = Y - oy;
            int lx = (int)((c * du + s * dv) / sx + px + 0.25);
            int ly = (int)((c * dv - s * du) / sy + py + 0.25);
            if (lx >= 0 && lx < iw && ly >= 0 && ly < ih) {
                int gxp = ssx + lx, gyp = ssy + ly;
                if (gxp >= 0 && gxp < sh->w && gyp >= 0 && gyp < sh->h) plot_s(X, Y, sh->px[gyp * sh->w + gxp]);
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
