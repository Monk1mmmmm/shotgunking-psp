/* Surface / spritesheet / sprite / window bindings (docs/api/sprites_surfaces.md). */
#include "host.h"
#include "surf.h"
#include "win.h"
#include "vfs.h"
#include <math.h>
#include <string.h>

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

/* ---------- surfaces ---------- */
static void glob_png(const char *path, const char *cap, void *ud)
{
    (void)ud;
    surf_load_png(cap ? cap : path, path);
}

static int l_newsrf(lua_State *L)
{
    int n = lua_gettop(L);
    if (n == 1 && lua_type(L, 1) == LUA_TSTRING) {
        lua_pushinteger(L, vfs_glob(lua_tostring(L, 1), glob_png, NULL));
        return 1;
    }
    if (n >= 2 && lua_type(L, 2) == LUA_TSTRING) {
        const char *name = luaL_checkstring(L, 1), *path = lua_tostring(L, 2);
        size_t pl = strlen(path);
        Surface *s = (pl >= 4 && !strcmp(path + pl - 4, ".png")) ? surf_load_png(name, path) : NULL;
        lua_pushstring(L, s ? name : "");
        return 1;
    }
    if (n >= 3) {
        const char *name = luaL_tolstring(L, 1, NULL);
        Surface *s = surf_create(name, T(L, 2), T(L, 3));
        lua_pushstring(L, s ? s->name : "");
        return 1;
    }
    if (n == 2) {
        const char *name = surf_autoname();
        Surface *s = surf_create(name, T(L, 1), T(L, 2));
        lua_pushstring(L, s ? s->name : "");
        return 1;
    }
    lua_pushstring(L, "");
    return 1;
}

static int l_delsrf(lua_State *L) { surf_delete(luaL_checkstring(L, 1)); return 0; }

static int l_target(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) { gfx_set_target(win_screen()); return 0; }
    Surface *s = surf_find(luaL_checkstring(L, 1));
    if (!s) { fprintf(stderr, "[error] Cannot target inexistant surface '%s'\n", lua_tostring(L, 1)); return 0; }
    gfx_set_target(s);
    return 0;
}

static int l_srfname(lua_State *L)
{
    if (lua_gettop(L) >= 1) { lua_pushboolean(L, surf_find(luaL_checkstring(L, 1)) != NULL); return 1; }
    if (ST->target == win_screen()) lua_pushnil(L); else lua_pushstring(L, ST->target->name);
    return 1;
}

static int l_srfsize(lua_State *L)
{
    Surface *s = lua_gettop(L) >= 1 ? surf_find(luaL_checkstring(L, 1)) : ST->target;
    lua_pushinteger(L, s ? s->w : 0);
    lua_pushinteger(L, s ? s->h : 0);
    return 2;
}

/* ---------- spritesheet & grid ---------- */
static void sprgrid_args(lua_State *L, int base, int n)
{
    /* n = number of grid args starting at base */
    if (n == 0) { if (ST->sheet) ST->grid = ST->sheet_grid; return; }
    if (n == 1 || n == 2 || n == 3) {
        int cw = T(L, base), ch = n >= 2 ? T(L, base + 1) : cw, cols = n >= 3 ? T(L, base + 2) : 0;
        Surface *s = ST->sheet;
        Grid g;
        grid_compute(&g, s ? s->w : 1, s ? s->h : 1, 0, 0, cw, ch, cols);
        if (s) s->grid = g;
        ST->sheet_grid = ST->grid = g;
        return;
    }
    if (!ST->sheet) return;
    grid_compute(&ST->grid, ST->sheet->w, ST->sheet->h, T(L, base), T(L, base + 1), T(L, base + 2), T(L, base + 3),
                 n >= 5 ? T(L, base + 4) : 0);
}

static int l_spritesheet(lua_State *L)
{
    int n = lua_gettop(L);
    if (n == 0) { if (ST->sheet) lua_pushstring(L, ST->sheet->name); else lua_pushnil(L); return 1; }
    Surface *s = surf_find(luaL_checkstring(L, 1));
    if (!s) { fprintf(stderr, "[error] Cannot set inexistent surface '%s' as spritesheet.\n", lua_tostring(L, 1)); return 0; }
    sheet_set(s);
    if (n > 1) sprgrid_args(L, 2, n - 1);
    return 0;
}

