/* Text/font API. Spec: docs/api/text_fonts.md. Raw print/bprint(_col) are wrapped by the exe prelude. */
#include "host.h"
#include "font.h"
#include "gfx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_psyms = 1;

/* §0 string arg */
static const char *targ(lua_State *L, int i, size_t *len)
{
    switch (lua_type(L, i)) {
    case LUA_TSTRING: case LUA_TNUMBER: return lua_tolstring(L, i, len);
    case LUA_TBOOLEAN: lua_pushstring(L, lua_toboolean(L, i) ? "true" : "false"); break;
    case LUA_TNIL: case LUA_TNONE: lua_pushliteral(L, "[nil]"); break;
    default: lua_pushfstring(L, "[%s]", luaL_typename(L, i)); break;
    }
    lua_replace(L, i);
    return lua_tolstring(L, i, len);
}
static int R(lua_State *L, int i) { return (int)lrint(lua_tonumber(L, i)); }

static int u16arg(lua_State *L, int i, uint16_t **s)
{
    size_t len;
    const char *str = targ(L, i, &len);
    return utf8_to_u16(str, len, s);
}

static int l_print(lua_State *L)
{
    uint16_t *s; int n = u16arg(L, 1, &s);
    int r = text_print(s, n, R(L, 2), R(L, 3));
    free(s);
    lua_pushinteger(L, r);
    return 1;
}
static int l_print_col(lua_State *L) { gfx_set_color(R(L, 4) & 0xffff); return l_print(L); }

static int l_bprint(lua_State *L)
{
    uint16_t *s; int n = u16arg(L, 1, &s);
    int r = text_bprint(s, n, R(L, 2), R(L, 3), R(L, 4));
    free(s);
    lua_pushinteger(L, r);
    return 1;
}
static int l_bprint_col(lua_State *L) { gfx_set_color(R(L, 5) & 0xffff); return l_bprint(L); }

static int l_strwidth(lua_State *L)
{
    uint16_t *s; int n = u16arg(L, 1, &s);
    lua_pushinteger(L, text_strwidth(FONT_CUR, s, n));
    free(s);
    return 1;
}
static int l_strheight(lua_State *L)
{
    uint16_t *s; int n = u16arg(L, 1, &s);
    lua_pushinteger(L, text_strheight(FONT_CUR, s, n, R(L, 2)));
    free(s);
    return 1;
}

