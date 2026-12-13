/* Sugar graphics core: 8-bit indexed surfaces, draw state, primitives. Spec: docs/api/graphics.md */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>

typedef struct Grid { int cw, ch, ox, oy, cols, rows, count; } Grid;

typedef struct Surface {
    int w, h;
    uint8_t *px;          /* w*h bytes */
    char name[64];
    Grid grid;            /* grid stored with the surface (sprgrid) */
    int protect;
    /* PSP path (GFX_HIRES): the screen keeps a 2x buffer that all draws go to (exact 2x pixels);
       in half mode draws land 1:1 (native-size art) anchored at a point, for compact HUD parts */
    uint8_t *hpx; int hw, hh;
    /* GE renderer (PSP): gpu = this screen's 2x buffer is the GE's index buffer in VRAM (hpx unused meanwhile);
       gwb = frame the pixels were last written back for the GE, gtex/gtw = 16-aligned copy for odd widths */
    int gpu;
    uint32_t gwb;
    uint8_t *gtex; int gtw;
    uint32_t glist;       /* GE list (g_listgen) that last used it as a texture */
} Surface;

extern int GFX_HIRES;                       /* 2x screen buffer (PSP) */
extern int HS_HALF, HS_AX, HS_AY;           /* half mode: target pixel x -> buffer x + HS_AX (1:1) */
static inline int HX(int x) { return HS_HALF ? x + HS_AX : 2 * x; }
static inline int HY(int y) { return HS_HALF ? y + HS_AY : 2 * y; }
void surf_enable_hires(Surface *s);
void gfx_half(int on, int ax, int ay);      /* ax,ay: anchor in target coords */
typedef struct DrawState {
    Surface *target;
    int camx, camy;
    int cx0, cx1, cy0, cy1;     /* clip, inclusive */
    uint8_t col1, col2;
    uint8_t drawpal[256];
    uint16_t fillp;
    uint8_t fillp_twocolor;
    uint8_t palt[256];
    uint32_t sfillp[256];       /* hi16 pattern, lo16 color pair */
    uint8_t *blend;             /* 65536: [dst<<8 | src] */
    Surface *sheet;
    Grid sheet_grid, grid;      /* sheet's stored grid copy / active grid */
    int blend_identity;
    int blend_nonid;            /* entries that differ from identity (blend_identity = !blend_nonid) */
    uint32_t pal_ver;           /* bumped on every drawpal / palt / sfillp change (GE CLUT cache) */
    int sfillp_npat;            /* sfillp entries with a pattern (GE: per-pixel path while > 0) */
} DrawState;

/* GE renderer hooks (plat_psp.c). Coordinates in 2x-buffer pixels; everything is already clipped. */
#ifdef __PSP__
void gpu_run(const uint8_t *src, int step, int n, int bx, int by, int scale);   /* src: pixels of ST->sheet */
int  gpu_rect(int sx, int sy, int w, int h, int fx, int fy, int tx, int ty);   /* 1 = drawn */
void gpu_fill(int x0, int y0, int x1, int y1, int c);                              /* [x0,x1) x [y0,y1) */
int  gpu_get(int x, int y);
void gpu_set(int x, int y, int c);
void gpu_clear(int c);
void gpu_pattern(int x0, int y0, int x1, int y1, unsigned pat, int c1, int c2, int two);   /* fillp span */
void gpu_target_changed(Surface *s);
void gpu_dirty(Surface *s);
int  gpu_rot(const uint8_t *buf, const uint8_t *mask, int w, int h, int x0, int y0);   /* rotated sprite texels, 1 = drawn */                   /* CPU changed s's pixels (texture write-back) */
#endif

extern DrawState *ST;
#define ST_BLEND_ID (ST->blend_identity ? ST->blend : (const uint8_t *)0)
/* write colour c to the buffer block of target pixel (x,y), bounds-checked */
static inline void gfx_hblock(Surface *T, int x, int y, int c, const uint8_t *blend)
{
#ifdef __PSP__
    if (T->gpu) {
        int x0 = HX(x), x1 = HX(x + 1), y0 = HY(y), y1 = HY(y + 1);
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > T->hw) x1 = T->hw;
        if (y1 > T->hh) y1 = T->hh;
        if (x1 <= x0 || y1 <= y0) return;
        if (blend == ST_BLEND_ID) { gpu_fill(x0, y0, x1, y1, c); return; }
        for (int yy = y0; yy < y1; yy++)
            for (int xx = x0; xx < x1; xx++) gpu_set(xx, yy, blend[(gpu_get(xx, yy) << 8) | c]);
        return;
    }
