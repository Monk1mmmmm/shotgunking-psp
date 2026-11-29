/* Font registry, loaders and text layout. Spec: docs/api/text_fonts.md (section numbers in comments). */
#include "font.h"
#include "gfx.h"
#include "img.h"
#include "vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef HAVE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

#define MAX_FONTS 32
#define MAX_ALIAS 16
static Font *g_fonts[MAX_FONTS];
static struct { char name[64]; Font *f; } g_alias[MAX_ALIAS];
static int g_nalias;
Font *FONT_CUR, *FONT_DEFAULT;

/* ---------- registry (§5) ---------- */
static Font *find_exact(const char *name)
{
    for (int i = 0; i < MAX_FONTS; i++)
        if (g_fonts[i] && !strcmp(g_fonts[i]->name, name)) return g_fonts[i];
    return NULL;
}

Font *font_find(const char *name)
{
    Font *f = find_exact(name);
    if (f) return f;
    for (int i = 0; i < g_nalias; i++)
        if (!strcmp(g_alias[i].name, name)) return g_alias[i].f;
    return NULL;
}

static void font_free(Font *f)
{
    if (!f) return;
    free(f->bits); free(f->cp); free(f->g); free(f);
}

static void repoint(Font *old, Font *nw)
{
    for (int i = 0; i < MAX_FONTS; i++)
        if (g_fonts[i] && g_fonts[i]->fallback == old) g_fonts[i]->fallback = nw;
    for (int i = 0; i < g_nalias; i++)
        if (g_alias[i].f == old) g_alias[i].f = nw;
    if (FONT_CUR == old) FONT_CUR = nw;
    if (FONT_DEFAULT == old) FONT_DEFAULT = nw;
}

void font_register(Font *f)
{
    for (int i = 0; i < MAX_FONTS; i++)
        if (g_fonts[i] && !strcmp(g_fonts[i]->name, f->name)) {
            Font *old = g_fonts[i];
            g_fonts[i] = f;
            repoint(old, f);
            if (f->fallback == old) f->fallback = NULL;
            font_free(old);
            return;
        }
    for (int i = 0; i < MAX_FONTS; i++)
        if (!g_fonts[i]) {
            g_fonts[i] = f;
            if (!FONT_DEFAULT) FONT_DEFAULT = f;
            if (!FONT_CUR) FONT_CUR = f;
            return;
        }
    fprintf(stderr, "[error] too many fonts\n");
    font_free(f);
}

int font_delete(const char *name)
{
    for (int i = 0; i < MAX_FONTS; i++)
        if (g_fonts[i] && !strcmp(g_fonts[i]->name, name)) {
            Font *old = g_fonts[i];
            g_fonts[i] = NULL;
            repoint(old, NULL);
            font_free(old);
            return 1;
        }
    return 0;
}

void font_alias(const char *alias, Font *f)
{
    for (int i = 0; i < g_nalias; i++)
        if (!strcmp(g_alias[i].name, alias)) { g_alias[i].f = f; return; }
    if (g_nalias < MAX_ALIAS) {
        snprintf(g_alias[g_nalias].name, sizeof g_alias[0].name, "%s", alias);
        g_alias[g_nalias++].f = f;
    }
}

/* §6d */
Font *font_default_fallback(int m)
{
    if (m < 4) { Font *t = find_exact("thin"); if (t) return t; }
    if (m <= 5) return find_exact("console");
    return find_exact("icono");
}

/* ---------- builder ---------- */
static Font *font_new(const char *name)
{
    Font *f = calloc(1, sizeof *f);
    snprintf(f->name, sizeof f->name, "%s", name);
    memset(f->fast, 0xff, sizeof f->fast);
    return f;
}

static int find_idx(const Font *f, uint16_t ch)
{
    if (ch < 256) return f->fast[ch];
    int lo = 0, hi = f->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (f->cp[m] == ch) return m;
        if (f->cp[m] < ch) lo = m + 1; else hi = m - 1;
    }
    return -1;
}

