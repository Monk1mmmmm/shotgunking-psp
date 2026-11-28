/* Named surfaces, spritesheet/grid, sprite blits (docs/api/sprites_surfaces.md). */
#ifndef SURF_H
#define SURF_H
#include "gfx.h"

Surface *surf_find(const char *name);
Surface *surf_create(const char *name, int w, int h);      /* replaces existing */
Surface *surf_load_png(const char *name, const char *path); /* nearest-palette mapping */
int      surf_delete(const char *name);
const char *surf_autoname(void);

void grid_compute(Grid *g, int W, int H, int ox, int oy, int cw, int ch, int cols);
void sheet_set(Surface *s);

void spr_cell(unsigned n, int x, int y);
void spr_ext(unsigned n, int x, int y, double w, double h, int fx, int fy);
void sspr6(int sx, int sy, int sw, int sh, int dx, int dy);
void sspr8(int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh);
void aspr(unsigned n, int x, int y, double a, double w, double h, double sx, double sy, double px, double py);
void asspr(int ssx, int ssy, int sw, int sh, int x, int y, double a, double sx, double sy, double px, double py);
double cos_t(double a);
double sin_t(double a);
#endif
