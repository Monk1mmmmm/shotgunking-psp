/* Lua bindings for graphics state + primitives (docs/api/graphics.md). */
#include "host.h"
#include "gfx.h"
#include "win.h"
#include "img.h"
#include <math.h>
#include <string.h>

/* arg conversion (graphics.md 0): missing -> 0; F = floor; T = trunc */
static double N(lua_State *L, int i) { return lua_tonumber(L, i); }
/* floor to int without the double round trip (on the PSP a float -> double -> floor -> int is three soft-float
   library calls per coordinate); the same result for every value in int range */
static int F(lua_State *L, int i)
{
    lua_Number n = lua_tonumber(L, i);
    int r = (int)n;
    return (lua_Number)r > n ? r - 1 : r;
}
static int T(lua_State *L, int i) { return (int)N(L, i); }
static void opt_color(lua_State *L, int i) { if (lua_gettop(L) >= i) gfx_set_color(F(L, i) & 0xffff); }

static int l_camera(lua_State *L)
{
    if (lua_gettop(L) == 0) { ST->camx = ST->camy = 0; return 0; }
    ST->camx = F(L, 1); ST->camy = F(L, 2);
    return 0;
}
static int l_tcamera(lua_State *L) { ST->camx += T(L, 1); ST->camy += T(L, 2); return 0; }

static int l_clip(lua_State *L)
{
    Surface *t = ST->target;
    if (lua_gettop(L) == 0) { gfx_set_target(t); return 0; }
    int x = F(L, 1), y = F(L, 2), w = T(L, 3), h = T(L, 4);
    if (lua_gettop(L) >= 5 && lua_toboolean(L, 5)) { x -= ST->camx; y -= ST->camy; }
    ST->cx0 = x > 0 ? x : 0; ST->cy0 = y > 0 ? y : 0;
    ST->cx1 = (x + w < t->w ? x + w : t->w) - 1;
    ST->cy1 = (y + h < t->h ? y + h : t->h) - 1;
    return 0;
}

static int l_color(lua_State *L)
{
    int n = lua_gettop(L);
    if (n == 0) gfx_set_color(0);
    else if (n == 1) gfx_set_color(F(L, 1) & 0xffff);
    else { ST->col1 = (uint8_t)F(L, 1); ST->col2 = (uint8_t)F(L, 2); }
    return 0;
}

static int l_pal(lua_State *L)
{
    ST->pal_ver++;
    int n = lua_gettop(L);
    if (n == 0) { gfx_pal_reset(); return 0; }
    if (lua_istable(L, 1)) {
        int disp = lua_toboolean(L, 2);
        lua_pushnil(L);
        while (lua_next(L, 1)) {
            int a = F(L, -2) & 0xff, b = F(L, -1) & 0xff;
            if (disp) DISP_PAL[a] = (uint8_t)b; else ST->drawpal[a] = (uint8_t)b;
            lua_pop(L, 1);
        }
        return 0;
    }
    int a = F(L, 1) & 0xff, b = F(L, 2) & 0xff;
    if (n >= 3 && lua_toboolean(L, 3)) DISP_PAL[a] = (uint8_t)b;
    else ST->drawpal[a] = (uint8_t)b;
    return 0;
}

static int l_palt(lua_State *L)
{
    ST->pal_ver++;
    ST->palt[F(L, 1) & 0xff] = lua_gettop(L) >= 2 ? (uint8_t)lua_toboolean(L, 2) : 0;
    return 0;
}

static int l_palette(lua_State *L)
{
    if (lua_gettop(L) == 0) {
        lua_createtable(L, PAL_N, 0);
        for (int i = 0; i < PAL_N; i++) { lua_pushinteger(L, PAL_RGB[i] & 0xffffff); lua_rawseti(L, -2, i + 1); }
        return 1;
    }
    if (lua_istable(L, 1)) {
        int n = (int)lua_rawlen(L, 1);
        uint32_t c[256];
        if (n > 256) n = 256;
        for (int i = 0; i < n; i++) { lua_rawgeti(L, 1, i + 1); c[i] = (uint32_t)(long long)lua_tonumber(L, -1); lua_pop(L, 1); }
        if (n == 0) return luaL_error(L, "Cannot use empty palette.");
        gfx_set_palette(c, n);
        lua_pushinteger(L, PAL_N);
        return 1;
    }
    size_t len; const char *s = luaL_checklstring(L, 1, &len);
    if (len >= 5 && !strcmp(s + len - 4, ".png")) {
        uint32_t c[256]; int n = img_unique_colors(s, c, 256);
        if (n <= 0) return luaL_error(L, "Couldn't load palette '%s'", s);
        gfx_set_palette(c, n);
        lua_pushinteger(L, PAL_N);
        return 1;
    }
    return luaL_error(L, "'%s' isn't a preset palette.", s);
}