/* bitmap: 1 byte per pixel (nonzero = ink), w*h */
static void add_glyph(Font *f, uint16_t ch, int w, int h, int xoff, int yoff, int adv, const uint8_t *px)
{
    size_t nb = ((size_t)w * h + 7) / 8;
    if (f->nbits + nb > f->capbits) {
        f->capbits = (f->nbits + nb) * 2 + 64;
        f->bits = realloc(f->bits, f->capbits);
    }
    uint32_t off = (uint32_t)f->nbits;
    memset(f->bits + off, 0, nb);
    for (int i = 0; i < w * h; i++) if (px[i]) f->bits[off + (i >> 3)] |= (uint8_t)(1 << (i & 7));
    f->nbits += nb;
    Glyph g = {(uint8_t)w, (uint8_t)h, (int8_t)xoff, (int8_t)yoff, (int8_t)adv, off};
    /* sorted insert / replace */
    int lo = 0, hi = f->n;
    while (lo < hi) { int m = (lo + hi) >> 1; if (f->cp[m] < ch) lo = m + 1; else hi = m; }
    if (lo < f->n && f->cp[lo] == ch) { f->g[lo] = g; return; }
    if (f->n == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 128;
        f->cp = realloc(f->cp, sizeof *f->cp * (size_t)f->cap);
        f->g = realloc(f->g, sizeof *f->g * (size_t)f->cap);
    }
    memmove(f->cp + lo + 1, f->cp + lo, sizeof *f->cp * (size_t)(f->n - lo));
    memmove(f->g + lo + 1, f->g + lo, sizeof *f->g * (size_t)(f->n - lo));
    f->cp[lo] = ch; f->g[lo] = g; f->n++;
    memset(f->fast, 0xff, sizeof f->fast);
    for (int i = 0; i < f->n && f->cp[i] < 256; i++) f->fast[f->cp[i]] = (int16_t)i;
}

/* ---------- hex format (§8, §6c) ---------- */
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }
static unsigned hexn(const char *s, int n) { unsigned v = 0; for (int i = 0; i < n; i++) v = v * 16 + (unsigned)hexv(s[i]); return v; }

Font *font_from_hex(const char *name, const char *data)
{
    for (const char *c = data; *c; c++)
        if (!strchr("0123456789ABCDEFabcdef|=", *c)) { fprintf(stderr, "[error] data format is wrong.\n"); return NULL; }
    const char *last = strrchr(data, '|');
    if (!last) { fprintf(stderr, "[error] data format is wrong.\n"); return NULL; }
    const char *blob = last + 1;
    size_t bloblen = strlen(blob) / 2;
    Font *f = font_new(name);
    const char *p = data, *bar = strchr(p, '|');
    f->space = (uint8_t)hexn(p, (int)(bar - p));
    int maxw = 0, bottom = 0;
    static uint8_t px[256 * 256];
    for (p = bar + 1; p < last; p = bar + 1) {
        bar = strchr(p, '|');
        const char *eq = memchr(p, '=', (size_t)(bar - p));
        if (!eq || bar - eq - 1 < 11) continue;
        uint16_t ch = (uint16_t)hexn(p, (int)(eq - p));
        const char *q = eq + 1;
        int w = (int)hexn(q, 2), h = (int)hexn(q + 2, 2);
        int xo = (int)hexn(q + 4, 2) - 0x80, yo = (int)hexn(q + 6, 2) - 0x80, adv = (int)hexn(q + 8, 2) - 0x80;
        unsigned off = hexn(q + 10, (int)(bar - q - 10));
        for (int i = 0; i < w * h; i++) {
            size_t byte = off + (size_t)(i >> 3);
            px[i] = byte < bloblen ? (uint8_t)((hexn(blob + byte * 2, 2) >> (i & 7)) & 1) : 0;
        }
        add_glyph(f, ch, w, h, xo, yo, adv, px);
        if (w > maxw) maxw = w;
        if (yo + h > bottom) bottom = yo + h;
    }
    f->maxadv = maxw + 1; f->top = 0; f->bottom = bottom; f->h = bottom + 2; f->dy = 0;
    f->fallback = font_default_fallback(maxw);
    font_register(f);
    return f;
}

