/* PNG loading (libpng) via VFS: archive first, then disk root. */
#ifndef IMG_H
#define IMG_H
#include <stdint.h>
/* decode to RGB24 (alpha ignored); malloc'd, caller frees */
uint8_t *img_load_rgb(const char *path, int *w, int *h);
uint8_t *img_load_rgba(const char *path, int *w, int *h);
uint8_t *img_load_rgb_file(const char *path, int *w, int *h);
/* unique colors in raster order (palette("x.png")) */
int img_unique_colors(const char *path, uint32_t *out, int max);
#endif