static int l_rgb(lua_State *L)
{
    uint32_t v = 0xff000000u | (uint32_t)(F(L, 1) & 255) << 16 | (uint32_t)(F(L, 2) & 255) << 8 | (uint32_t)(F(L, 3) & 255);
    lua_pushinteger(L, (int32_t)v);
    return 1;
}

static int l_hsv(lua_State *L)
{
    int h = F(L, 1) & 255, s = F(L, 2) & 255, v = F(L, 3) & 255;
    double V = v / 255.0, C = s * V / 255.0;
    double hp = fmod((float)h * 6.0f * (1 / 256.f), 2.0);
    if (hp < 0) hp += 2;
    double X = (1 - fabs(hp - 1)) * C, r = 0, g = 0, b = 0;
    switch ((h * 3) >> 7) {
    case 0: r = C; g = X; break;
    case 1: r = X; g = C; break;
    case 2: g = C; b = X; break;
    case 3: g = X; b = C; break;
    case 4: r = X; b = C; break;
    default: r = C; b = X; break;
    }
    double m = V - C;
    uint32_t o = 0xff000000u | (uint32_t)(uint8_t)(int)((r + m) * 255) << 16 | (uint32_t)(uint8_t)(int)((g + m) * 255) << 8 |
                 (uint32_t)(uint8_t)(int)((b + m) * 255);
    lua_pushinteger(L, (int32_t)o);
    return 1;
}

static int l_blend(lua_State *L)
{
    if (lua_gettop(L) == 0) { gfx_blend_reset(); return 0; }
    int a = F(L, 1) & 255, b = F(L, 2) & 255, c = F(L, 3) & 255;
    uint8_t *e = &ST->blend[(b << 8) | a];
    /* count entries that differ from identity, so restoring them one by one makes the table identity again */
    ST->blend_nonid += (c != a) - (*e != a);
    *e = (uint8_t)c;
    ST->blend_identity = ST->blend_nonid == 0;
    return 0;
}

static int l_fillp(lua_State *L)
{
    if (lua_gettop(L) == 0) { ST->fillp = 0; ST->fillp_twocolor = 1; return 0; }
    ST->fillp = (uint16_t)(T(L, 1) & 0xffff);
    ST->fillp_twocolor = !(lua_gettop(L) >= 2 && lua_toboolean(L, 2));
    return 0;
}

static int l_sfillp(lua_State *L)
{
    if (lua_gettop(L) == 0) { gfx_sfillp_reset(); return 0; }
    uint32_t *e = &ST->sfillp[F(L, 1) & 255], v = ((uint32_t)(T(L, 2) & 0xffff) << 16) | (uint32_t)(F(L, 3) & 0xffff);
    ST->sfillp_npat += (v >> 16 != 0) - (*e >> 16 != 0);
    *e = v;
    ST->pal_ver++;
    return 0;
}

/* the game's sfillp_rst(): for i=0,5 do sfillp(i,0,i) end (after each piece's draw, ~40 a frame) */
static int l_psp_sfillp_rst(lua_State *L)
{
    for (int i = 0; i <= 5; i++) {
        uint32_t *e = &ST->sfillp[i], v = (uint32_t)i;
        ST->sfillp_npat += 0 - (*e >> 16 != 0);
        *e = v;
        ST->pal_ver++;
    }
    return 0;
}