void font_builtins_init(const char *dir)
{
    static const char *names[] = {"big", "console", "icons", "old_console", "thin"};
    for (int i = 0; i < 5; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.txt", dir, names[i]);
        FILE *fp = fopen(path, "rb");
        if (!fp) { fprintf(stderr, "[warn] builtin font %s missing (run tools/decode_builtin_fonts.py --hex)\n", path); continue; }
        fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
        char *s = malloc((size_t)n + 1);
        size_t got = fread(s, 1, (size_t)n, fp); s[got] = 0;
        fclose(fp);
        while (got && (s[got - 1] == '\n' || s[got - 1] == '\r')) s[--got] = 0;
        font_from_hex(names[i], s);
        free(s);
    }
    Font *t = find_exact("thin");
    if (t) { FONT_DEFAULT = FONT_CUR = t; }
    const char *al[][2] = {{"t", "thin"}, {"c", "console"}, {"b", "big"}, {"i", "icons"}};
    for (int i = 0; i < 4; i++) { Font *f = find_exact(al[i][1]); if (f) font_alias(al[i][0], f); }
}

/* ---------- PNG column scan (§6a) ---------- */
Font *font_from_png(const char *name, const char *path, const char *chars_utf8, int spacing)
{
    int W, H;
    uint8_t *img = img_load_rgba(path, &W, &H);
    if (!img) { fprintf(stderr, "[warn] Couldn't load font image '%s'\n", path); return NULL; }
    uint16_t *chars; int nch = utf8_to_u16(chars_utf8, strlen(chars_utf8), &chars);
    uint32_t *pix = (uint32_t *)img;  /* compare raw RGBA words */
    uint32_t bg = pix[0];
    Font *f = font_new(name);
    int start = 0, ci = 0, minInk = W, lastInk = 0, top = H - 1, bottom = 0, maxw = 0, fbottom = 0;
    uint8_t *gp = malloc((size_t)W * H + 1);
    for (int x = 0; x < W && ci < nch; x++) {
        int colAny = 0, colInk = 0, ctop = 0, cbot = 0, run = 0;
        for (int y = 0; y < H; y++) {
            int nb = pix[y * W + x] != bg;
            if (y == H - 1) {
                if (run) { cbot = H - 1; run = 0; }
                if (nb) { if (!colAny) ctop = y; colAny = run = 1; }
            } else if (nb) { colInk = 1; if (!colAny) ctop = y; colAny = run = 1; }
            else if (run) { run = 0; cbot = y; }
        }
        if (colAny) {
            if (colInk) { lastInk = x; if (x < minInk) minInk = x; }
            if (ctop < top) top = ctop;
            if (cbot > bottom) bottom = cbot;
            continue;
        }
        if (x == start) { start = x + 1; continue; }
        int cell = x - start;
        int gw = lastInk + 1 - minInk, gh = bottom - top;
        if (gw < 0) gw = 0;
        if (gh < 0) gh = 0;
        for (int yy = 0; yy < gh; yy++)
            for (int xx = 0; xx < gw; xx++)
                gp[yy * gw + xx] = pix[(top + yy) * W + minInk + xx] != bg;
        uint16_t cp = chars[ci++];
        add_glyph(f, cp, gw, gh, minInk - start, top, cell + spacing, gp);
        if (cp == ' ' || f->space == 0) f->space = (uint8_t)(cell + 1);
        if (gw > maxw) maxw = gw;
        if (top + gh > fbottom) fbottom = top + gh;
        start = x + 1; minInk = W; lastInk = 0; top = H - 1; bottom = 0;
    }
    free(gp); free(chars); free(img);
    f->maxadv = maxw + 1; f->top = 0; f->bottom = fbottom; f->h = fbottom + 2; f->dy = 0;
    f->fallback = font_default_fallback(maxw);
    font_register(f);
    return f;
}

