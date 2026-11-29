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
    /* PSP hi-res path (GFX_HIRES): screen keeps a 1.5x buffer that all draws go to;
       sprite sheets may carry a 1.5x companion used when blitting onto a hi-res target */
    uint8_t *hpx; int hw, hh;
    struct Surface *hi;
    struct HiOvr *ovr;    /* hand-made art for exact source rects (odd-sized sprites) */
} Surface;
typedef struct HiOvr { int x, y, w, h; Surface *img; struct HiOvr *next; } HiOvr;

extern int GFX_HIRES;                       /* 1.5x render path enabled (PSP) */
static inline int H0(int v) { return (3 * v) >> 1; }   /* floor(1.5*v), also for negatives */
void surf_enable_hires(Surface *s);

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
} DrawState;

extern DrawState *ST;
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
    if (T->hpx) {   /* native-res source on hi-res target: fill the 1.5x block */
        for (int yy = H0(ty); yy < H0(ty + 1); yy++)
            for (int xx = H0(tx); xx < H0(tx + 1); xx++) { uint8_t *p = &T->hpx[yy * T->hw + xx]; *p = ST->blend[(*p << 8) | c]; }
        return;
    }
    uint8_t *p = &T->px[ty * T->w + tx];
    *p = ST->blend[(*p << 8) | c];
}

/* hi-res sprite blit: native clipped dest rect [x0..x1]x[y0..y1] (target coords); map() turns a native
   dest point (pixel-center floats) into a native source point; samples ST->sheet->hi, clamped to src rect */
typedef int (*HiMap)(const void *ctx, double u, double v, double *sx, double *sy);
void gfx_hires_blit(int x0, int y0, int x1, int y1, HiMap map, const void *ctx, int srx0, int sry0, int srx1, int sry1);
static inline int gfx_hires_ok(void) { return ST->target->hpx && ST->sheet && (ST->sheet->hi || ST->sheet->ovr); }

/* palette -> RGB conversion of a surface through display palette */
void gfx_to_rgb(const Surface *s, uint8_t *rgb);
#endif