static int ends(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcmp(s + a - b, suf);
}
static void base_name(const char *path, char *out, size_t cap)
{
    const char *b = path;
    for (const char *c = path; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    snprintf(out, cap, "%s", b);
    char *dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

/* §6 */
static int l_newfnt(lua_State *L)
{
    int n = lua_gettop(L);
    const char *a1 = luaL_optstring(L, 1, "");
    Font *f = NULL;
    if (n == 2 && lua_type(L, 2) == LUA_TNUMBER) {
        char nm[64]; base_name(a1, nm, sizeof nm);
        f = font_from_ttf(nm, a1, R(L, 2));
        lua_pushinteger(L, f ? 1 : 0);
        return 1;
    }
    if (n == 2) {
        if (ends(a1, ".png")) { lua_pushliteral(L, ""); return 1; }  /* unused form */
        f = font_from_hex(a1, luaL_checkstring(L, 2));
        lua_pushstring(L, f ? f->name : "");
        return 1;
    }
    if (n == 3) {
        const char *a2 = luaL_tolstring(L, 2, NULL); lua_pop(L, 1);
        if (ends(a2, ".png")) f = font_from_png(a1, a2, luaL_checkstring(L, 3), 1);
        else if (ends(a2, ".hexfnt")) {  /* port extension: host file with a hex font string */
            FILE *fp = fopen(a2, "rb");
            if (fp) {
                fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
                char *buf = malloc((size_t)sz + 1);
                size_t got = fread(buf, 1, (size_t)sz, fp); buf[got] = 0; fclose(fp);
                while (got && (buf[got - 1] == '\n' || buf[got - 1] == '\r')) buf[--got] = 0;
                f = font_from_hex(a1, buf);
                free(buf);
            } else fprintf(stderr, "[error] Couldn't open font '%s'\n", a2);
        }
        else if (ends(a2, ".ttf") || ends(a2, ".otf")) f = font_from_ttf(a1, a2, R(L, 3));
        else {
            char nm[64]; base_name(a1, nm, sizeof nm);
            f = font_from_png(nm, a1, a2, R(L, 3));
            lua_pushinteger(L, f ? 1 : 0);
            return 1;
        }
        lua_pushstring(L, f ? f->name : "");
        return 1;
    }
    if (n >= 4) {
        f = font_from_png(a1, luaL_checkstring(L, 2), luaL_checkstring(L, 3), R(L, 4));
        lua_pushstring(L, f ? f->name : "");
        return 1;
    }
    lua_pushliteral(L, "");
    return 1;
}

static int l_font(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) { FONT_CUR = FONT_DEFAULT; return 0; }
    const char *nm = luaL_checkstring(L, 1);
    Font *f = font_find(nm);
    if (f) FONT_CUR = f;
    else fprintf(stderr, "[error] Cannot use inexistant font '%s'.\n", nm);
    return 0;
}

static int l_fntalias(lua_State *L)
{
    const char *nm = luaL_checkstring(L, 1), *al = luaL_optstring(L, 2, "");
    Font *f = font_find(nm);
    if (!f) { fprintf(stderr, "[error] Couldn't find font '%s'.\n", nm); return 0; }
    if (*al) font_alias(al, f);
    return 0;
}

static int l_delfnt(lua_State *L)
{
    const char *nm = luaL_checkstring(L, 1);
    if (font_delete(nm)) fprintf(stderr, "Deleted font '%s'\n", nm);
    else fprintf(stderr, "[error] Could not delete inexistant font '%s'.\n", nm);
    return 0;
}

/* §7 */
static int l_fntspec(lua_State *L)
{
    Font *F = FONT_CUR;
    if (!F) { fprintf(stderr, "[error] No font is set.\n"); return 0; }
    const char *k = luaL_optstring(L, 1, "");
    int set = lua_gettop(L) >= 2;
    if (!strcmp(k, "name")) { if (set) return 0; lua_pushstring(L, F->name); return 1; }
    if (!strcmp(k, "charcount")) { if (set) return 0; lua_pushinteger(L, F->n); return 1; }
    if (!strcmp(k, "dy")) { if (set) { F->dy = R(L, 2); return 0; } lua_pushinteger(L, F->dy); return 1; }
    if (!strcmp(k, "h")) { if (set) { F->h = R(L, 2); return 0; } lua_pushinteger(L, F->h); return 1; }
    if (!strcmp(k, "space")) { if (set) { F->space = (uint8_t)R(L, 2); return 0; } lua_pushinteger(L, F->space); return 1; }
    if (!strcmp(k, "fallback")) {
        if (set) {
            const char *v = luaL_checkstring(L, 2);
            Font *fb = font_find(v);
            if (fb && fb != F) F->fallback = fb;
            else fprintf(stderr, "[error] Cannot use inexistant font '%s' as fallback.\n", v);
            return 0;
        }
        if (!F->fallback) return 0;
        lua_pushstring(L, F->fallback->name);
        return 1;
    }
    if (!*k) { fprintf(stderr, "[error] Please use a valid specification for fntspec() call.\n"); return 0; }
    return set ? 0 : 1;  /* quirk: unknown 1-arg key returns the key */
}

static int l_expfnt(lua_State *L)
{
    Font *F = FONT_CUR;
    if (!F) { fprintf(stderr, "[error] No font is set.\n"); lua_pushliteral(L, ""); return 1; }
    luaL_Buffer b; luaL_buffinit(L, &b);
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%X|", F->space); luaL_addstring(&b, tmp);
    for (int i = 0; i < F->n; i++) {
        const Glyph *g = &F->g[i];
        snprintf(tmp, sizeof tmp, "%X=%02X%02X%02X%02X%02X%X|", F->cp[i], g->w, g->h,
                 (g->xoff + 0x80) & 0xff, (g->yoff + 0x80) & 0xff, (g->adv + 0x80) & 0xff, g->off);
        luaL_addstring(&b, tmp);
    }
    for (size_t i = 0; i < F->nbits; i++) { snprintf(tmp, sizeof tmp, "%02X", F->bits[i]); luaL_addstring(&b, tmp); }
    luaL_pushresult(&b);
    return 1;
}

/* §9: stub, game disables it */
static int l_psyms(lua_State *L)
{
    int old = g_psyms;
    if (lua_gettop(L) == 0) g_psyms = 1;
    else if (lua_isboolean(L, 1) || lua_isnil(L, 1)) g_psyms = lua_toboolean(L, 1);
    else g_psyms = 1;
    lua_pushboolean(L, old);
    return 1;
}

void api_text_register(lua_State *L)
{
    (void)L;
    font_builtins_init("extracted/builtin_fonts");
    static const luaL_Reg fns[] = {
        {"print", l_print}, {"print_col", l_print_col}, {"bprint", l_bprint}, {"bprint_col", l_bprint_col},
        {"strwidth", l_strwidth}, {"strheight", l_strheight}, {"newfnt", l_newfnt}, {"font", l_font},
        {"fntalias", l_fntalias}, {"delfnt", l_delfnt}, {"fntspec", l_fntspec}, {"expfnt", l_expfnt},
        {"psyms", l_psyms},
        {NULL, NULL}};
    host_register(fns);
}