/* ---------- TTF via FreeType mono (§6b) ---------- */
Font *font_from_ttf(const char *name, const char *path, int size)
{
#ifdef HAVE_FREETYPE
    static FT_Library lib;
    if (!lib && FT_Init_FreeType(&lib)) return NULL;
    size_t n;
    uint8_t *buf = vfs_read(path, &n);
    if (!buf) buf = vfs_read_root(path, &n);
    if (!buf) { fprintf(stderr, "[error] Could not open %s font: not found\n", path); return NULL; }
    FT_Face face;
    if (FT_New_Memory_Face(lib, buf, (FT_Long)n, 0, &face)) { fprintf(stderr, "[error] Could not open %s font\n", path); free(buf); return NULL; }
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)size);
    Font *f = font_new(name);
    int top = 0, bottom = 0, maxadv = 0, first = 1;
    uint8_t *px = NULL; size_t pxcap = 0;
    FT_UInt gi;
    for (FT_ULong cp = FT_Get_First_Char(face, &gi); gi; cp = FT_Get_Next_Char(face, cp, &gi)) {
        if (FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT)) { fprintf(stderr, "[warn] Failed to load char %lu from %s font\n", cp, path); continue; }
        FT_GlyphSlot sl = face->glyph;
        if (sl->format != FT_GLYPH_FORMAT_BITMAP && FT_Render_Glyph(sl, FT_RENDER_MODE_MONO)) continue;
        FT_Bitmap *b = &sl->bitmap;
        int w = (int)b->width, h = (int)b->rows;
        if ((size_t)w * h + 1 > pxcap) { pxcap = (size_t)w * h + 1; px = realloc(px, pxcap); }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t *row = b->buffer + y * b->pitch;
                px[y * w + x] = b->pixel_mode == FT_PIXEL_MODE_MONO ? (row[x >> 3] >> (7 - (x & 7))) & 1 : row[x] >= 128;
            }
        int adv = (int8_t)(sl->advance.x >> 6), yo = -sl->bitmap_top;
        add_glyph(f, (uint16_t)(cp & 0xffff), w, h, sl->bitmap_left, yo, adv, px);
        if (cp == 0x20) f->space = (uint8_t)adv;
        if (first || yo < top) top = yo;
        if (first || yo + h > bottom) bottom = yo + h;
        if (adv > maxadv) maxadv = adv;
        first = 0;
    }
    free(px);
    FT_Done_Face(face);
    free(buf);
    f->maxadv = maxadv; f->top = top; f->bottom = bottom; f->h = size; f->dy = 0;
    f->fallback = font_default_fallback(maxadv - 1);
    font_register(f);
    return f;
#else
    fprintf(stderr, "[warn] TTF font '%s' unsupported in this build\n", path);
    return NULL;
#endif
}

/* ---------- lookup (§1) ---------- */
const Glyph *font_lookup(Font *f, uint16_t ch, int *ydelta, Font **out)
{
    if (ch == 0x20) return NULL;
    for (int guard = 0; f && guard < 16; guard++) {
        int i = find_idx(f, ch);
        if (i >= 0) { if (out) *out = f; return &f->g[i]; }
        if (!f->fallback) return NULL;
        if (ydelta) *ydelta = *ydelta - f->dy + f->fallback->dy;
        f = f->fallback;
    }
    return NULL;
}

/* ---------- UTF-8 -> UTF-16 ---------- */
int utf8_to_u16(const char *s, size_t len, uint16_t **out)
{
    uint16_t *o = malloc(sizeof *o * (len * 2 + 1));
    int n = 0;
    const uint8_t *p = (const uint8_t *)s, *e = p + len;
    while (p < e) {
        uint32_t c = *p++;
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (extra) c &= (0x3f >> extra);
        for (; extra && p < e; extra--) c = (c << 6) | (*p++ & 0x3f);
        if (c >= 0x10000) { c -= 0x10000; o[n++] = (uint16_t)(0xd800 | (c >> 10)); o[n++] = (uint16_t)(0xdc00 | (c & 0x3ff)); }
        else o[n++] = (uint16_t)c;
    }
    *out = o;
    return n;
}

/* ---------- measure (§4) ---------- */
int text_strwidth(Font *f, const uint16_t *s, int n)
{
    if (!f) return 0;
    int sum = 0;
    for (int i = 0; i < n; i++) {
        const Glyph *g = font_lookup(f, s[i], NULL, NULL);
        sum += g ? g->adv : f->space;
    }
    return sum;
}

static int adv_of(Font *f, uint16_t ch)
{
    if (ch == ' ' || ch == '\t') return f->space;
    const Glyph *g = font_lookup(f, ch, NULL, NULL);
    if (!g) g = font_lookup(f, 0x2B1C, NULL, NULL);
    return g ? g->adv : f->space;
}