static int l_sprgrid(lua_State *L) { sprgrid_args(L, 1, lua_gettop(L)); return 0; }

static int l_spr(lua_State *L)
{
    int n = lua_gettop(L);
    unsigned id = (unsigned)F(L, 1);
    if (n <= 3) { spr_cell(id, F(L, 2), F(L, 3)); return 0; }
    spr_ext(id, F(L, 2), F(L, 3), N(L, 4), n >= 5 ? N(L, 5) : 1.0, lua_toboolean(L, 6), lua_toboolean(L, 7));
    return 0;
}

static int l_sspr(lua_State *L)
{
    if (lua_gettop(L) <= 6) sspr6(F(L, 1), F(L, 2), F(L, 3), F(L, 4), F(L, 5), F(L, 6));
    else sspr8(F(L, 1), F(L, 2), F(L, 3), F(L, 4), F(L, 5), F(L, 6), F(L, 7), F(L, 8));
    return 0;
}

static double opt1(lua_State *L, int i) { return lua_gettop(L) >= i ? N(L, i) : 1.0; }

static int l_aspr(lua_State *L)
{
    int n = lua_gettop(L);
    double w = opt1(L, 5), h = opt1(L, 6), sx = opt1(L, 7), sy = opt1(L, 8);
    double px, py;
    if (n >= 9) { px = N(L, 9); py = N(L, 10); }
    else { px = ST->grid.cw * w * 0.5; py = ST->grid.ch * h * 0.5; }
    aspr((unsigned)F(L, 1), F(L, 2), F(L, 3), N(L, 4), w, h, sx, sy, px, py);
    return 0;
}

static int l_asspr(lua_State *L)
{
    int n = lua_gettop(L);
    int sw = F(L, 3), sh = F(L, 4);
    double sx = opt1(L, 8), sy = opt1(L, 9);
    double px = n >= 10 ? N(L, 10) : sw * 0.5f, py = n >= 10 ? N(L, 11) : sh * 0.5f;
    asspr(F(L, 1), F(L, 2), sw, sh, F(L, 5), F(L, 6), N(L, 7), sx, sy, px, py);
    return 0;
}

static int l_sget(lua_State *L)
{
    Surface *s = ST->sheet;
    unsigned x = (unsigned)F(L, 1), y = (unsigned)F(L, 2);
    lua_pushinteger(L, (s && x < (unsigned)s->w && y < (unsigned)s->h) ? s->px[y * s->w + x] : 0);
    return 1;
}

/* psp_shpr(px,py,pw,ph,x,y,inc): the game's shpr (piece shadows: darken the screen under a sheet mask) --
   for dx=0,pw-1 do for dy=0,ph-1 do if sget(px+dx,py+dy)>0 then pset(x+dx,y+dy,bright(pget(x+dx,y+dy),inc)) end
   end end, with bright(k,n) = sget(16+k,mid(1,4+n,8)). Same calls in the same order (pset's colour argument
   sets the draw colour, as there). Returns false without drawing while the HUD is being recorded (psp.lua then
   runs the Lua, whose pset calls are recorded). */
