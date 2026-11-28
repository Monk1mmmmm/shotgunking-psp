/* Minimal RGB PNG writer (zlib) for headless frame dumps. */
#ifndef PNGOUT_H
#define PNGOUT_H
#include <stdint.h>
int png_write_rgb(const char *path, const uint8_t *rgb, int w, int h); /* rgb: w*h*3 */
#endif