int text_strheight(Font *f, const uint16_t *s, int n, int w)
{
    if (!f) return 0;
    if (w < 1) return f->h;
    if (n == 0) return 0;
    int total = 0, ls = 0, lw = 0, lastSp = 0, wAtSp = 0;
    for (int p = 0; p < n; p++) {
        uint16_t ch = s[p];
        if (ch == '\n') { total += f->h; ls = p + 1; lw = 0; continue; }
        int adv = adv_of(f, ch);
        if (ch == ' ' || ch == '\t') { lastSp = p; wAtSp = lw + adv; }
        int nw = lw + adv;
        if (nw > w) {
            total += f->h;
            if (ls < lastSp) { ls = lastSp + 1; lw = nw - wAtSp; }
            else { ls = p; lw = adv; }
        } else lw = nw;
    }
    if (ls < n) total += f->h;
    return total;
}

/* ---------- draw ---------- */
static void blit_glyph(const Glyph *g, const Font *gf, int x, int y)
{
    const uint8_t *b = gf->bits + g->off;
    for (int r = 0; r < g->h; r++) {
        int ty = y + r;
        if (ty < ST->cy0 || ty > ST->cy1) continue;
        for (int c = 0; c < g->w; c++) {
            int i = r * g->w + c, tx = x + c;
            if (((b[i >> 3] >> (i & 7)) & 1) && tx >= ST->cx0 && tx <= ST->cx1) gfx_plot(tx, ty);
        }
    }
}

/* draws [a,b) at pen X, line top Y (screen). returns pen */
static int draw_run(Font *F, const uint16_t *s, int a, int b, int X, int Y, int draw)
{
    int pen = X;
    for (int i = a; i < b; i++) {
        uint16_t ch = s[i];
        if (ch == ' ' || ch == '\t') pen += F->space;
        else {
            int yd = 0; Font *gf = NULL;
            const Glyph *g = font_lookup(F, ch, &yd, &gf);
            if (!g) { yd = 0; g = font_lookup(F, 0x2B1C, &yd, &gf); }
            if (g) { if (draw) blit_glyph(g, gf, pen + g->xoff, Y + yd + g->yoff); pen += g->adv; }
            else pen += F->space;
        }
        if (pen > ST->cx1) break;
    }
    return pen;
}

/* §2 */
int text_print(const uint16_t *s, int n, int x, int y)
{
    Font *F = FONT_CUR;
    if (!F) { fprintf(stderr, "[warn] Attempt to draw text but no font is set.\n"); return x; }
    if (n == 0) return x;
    int X = x - ST->camx, Y = y - ST->camy + F->dy;
    if (ST->cy1 < Y + F->top || Y + F->bottom < ST->cy0 || X > ST->cx1 || X + F->maxadv * n < ST->cx0)
        return x + text_strwidth(F, s, n);
    return draw_run(F, s, 0, n, X, Y, 1) + ST->camx;
}

/* §3 (align/psyms omitted: game disables psyms) */
int text_bprint(const uint16_t *s, int n, int x, int y, int w)
{
    Font *F = FONT_CUR;
    if (!F) { fprintf(stderr, "[warn] Attempt to draw text but no font is set.\n"); return y; }
    if (n == 0) return y;
    int Y = y - ST->camy + F->dy;
    if (ST->cy1 < Y + F->top) return Y + text_strheight(F, s, n, w);
    int X = x - ST->camx;
    if (X > ST->cx1 || X + w < ST->cx0) return Y + text_strheight(F, s, n, w);
    int ls = 0, lw = 0, lastSp = 0, wAtSp = 0;
#define LINE(a, b) do { draw_run(F, s, (a), (b), X, Y, ST->cy0 <= Y + F->bottom); Y += F->h; } while (0)
    int p = 0;
    while (Y + F->top <= ST->cy1) {
        uint16_t ch = s[p];
        if (ch == '\n') { LINE(ls, p); ls = p + 1; lw = 0; }
        else {
            int adv = adv_of(F, ch);
            if (ch == ' ' || ch == '\t') { lastSp = p; wAtSp = lw + adv; }
            int nw = lw + adv;
            if (nw > w) {
                if (ls < lastSp) { LINE(ls, lastSp); ls = lastSp + 1; lw = nw - wAtSp; }
                else { LINE(ls, p); ls = p; lw = adv; }
            } else lw = nw;
        }
        p++;
        if (p >= n) {
            if (ls < n) LINE(ls, n);
            return Y + ST->camy - F->dy;
        }
    }
#undef LINE
    Y += text_strheight(F, s + ls, n - ls, w);
    return Y + ST->camy - F->dy;
}