static int l_cls(lua_State *L) { gfx_cls(F(L, 1)); return 0; }
static int l_pset(lua_State *L) { opt_color(L, 3); gfx_pset(F(L, 1), F(L, 2)); return 0; }
static int l_pget(lua_State *L) { lua_pushinteger(L, gfx_pget(F(L, 1), F(L, 2))); return 1; }
static int l_line(lua_State *L) { opt_color(L, 5); gfx_line(F(L, 1), F(L, 2), F(L, 3), F(L, 4)); return 0; }
static int l_rect(lua_State *L) { opt_color(L, 5); gfx_rect(F(L, 1), F(L, 2), F(L, 3), F(L, 4)); return 0; }
static int l_rectfill(lua_State *L)
{
    if (lua_gettop(L) >= 5) gfx_set_color(T(L, 5) & 0xffff);
    gfx_rectfill(F(L, 1), F(L, 2), F(L, 3), F(L, 4));
    return 0;
}
static int l_circ(lua_State *L) { opt_color(L, 4); gfx_circ(F(L, 1), F(L, 2), N(L, 3), 0); return 0; }
static int l_circfill(lua_State *L) { opt_color(L, 4); gfx_circ(F(L, 1), F(L, 2), N(L, 3), 1); return 0; }
static int l_rrect(lua_State *L) { opt_color(L, 6); gfx_rrect(F(L, 1), F(L, 2), F(L, 3), F(L, 4), F(L, 5), 0); return 0; }
static int l_rrectfill(lua_State *L) { opt_color(L, 6); gfx_rrect(F(L, 1), F(L, 2), F(L, 3), F(L, 4), F(L, 5), 1); return 0; }
static int l_trifill(lua_State *L)
{
    opt_color(L, 7);
    gfx_trifill(F(L, 1), F(L, 2), F(L, 3), F(L, 4), F(L, 5), F(L, 6));
    return 0;
}
static int l_tri(lua_State *L)
{
    opt_color(L, 7);
    int x0 = F(L, 1), y0 = F(L, 2), x1 = F(L, 3), y1 = F(L, 4), x2 = F(L, 5), y2 = F(L, 6);
    gfx_line(x0, y0, x1, y1); gfx_line(x1, y1, x2, y2); gfx_line(x2, y2, x0, y0);
    return 0;
}
static int l_oval(lua_State *L) { opt_color(L, 5); gfx_oval(F(L, 1), F(L, 2), F(L, 3), F(L, 4), 0); return 0; }
static int l_ovalfill(lua_State *L) { opt_color(L, 5); gfx_oval(F(L, 1), F(L, 2), F(L, 3), F(L, 4), 1); return 0; }

/* port extension (PSP layout): psp_half(x, y) draws following calls at native size (1:1 PSP pixels)
   around world point (x,y), which stays at its 2x position; psp_half() returns to 2x. No-op off PSP. */
static int l_psp_half(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) gfx_half(0, 0, 0);
    else gfx_half(1, (int)floor(lua_tonumber(L, 1)) - ST->camx, (int)floor(lua_tonumber(L, 2)) - ST->camy);
    return 0;
}

/* psp_view(w, h): switch the PSP screen size (board 240x136 / original 320x180) with its 2x buffer and overlay;
   psp_pan(x, y): top-left, in game pixels, of the part of a 320x180 screen shown at 2x */
static int l_psp_view(lua_State *L) { win_set_view((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2)); return 0; }
static int l_psp_pan(lua_State *L)
{
    Window *w = win_get();
    w->pan_x = (int)floor(2 * luaL_checknumber(L, 1) + .5);
    w->pan_y = (int)floor(2 * luaL_checknumber(L, 2) + .5);
    return 0;
}

void api_gfx_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"psp_half", l_psp_half}, {"psp_view", l_psp_view}, {"psp_pan", l_psp_pan}, {"camera", l_camera}, {"tcamera", l_tcamera}, {"clip", l_clip}, {"color", l_color},
        {"pal", l_pal}, {"palt", l_palt}, {"palette", l_palette}, {"rgb", l_rgb}, {"hsv", l_hsv},
        {"blend", l_blend}, {"fillp", l_fillp}, {"sfillp", l_sfillp}, {"psp_sfillp_rst", l_psp_sfillp_rst}, {"cls", l_cls},
        {"pset", l_pset}, {"pget", l_pget}, {"line", l_line}, {"rect", l_rect}, {"rectfill", l_rectfill},
        {"circ", l_circ}, {"circfill", l_circfill}, {"rrect", l_rrect}, {"rrectfill", l_rrectfill},
        {"tri", l_tri}, {"trifill", l_trifill}, {"oval", l_oval}, {"ovalfill", l_ovalfill},
        {NULL, NULL}};
    host_register(fns);
}