static int sheet_px(lua_Number fx, lua_Number fy)
{
    Surface *s = ST->sheet;
    int ix = (int)fx, iy = (int)fy;
    if ((lua_Number)ix > fx) ix--;
    if ((lua_Number)iy > fy) iy--;
    unsigned x = (unsigned)ix, y = (unsigned)iy;
    return (s && x < (unsigned)s->w && y < (unsigned)s->h) ? s->px[y * s->w + x] : 0;
}
static int l_psp_shpr(lua_State *L)
{
    if (host_rec_active()) { lua_pushboolean(L, 0); return 1; }
    lua_Number px = lua_tonumber(L, 1), py = lua_tonumber(L, 2), pw = lua_tonumber(L, 3), ph = lua_tonumber(L, 4);
    lua_Number x = lua_tonumber(L, 5), y = lua_tonumber(L, 6);
    lua_Number inc = lua_toboolean(L, 7) ? lua_tonumber(L, 7) : -1;
    lua_Number m = 4 + inc;                       /* mid(1, 4+n, 8) */
    m = m < 1 ? 1 : (m > 8 ? 8 : m);
    for (lua_Number dx = 0; dx <= pw - 1; dx++)
        for (lua_Number dy = 0; dy <= ph - 1; dy++) {
            if (sheet_px(px + dx, py + dy) > 0) {
                lua_Number qx = x + dx, qy = y + dy;
                int ix = (int)qx, iy = (int)qy;
                if ((lua_Number)ix > qx) ix--;
                if ((lua_Number)iy > qy) iy--;
                int k = gfx_pget(ix, iy);
                gfx_set_color(sheet_px(16 + (lua_Number)k, m) & 0xffff);
                gfx_pset(ix, iy);
            }
        }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_sset(lua_State *L)
{
    Surface *s = ST->sheet;
    unsigned x = (unsigned)F(L, 1), y = (unsigned)F(L, 2);
    if (s && x < (unsigned)s->w && y < (unsigned)s->h) {
#ifdef __PSP__
        gpu_dirty(s);
#endif
        s->px[y * s->w + x] = (uint8_t)F(L, 3);
    }
    return 0;
}

/* ---------- window ---------- */
static int l_newwin(lua_State *L)
{
    lua_pushboolean(L, win_create(luaL_checkstring(L, 1), T(L, 2), T(L, 3), lua_gettop(L) >= 4 ? N(L, 4) : 2.0));
    return 1;
}

static int l_winspec(lua_State *L)
{
    const char *k = luaL_checkstring(L, 1);
    int set = lua_gettop(L) >= 2;
    Window *w = win_get();
    if (!strcmp(k, "screen")) {
        if (set) { win_resize_screen(T(L, 2), T(L, 3)); return 0; }
        lua_pushinteger(L, w->screen->w); lua_pushinteger(L, w->screen->h);
        return 2;
    }
    if (!strcmp(k, "overlay")) {
        if (set) {
            const char *nm = luaL_checkstring(L, 2);
            Surface *s = *nm ? surf_find(nm) : NULL;
            w->overlay = s;
            w->overlay_key = F(L, 3) & 255;
            if (s) s->protect = 1;
            return 0;
        }
        if (w->overlay) lua_pushstring(L, w->overlay->name); else lua_pushnil(L);
        return 1;
    }
    if (!strcmp(k, "bgcol")) {
        if (set) { w->bgcol = F(L, 2); return 0; }
        lua_pushinteger(L, w->bgcol);
        return 1;
    }
    if (!strcmp(k, "lay")) {
        if (set) return 0;
        lua_pushinteger(L, 0); lua_pushinteger(L, 0);
        lua_pushinteger(L, w->win_w); lua_pushinteger(L, w->win_h);
        return 4;
    }
    if (!strcmp(k, "title") || !strcmp(k, "name")) {
        if (set) return 0;
        lua_pushstring(L, w->name);
        return 1;
    }
    if (!strcmp(k, "wmode")) { if (set) return 0; lua_pushstring(L, "resize"); return 1; }
    if (!strcmp(k, "focus")) { if (set) return 0; lua_pushboolean(L, 1); return 1; }
    if (!strcmp(k, "smode")) { if (set) return 0; lua_pushstring(L, "scale"); lua_pushnumber(L, w->scale); lua_pushnumber(L, w->scale); return 3; }
    if (set) return 0;
    lua_pushnil(L);
    return 1;
}

static int l_flip(lua_State *L) { win_present(); return 0; }

/* shader uniforms: only "flash" matters (emulated as brightening) */
static int l_shdrf(lua_State *L)
{
    if (!strcmp(luaL_checkstring(L, 1), "flash")) win_get()->flash = N(L, 2);
    return 0;
}
static int l_nop(lua_State *L) { return 0; }

void api_spr_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"newsrf", l_newsrf}, {"delsrf", l_delsrf}, {"target", l_target}, {"srfname", l_srfname},
        {"srfsize", l_srfsize}, {"spritesheet", l_spritesheet}, {"sprgrid", l_sprgrid}, {"spr", l_spr},
        {"sspr", l_sspr}, {"aspr", l_aspr}, {"asspr", l_asspr}, {"sget", l_sget}, {"psp_shpr", l_psp_shpr}, {"sset", l_sset},
        {"newwin", l_newwin}, {"winspec", l_winspec}, {"flip", l_flip}, {"shdrf", l_shdrf},
        {"shader", l_nop}, {"srfshot", l_nop},
        {NULL, NULL}};
    host_register(fns);
}
