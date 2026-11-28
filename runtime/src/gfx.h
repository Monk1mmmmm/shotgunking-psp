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
} Surface;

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
static inline void gfx_sprite_px(int tx, int ty, uint8_t s)
{
    uint32_t e = ST->sfillp[s];
    int bit = (int)((e >> 16) >> (((ty & 3) << 2) | (tx & 3))) & 1;
    uint8_t c = bit ? (uint8_t)(e >> 8) : (uint8_t)e;
    if (ST->palt[c]) return;
    uint8_t *p = &ST->target->px[ty * ST->target->w + tx];
    *p = ST->blend[(*p << 8) | ST->drawpal[c]];
}

/* palette -> RGB conversion of a surface through display palette */
void gfx_to_rgb(const Surface *s, uint8_t *rgb);
#endif