#endif
    if (!HS_HALF) {   /* common case: a full 2x2 block inside the buffer */
        unsigned x0 = 2u * (unsigned)x, y0 = 2u * (unsigned)y;
        if (x0 + 2 <= (unsigned)T->hw && y0 + 2 <= (unsigned)T->hh) {
            uint8_t *p = &T->hpx[y0 * (unsigned)T->hw + x0], *q = p + T->hw;
            if (blend == ST_BLEND_ID) { p[0] = p[1] = q[0] = q[1] = (uint8_t)c; return; }
            p[0] = blend[(p[0] << 8) | c]; p[1] = blend[(p[1] << 8) | c];
            q[0] = blend[(q[0] << 8) | c]; q[1] = blend[(q[1] << 8) | c];
            return;
        }
    }
    int x0 = HX(x), x1 = HX(x + 1), y0 = HY(y), y1 = HY(y + 1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > T->hw) x1 = T->hw;
    if (y1 > T->hh) y1 = T->hh;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) { uint8_t *p = &T->hpx[yy * T->hw + xx]; *p = blend[(*p << 8) | c]; }
}

extern uint32_t PAL_RGB[256];  /* ARGB */
extern int PAL_N;
extern uint8_t DISP_PAL[256];  /* display palette (window) */
extern int PAL_DARK, PAL_BRIGHT;

void gfx_init(Surface *screen);
Surface *surf_new(int w, int h);
void surf_free(Surface *s);

void gfx_set_target(Surface *s);     /* resets clip, keeps camera */
void gfx_set_palette(const uint32_t *rgb, int n);
void gfx_pal_reset(void);
void gfx_blend_reset(void);
void gfx_sfillp_reset(void);
void gfx_set_color(int pair);        /* pair & 0xffff */

/* target-space (camera applied, already clipped) */
void gfx_plot(int x, int y);
void gfx_hline(int y, int x0, int x1); /* clamps to clip, skips if y out */
void gfx_vline(int x, int y0, int y1);

/* world-space primitives (apply camera + clip) */
void gfx_cls(int c);
void gfx_pset(int x, int y);
int  gfx_pget(int x, int y);
void gfx_line(int x0, int y0, int x1, int y1);
void gfx_rect(int x0, int y0, int x1, int y1);
void gfx_rectfill(int x0, int y0, int x1, int y1);
void gfx_circ(int x, int y, double r, int fill);
void gfx_rrect(int x, int y, int w, int h, int r, int fill);
void gfx_trifill(int x0, int y0, int x1, int y1, int x2, int y2);
void gfx_oval(int x0, int y0, int x1, int y1, int fill);

/* sprite pixel write (sfillp -> palt -> drawpal -> blend); tx,ty target coords, already clipped */
static inline int gfx_sprite_color(int tx, int ty, uint8_t s)   /* -1 = transparent */
{
    uint32_t e = ST->sfillp[s];
    int bit = (int)((e >> 16) >> (((ty & 3) << 2) | (tx & 3))) & 1;
    uint8_t c = bit ? (uint8_t)(e >> 8) : (uint8_t)e;
    return ST->palt[c] ? -1 : ST->drawpal[c];
}
static inline void gfx_sprite_px(int tx, int ty, uint8_t s)
{
    int c = gfx_sprite_color(tx, ty, s);
    if (c < 0) return;
    Surface *T = ST->target;
    if (T->hpx) { gfx_hblock(T, tx, ty, c, ST->blend); return; }
    uint8_t *p = &T->px[ty * T->w + tx];
    *p = ST->blend[(*p << 8) | c];
}


/* palette -> RGB conversion of a surface through display palette */
void gfx_to_rgb(const Surface *s, uint8_t *rgb);
#endif
