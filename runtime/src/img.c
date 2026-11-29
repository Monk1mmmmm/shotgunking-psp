#include "img.h"
#include "vfs.h"
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const uint8_t *p; size_t n, o; } MemRd;
static void rd(png_structp ps, png_bytep out, png_size_t n)
{
    MemRd *m = png_get_io_ptr(ps);
    if (m->o + n > m->n) png_error(ps, "eof");
    memcpy(out, m->p + m->o, n); m->o += n;
}

static uint8_t *img_decode(uint8_t *buf, size_t n, int *w, int *h, int rgba);
static uint8_t *img_load(const char *path, int *w, int *h, int rgba)
{
    size_t n;
    uint8_t *buf = vfs_read(path, &n);
    if (!buf) buf = vfs_read_root(path, &n);
    if (!buf) return NULL;
    return img_decode(buf, n, w, h, rgba);
}

/* takes ownership of buf */
static uint8_t *img_decode(uint8_t *buf, size_t n, int *w, int *h, int rgba)
{
    png_structp ps = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop pi = png_create_info_struct(ps);
    uint8_t *out = NULL;
    png_bytep *rows = NULL;
    if (setjmp(png_jmpbuf(ps))) { free(out); free(rows); out = NULL; goto done; }
    MemRd m = {buf, n, 0};
    png_set_read_fn(ps, &m, rd);
    png_read_info(ps, pi);
    int W = (int)png_get_image_width(ps, pi), H = (int)png_get_image_height(ps, pi);
    int ct = png_get_color_type(ps, pi), bd = png_get_bit_depth(ps, pi);
    if (bd == 16) png_set_strip_16(ps);
    if (ct == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(ps);
    if (ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_GRAY_ALPHA) { if (bd < 8) png_set_expand_gray_1_2_4_to_8(ps); png_set_gray_to_rgb(ps); }
    if (rgba) {
        if (png_get_valid(ps, pi, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(ps);
        png_set_filler(ps, 0xff, PNG_FILLER_AFTER);
    } else png_set_strip_alpha(ps); /* tRNS ignored */
    png_read_update_info(ps, pi);
    size_t rb = png_get_rowbytes(ps, pi);
    out = malloc(rb * (size_t)H);
    rows = malloc(sizeof *rows * (size_t)H);
    for (int y = 0; y < H; y++) rows[y] = out + rb * (size_t)y;
    png_read_image(ps, rows);
    if (rb != (size_t)W * (rgba ? 4 : 3)) { /* unexpected layout */ free(out); out = NULL; }
    *w = W; *h = H;
    free(rows);
done:
    png_destroy_read_struct(&ps, &pi, NULL);
    free(buf);
    return out;
}

uint8_t *img_load_rgb(const char *path, int *w, int *h) { return img_load(path, w, h, 0); }
/* host file path (not VFS) */
uint8_t *img_load_rgb_file(const char *path, int *w, int *h)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return NULL; }
    fclose(f);
    return img_decode(buf, (size_t)n, w, h, 0);
}
uint8_t *img_load_rgba(const char *path, int *w, int *h) { return img_load(path, w, h, 1); }

int img_unique_colors(const char *path, uint32_t *out, int max)
{
    int w, h;
    uint8_t *rgb = img_load_rgb(path, &w, &h);
    if (!rgb) return -1;
    int n = 0;
    for (int i = 0; i < w * h && n < max; i++) {
        uint32_t c = (uint32_t)rgb[i * 3] << 16 | (uint32_t)rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2];
        int k = 0;
        for (; k < n; k++) if (out[k] == c) break;
        if (k == n) out[n++] = c;
    }
    free(rgb);
    return n;
}
