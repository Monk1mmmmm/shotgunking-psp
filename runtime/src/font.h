/* Sugar fonts: 1-bpp glyph tables keyed by UTF-16 code unit. Spec: docs/api/text_fonts.md */
#ifndef FONT_H
#define FONT_H
#include <stdint.h>
#include <stddef.h>

typedef struct Glyph { uint8_t w, h; int8_t xoff, yoff, adv; uint32_t off; } Glyph;

typedef struct Font {
    char name[64];
    uint8_t space;
    int maxadv, top, bottom, dy, h;
    struct Font *fallback;
    uint8_t *bits; size_t nbits, capbits;   /* glyph bitmaps, LSB-first, unpadded rows */
    uint16_t *cp; Glyph *g; int n, cap;      /* sorted by cp */
    int16_t fast[256];                       /* index for cp < 256, -1 = none */
} Font;

/* registry */
Font *font_find(const char *name);           /* names then aliases */
void font_register(Font *f);                 /* replaces same name */
int  font_delete(const char *name);
void font_alias(const char *alias, Font *f);
extern Font *FONT_CUR, *FONT_DEFAULT;

/* loaders, all return registered font or NULL */
Font *font_from_hex(const char *name, const char *data);
Font *font_from_png(const char *name, const char *path, const char *chars_utf8, int spacing);
Font *font_from_ttf(const char *name, const char *path, int size);
void  font_builtins_init(const char *dir);   /* <dir>/<name>.txt hex strings */
Font *font_default_fallback(int m);

/* glyph lookup with fallback chain (spec §1); ' ' -> NULL */
const Glyph *font_lookup(Font *f, uint16_t ch, int *ydelta, Font **out);

/* text, UTF-16 code units */
int utf8_to_u16(const char *s, size_t len, uint16_t **out);
int text_strwidth(Font *f, const uint16_t *s, int n);
int text_strheight(Font *f, const uint16_t *s, int n, int w);
int text_print(const uint16_t *s, int n, int x, int y);          /* world coords, returns pen x */
int text_bprint(const uint16_t *s, int n, int x, int y, int w);  /* returns y below last line */
#endif
