/* Port-only natives used by the platform patches (runtime/lua/psp*.lua) to replace hot game loops.
   Each one does exactly what the Lua it replaces does, in one call. */
#include "vfs.h"
#ifdef __PSP__
#include <psputility.h>
#endif
#include "host.h"
#include "plat.h"
#include "gfx.h"
#include "surf.h"
#include <stdlib.h>
#include <stdint.h>
#include "lstate.h"
#include "lobject.h"
#include "ltable.h"
#include "lgc.h"
#include "ltm.h"
#include "lvm.h"
#include "lapi.h"
#include <string.h>
#include <math.h>

/* game pal_rst(): pal(i,i) pal(i,i,1) for i=0..9, palt(1..9,false), palt(0,true), sfillp(1,0,1) */
static int l_psp_pal_rst(lua_State *L)
{
    for (int i = 0; i <= 9; i++) { ST->drawpal[i] = (uint8_t)i; DISP_PAL[i] = (uint8_t)i; }
    for (int i = 1; i <= 9; i++) ST->palt[i] = 0;
    ST->palt[0] = 1;
    if (ST->sfillp[1] >> 16) ST->sfillp_npat--;
    ST->sfillp[1] = 1;   /* (0 << 16) | 1, as l_sfillp stores it */
    ST->pal_ver++;
    return 0;
}

/* psp_fast_palrst(wrapper, pal, palt, sfillp): psp.lua's pal_rst wrapper does psp_pal_rst() while the globals
   pal/palt/sfillp are these natives. dre() then does the same without the Lua call (it runs ~200x a frame). */
static const void *g_fp[4];
static int l_psp_fast_palrst(lua_State *L)
{
    lua_settop(L, 4);
    lua_createtable(L, 4, 0);                                /* anchor them */
    for (int i = 1; i <= 4; i++) { lua_pushvalue(L, i); lua_rawseti(L, -2, i); }
    lua_setfield(L, LUA_REGISTRYINDEX, "psp_fastpr");
    for (int i = 0; i < 4; i++) g_fp[i] = lua_topointer(L, i + 1);
    return 0;
}
static int global_is(lua_State *L, int env, const char *k, const void *p)
{
    /* dre() asks this three times per entity per frame: a raw read with the key string made once (lua_getfield
       hashes and looks up the C string each time); a global that is not set raw takes the API path */
    static const char *ck[4];
    static TString *ct[4];
    int i = 0;
    while (i < 4 && ck[i] && ck[i] != k) i++;
    if (i < 4) {
        if (!ck[i]) {
            lua_pushstring(L, k);
            ct[i] = rawtsvalue(L->top - 1);
            luaL_ref(L, LUA_REGISTRYINDEX);            /* keeps the string alive */
            ck[i] = k;
        }
        lua_pushvalue(L, env);
        const TValue *e = L->top - 1;
        if (ttistable(e)) {
            const TValue *v = luaH_getstr(hvalue(e), ct[i]);
            if (!ttisnil(v)) {
                setobj2s(L, L->top - 1, v);
                int r = lua_topointer(L, -1) == p;
                lua_pop(L, 1);
                return r;
            }
        }
        lua_pop(L, 1);
    }
    lua_getfield(L, env, k);
    int r = lua_topointer(L, -1) == p;
    lua_pop(L, 1);
    return r;
}

/* ---- prerendered checkerboard (PSP): psp_board_cache(squares) draws every square's tile -- spr(30+cl, or 28+cl
   on a moat row, x, y, 1, 1+3/16), in list order -- as one copy of the 2x pixels it made the first time, and
   returns true; the squares then draw only what goes on top of their tile. Remade when a square's tile or
   position changes or the draw state differs; false (squares draw themselves) while a square is sinking
   (c_deep), shifted (dcx/dcy), or the target/clip/palette state is not the one the copy was made in. */
static struct {
    int valid, n, wx0, wy0, w, h;          /* region in world px (1x), buffer is 2w x 2h */
    uint32_t sig;
    uint8_t *px, *row_full;                /* 0xff = transparent */
    Surface *target, *sheet; Grid grid;
    int camx_mod;                          /* unused */
    int cx0, cy0, cx1, cy1;
    uint8_t drawpal[256], palt[256];
    uint32_t sfillp[256];
} g_bc;
static int bc_state_same(void)
{
    return g_bc.target == ST->target && g_bc.sheet == ST->sheet && !memcmp(&g_bc.grid, &ST->grid, sizeof(Grid)) &&
           g_bc.cx0 == ST->cx0 && g_bc.cy0 == ST->cy0 && g_bc.cx1 == ST->cx1 && g_bc.cy1 == ST->cy1 &&
           !memcmp(g_bc.drawpal, ST->drawpal, 256) && !memcmp(g_bc.palt, ST->palt, 256) &&
           !memcmp(g_bc.sfillp, ST->sfillp, sizeof g_bc.sfillp);
}
/* the squares' fields, read straight from the table (keys interned once) unless it has an __index */
enum { BK_DEEP, BK_DCX, BK_DCY, BK_X, BK_Y, BK_CL, BK_MOAT, BK_N };
static TString *bc_k[BK_N];
static void bc_field(lua_State *L, int t, int k)
{
    static const char *const nm[BK_N] = {"c_deep", "dcx", "dcy", "x", "y", "cl", "moat"};
    const TValue *o = L->ci->func + t;
    Table *mt = hvalue(o)->metatable;
    if (mt && fasttm(L, mt, TM_INDEX)) { lua_getfield(L, t, nm[k]); return; }
    setobj2s(L, L->top, luaH_getstr(hvalue(o), bc_k[k])); api_incr_top(L);
}
static int l_psp_board_cache(lua_State *L)
{
    if (!bc_k[0]) {
        static const char *const nm[BK_N] = {"c_deep", "dcx", "dcy", "x", "y", "cl", "moat"};
        lua_createtable(L, BK_N, 0);
        for (int k = 0; k < BK_N; k++) { lua_pushstring(L, nm[k]); bc_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k + 1); }
        luaL_ref(L, LUA_REGISTRYINDEX);
    }
    luaL_checktype(L, 1, LUA_TTABLE);
    Surface *T = ST->target;
    int n = (int)luaL_len(L, 1);
    if (n <= 0 || n > 256 || !T || !T->hpx || HS_HALF || !ST->blend_identity) { lua_pushboolean(L, 0); return 1; }
    int xs[256], ys[256], frs[256];
    uint32_t sig = 2166136261u;
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < n; i++) {
        lua_rawgeti(L, 1, i + 1);
        int sq = lua_gettop(L);
        if (!lua_istable(L, sq)) { lua_pushboolean(L, 0); return 1; }
        bc_field(L, sq, BK_DEEP); bc_field(L, sq, BK_DCX); bc_field(L, sq, BK_DCY);
        int bad = lua_toboolean(L, -3) || lua_tonumber(L, -2) != 0 || lua_tonumber(L, -1) != 0;
        lua_pop(L, 3);
        if (bad) { lua_pushboolean(L, 0); return 1; }
        bc_field(L, sq, BK_X); bc_field(L, sq, BK_Y); bc_field(L, sq, BK_CL); bc_field(L, sq, BK_MOAT);
        xs[i] = (int)l_mathop(floor)(lua_tonumber(L, -4));
        ys[i] = (int)l_mathop(floor)(lua_tonumber(L, -3));
        frs[i] = (lua_toboolean(L, -1) ? 28 : 30) + (int)lua_tonumber(L, -2);
        lua_settop(L, sq - 1);
        sig = (sig ^ (uint32_t)xs[i]) * 16777619u; sig = (sig ^ (uint32_t)ys[i]) * 16777619u;
        sig = (sig ^ (uint32_t)frs[i]) * 16777619u;
        if (xs[i] < x0) x0 = xs[i];
        if (ys[i] < y0) y0 = ys[i];
        if (xs[i] + 16 > x1) x1 = xs[i] + 16;
        if (ys[i] + 19 > y1) y1 = ys[i] + 19;
    }
    if (T->gpu) {   /* GE renderer: nothing to keep, the GE draws the tiles; one native pass instead of 64 spr calls */
        for (int i = 0; i < n; i++) spr_ext((unsigned)frs[i], xs[i], ys[i], 1, 1 + 3 / 16.0, 0, 0);
        lua_pushboolean(L, 1);
        return 1;
    }
    int W = (x1 - x0) * 2, H = (y1 - y0) * 2;
    if (!g_bc.valid || g_bc.sig != sig || g_bc.n != n || !bc_state_same()) {
        /* make: the region must lie fully inside the buffer and the clip */
        int tx = (x0 - ST->camx) * 2, ty = (y0 - ST->camy) * 2;
        if (tx < 0 || ty < 0 || tx + W > T->hw || ty + H > T->hh || x0 - ST->camx < ST->cx0 || y0 - ST->camy < ST->cy0 ||
            x1 - ST->camx > ST->cx1 + 1 || y1 - ST->camy > ST->cy1 + 1) { g_bc.valid = 0; lua_pushboolean(L, 0); return 1; }
        uint8_t *save = malloc((size_t)W * H), *px = realloc(g_bc.px, (size_t)W * H), *rf = realloc(g_bc.row_full, (size_t)H);
        if (!save || !px || !rf) { free(save); if (px) g_bc.px = px; if (rf) g_bc.row_full = rf; g_bc.valid = 0; lua_pushboolean(L, 0); return 1; }
        g_bc.px = px; g_bc.row_full = rf;
        for (int r = 0; r < H; r++) {
            uint8_t *d = T->hpx + (size_t)(ty + r) * T->hw + tx;
            memcpy(save + (size_t)r * W, d, (size_t)W);
            memset(d, 0xff, (size_t)W);
        }
        for (int i = 0; i < n; i++) spr_ext((unsigned)frs[i], xs[i], ys[i], 1, 1 + 3 / 16.0, 0, 0);
        for (int r = 0; r < H; r++) {
            uint8_t *d = T->hpx + (size_t)(ty + r) * T->hw + tx, *c = px + (size_t)r * W, *sv = save + (size_t)r * W;
            memcpy(c, d, (size_t)W);
            int full = 1;
            for (int k = 0; k < W; k++) if (c[k] == 0xff) { d[k] = sv[k]; full = 0; }
            rf[r] = (uint8_t)full;
        }
        free(save);
        g_bc.valid = 1; g_bc.sig = sig; g_bc.n = n; g_bc.wx0 = x0; g_bc.wy0 = y0; g_bc.w = W; g_bc.h = H;
        g_bc.target = T; g_bc.sheet = ST->sheet; g_bc.grid = ST->grid;
        g_bc.cx0 = ST->cx0; g_bc.cy0 = ST->cy0; g_bc.cx1 = ST->cx1; g_bc.cy1 = ST->cy1;
        memcpy(g_bc.drawpal, ST->drawpal, 256); memcpy(g_bc.palt, ST->palt, 256);
        memcpy(g_bc.sfillp, ST->sfillp, sizeof g_bc.sfillp);
        lua_pushboolean(L, 1);
        return 1;
    }
    /* copy, clipped to the clip rectangle (in 2x px) */
    int tx = (x0 - ST->camx) * 2, ty = (y0 - ST->camy) * 2;
    int cx0 = ST->cx0 * 2, cy0 = ST->cy0 * 2, cx1 = (ST->cx1 + 1) * 2, cy1 = (ST->cy1 + 1) * 2;
    if (cx1 > T->hw) cx1 = T->hw;
    if (cy1 > T->hh) cy1 = T->hh;
    int a0 = tx < cx0 ? cx0 - tx : 0, a1 = tx + W > cx1 ? cx1 - tx : W;
    for (int r = 0; r < H; r++) {
        int yy = ty + r;
        if (yy < cy0 || yy >= cy1 || a1 <= a0) continue;
        uint8_t *d = T->hpx + (size_t)yy * T->hw + tx, *c = g_bc.px + (size_t)r * W;
        if (g_bc.row_full[r]) memcpy(d + a0, c + a0, (size_t)(a1 - a0));
        else for (int k = a0; k < a1; k++) if (c[k] != 0xff) d[k] = c[k];
    }
    lua_pushboolean(L, 1);
    return 1;
}

/* upe() counters: for every key "c_*" of e: n = n + (rev and 1 or -1); e[k] = n > 0 and n or nil.
   Entities from mke get a tracking metatable (psp_track): its __newindex marks the entity when a "c_*" key is
   created, so entities without counters (most of them, most frames) skip the walk over all their fields. */
static int is_ckey(lua_State *L, int i)
{
    size_t kl;
    if (lua_type(L, i) != LUA_TSTRING) return 0;
    const char *k = lua_tolstring(L, i, &kl);
    return kl >= 2 && k[0] == 'c' && k[1] == '_';
}
static void push_cmark(lua_State *L) { lua_getfield(L, LUA_REGISTRYINDEX, "psp_cmark"); }
/* the tracking metatable and the mark set, cached (both stay anchored in the registry once made) */
static Table *g_cmt, *g_cmark;
/* 1 when psp_counters(e) would return at once: e tracked and not marked (most entities, every frame) */
static int counters_idle(const TValue *e)
{
    if (!g_cmt || !ttistable(e) || hvalue(e)->metatable != g_cmt) return 0;
    return l_isfalse(luaH_get(g_cmark, e));
}
static int l_cnew(lua_State *L)   /* __newindex(t, k, v) */
{
    lua_settop(L, 3);
    lua_pushvalue(L, 2); lua_pushvalue(L, 3); lua_rawset(L, 1);
    if (!lua_isnil(L, 3) && is_ckey(L, 2)) { push_cmark(L); lua_pushvalue(L, 1); lua_pushboolean(L, 1); lua_rawset(L, -3); }
    return 0;
}
static int tracked(lua_State *L, int t)
{
    if (!lua_getmetatable(L, t)) return 0;
    lua_getfield(L, LUA_REGISTRYINDEX, "psp_cmt");
    int r = lua_rawequal(L, -1, -2);
    lua_pop(L, 2);
    return r;
}
static int l_psp_counters(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    if (counters_idle(L->ci->func + 1)) return 0;
    lua_settop(L, 2);
    int tr = tracked(L, 1);
    if (tr) {
        push_cmark(L); lua_pushvalue(L, 1); lua_rawget(L, -2);
        int marked = lua_toboolean(L, -1);
        lua_pop(L, 2);
        if (!marked) return 0;
    }
    lua_Number d = lua_toboolean(L, 2) ? 1 : -1;
    int found = 0;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        if (is_ckey(L, -2)) {
            found = 1;
            if (!lua_isnumber(L, -1)) return luaL_error(L, "attempt to perform arithmetic on field '%s'", lua_tostring(L, -2));
            lua_Number n = lua_tonumber(L, -1) + d;
            lua_pushvalue(L, -2);
            if (n > 0) lua_pushnumber(L, n); else lua_pushnil(L);
            lua_rawset(L, 1);
        }
        lua_pop(L, 1);
    }
    if (tr && !found) { push_cmark(L); lua_pushvalue(L, 1); lua_pushnil(L); lua_rawset(L, -3); lua_pop(L, 1); }
    return 0;
}
/* psp_track(e): attach the tracking metatable to a plain table (marks it if it already has "c_*" keys) */
static int l_psp_track(lua_State *L)
{
    if (!lua_istable(L, 1) || lua_getmetatable(L, 1)) return 0;
    lua_getfield(L, LUA_REGISTRYINDEX, "psp_cmt");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushcfunction(L, l_cnew); lua_setfield(L, -2, "__newindex");
        lua_pushvalue(L, -1); lua_setfield(L, LUA_REGISTRYINDEX, "psp_cmt");
        lua_newtable(L);
        lua_newtable(L); lua_pushstring(L, "k"); lua_setfield(L, -2, "__mode");
        lua_setmetatable(L, -2);
        lua_setfield(L, LUA_REGISTRYINDEX, "psp_cmark");
        lua_getfield(L, LUA_REGISTRYINDEX, "psp_cmt"); g_cmt = hvalue(L->top - 1);
        lua_getfield(L, LUA_REGISTRYINDEX, "psp_cmark"); g_cmark = hvalue(L->top - 1);
        lua_pop(L, 2);
    }
    lua_setmetatable(L, 1);
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        lua_pop(L, 1);
        if (is_ckey(L, -1)) { lua_pop(L, 1); push_cmark(L); lua_pushvalue(L, 1); lua_pushboolean(L, 1); lua_rawset(L, -3); break; }
    }
    return 0;
}

/* ---- prelude list helpers (exe chunk A, pure Lua there) with identical semantics ---- */
static void argtype(lua_State *L, int i, int t, const char *fn)
{
    if (lua_type(L, i) != t)
        luaL_error(L, "bad argument #%d to '%s' (%s expected, got %s)", i, fn, lua_typename(L, t), luaL_typename(L, i));
}

/* ar[i] and sav == ar[i] straight on the table when nothing can differ from the API path: no __index on ar,
   and the equality needs no __eq (fast_eq -1: take the API path) */
static int plain_arr(lua_State *L, const TValue *t)
{
    return ttistable(t) && (!hvalue(t)->metatable || !fasttm(L, hvalue(t)->metatable, TM_INDEX));
}
static int fast_eq(lua_State *L, const TValue *a, const TValue *b)
{
    if (luaV_rawequalobj(a, b)) return 1;
    if (!ttisequal(a, b)) return 0;
    if (ttistable(a)) {
        if ((hvalue(a)->metatable && fasttm(L, hvalue(a)->metatable, TM_EQ)) ||
            (hvalue(b)->metatable && fasttm(L, hvalue(b)->metatable, TM_EQ))) return -1;
        return 0;
    }
    if (ttisuserdata(a)) return -1;
    return 0;
}
/* the next all()/foreach element: *i and *sav as the Lua loop keeps them; 0 when the API path must run */
static int fast_next(lua_State *L, const TValue *t, lua_Integer *i, const TValue *sav, const TValue **out)
{
    if (!plain_arr(L, t) || *i < 1 || *i >= 0x7fffffff) return 0;
    const TValue *v = luaH_getint(hvalue(t), (int)*i);
    int eq = fast_eq(L, sav, v);
    if (eq < 0) return 0;
    if (eq) { ++*i; v = luaH_getint(hvalue(t), (int)*i); }
    *out = v;
    return 1;
}

/* all(): if sav == ar[i] then i = i + 1 end; sav = ar[i]; return sav */
static int all_step(lua_State *L)
{
    CClosure *cl = clCvalue(L->ci->func);
    if (ttisnumber(&cl->upvalue[1])) {
        lua_Integer fi = (lua_Integer)nvalue(&cl->upvalue[1]);
        const TValue *v;
        if ((lua_Number)fi == nvalue(&cl->upvalue[1]) && fast_next(L, &cl->upvalue[0], &fi, &cl->upvalue[2], &v)) {
            setnvalue(&cl->upvalue[1], (lua_Number)fi);
            setobj(L, &cl->upvalue[2], v);
            luaC_barrier(L, cl, v);
            setobj2s(L, L->top, v); api_incr_top(L);
            return 1;
        }
    }
    lua_Integer i = lua_tointeger(L, lua_upvalueindex(2));
    lua_pushinteger(L, i);
    lua_gettable(L, lua_upvalueindex(1));
    if (lua_compare(L, lua_upvalueindex(3), -1, LUA_OPEQ)) {
        lua_pop(L, 1);
        i++;
        lua_pushinteger(L, i);
        lua_replace(L, lua_upvalueindex(2));
        lua_pushinteger(L, i);
        lua_gettable(L, lua_upvalueindex(1));
    }
    lua_pushvalue(L, -1);
    lua_replace(L, lua_upvalueindex(3));
    return 1;
}
static int l_all(lua_State *L)
{
    argtype(L, 1, LUA_TTABLE, "all");
    lua_settop(L, 1);
    lua_pushinteger(L, 1);
    lua_pushnil(L);
    lua_pushcclosure(L, all_step, 3);
    return 1;
}

static int l_foreach(lua_State *L)
{
    argtype(L, 1, LUA_TTABLE, "foreach");
    argtype(L, 2, LUA_TFUNCTION, "foreach");
    lua_settop(L, 2);
    lua_pushnil(L);                         /* 3: sav */
    lua_Integer i = 1;
    for (;;) {
        const TValue *v;
        if (fast_next(L, L->ci->func + 1, &i, L->ci->func + 3, &v)) {
            setobj2s(L, L->ci->func + 3, v);
            if (ttisnil(v)) return 0;
            lua_pushvalue(L, 2);
            lua_pushvalue(L, 3);
            lua_call(L, 1, 0);
            continue;
        }
        lua_pushinteger(L, i);
        lua_gettable(L, 1);                 /* 4: ar[i] */
        if (lua_compare(L, 3, 4, LUA_OPEQ)) {
            lua_pop(L, 1);
            i++;
            lua_pushinteger(L, i);
            lua_gettable(L, 1);
        }
        lua_replace(L, 3);
        if (lua_isnil(L, 3)) return 0;
        lua_pushvalue(L, 2);
        lua_pushvalue(L, 3);
        lua_call(L, 1, 0);
    }
}

/* add(ar, v [, i]) = table.insert(ar [, i], v) */
static int l_add(lua_State *L)
{
    argtype(L, 1, LUA_TTABLE, "add");
    int e = luaL_len(L, 1) + 1;
    if (lua_toboolean(L, 3)) {
        int isnum;
        lua_Number pn = lua_tonumberx(L, 3, &isnum);
        if (!isnum) return luaL_error(L, "bad argument #3 to 'add' (number expected, got %s)", luaL_typename(L, 3));
        int pos = (int)pn;
        luaL_argcheck(L, 1 <= pos && pos <= e, 2, "position out of bounds");
        for (int k = e; k > pos; k--) { lua_rawgeti(L, 1, k - 1); lua_rawseti(L, 1, k); }
        lua_pushvalue(L, 2);
        lua_rawseti(L, 1, pos);
    } else {
        lua_pushvalue(L, 2);
        lua_rawseti(L, 1, e);
    }
    return 0;
}

/* draw_game's y-sort: for e in all(a) do del(ents,e) add(ents,e) end, in one pass. Entities are unique in
   ents, so this is: every entity of ents not in a, in order, then a in order. (a holds only ents' entities.) */
/* psp_hdist(out, start, mode, self, a, b, dmin, dmax): the game's trace_hdist / trace_piece_dist breadth-first
 * search, natively. Unit steps and a FIFO queue give each square its shortest step count whatever the neighbour
 * order, so the result matches the Lua loop. out is a key (sets sq.dist and sq[out], 99 when unreached) or a table
 * (sets out[sq]). Modes: 1 orthogonal walk (empty or type-6 piece), 2 lines a..b from dmin to dmax, 3 knight,
 * 4 any neighbour, 5 orthogonal free. self: a piece whose own square counts as free. Returns false (the Lua code
 * then runs) when something is outside what this covers. */
#define HD_MAX 1024
static int l_psp_hdist(lua_State *L)
{
    static const int DX[8] = {1, 0, -1, 0, 1, -1, -1, 1}, DY[8] = {0, 1, 0, -1, 1, 1, -1, -1};
    static const int KX[8] = {2, 2, 1, -1, -2, -2, -1, 1}, KY[8] = {-1, 1, 2, 2, -1, 1, -2, -2};
    static unsigned char ok[HD_MAX], fr[HD_MAX], wk[HD_MAX], mo[HD_MAX];
    static int dist[HD_MAX], q[HD_MAX];
    lua_settop(L, 8);
    int tblout = lua_istable(L, 1);
    if (!tblout && !lua_isstring(L, 1)) { lua_pushboolean(L, 0); return 1; }
    if (!lua_istable(L, 2)) { lua_pushboolean(L, 0); return 1; }
    int mode = (int)luaL_checkinteger(L, 3);
    int hasself = !lua_isnil(L, 4);
    int a = (int)luaL_optinteger(L, 5, 0), b = (int)luaL_optinteger(L, 6, 0);
    lua_Number dminf = luaL_optnumber(L, 7, 1), dmaxf = luaL_optnumber(L, 8, 12);
    int dmin = (int)dminf, dmax = (int)dmaxf;
    if (dmin != dminf || dmax != dmaxf || a < 0 || b > 7) { lua_pushboolean(L, 0); return 1; }
    lua_getglobal(L, "xmax"); lua_getglobal(L, "ymax"); lua_getglobal(L, "squares"); lua_getglobal(L, "fly");
    int fly = lua_toboolean(L, 12);
    if (!lua_isnumber(L, 9) || !lua_isnumber(L, 10) || !lua_istable(L, 11)) { lua_pushboolean(L, 0); return 1; }
    lua_Number xmf = lua_tonumber(L, 9), ymf = lua_tonumber(L, 10);
    int xm = (int)xmf, ym = (int)ymf;
    if (xm != xmf || ym != ymf || xm <= 0 || ym <= 0 || xm * ym > HD_MAX) { lua_pushboolean(L, 0); return 1; }
    int n = xm * ym, sqs = 11, top = lua_gettop(L);
    for (int i = 0; i < n; i++) {               /* squares[1+x*ymax+y] */
        lua_rawgeti(L, sqs, i + 1);
        ok[i] = lua_istable(L, -1);
        fr[i] = wk[i] = mo[i] = 0;
        dist[i] = 99;
        if (ok[i]) {
            lua_getfield(L, -1, "p");
            int p = lua_toboolean(L, -1);
            if (!p) {
                lua_getfield(L, -2, "reserved");
                fr[i] = !lua_toboolean(L, -1);
                lua_pop(L, 1);
                wk[i] = 1;
            } else {
                if (hasself && lua_compare(L, -1, 4, LUA_OPEQ)) fr[i] = 1;
                if (lua_istable(L, -1)) {
                    lua_getfield(L, -1, "type");
                    wk[i] = lua_type(L, -1) == LUA_TNUMBER && lua_tonumber(L, -1) == 6;
                    lua_pop(L, 1);
                } else { lua_settop(L, top); lua_pushboolean(L, 0); return 1; }
            }
            lua_pop(L, 1);
            lua_getfield(L, -1, "moat");
            mo[i] = lua_toboolean(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    int qh = 0, qt = 0, ns = luaL_len(L, 2);
    for (int i = 1; i <= ns; i++) {
        lua_rawgeti(L, 2, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); continue; }
        if (!lua_istable(L, -1)) { lua_settop(L, top); lua_pushboolean(L, 0); return 1; }
        lua_getfield(L, -1, "px"); lua_getfield(L, -2, "py");
        lua_Number px = lua_tonumber(L, -2), py = lua_tonumber(L, -1);
        int x = (int)px, y = (int)py, c = x * ym + y;
        if (x != px || y != py || x < 0 || x >= xm || y < 0 || y >= ym || !ok[c]) { lua_settop(L, top); lua_pushboolean(L, 0); return 1; }
        lua_rawgeti(L, sqs, c + 1);
        int same = lua_rawequal(L, -1, -4);
        lua_pop(L, 4);
        if (!same) { lua_settop(L, top); lua_pushboolean(L, 0); return 1; }
        if (dist[c] > 0) { dist[c] = 0; q[qt++] = c; }
    }
    while (qh < qt) {
        int c = q[qh++], x = c / ym, y = c % ym, nd = dist[c] + 1;
#define HD_TRY(nx, ny, cond) do { int _x = (nx), _y = (ny); if (_x >= 0 && _x < xm && _y >= 0 && _y < ym) { int _c = _x * ym + _y; \
        if (ok[_c] && (cond) && dist[_c] > nd) { dist[_c] = nd; q[qt++] = _c; } } } while (0)
        switch (mode) {
        case 1: for (int d = 0; d < 4; d++) HD_TRY(x + DX[d], y + DY[d], wk[_c]); break;
        case 3: for (int d = 0; d < 8; d++) HD_TRY(x + KX[d], y + KY[d], fr[_c]); break;
        case 4: for (int d = 0; d < 8; d++) HD_TRY(x + DX[d], y + DY[d], 1); break;
        case 5: for (int d = 0; d < 4; d++) HD_TRY(x + DX[d], y + DY[d], fr[_c]); break;
        case 2:
            for (int d = a; d <= b; d++)
                for (int k = dmin; k <= dmax; k++) {
                    int lx = x + DX[d] * k, ly = y + DY[d] * k;
                    int in = lx >= 0 && lx < xm && ly >= 0 && ly < ym && ok[lx * ym + ly];
                    int lc = in ? lx * ym + ly : 0;
                    if (in && fr[lc]) {
                        if (dist[lc] > nd) { dist[lc] = nd; q[qt++] = lc; }
                        if (mo[lc]) break;
                    } else if (!(in && fly)) break;
                }
            break;
        default: lua_settop(L, top); lua_pushboolean(L, 0); return 1;
        }
#undef HD_TRY
    }
    /* writes: every square of the list to 99 in list order (as the Lua reset loop), then the reached ones */
    int nl = luaL_len(L, sqs);
    for (int i = 1; i <= nl; i++) {
        lua_rawgeti(L, sqs, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        if (tblout) { lua_pushinteger(L, 99); lua_settable(L, 1); }
        else {
            lua_pushinteger(L, 99); lua_setfield(L, -2, "dist");
            lua_pushvalue(L, 1); lua_pushinteger(L, 99); lua_settable(L, -3);
            lua_pop(L, 1);
        }
    }
    for (int i = 0; i < n; i++) {
        if (dist[i] >= 99) continue;
        lua_rawgeti(L, sqs, i + 1);
        if (tblout) { lua_pushinteger(L, dist[i]); lua_settable(L, 1); }
        else {
            lua_pushinteger(L, dist[i]); lua_setfield(L, -2, "dist");
            lua_pushvalue(L, 1); lua_pushinteger(L, dist[i]); lua_settable(L, -3);
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top);
    lua_pushboolean(L, 1);
    return 1;
}

/* ---- RNG: the prelude's xorshift generator (srand / rnd / irnd / init_rng) in C ----
   Same state, steps and results as the Lua, whose arithmetic was double precision with LuaBitOp conversions:
   tobit() keeps the low 32 bits of the number rounded to an integer, and (y*2+1)*v is a double product (rounded
   to 53 bits) before band(). Done here on 32-bit integers and C doubles, so a float Lua build (PSP) draws the
   same sequence from the same seed, and rnd(n) stays below n. */
static int32_t rng_x = 123456789, rng_y = 362436069, rng_z = 521288629, rng_w = 88675123, rng_v = 886756453;
static int32_t rng_sti, rng_sri;
static int32_t tobit_d(double n)
{
    union { double d; uint64_t b; } u;
    u.d = n + 6755399441055744.0;   /* 2^52 + 2^51 */
    return (int32_t)(uint32_t)u.b;
}
static int32_t shl32(int32_t a, int n) { return (int32_t)((uint32_t)a << n); }
static int32_t shr32(int32_t a, int n) { return (int32_t)((uint32_t)a >> n); }
static void rng_seed(double seed)
{
    int32_t x = tobit_d(seed);
    rng_x = x;
    rng_y = 362436069 ^ (x ^ shl32(x, 3));
    rng_z = 521288629 ^ (x ^ shl32(x, 5));
    rng_w = 88675123 ^ (x ^ shl32(x, 7));
    rng_v = 886756453 ^ (x ^ shl32(x, 11));
}
static int g_rnglog = -1, g_rngn;
static lua_State *g_rngL;
static int32_t rng_raw(void)
{
    if (g_rnglog < 0) g_rnglog = getenv("SUGAR_RNGLOG") != NULL;
    if (g_rnglog && g_rngL) {
        lua_Debug ar;
        if (lua_getstack(g_rngL, 1, &ar) && lua_getinfo(g_rngL, "Sl", &ar))
            fprintf(stderr, "[rng] %d %s:%d\n", ++g_rngn, ar.short_src, ar.currentline);
    }
    int32_t t = rng_x ^ shr32(rng_x, 7);
    rng_x = rng_y; rng_y = rng_z; rng_z = rng_w; rng_w = rng_v;
    rng_v = (rng_v ^ shl32(rng_v, 6)) ^ (t ^ shl32(t, 13));
    double p = ((double)rng_y * 2 + 1) * (double)rng_v;
    return tobit_d(p) & 0x7fffffff;
}
static double numor_d(lua_State *L, int i, double b)
{
    int ok;
    lua_Number n = lua_tonumberx(L, i, &ok);
    return ok ? (double)n : b;
}
static int l_psp_rnd(lua_State *L)
{
    g_rngL = L;
    if (lua_gettop(L) >= 1 && lua_toboolean(L, 1)) {
        if (lua_type(L, 1) == LUA_TTABLE) {
            double len = (double)luaL_len(L, 1);
            double r = (double)rng_raw();
            if (len == 0) { lua_pushnil(L); return 1; }      /* r % 0 is nan in the Lua: n[nan] is nil */
            double k = r - floor(r / len) * len + 1;
            lua_pushnumber(L, (lua_Number)k);
            lua_gettable(L, 1);
            return 1;
        }
        double n = numor_d(L, 1, 1);
        double r = (double)rng_raw() * (1.0 / 2147483648.0) * n;
        lua_Number v = (lua_Number)r;
#if defined(LUA_NUMBER_FLOAT)
        if (n > 0 && v >= (lua_Number)n) v = nextafterf((float)n, 0);   /* float rounding must not reach n */
        if (n < 0 && v <= (lua_Number)n) v = nextafterf((float)n, 0);
#endif
        lua_pushnumber(L, v);
        return 1;
    }
#if defined(LUA_NUMBER_FLOAT)
    /* rnd() with no argument is a 31-bit integer, used by the game as a seed (seer.seed + mode.turns): a float
       holds 24 bits, so the + turns would be lost. Keep 24 random bits. */
    lua_pushnumber(L, (lua_Number)(rng_raw() & 0xffffff));
#else
    lua_pushnumber(L, (lua_Number)rng_raw());
#endif
    return 1;
}
static int l_psp_irnd(lua_State *L)
{
    g_rngL = L;
    double n = numor_d(L, 1, 1);
    if (n == 0) n = 1;
    double r = (double)rng_raw();
    lua_pushnumber(L, (lua_Number)floor(r - floor(r / n) * n));
    return 1;
}
static int l_psp_srand(lua_State *L)
{
    g_rngL = L;
    if (lua_gettop(L) >= 1 && lua_toboolean(L, 1)) { rng_seed(numor_d(L, 1, 0)); return 0; }
    rng_sri++;
    int32_t seed = rng_sti ^ (rng_sri ^ shl32(rng_sri, 17));
    rng_seed((double)(rng_raw() ^ seed));
    return 0;
}
static int l_psp_init_rng(lua_State *L)
{
    lua_getglobal(L, "t"); lua_call(L, 0, 1);
    double ms = floor((double)lua_tonumber(L, -1) * 1000);
    lua_getglobal(L, "rawtime"); lua_call(L, 0, 1);
    rng_sti = tobit_d(ms) ^ tobit_d((double)lua_tonumber(L, -1));
    lua_pop(L, 2);
    lua_settop(L, 0);
    return l_psp_srand(L);
}

/* quit(): the main menu's Quit was a stub (did nothing). Back to the XMB on the PSP, exit elsewhere. Saves are
   written by the game as it goes, and fclose'd per write. */
static int l_quit(lua_State *L)
{
    (void)L;
    plat_shutdown();
    exit(0);
    return 0;
}

/* ---- psp_get_range(p, pm): the game's get_range (squares a piece can move to or attack), natively ----
   The enemy turn calls it thousands of times (score_grid tries every move of every piece), and each Lua call makes
   four closures and walks lines through dsq(). Same steps in the same order, same side effects (sq.hop_trg,
   sq.mark[p]), same result order. Returns nil before touching anything when the call is outside what this covers
   (big pieces, unusual behaviours), and the Lua runs instead. Reads go straight to the tables. */
enum { GR_SQ, GR_MOAT, GR_PEACE, GR_FEAR, GR_FRIEND, GR_STUN, GR_BAD, GR_JAIL, GR_MINR, GR_MOTHER, GR_CAGE,
       GR_POISONED, GR_ASSAULT, GR_STILL, GR_BIG, GR_HOP, GR_AIRY, GR_HOPPED, GR_FLYING, GR_IGNMOAT, GR_P,
       GR_MARK, GR_FATAL, GR_PX, GR_PY, GR_BEHAV, GR_TYPE, GR_ID, GR_BACKSTAB, GR_SWEATY, GR_ATK,
       GR_MOVE, GR_SCAN, GR_SOUL, GR_LINE, GR_JUMP, GR_TELE, GR_DEEP, GR_SPRINT, GR_N };
static const char *const GR_NAMES[GR_N] = {"sq", "moat", "peace", "fear", "friend", "stun", "bad", "jail", "minr",
    "mother_range", "cage", "poisoned", "assault", "still", "big", "hop", "airy", "hopped_on", "flying",
    "ignore_moat", "p", "mark", "fatality", "px", "py", "behavior", "type", "id", "backstab", "sweaty",
    "atk", "move", "scan", "soul", "line", "jump", "teleport", "deepwater", "sprint"};
static TString *gr_k[GR_N];
static int gr_ref = LUA_NOREF;
static const int GR_DX[8] = {1, 0, -1, 0, 1, -1, -1, 1}, GR_DY[8] = {0, 1, 0, -1, 1, 1, -1, -1};

static const TValue *gf(const TValue *t, int k) { return ttistable(t) ? luaH_getstr(hvalue(t), gr_k[k]) : luaO_nilobject; }
#define GT(t, k) (!l_isfalse(gf((t), (k))))

typedef struct {
    lua_State *L;
    TValue p, psq, hero, hop_trg;   /* copies: the tables stay anchored by the caller's stack */
    Table *squares;
    int xm, ym, pm_atk, pm_move, pm_scan, flying, hop, psq_moat, has_hop_trg, hop_done, nres;
    int dirs[16];
} GR;

static const TValue *gr_gsq(GR *g, int x, int y)
{
    if (x >= 0 && x < g->xm && y >= 0 && y < g->ym) return luaH_getint(g->squares, 1 + x * g->ym + y);
    return luaO_nilobject;
}
static int gr_free(const TValue *sq) { return l_isfalse(gf(sq, GR_P)); }   /* get_range's is_free, p not big */
static int gr_pass(GR *g, const TValue *sq, const TValue *bh)
{
    if (ttisnil(sq)) return 0;
    const TValue *sp = gf(sq, GR_P);
    if (!l_isfalse(sp) && g->hop && !g->hop_done && !GT(sp, GR_AIRY) && g->pm_move && !GT(sp, GR_HOPPED)) {
        setobj(g->L, &g->hop_trg, sp); g->has_hop_trg = 1; g->hop_done = 1;
        return 1;
    }
    if (g->flying) return 1;
    if (!g->psq_moat && GT(sq, GR_MOAT) && !GT(bh, GR_IGNMOAT)) return 0;
    if (!l_isfalse(sp) && luaV_rawequalobj(sp, &g->hero) && g->pm_scan) return 1;
    if (!l_isfalse(sp) && GT(sp, GR_JAIL)) return 1;
    return l_isfalse(sp) || GT(sp, GR_AIRY);
}
static void gr_add(GR *g, const TValue *sq, const TValue *bh)
{
    lua_State *L = g->L;
    if (ttisnil(sq)) return;
    if (g->has_hop_trg) {                               /* hop_trg is a piece, never 1 */
        setobj2s(L, L->top, sq); api_incr_top(L);
        setobj2s(L, L->top, &g->hop_trg); api_incr_top(L);
        lua_setfield(L, -2, "hop_trg");
        lua_pop(L, 1);
    }
    g->has_hop_trg = 0;
    if (gr_free(sq) || g->pm_atk) {
        const TValue *mark = gf(sq, GR_MARK);
        Table *mt = ttistable(mark) ? hvalue(mark) : NULL;
        if (mt && (!mt->metatable || !fasttm(L, mt->metatable, TM_NEWINDEX))) {
            const TValue *fat = gf(bh, GR_FATAL);       /* sq.mark[p] = bh.fatality, as luaV_settable does */
            TValue *slot = (TValue *)luaH_get(mt, &g->p);
            if (slot == luaO_nilobject) slot = luaH_newkey(L, mt, &g->p);
            setobj2t(L, slot, fat);
            invalidateTMcache(mt);
            luaC_barrierback(L, obj2gco(mt), fat);
        } else {
            setobj2s(L, L->top, mark); api_incr_top(L);
            setobj2s(L, L->top, &g->p); api_incr_top(L);
            setobj2s(L, L->top, gf(bh, GR_FATAL)); api_incr_top(L);
            lua_settable(L, -3);
            lua_pop(L, 1);
        }
        setobj2s(L, L->top, sq); api_incr_top(L);
        lua_rawseti(L, 3, ++g->nres);                   /* add(result, sq); the result is stack slot 3 */
    }
}
static void gr_line(GR *g, int ndirs, lua_Number max, lua_Number minr, const TValue *bh)
{
    for (int i = 0; i < ndirs; i++) {
        int di = g->dirs[i];
        g->hop_done = 0; g->has_hop_trg = 0;
        lua_Number k = 1;
        const TValue *sq = &g->psq;
        while (k <= max) {
            if (!ttisnil(sq)) sq = gr_gsq(g, (int)nvalue(gf(sq, GR_PX)) + GR_DX[di], (int)nvalue(gf(sq, GR_PY)) + GR_DY[di]);
            if (k >= minr) gr_add(g, sq, bh);
            if (!gr_pass(g, sq, bh)) break;
            if (g->has_hop_trg) k = max; else k = k + 1;
        }
    }
}

/* raw reads match the Lua's only without __index (the entity metatable psp_track sets has only __newindex) */
static int gr_hasidx(lua_State *L, const TValue *o)
{
    Table *mt = ttistable(o) ? hvalue(o)->metatable : NULL;
    return mt && fasttm(L, mt, TM_INDEX) != NULL;
}
static int gr_int(const TValue *o, int lo, int hi, int *out)
{
    if (!ttisnumber(o)) return 0;
    lua_Number n = nvalue(o);
    if (!(n >= lo && n <= hi)) return 0;
    int i = (int)n;
    if (i != n) return 0;
    if (out) *out = i;
    return 1;
}
/* the behaviour's directions (bh[1]..bh[2], or the list bh[1]) into g->dirs; 0 if malformed */
static int gr_dirs(GR *g, Table *bh, int *nd)
{
    const TValue *a = luaH_getint(bh, 1);
    int n = 0;
    if (ttistable(a)) {
        Table *t = hvalue(a);
        for (int i = 1;; i++) {
            const TValue *d = luaH_getint(t, i);
            if (ttisnil(d)) break;
            if (n >= 16 || !gr_int(d, 0, 7, &g->dirs[n])) return 0;
            n++;
        }
    } else {
        int lo, hi;
        if (!gr_int(a, 0, 7, &lo) || !gr_int(luaH_getint(bh, 2), -1000, 7, &hi)) return 0;
        for (int d = lo; d <= hi; d++) g->dirs[n++] = d;
    }
    *nd = n;
    return 1;
}
/* every behaviour well formed (so the main loop cannot fail halfway) */
static int gr_check(GR *g, const TValue *beh, int need_hero)
{
    if (!ttistable(beh)) return 0;
    Table *bt = hvalue(beh);
    for (int i = 1;; i++) {
        const TValue *bh = luaH_getint(bt, i);
        if (ttisnil(bh)) break;
        if (!ttistable(bh) || gr_hasidx(g->L, bh)) return 0;
        if (GT(bh, GR_BACKSTAB) && need_hero && !ttistable(&g->hero)) return 0;
        const TValue *id = gf(bh, GR_ID);
        if (!ttisstring(id)) continue;
        TString *s = rawtsvalue(id);
        if (s == gr_k[GR_LINE]) {
            int nd;
            if (!ttisnumber(luaH_getint(hvalue(bh), 3)) || !gr_dirs(g, hvalue(bh), &nd)) return 0;
        } else if (s == gr_k[GR_JUMP]) {
            int n = luaH_getn(hvalue(bh));
            if (n & 1) return 0;
            for (int k = 1; k <= n; k++) if (!gr_int(luaH_getint(hvalue(bh), k), -64, 64, NULL)) return 0;
        }
    }
    return 1;
}
#define GR_NIL() do { lua_settop(L, 2); lua_pushnil(L); return 1; } while (0)
static int l_psp_get_range(lua_State *L)
{
    lua_settop(L, 2);
    if (!gr_k[0]) {
        lua_createtable(L, GR_N, 0);
        for (int k = 0; k < GR_N; k++) { lua_pushstring(L, GR_NAMES[k]); gr_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k + 1); }
        gr_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    luaL_checkstack(L, 24, "psp_get_range");
    /* stack: 1 p, 2 pm, 3 result, 4 hero, 5 stack, 6 squares, 7 PIECES, 8 xmax, 9 ymax */
    lua_pushnil(L);
    lua_getglobal(L, "hero"); lua_getglobal(L, "stack"); lua_getglobal(L, "squares"); lua_getglobal(L, "PIECES");
    lua_getglobal(L, "xmax"); lua_getglobal(L, "ymax");
#define SLOT(i) (L->ci->func + (i))
    GR g;
    memset(&g, 0, sizeof g);
    g.L = L;
    if (!ttistable(SLOT(1)) || gr_hasidx(L, SLOT(1)) || gr_hasidx(L, SLOT(4))) GR_NIL();
    setobj(L, &g.p, SLOT(1));
    setobj(L, &g.hero, SLOT(4));
    if (GT(&g.p, GR_BIG)) GR_NIL();
    const TValue *psq = gf(&g.p, GR_SQ);
    if (!ttistable(psq) || !gr_int(gf(psq, GR_PX), -1000, 1000, NULL) || !gr_int(gf(psq, GR_PY), -1000, 1000, NULL)) GR_NIL();
    setobj(L, &g.psq, psq);
    if (!ttistable(SLOT(5)) || !ttistable(SLOT(6)) || !gr_int(SLOT(8), 1, 64, &g.xm) || !gr_int(SLOT(9), 1, 64, &g.ym)) GR_NIL();
    g.squares = hvalue(SLOT(6));
    if (gr_hasidx(L, SLOT(6)) || gr_hasidx(L, luaH_getint(g.squares, 1))) GR_NIL();
    TValue stk; setobj(L, &stk, SLOT(5));
    TValue keys[16];
    int npm = 0, pm_soul = 0;
    const TValue *pm_type = luaO_nilobject;
    if (ttistable(SLOT(2))) {
        const TValue *pm = SLOT(2);
        g.pm_atk = GT(pm, GR_ATK); g.pm_move = GT(pm, GR_MOVE); g.pm_scan = GT(pm, GR_SCAN); pm_soul = GT(pm, GR_SOUL);
        pm_type = gf(pm, GR_TYPE);
        lua_pushnil(L);
        while (lua_next(L, 2)) {                  /* pairs(pm) order; pm's keys stay anchored by pm */
            lua_pop(L, 1);
            if (npm >= 16) GR_NIL();
            setobj(L, &keys[npm], L->top - 1);
            npm++;
        }
    } else if (ttisnil(SLOT(2))) {
        g.pm_move = 1;                            /* pm = {move=1} */
        setsvalue(L, &keys[0], gr_k[GR_MOVE]);
        npm = 1;
    } else GR_NIL();
    const TValue *beh = gf(&g.p, GR_BEHAV);
    if (!ttisnil(pm_type) || l_isfalse(beh)) {
        int ty = 5;
        if (!ttisnil(pm_type)) { if (!gr_int(pm_type, -1, 1000, &ty)) GR_NIL(); }
        else if (!ttisnil(gf(&g.p, GR_TYPE)) && !gr_int(gf(&g.p, GR_TYPE), -1, 1000, &ty)) GR_NIL();
        if (!ttistable(SLOT(7))) GR_NIL();
        const TValue *pc = luaH_getint(hvalue(SLOT(7)), ty + 1);
        if (!ttistable(pc)) GR_NIL();
        beh = gf(pc, GR_BEHAV);
    }
    if (!gr_check(&g, beh, !pm_soul)) GR_NIL();
    TValue behv; setobj(L, &behv, beh);
    lua_Number inc = 0, maxr = 8, minr = 1;
    const TValue *mr = gf(&g.p, GR_MINR);
    if (!l_isfalse(mr)) { if (!ttisnumber(mr)) GR_NIL(); minr = nvalue(mr); }
    const TValue *mx = gf(&g.p, GR_MOTHER);
    if (l_isfalse(mx)) mx = gf(&g.p, GR_CAGE);
    if (!l_isfalse(mx)) { if (!ttisnumber(mx)) GR_NIL(); maxr = nvalue(mx); }
    int is_hero = luaV_rawequalobj(&g.p, &g.hero);
    const TValue *sp = gf(&stk, GR_SPRINT);
    if (is_hero && !l_isfalse(sp) && !ttisnumber(sp)) GR_NIL();

    /* ---- from here on, the Lua's steps ---- */
    if (g.pm_atk) {
        int deep = GT(&g.psq, GR_MOAT) && GT(&stk, GR_DEEP) && GT(&stk, GR_MOAT) && GT(&g.p, GR_BAD);
        if (GT(&g.p, GR_PEACE) || GT(&g.p, GR_FEAR) || GT(&g.p, GR_FRIEND) || GT(&g.p, GR_STUN) || deep) {
            lua_newtable(L); return 1;
        }
    }
    if (GT(&g.p, GR_JAIL)) { lua_newtable(L); return 1; }
    lua_newtable(L); lua_replace(L, 3);
    if (GT(&g.p, GR_POISONED)) maxr = 1;
    if (is_hero && !l_isfalse(sp)) inc += nvalue(sp);
    if (GT(&g.p, GR_ASSAULT) && GT(&g.p, GR_STILL) && g.pm_move) inc = 1;
    g.flying = GT(&g.p, GR_FLYING);
    g.hop = GT(&g.p, GR_HOP);
    g.psq_moat = GT(&g.psq, GR_MOAT);
    Table *bt = hvalue(&behv);
    for (int i = 1;; i++) {
        const TValue *bh = luaH_getint(bt, i);
        if (ttisnil(bh)) break;
        for (int t = 0; t < npm; t++) {
            if (l_isfalse(luaH_get(hvalue(bh), &keys[t]))) continue;
            if (GT(bh, GR_BACKSTAB) && !GT(&g.hero, GR_SWEATY) && !pm_soul) continue;
            const TValue *id = gf(bh, GR_ID);
            if (!ttisstring(id)) continue;
            TString *s = rawtsvalue(id);
            if (s == gr_k[GR_LINE]) {
                lua_Number r = nvalue(luaH_getint(hvalue(bh), 3)) + inc;
                if (maxr < r) r = maxr;               /* min(bh[3]+inc_range, max_range) */
                int nd;
                gr_dirs(&g, hvalue(bh), &nd);
                gr_line(&g, nd, r, minr, bh);
            } else if (s == gr_k[GR_JUMP]) {
                int n = luaH_getn(hvalue(bh));
                int px = (int)nvalue(gf(&g.psq, GR_PX)), py = (int)nvalue(gf(&g.psq, GR_PY));
                for (int k = 1; k <= n; k += 2)
                    gr_add(&g, gr_gsq(&g, px + (int)nvalue(luaH_getint(hvalue(bh), k)), py + (int)nvalue(luaH_getint(hvalue(bh), k + 1))), bh);
            } else if (s == gr_k[GR_TELE]) {
                for (int k = 1;; k++) {
                    const TValue *sq = luaH_getint(g.squares, k);
                    if (ttisnil(sq)) break;
                    if (gr_free(sq)) gr_add(&g, sq, bh);
                }
            }
        }
    }
#undef SLOT
    lua_settop(L, 3);
    return 1;
}


/* ---- psp_sg_pieces(grid, from, hsq, hsd): score_grid's loop over the pieces of a candidate grid, natively ----
   Same steps, same order (pairs order of grid.pos), same arithmetic as code/grid.lua; get_piece_targets, bres_2
   and gsq are called as the Lua does; get_range as the patched Lua get_range (psp_get_range, else the game's).
   Returns false, having changed nothing, when a piece has a ward (the rare branch stays in Lua) or a danger value
   the Lua would not add. Reads and writes go through lua_gettable / lua_settable, so metamethods act as in Lua. */
enum { SP_POS = 1, SP_SCORE, SP_DANGER, SP_BAD, SP_TYPE, SP_PROMOTE, SP_PY, SP_PX, SP_SQ, SP_DAN, SP_MOAT, SP_BRIDGE,
       SP_FLYING, SP_DEEPWATER, SP_FEAR, SP_WDIST, SP_JESTER, SP_JGUARD, SP_GDIST, SP_DGR, SP_DDIST, SP_WAYPOINT,
       SP_INVESTIGATE, SP_CLOAKED, SP_DISGUISED, SP_DOUBT, SP_WARD, SP_AI, SP_P, SP_HP, SP_X, SP_Y, SP_ATK, SP_PLAN,
       SP_N };
static const char *const SP_NAMES[SP_N] = {"", "pos", "score", "danger", "bad", "type", "promote", "py", "px", "sq",
    "dan", "moat", "bridge", "flying", "deepwater", "fear", "wdist", "jester", "jester_guard", "gdist", "dgr", "ddist",
    "waypoint", "investigate", "cloaked", "disguised", "doubt_dist", "ward", "ai_lvl", "p", "hp", "x", "y", "atk", "plan"};
static int sp_ref = LUA_NOREF;
static TString *sp_k[SP_N];
/* pushes t[k]: straight from the hash part when that is what gettable would return (the key is there, or the
   table has no __index), else through lua_gettable */
static void sp_get(lua_State *L, int t, int k)
{
    t = lua_absindex(L, t);
    const TValue *o = L->ci->func + t;
    if (ttistable(o)) {
        Table *h = hvalue(o);
        const TValue *v = luaH_getstr(h, sp_k[k]);
        if (!ttisnil(v) || !h->metatable || !fasttm(L, h->metatable, TM_INDEX)) {
            setobj2s(L, L->top, v);
            api_incr_top(L);
            return;
        }
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, sp_ref);
    lua_rawgeti(L, -1, k);
    lua_remove(L, -2);
    lua_gettable(L, t);
}
/* t[k] = value at v; a number over an existing field is stored in place (settable would do the same: no
   __newindex for a present key, and numbers need no GC barrier) */
static void sp_set(lua_State *L, int t, int k, int v)
{
    t = lua_absindex(L, t); v = lua_absindex(L, v);
    const TValue *o = L->ci->func + t, *nv = L->ci->func + v;
    if (ttistable(o) && ttisnumber(nv)) {
        TValue *slot = (TValue *)luaH_getstr(hvalue(o), sp_k[k]);
        if (!ttisnil(slot)) { setobj(L, slot, nv); return; }
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, sp_ref);
    lua_rawgeti(L, -1, k);
    lua_remove(L, -2);
    lua_pushvalue(L, v);
    lua_settable(L, t);
}
static int sp_truthy(lua_State *L, int t, int k) { sp_get(L, t, k); int r = lua_toboolean(L, -1); lua_pop(L, 1); return r; }
static lua_Number sp_arith_num(lua_State *L, int idx, const char *what)   /* a number operand, as Lua arithmetic */
{
    int isnum; lua_Number n = lua_tonumberx(L, idx, &isnum);
    if (!isnum) luaL_error(L, "attempt to perform arithmetic on a %s value (%s)", luaL_typename(L, idx), what);
    return n;
}
static lua_Number sp_mmnum(lua_State *L, int idx) { int isnum; lua_Number n = lua_tonumberx(L, idx, &isnum); return isnum ? n : 0; }
static int sp_eqnum(lua_State *L, int idx, lua_Number v) { return lua_type(L, idx) == LUA_TNUMBER && lua_tonumber(L, idx) == v; }
static int l_psp_sg_pieces(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 4);
    luaL_checkstack(L, 40, "psp_sg_pieces");
    if (sp_ref == LUA_NOREF) {
        lua_createtable(L, SP_N, 0);
        for (int k = 1; k < SP_N; k++) { lua_pushstring(L, SP_NAMES[k]); sp_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k); }
        lua_createtable(L, 0, 2);       /* get_range's pm {atk=1, plan=1}: read only by get_range */
        lua_pushnumber(L, 1); lua_setfield(L, -2, "atk");
        lua_pushnumber(L, 1); lua_setfield(L, -2, "plan");
        lua_rawseti(L, -2, SP_N);
        sp_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    const int G = 1, FROM = 2, HSQ = 3;
    lua_Number hsd = luaL_checknumber(L, 4);
    sp_get(L, G, SP_POS);                                    /* 5 pos */
    const int POS = 5;
    if (!lua_istable(L, POS)) { lua_pushboolean(L, 0); return 1; }
    lua_getglobal(L, "stack");                               /* 6 */
    lua_getglobal(L, "leader");                              /* 7 */
    lua_getglobal(L, "hero");                                /* 8 */
    const int STACK = 6, LEADER = 7, HERO = 8;
    if (!lua_istable(L, STACK) || !lua_istable(L, HERO)) { lua_pushboolean(L, 0); return 1; }
    /* checks first: nothing is changed when the Lua must run instead */
    lua_pushnil(L);
    while (lua_next(L, POS)) {
        lua_pop(L, 1);
        if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_pushboolean(L, 0); return 1; }
        int bad = sp_truthy(L, -1, SP_WARD);
        sp_get(L, -1, SP_DANGER);
        if (!lua_isnil(L, -1) && lua_type(L, -1) != LUA_TNUMBER && lua_toboolean(L, -1)) bad = 1;
        lua_pop(L, 1);
        if (bad) { lua_pop(L, 1); lua_pushboolean(L, 0); return 1; }
    }
    sp_get(L, STACK, SP_AI);
    lua_Number ai = lua_toboolean(L, -1) ? sp_arith_num(L, -1, "ai_lvl") : 0;
    lua_pop(L, 1);
    int st_moat = sp_truthy(L, STACK, SP_MOAT) && !sp_truthy(L, STACK, SP_BRIDGE);
    int st_deep = sp_truthy(L, STACK, SP_DEEPWATER), st_jg = sp_truthy(L, STACK, SP_JGUARD);
    int doubt = sp_truthy(L, HERO, SP_CLOAKED) && sp_truthy(L, HERO, SP_DISGUISED);
    sp_get(L, G, SP_SCORE);
    lua_Number score = sp_arith_num(L, -1, "score");
    lua_pop(L, 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, sp_ref); lua_rawgeti(L, -1, SP_N); lua_remove(L, -2);   /* 9 pm */
    const int PM = 9;
    lua_pushnil(L);
    while (lua_next(L, POS)) {
        int P = lua_gettop(L) - 1, SQ = lua_gettop(L);
        sp_get(L, P, SP_DANGER);
        lua_Number pdan = lua_toboolean(L, -1) ? lua_tonumber(L, -1) : 0;
        lua_pop(L, 1);
        int pbad = sp_truthy(L, P, SP_BAD);
        sp_get(L, P, SP_TYPE);                               /* P+2 type */
        int TY = lua_gettop(L);
        int is_leader = lua_compare(L, TY, LEADER, LUA_OPEQ);
        if (!pbad && ai >= 1) {                              /* black piece */
            if (!sp_eqnum(L, TY, 5)) {
                lua_getglobal(L, "get_piece_targets");
                lua_pushvalue(L, P); lua_pushvalue(L, SQ);
                lua_call(L, 2, 1);
                int A = lua_gettop(L);
                if (lua_istable(L, A)) for (int i = 1;; i++) {
                    lua_rawgeti(L, A, i);
                    if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
                    sp_get(L, -1, SP_DANGER);
                    lua_Number n = lua_toboolean(L, -1) ? sp_arith_num(L, -1, "danger") : 0;
                    lua_pop(L, 1);
                    sp_get(L, -1, SP_TYPE);
                    if (lua_compare(L, -1, LEADER, LUA_OPEQ)) n = n * 2;
                    lua_pop(L, 2);
                    score = score + (-n);
                }
                lua_pop(L, 1);
            }
            lua_settop(L, SQ);
            lua_pop(L, 1);
            continue;
        }
        score = score + pdan;                                /* army sum */
        if (sp_truthy(L, P, SP_PROMOTE)) {                   /* promotion eval */
            sp_get(L, SQ, SP_PY);
            if (sp_eqnum(L, -1, 7)) score = score + 3;
            else {
                lua_Number py = sp_arith_num(L, -1, "py");
                score = score + py * (sp_eqnum(L, TY, 0) ? 1 : 2) / 8;
            }
            lua_pop(L, 1);
        }
        if (pbad) {                                          /* paint danger */
            sp_get(L, P, SP_SQ);                             /* osq */
            int OSQ = lua_gettop(L);
            sp_set(L, P, SP_SQ, SQ);
            lua_pushcfunction(L, l_psp_get_range);
            lua_pushvalue(L, P); lua_pushvalue(L, PM);
            lua_call(L, 2, 1);
            if (!lua_toboolean(L, -1)) {
                lua_pop(L, 1);
                lua_getglobal(L, "get_range");
                lua_pushvalue(L, P); lua_pushvalue(L, PM);
                lua_call(L, 2, 1);
            }
            int A = lua_gettop(L);
            sp_set(L, P, SP_SQ, OSQ);
            if (lua_istable(L, A)) for (int i = 1;; i++) {
                lua_rawgeti(L, A, i);
                if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
                sp_get(L, -1, SP_DAN);
                lua_Number d = sp_arith_num(L, -1, "dan");
                lua_pop(L, 1);
                lua_pushnumber(L, d + 1);
                sp_set(L, -2, SP_DAN, -1);
                lua_pop(L, 2);
            }
            lua_settop(L, TY);
        }
        if (st_moat && !sp_truthy(L, P, SP_FLYING) && !sp_eqnum(L, TY, 1)) {   /* moat */
            sp_get(L, SQ, SP_PY);
            lua_Number py = sp_arith_num(L, -1, "py");
            lua_pop(L, 1);
            lua_Number psd = py > 4 ? 1 : (py < 4 ? -1 : 0);
            if ((hsd != 0 && psd == -hsd) || (hsd == 0 && st_deep)) score = score + (-pdan);
        }
        if (lua_rawequal(L, FROM, P)) {                     /* the piece's own point of view */
            if (sp_truthy(L, P, SP_FEAR)) {
                sp_get(L, SQ, SP_WDIST);
                score = score + sp_arith_num(L, -1, "wdist") * 10;
                lua_pop(L, 1);
            }
            if (sp_truthy(L, P, SP_JESTER) && st_jg) {
                sp_get(L, SQ, SP_GDIST);
                lua_Number g = lua_toboolean(L, -1) ? sp_arith_num(L, -1, "gdist") : 0;
                lua_pop(L, 1);
                score = score + (-g) * 2;
            }
        }
        if (is_leader) {                                     /* cover */
            lua_getglobal(L, "bres_2");
            sp_get(L, HSQ, SP_PX); sp_get(L, HSQ, SP_PY); sp_get(L, SQ, SP_PX); sp_get(L, SQ, SP_PY);
            lua_call(L, 4, 1);
            int A = lua_gettop(L);
            int n = (int)lua_rawlen(L, A);
            for (int i = 2; i <= n; i++) {
                lua_getglobal(L, "gsq");
                lua_rawgeti(L, A, i);
                sp_get(L, -1, SP_X); sp_get(L, -2, SP_Y); lua_remove(L, -3);
                lua_call(L, 2, 1);
                int O = lua_gettop(L);
                if (lua_toboolean(L, O)) {
                    sp_get(L, O, SP_P);
                    if (lua_toboolean(L, -1)) {
                        sp_get(L, -1, SP_TYPE);
                        int lt = lua_compare(L, -1, LEADER, LUA_OPEQ);
                        lua_pop(L, 1);
                        if (!lt) {
                            sp_get(L, -1, SP_HP);
                            lua_Number hp = sp_mmnum(L, -1);
                            lua_pop(L, 1);
                            score = score + (3 < hp ? 3 : hp) / 80;
                        }
                    }
                }
                lua_settop(L, A);
            }
            lua_settop(L, TY);
        }
        if (sp_truthy(L, P, SP_DGR)) {                       /* seek */
            sp_get(L, P, SP_DGR);
            lua_pushvalue(L, SQ);
            lua_gettable(L, -2);
            lua_Number v = sp_mmnum(L, -1);
            lua_pop(L, 2);
            score = score + (-(6 < v ? 6 : v)) / 8;
        }
        sp_get(L, SQ, SP_DDIST);                             /* diag near trg */
        lua_Number dd = sp_arith_num(L, -1, "ddist");
        lua_pop(L, 1);
        score = score + (lua_Number)1 / (dd + 20);
        if (sp_truthy(L, SQ, SP_WAYPOINT) && sp_truthy(L, P, SP_INVESTIGATE)) score = score + 2;   /* inquisition */
        if (is_leader && doubt) {                            /* doubt (disguise) */
            sp_get(L, SQ, SP_DOUBT);
            lua_Number d = lua_toboolean(L, -1) ? sp_arith_num(L, -1, "doubt_dist") : 0;
            lua_pop(L, 1);
            score = score + d;
        }
        lua_settop(L, SQ);
        lua_pop(L, 1);
    }
    lua_pushnumber(L, score);
    sp_set(L, G, SP_SCORE, -1);
    lua_pushboolean(L, 1);
    return 1;
}

/* ---- score_grid's passes over all squares (the AI scores every candidate move with it) ----
   (grid.dangers is not filled: see below)
   psp_sg_begin(squares): sq.op=sq.p, sq.dan=0 for every square (the Lua does the two in separate passes, around
   placing grid.pos, which touches only sq.p). psp_sg_end(grid, squares, scan, trg, ai_lvl, score): the danger scan
   (adding to score in the same order), grid.dangers, and sq.p=sq.op; returns the new score. Writes go through
   luaV_settable, so metamethods behave as in the Lua. */
enum { SG_OP, SG_P, SG_DAN, SG_DDIST, SG_BAD, SG_DANGERS, SG_N };
static const char *const SG_NAMES[SG_N] = {"op", "p", "dan", "ddist", "bad", "dangers"};
static TString *sg_k[SG_N];
static int sg_ref = LUA_NOREF;
static void sg_init(lua_State *L)
{
    if (sg_k[0]) return;
    lua_createtable(L, SG_N, 0);
    for (int k = 0; k < SG_N; k++) { lua_pushstring(L, SG_NAMES[k]); sg_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k + 1); }
    sg_ref = luaL_ref(L, LUA_REGISTRYINDEX);
}
static const TValue *sg_get(lua_State *L, const TValue *t, int k)    /* t.k with __index, like the Lua */
{
    if (ttistable(t)) {
        const TValue *v = luaH_getstr(hvalue(t), sg_k[k]);
        if (!ttisnil(v) || !hvalue(t)->metatable || !fasttm(L, hvalue(t)->metatable, TM_INDEX)) return v;
    }
    TValue key;
    setsvalue(L, &key, sg_k[k]);
    luaV_gettable(L, t, &key, L->top);
    api_incr_top(L);
    return L->top - 1;      /* caller pops (sg_pop) */
}
#define SG_GET(var, t, k) do { StkId sg_top = L->top; var = sg_get(L, (t), (k)); setobj(L, &sg_tmp, var); L->top = sg_top; var = &sg_tmp; } while (0)
static void sg_set(lua_State *L, const TValue *t, int k, const TValue *v)
{
    TValue key, val;
    setsvalue(L, &key, sg_k[k]);
    setobj(L, &val, v);
    luaV_settable(L, t, &key, &val);
}
static int l_psp_sg_begin(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    sg_init(L);
    luaL_checkstack(L, 8, "psp_sg_begin");
    Table *sqs = hvalue(L->ci->func + 1);
    TValue zero, sg_tmp;
    setnvalue(&zero, 0);
    for (int i = 1;; i++) {
        const TValue *sq = luaH_getint(sqs, i), *p;
        if (ttisnil(sq)) break;
        SG_GET(p, sq, SG_P);
        sg_set(L, sq, SG_OP, p);
        sg_set(L, sq, SG_DAN, &zero);
    }
    return 0;
}
static int l_psp_sg_end(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_settop(L, 6);
    sg_init(L);
    luaL_checkstack(L, 8, "psp_sg_end");
    int scan = lua_toboolean(L, 3);
    lua_Number ai = luaL_checknumber(L, 5);
    lua_Number score = luaL_checknumber(L, 6);
    Table *sqs = hvalue(L->ci->func + 2);
    TValue sg_tmp, trg;
    setobj(L, &trg, L->ci->func + 4);
    if (scan) {
        for (int i = 1;; i++) {
            const TValue *sq = luaH_getint(sqs, i), *v, *p;
            if (ttisnil(sq)) break;
            SG_GET(v, sq, SG_DAN);
            if (!ttisnumber(v)) return luaL_error(L, "attempt to compare number with %s", objtypename(v));
            lua_Number dan = nvalue(v);
            if (!(dan > 0)) continue;
            SG_GET(p, sq, SG_P);
            TValue pv; setobj(L, &pv, p);
            if (equalobj(L, &pv, &trg)) score = score + (dan > 1 ? 5 : 3);
            else {
                int pbad = 0;
                if (!l_isfalse(&pv)) { const TValue *b; SG_GET(b, &pv, SG_BAD); pbad = !l_isfalse(b); }
                if (!l_isfalse(&pv) && !pbad) score = score + 2;
                else {
                    SG_GET(v, sq, SG_DDIST);
                    if (!ttisnumber(v)) return luaL_error(L, "attempt to compare %s with number", objtypename(v));
                    if (nvalue(v) <= 1 && ai >= 1) score = score + 1;
                    else if (ai >= 2) score = score + (lua_Number)1 / (lua_Number)20;
                }
            }
        }
    }
    /* grid.dangers: nothing reads it (the game's only reader is commented-out debug drawing), so instead of a new
       64-entry table per scored move it gets one shared empty table, kept in the registry */
    lua_getfield(L, LUA_REGISTRYINDEX, "psp_sg_dangers");
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setfield(L, LUA_REGISTRYINDEX, "psp_sg_dangers"); }
    TValue dt; setobj(L, &dt, L->top - 1);
    sg_set(L, L->ci->func + 1, SG_DANGERS, &dt);
    for (int i = 1;; i++) {
        const TValue *sq = luaH_getint(sqs, i), *v;
        if (ttisnil(sq)) break;
        SG_GET(v, sq, SG_OP);
        sg_set(L, sq, SG_P, v);
    }
    lua_pushnumber(L, score);
    return 1;
}


/* the prelude's min / max / mid: every argument through tonumber(x) or 0; min and max stop at the first nil or
   false argument after the first (their recursion tests `if b`) */
static lua_Number mm_num(lua_State *L, int i)
{
    int isnum;
    lua_Number n = lua_tonumberx(L, i, &isnum);
    return isnum ? n : 0;
}
static int mm_fold(lua_State *L, int mx)
{
    int top = lua_gettop(L);
    lua_Number a = mm_num(L, 1);
    for (int i = 2; i <= top; i++) {
        if (!lua_toboolean(L, i)) break;
        lua_Number b = mm_num(L, i);
        if (mx ? b > a : b < a) a = b;
    }
    lua_pushnumber(L, a);
    return 1;
}
static int l_psp_min(lua_State *L) { return mm_fold(L, 0); }
static int l_psp_max(lua_State *L) { return mm_fold(L, 1); }
static int l_psp_mid(lua_State *L)
{
    lua_Number a = mm_num(L, 1), b = mm_num(L, 2), c = mm_num(L, 3), r;
    if (b <= c) r = a <= b ? b : (a <= c ? a : c);
    else r = a <= c ? c : (a <= b ? a : b);
    lua_pushnumber(L, r);
    return 1;
}


/* the prelude's cos/sin (PICO-8 turns, a polynomial on |a| mod 1), same operations in the same order:
   p = |4*(|a| % 1) - 2| - 1; c1*p - c2*p^3 + c3*p^5 - c4*p^7, clamped to [-1, 1]; sin(a) = cos(a - 0.25) */
static lua_Number pico_fcos(lua_Number a)
{
    lua_Number aa = l_mathop(fabs)(a);
    lua_Number m = aa - l_mathop(floor)(aa / 1) * 1;   /* Lua's % (luai_nummod) */
    lua_Number p = l_mathop(fabs)(4 * m - 2) - 1;
    lua_Number pp = p * p;
    lua_Number r = l_mathop(1.5707963267948965580e+00) * p - l_mathop(6.4581411791873211126e-01) * pp * p
                 + l_mathop(7.9239255452774770561e-02) * pp * pp * p - l_mathop(4.2214643289391062808e-03) * pp * pp * pp * p;
    return r < -1 ? -1 : r > 1 ? 1 : r;
}
static int l_psp_cos(lua_State *L) { lua_pushnumber(L, pico_fcos(mm_num(L, 1))); return 1; }
static int l_psp_sin(lua_State *L) { lua_pushnumber(L, pico_fcos(mm_num(L, 1) - (lua_Number)0.25)); return 1; }

/* psp_need_kv(t) -> {k1, v1, k2, v2, ...}: the fields of t whose key is a string containing "need", in next() order
   (is_card_available's loop over a card's fields, where no other key has an effect) */
static int l_psp_need_kv(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_newtable(L);
    int n = 0;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        if (lua_type(L, -2) == LUA_TSTRING && strstr(lua_tostring(L, -2), "need")) {
            lua_pushvalue(L, -2); lua_rawseti(L, 2, ++n);
            lua_pushvalue(L, -1); lua_rawseti(L, 2, ++n);
        }
        lua_pop(L, 1);
    }
    return 1;
}

/* psp_soulkey(ok): whether a tap of L may open the soul menu now (plat_psp.c) */
#ifdef __PSP__
extern int g_soulkey_ok;
#else
static int g_soulkey_ok;
#endif
static int l_psp_soulkey(lua_State *L) { g_soulkey_ok = lua_toboolean(L, 1); return 0; }

/* psp_pal_inc(k): the game's pal_inc -- for i=0,9 do pal(i, sget(16+i, mid(1, 4+k, 8))) end -- with mid done here and
   sget/pal called as the globals (so a HUD recording sees the pal calls). False (the Lua runs) if k is not a number. */
static int l_psp_pal_inc(lua_State *L)
{
    if (lua_type(L, 1) != LUA_TNUMBER) { lua_pushboolean(L, 0); return 1; }
    lua_Number a = 1, b = 4 + lua_tonumber(L, 1), c = 8, y;   /* mid(1, 4+k, 8) as l_psp_mid */
    if (b <= c) y = a <= b ? b : (a <= c ? a : c);
    else y = a <= c ? c : (a <= b ? a : b);
    lua_getglobal(L, "sget");
    lua_getglobal(L, "pal");
    int sg = lua_gettop(L) - 1, pl = sg + 1;
    for (int i = 0; i <= 9; i++) {
        lua_pushvalue(L, pl);
        lua_pushinteger(L, i);
        lua_pushvalue(L, sg);
        lua_pushinteger(L, 16 + i);
        lua_pushnumber(L, y);
        lua_call(L, 2, 1);
        lua_call(L, 2, 0);
    }
    lua_pushboolean(L, 1);
    return 1;
}

/* psp_ksort(a, f): toolkit's custom_sort (insertion sort, f(a[j-1]) > f(a[j]) -> swap) with each key computed once,
   for a pure key function: the same comparisons and swaps, so the same order. Keys that are not all numbers fall
   back to the Lua version (psp.lua psp_ksort_lua). */
static int l_psp_ksort(lua_State *L)
{
    static lua_Number *k; static int *ix; static int cap;
    luaL_checktype(L, 1, LUA_TTABLE);
    int n = (int)lua_rawlen(L, 1);
    if (n < 2) return 0;
    if (n > cap) {
        lua_Number *nk = realloc(k, (size_t)n * sizeof *k); int *ni = realloc(ix, (size_t)n * sizeof *ix);
        if (nk) k = nk;
        if (ni) ix = ni;
        if (!nk || !ni) return luaL_error(L, "psp_ksort: out of memory");
        cap = n;
    }
    luaL_checkstack(L, n + 4, "psp_ksort");
    int base = lua_gettop(L);
    for (int i = 0; i < n; i++) lua_rawgeti(L, 1, i + 1);   /* the elements, at base+1 .. base+n */
    for (int i = 0; i < n; i++) {
        lua_pushvalue(L, 2);
        lua_pushvalue(L, base + 1 + i);
        lua_call(L, 1, 1);
        int isnum;
        lua_Number v = lua_tonumberx(L, -1, &isnum);
        if (!isnum || lua_type(L, -1) != LUA_TNUMBER) {
            lua_settop(L, 2);
            lua_getglobal(L, "psp_ksort_lua");
            lua_insert(L, 1);
            lua_call(L, 2, 0);
            return 0;
        }
        lua_pop(L, 1);
        k[i] = v; ix[i] = i;
    }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && k[j - 1] > k[j]; j--) {
            lua_Number t = k[j]; k[j] = k[j - 1]; k[j - 1] = t;
            int u = ix[j]; ix[j] = ix[j - 1]; ix[j - 1] = u;
        }
    for (int i = 0; i < n; i++) if (ix[i] != i) { lua_pushvalue(L, base + 1 + ix[i]); lua_rawseti(L, 1, i + 1); }
    lua_settop(L, base);
    return 0;
}


/* psp_gsa(x, y): the game's get_square_at -- gsq(flr((x-board.x)/SQ), flr((y-board.y)/SQ)) -- for the shot's hit
   test (36 calls per pellet per frame). Returns false (the Lua then runs) when a global is not a plain number. */
enum { GA_BOARD, GA_X, GA_Y, GA_SQ, GA_XMAX, GA_YMAX, GA_SQUARES, GA_N };
static const char *const GA_NAMES[GA_N] = {"board", "x", "y", "SQ", "xmax", "ymax", "squares"};
static TString *ga_k[GA_N];
static int l_psp_gsa(lua_State *L)
{
    if (!ga_k[0]) {
        lua_createtable(L, GA_N, 0);
        for (int k = 0; k < GA_N; k++) { lua_pushstring(L, GA_NAMES[k]); ga_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k + 1); }
        luaL_ref(L, LUA_REGISTRYINDEX);
    }
    const TValue *gt = luaH_getint(hvalue(&G(L)->l_registry), LUA_RIDX_GLOBALS);
    const TValue *x = L->ci->func + 1, *y = L->ci->func + 2;
    if (lua_gettop(L) < 2 || !ttisnumber(x) || !ttisnumber(y) || !ttistable(gt)) { lua_pushboolean(L, 0); return 1; }
    Table *g = hvalue(gt);
    const TValue *bd = luaH_getstr(g, ga_k[GA_BOARD]), *sq = luaH_getstr(g, ga_k[GA_SQ]);
    const TValue *xm = luaH_getstr(g, ga_k[GA_XMAX]), *ym = luaH_getstr(g, ga_k[GA_YMAX]), *sqs = luaH_getstr(g, ga_k[GA_SQUARES]);
    if (!ttistable(bd) || hvalue(bd)->metatable || !ttisnumber(sq) || !ttisnumber(xm) || !ttisnumber(ym)) { lua_pushboolean(L, 0); return 1; }
    const TValue *bx = luaH_getstr(hvalue(bd), ga_k[GA_X]), *by = luaH_getstr(hvalue(bd), ga_k[GA_Y]);
    if (!ttisnumber(bx) || !ttisnumber(by)) { lua_pushboolean(L, 0); return 1; }
    lua_Number s = nvalue(sq);
    lua_Number px = l_mathop(floor)((nvalue(x) - nvalue(bx)) / s), py = l_mathop(floor)((nvalue(y) - nvalue(by)) / s);
    if (px >= 0 && px < nvalue(xm) && py >= 0 && py < nvalue(ym)) {
        if (!ttistable(sqs) || hvalue(sqs)->metatable) { lua_pushboolean(L, 0); return 1; }
        lua_Number k = 1 + px * nvalue(ym) + py;
        TValue kv; setnvalue(&kv, k);
        setobj2s(L, L->top, luaH_get(hvalue(sqs), &kv)); api_incr_top(L);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}


/* psp_blend_light(src, inc): the game's blend_light -- blend(src, dst, bright(dst, inc)) for dst 0..CLM-1, src
   remembered in the global list `blended`; with no src every remembered colour is reset (blend(s, dst, s)).
   bright(k, n) = sget(16+k, mid(1, 4+n, 8)). Pellet trails call it three times each per frame. Returns false (the
   Lua then runs) when a global is not what the Lua would find. */
enum { BL_BLENDED, BL_CLM, BL_N };
static TString *bl_k[BL_N];
static void bl_blend(int a, int b, int c)       /* api_gfx.c l_blend */
{
    a &= 255; b &= 255; c &= 255;
    uint8_t *e = &ST->blend[(b << 8) | a];
    ST->blend_nonid += (c != a) - (*e != a);
    *e = (uint8_t)c;
    ST->blend_identity = ST->blend_nonid == 0;
}
static int l_psp_blend_light(lua_State *L)
{
    if (!bl_k[0]) {
        static const char *const n[BL_N] = {"blended", "CLM"};
        lua_createtable(L, BL_N, 0);
        for (int k = 0; k < BL_N; k++) { lua_pushstring(L, n[k]); bl_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k + 1); }
        luaL_ref(L, LUA_REGISTRYINDEX);
    }
    lua_settop(L, 2);
    const TValue *gt = luaH_getint(hvalue(&G(L)->l_registry), LUA_RIDX_GLOBALS);
    if (!ttistable(gt)) { lua_pushboolean(L, 0); return 1; }
    const TValue *bl = luaH_getstr(hvalue(gt), bl_k[BL_BLENDED]), *clm = luaH_getstr(hvalue(gt), bl_k[BL_CLM]);
    if (!ttistable(bl) || hvalue(bl)->metatable || !ttisnumber(clm)) { lua_pushboolean(L, 0); return 1; }
    Table *b = hvalue(bl);
    lua_Number cm = nvalue(clm);
    int nb = (int)luaH_getn(b);
    if (lua_isnil(L, 1) || !lua_toboolean(L, 1)) {
        for (int i = 1; i <= nb; i++) {
            const TValue *s = luaH_getint(b, i);
            if (!ttisnumber(s)) { lua_pushboolean(L, 0); return 1; }   /* (checked before any change) */
        }
        for (int i = 1; i <= nb; i++) {
            int s = (int)l_mathop(floor)(nvalue(luaH_getint(b, i)));
            for (lua_Number d = 0; d <= cm - 1; d++) bl_blend(s, (int)d, s);
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    if (!lua_isnumber(L, 1) || lua_type(L, 1) != LUA_TNUMBER || lua_type(L, 2) != LUA_TNUMBER) { lua_pushboolean(L, 0); return 1; }
    lua_Number src = lua_tonumber(L, 1), inc = lua_tonumber(L, 2);
    int found = 0;
    for (int i = 1; i <= nb && !found; i++) {
        const TValue *c = luaH_getint(b, i);
        if (ttisnumber(c) && nvalue(c) == src) found = 1;
    }
    if (!found) {                                     /* uadd(blended, src) */
        setobj2s(L, L->top, bl); api_incr_top(L);
        lua_pushvalue(L, 1);
        lua_rawseti(L, -2, nb + 1);
        lua_pop(L, 1);
    }
    /* mid(1, 4+inc, 8) */
    lua_Number m = 4 + inc, y = m <= 8 ? (1 <= m ? m : 1) : 8;
    Surface *sh = ST->sheet;
    unsigned yy = (unsigned)(int)l_mathop(floor)(y);
    int s = (int)l_mathop(floor)(src);
    for (lua_Number d = 0; d <= cm - 1; d++) {
        unsigned xx = (unsigned)(16 + (int)d);
        int c = (sh && xx < (unsigned)sh->w && yy < (unsigned)sh->h) ? sh->px[yy * sh->w + xx] : 0;
        bl_blend(s, (int)d, c);
    }
    lua_pushboolean(L, 1);
    return 1;
}


/* psp_sq_hide(squares, on): with the board's tiles drawn in one go (on), a plain square's dr draws nothing (the
   fast path in psp_src.lua), so its dr is set aside (sq.psp_dr) and dre() skips the call; put back as soon as the
   square is not plain or the tiles are not drawn in one go. Plain: the fast path's test, with the per-frame
   globals psp_sqg / psp_sqhl / psp_sqdz. */
enum { SH_DR, SH_PSPDR, SH_SQG, SH_SQHL, SH_SQDZ, SH_HL, SH_DANGER, SH_F0 };
static const char *const SH_NAMES[] = {"dr", "psp_dr", "psp_sqg", "psp_sqhl", "psp_sqdz", "highlight", "danger",
    "c_deep", "penta", "waypoint", "flagstone", "hole", "c_was_hole", "show", "c_show", "selectable"};
#define SH_N ((int)(sizeof SH_NAMES / sizeof SH_NAMES[0]))
static TString *sh_k[SH_N];
static int l_psp_sq_hide(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    int on = lua_toboolean(L, 2);
    if (!sh_k[0]) {
        lua_createtable(L, SH_N, 0);
        for (int k = 0; k < SH_N; k++) { lua_pushstring(L, SH_NAMES[k]); sh_k[k] = rawtsvalue(L->top - 1); lua_rawseti(L, -2, k + 1); }
        luaL_ref(L, LUA_REGISTRYINDEX);
    }
    lua_settop(L, 2);
    luaL_checkstack(L, 8, "psp_sq_hide");
    const TValue *gt = luaH_getint(hvalue(&G(L)->l_registry), LUA_RIDX_GLOBALS);
    if (!ttistable(gt)) return 0;
    int g = !l_isfalse(luaH_getstr(hvalue(gt), sh_k[SH_SQG]));
    int hl = !l_isfalse(luaH_getstr(hvalue(gt), sh_k[SH_SQHL]));
    int dz = !l_isfalse(luaH_getstr(hvalue(gt), sh_k[SH_SQDZ]));
    Table *sqs = hvalue(L->ci->func + 1);
    for (int i = 1;; i++) {
        const TValue *sq = luaH_getint(sqs, i);
        if (ttisnil(sq)) break;
        if (!ttistable(sq)) continue;
        Table *t = hvalue(sq);
        if (t->metatable && fasttm(L, t->metatable, TM_INDEX)) continue;
        int plain = on && !g;
        for (int k = SH_F0; plain && k < SH_N; k++) if (!l_isfalse(luaH_getstr(t, sh_k[k]))) plain = 0;
        if (plain && hl && !l_isfalse(luaH_getstr(t, sh_k[SH_HL]))) plain = 0;
        if (plain && dz) {
            const TValue *d = luaH_getstr(t, sh_k[SH_DANGER]);
            if (!ttistable(d) || !l_isfalse(luaH_getint(hvalue(d), 1))) plain = 0;
        }
        const TValue *dr = luaH_getstr(t, sh_k[SH_DR]);
        if (plain && !l_isfalse(dr)) {                 /* sq.psp_dr = sq.dr ; sq.dr = nil */
            TValue v; setobj(L, &v, dr);
            setobj2s(L, L->top, sq); api_incr_top(L);
            setobj2s(L, L->top, &v); api_incr_top(L);
            lua_setfield(L, -2, "psp_dr");
            lua_pushnil(L);
            lua_setfield(L, -2, "dr");
            lua_pop(L, 1);
        } else if (!plain && l_isfalse(dr)) {          /* sq.dr = sq.psp_dr */
            const TValue *pd = luaH_getstr(t, sh_k[SH_PSPDR]);
            if (l_isfalse(pd)) continue;
            TValue v; setobj(L, &v, pd);
            setobj2s(L, L->top, sq); api_incr_top(L);
            setobj2s(L, L->top, &v); api_incr_top(L);
            lua_setfield(L, -2, "dr");
            lua_pop(L, 1);
        }
    }
    return 0;
}


/* draw_game's depth lists: local a={} for i=0,15 do add(a,{}) end for e in all(ents) do add(a[e.dp+1],e) end
   (~200 entities per drawn frame). The 16 lists were made anew each frame and grew by reallocation, and each
   step was two C calls. psp_buckets(ents) refills the same 16 lists (kept between frames, emptied first: only
   draw_game holds them, for the frame) on the tables' internals. Nothing is removed meanwhile, so all() is a
   plain walk to the first nil. Anything unusual (dp not a whole number, outside 0..15) takes the API path,
   which errors like the Lua. */
static TString *g_dp_key;
static int g_lists_ref = LUA_NOREF;
static int l_psp_buckets(lua_State *L)
{
    argtype(L, 1, LUA_TTABLE, "psp_buckets");
    lua_settop(L, 1);
    if (!g_dp_key) {
        lua_pushliteral(L, "dp");
        g_dp_key = rawtsvalue(L->top - 1);
        luaL_ref(L, LUA_REGISTRYINDEX);             /* keeps the string alive */
        lua_createtable(L, 16, 0);
        for (int k = 1; k <= 16; k++) { lua_createtable(L, 64, 0); lua_rawseti(L, -2, k); }
        g_lists_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_lists_ref);  /* 2: the lists */
    Table *lists = hvalue(L->top - 1);
    for (int k = 1; k <= 16; k++) {
        Table *t = hvalue(luaH_getint(lists, k));
        for (int n = luaH_getn(t); n > 0; n--) setnilvalue((TValue *)luaH_getint(t, n));
    }
    Table *ents = hvalue(L->top - 2);
    for (int i = 1;; i++) {
        const TValue *e = luaH_getint(ents, i);
        if (ttisnil(e)) break;
        if (ttistable(e)) {
            const TValue *dp = luaH_getstr(hvalue(e), g_dp_key);
            if (ttisnumber(dp)) {
                lua_Number d = nvalue(dp) + 1;
                int k = (int)d;
                if (k == d && k >= 1 && k <= 16) {
                    Table *t = hvalue(luaH_getint(lists, k));
                    luaH_setint(L, t, luaH_getn(t) + 1, (TValue *)e);
                    luaC_barrierback(L, obj2gco(t), e);
                    continue;
                }
            }
        }
        /* API path (the Lua's error) */
        lua_rawgeti(L, 1, i);
        lua_getfield(L, 3, "dp");
        if (!lua_isnumber(L, 4)) return luaL_error(L, "attempt to perform arithmetic on field 'dp' (a %s value)", luaL_typename(L, 4));
        return luaL_error(L, "bad argument #1 to 'add' (table expected, got nil)");
    }
    return 1;
}

static int l_psp_zmove(lua_State *L)
{
    argtype(L, 1, LUA_TTABLE, "psp_zmove");
    argtype(L, 2, LUA_TTABLE, "psp_zmove");
    lua_settop(L, 2);
    int na = luaL_len(L, 2);
    if (na == 0) return 0;
    lua_createtable(L, 0, na);                     /* 3: set of a */
    for (int i = 1; i <= na; i++) { lua_rawgeti(L, 2, i); lua_pushboolean(L, 1); lua_rawset(L, 3); }
    int n = luaL_len(L, 1), w = 1;
    for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, 1, i);
        lua_pushvalue(L, -1);
        lua_rawget(L, 3);
        int in = lua_toboolean(L, -1);
        lua_pop(L, 1);
        if (in) { lua_pop(L, 1); continue; }
        if (w != i) lua_rawseti(L, 1, w); else lua_pop(L, 1);
        w++;
    }
    for (int i = 1; i <= na; i++, w++) { lua_rawgeti(L, 2, i); lua_rawseti(L, 1, w); }
    for (; w <= n; w++) { lua_pushnil(L); lua_rawseti(L, 1, w); }
    return 0;
}

/* del(ar, v): first ipairs match removed with table.remove */
static int l_del(lua_State *L)
{
    argtype(L, 1, LUA_TTABLE, "del");
    lua_settop(L, 2);
    for (int i = 1;; i++) {
        lua_rawgeti(L, 1, i);
        if (lua_isnil(L, -1)) return 0;
        int eq = lua_compare(L, -1, 2, LUA_OPEQ);
        lua_pop(L, 1);
        if (eq) {
            int size = luaL_len(L, 1);
            if (size != i) luaL_argcheck(L, 1 <= i && i <= size + 1, 1, "position out of bounds");
            for (int k = i; k < size; k++) { lua_rawgeti(L, 1, k + 1); lua_rawseti(L, 1, k); }
            if (i <= size) { lua_pushnil(L); lua_rawseti(L, 1, size); }
            return 0;
        }
    }
}

/* ---- entity update/draw (game upe/dre, called for every entity every frame) ----
   Same steps in the same order; game callbacks (upd, sync_upd, dr, kl, pal_rst, clip, spr, upe/dre for children)
   are looked up as globals at call time like the Lua does. The rare tween block runs in Lua (psp_tween, psp.lua).
   Closure upvalues: 1 = globals table, 2.. = interned key strings. */
enum { K_T = 2, K_VX, K_VY, K_FRICT, K_X, K_Y, K_VZ, K_Z, K_WE, K_DCX, K_DCY, K_UPD, K_SYNC_UPD, K_C_SYNC, K_TWC,
       K_ENTS, K_REV_C, K_LIFE, K_KL, K_UPE, K_PSP_TWEEN, K_BLINK, K_C_BLINK, K_INVIS, K_FLX, K_FLY, K_OVL, K_CLP,
       K_W, K_H, K_FR, K_WW, K_HH, K_DR, K_CLIP, K_SPR, K_PAL_RST, K_CHILD_INVIS, K_DRE,
       K_PSP_BX, K_PSP_BY, K_PSP_BW, K_PSP_BH, K_PSP_IN, K_PSP_BUPD, K_PAR, K_MX, K_MY, K_PSP_SQUPD, K_PLAGUE, K_SHELLS,
       K_COUNT };
static const char *const KEYS[] = {"t", "vx", "vy", "frict", "x", "y", "vz", "z", "we", "dcx", "dcy", "upd", "sync_upd",
    "c_sync", "twc", "ents", "rev_c", "life", "kl", "upe", "psp_tween", "blink", "c_blink", "invis", "flx", "fly", "ovl",
    "clp", "w", "h", "fr", "ww", "hh", "dr", "clip", "spr", "pal_rst", "child_invis", "dre",
    "psp_bx", "psp_by", "psp_bw", "psp_bh", "psp_in", "psp_bupd", "par", "mx", "my", "psp_squpd", "plague", "shells"};
#define UV(k) lua_upvalueindex(k)
static void rget(lua_State *L, int t, int k) { lua_pushvalue(L, UV(k)); lua_rawget(L, t); }
/* Field reads/writes straight on the table's hash part (Lua 5.2 internals): ~200 entities x ~30 fields per frame
   went through the stack API (push key, rawget, convert, pop). Same results: a field that is missing or not a
   plain number takes the API path. The key strings are the closure's upvalues (interned, kept alive by it). */
static TString *g_key[K_COUNT];
static void keys_init(lua_State *L)
{
    if (g_key[K_T]) return;
    for (int k = K_T; k < K_COUNT; k++) { lua_pushvalue(L, UV(k)); g_key[k] = rawtsvalue(L->top - 1); lua_pop(L, 1); }
}
static TValue *fslot(lua_State *L, int t, int k)
{
    return (TValue *)luaH_getstr(hvalue(L->ci->func + t), g_key[k]);
}
static lua_Number rnum(lua_State *L, int t, int k)
{
    const TValue *o = fslot(L, t, k);
    if (ttisnumber(o)) return nvalue(o);
    if (ttisnil(o)) return 0;
    rget(L, t, k); lua_Number v = lua_tonumber(L, -1); lua_pop(L, 1); return v;
}
static int rbool(lua_State *L, int t, int k) { return !l_isfalse(fslot(L, t, k)); }
/* e[k] = e[k] + add / e[k] = e[k] * mul (missing = 0), one lookup when the field is already a number */
static void rsetn(lua_State *L, int t, int k, lua_Number v);
static lua_Number num_op(lua_State *L, int t, int k, int mul, lua_Number a)
{
    TValue *o = fslot(L, t, k);
    if (ttisnumber(o)) { lua_Number v = mul ? nvalue(o) * a : nvalue(o) + a; setnvalue(o, v); return v; }
    lua_Number v = mul ? rnum(L, t, k) * a : rnum(L, t, k) + a;
    rsetn(L, t, k, v);
    return v;
}
static void rsetn(lua_State *L, int t, int k, lua_Number v)
{
    TValue *o = fslot(L, t, k);
    if (!ttisnil(o)) { setnvalue(o, v); return; }   /* existing key: a number store needs no GC barrier */
    lua_pushvalue(L, UV(k)); lua_pushnumber(L, v); lua_rawset(L, t);
}
static void gget(lua_State *L, int k) { lua_pushvalue(L, UV(k)); lua_gettable(L, UV(1)); }
static lua_Number fmodf_lua(lua_Number a, lua_Number b) { return a - l_mathop(floor)(a / b) * b; }

/* for v in all(tbl) do <global fn>(v, extra...) end, all() semantics as in l_foreach */
static void each_child(lua_State *L, int tbl, int fnkey, int nextra, lua_Number ex, lua_Number ey)
{
    lua_pushnil(L);
    int sav = lua_gettop(L);
    lua_Integer i = 1;
    for (;;) {
        const TValue *v;
        if (fast_next(L, L->ci->func + tbl, &i, L->ci->func + sav, &v)) {
            setobj2s(L, L->ci->func + sav, v);
            if (ttisnil(v)) break;
            gget(L, fnkey);
            lua_pushvalue(L, sav);
            if (nextra) { lua_pushnumber(L, ex); lua_pushnumber(L, ey); }
            lua_call(L, 1 + nextra, 0);
            continue;
        }
        lua_pushinteger(L, i);
        lua_gettable(L, tbl);
        if (lua_compare(L, sav, -1, LUA_OPEQ)) {
            lua_pop(L, 1);
            i++;
            lua_pushinteger(L, i);
            lua_gettable(L, tbl);
        }
        lua_replace(L, sav);
        if (lua_isnil(L, sav)) break;
        gget(L, fnkey);
        lua_pushvalue(L, sav);
        if (nextra) { lua_pushnumber(L, ex); lua_pushnumber(L, ey); }
        lua_call(L, 1 + nextra, 0);
    }
    lua_settop(L, sav - 1);
}

/* a mk_but button (psp_src.lua marks it: psp_bx/by/bw/bh = its x, y, w, h; psp_in = its 'inside'; psp_bupd = its
   upd) whose upd would do nothing this frame: not hovered before and the cursor (mx, my) outside its box, the box
   placed by its parents' x, y as the Lua does. Then the call is skipped. Anything unusual: the Lua runs. */
static int but_idle(lua_State *L, int e)
{
    const TValue *bw = fslot(L, e, K_PSP_BW), *bh = fslot(L, e, K_PSP_BH);
    if (!ttisnumber(bw) || !ttisnumber(bh) || !l_isfalse(fslot(L, e, K_PSP_IN))) return 0;
    if (!luaV_rawequalobj(fslot(L, e, K_UPD), fslot(L, e, K_PSP_BUPD))) return 0;
    const TValue *bxv = fslot(L, e, K_PSP_BX), *byv = fslot(L, e, K_PSP_BY);
    if (!ttisnumber(bxv) || !ttisnumber(byv)) return 0;
    Table *g = hvalue(luaH_getint(hvalue(&G(L)->l_registry), LUA_RIDX_GLOBALS));
    const TValue *mxv = luaH_getstr(g, g_key[K_MX]), *myv = luaH_getstr(g, g_key[K_MY]);
    if (!ttisnumber(mxv) || !ttisnumber(myv)) return 0;
    lua_Number bx = nvalue(bxv), by = nvalue(byv);
    const TValue *par = fslot(L, e, K_PAR);
    for (int depth = 0; !l_isfalse(par); depth++) {
        if (!ttistable(par) || depth > 64) return 0;
        Table *pt = hvalue(par);
        const TValue *px = luaH_getstr(pt, g_key[K_X]), *py = luaH_getstr(pt, g_key[K_Y]);
        if (!ttisnumber(px) || !ttisnumber(py)) return 0;
        bx = bx + nvalue(px);
        by = by + nvalue(py);
        par = luaH_getstr(pt, g_key[K_PAR]);
    }
    lua_Number mx = nvalue(mxv), my = nvalue(myv);
    int ins = mx >= bx && mx < bx + nvalue(bw) && my >= by && my < by + nvalue(bh);
    return !ins;
}

/* a board square's upd (psp_src.lua marks it: psp_squpd) does nothing without plague and with fewer than 2 shells */
static int sq_idle(lua_State *L, int e)
{
    const TValue *u = fslot(L, e, K_PSP_SQUPD);
    if (ttisnil(u) || !luaV_rawequalobj(fslot(L, e, K_UPD), u) || !l_isfalse(fslot(L, e, K_PLAGUE))) return 0;
    const TValue *sh = fslot(L, e, K_SHELLS);
    if (!ttistable(sh) || hvalue(sh)->metatable) return 0;
    return luaH_getn(hvalue(sh)) < 2;
}

static int l_upe(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    keys_init(L);
    lua_settop(L, 1);
    const int e = 1;
    num_op(L, e, K_T, 0, 1);
    lua_Number fr = rnum(L, e, K_FRICT);
    lua_Number vx = num_op(L, e, K_VX, 1, fr), vy = num_op(L, e, K_VY, 1, fr);
    num_op(L, e, K_X, 0, vx);
    num_op(L, e, K_Y, 0, vy);
    if (rbool(L, e, K_VZ)) {
        lua_Number vz = rnum(L, e, K_VZ) * fr;
        rsetn(L, e, K_VZ, vz);
        rget(L, e, K_Z);
        lua_Number z = lua_toboolean(L, -1) ? lua_tonumber(L, -1) : 0;
        lua_pop(L, 1);
        rsetn(L, e, K_Z, z + vz);
        rsetn(L, e, K_VZ, vz + rnum(L, e, K_WE));
    } else rsetn(L, e, K_VY, vy + rnum(L, e, K_WE));
    lua_Number dcx = rnum(L, e, K_DCX) * l_mathop(.9), dcy = rnum(L, e, K_DCY) * l_mathop(.9);
    rsetn(L, e, K_DCX, dcx); rsetn(L, e, K_DCY, dcy);
    if (l_mathop(fabs)(dcx) < 1) rsetn(L, e, K_DCX, 0);
    if (l_mathop(fabs)(dcy) < 1) rsetn(L, e, K_DCY, 0);
    rget(L, e, K_UPD);
    if (lua_toboolean(L, -1) && !but_idle(L, e) && !sq_idle(L, e)) { lua_pushvalue(L, e); lua_call(L, 1, 0); } else lua_pop(L, 1);
    if (rbool(L, e, K_SYNC_UPD) && rbool(L, e, K_C_SYNC)) {
        rget(L, e, K_SYNC_UPD); lua_pushvalue(L, e); lua_call(L, 1, 0);
    }
    if (rbool(L, e, K_TWC)) { gget(L, K_PSP_TWEEN); lua_pushvalue(L, e); lua_call(L, 1, 0); }
    rget(L, e, K_ENTS);
    if (lua_toboolean(L, -1)) each_child(L, lua_gettop(L), K_UPE, 0, 0, 0);
    lua_settop(L, 1);
    if (!counters_idle(L->ci->func + e)) {
        lua_pushcfunction(L, l_psp_counters);
        lua_pushvalue(L, e);
        rget(L, e, K_REV_C);
        lua_call(L, 2, 0);
    }
    rget(L, e, K_LIFE);
    if (lua_toboolean(L, -1)) {
        lua_Number life = lua_tonumber(L, -1) - 1;
        rsetn(L, e, K_LIFE, life);
        if (life <= 0) { gget(L, K_KL); lua_pushvalue(L, e); lua_call(L, 1, 0); }
    }
    return 0;
}

static int l_dre(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    keys_init(L);
    lua_settop(L, 3);
    const int e = 1;
    lua_Number t = 0;
    int have_t = 0;
    if (rbool(L, e, K_BLINK)) {
        lua_Number life = rnum(L, e, K_LIFE), blink = rnum(L, e, K_BLINK);
        if (life < blink) { t = rnum(L, e, K_T); have_t = 1; if (fmodf_lua(t, 6) < 3) return 0; }
    }
    if (rbool(L, e, K_C_BLINK)) {
        if (!have_t) t = rnum(L, e, K_T);
        if (fmodf_lua(t, 3) < 1) return 0;
    }
    if (rbool(L, e, K_INVIS)) return 0;
    lua_Number x = (lua_toboolean(L, 2) ? lua_tonumber(L, 2) : 0) + rnum(L, e, K_X) + rnum(L, e, K_DCX);
    rget(L, e, K_Z);
    lua_Number z = lua_toboolean(L, -1) ? lua_tonumber(L, -1) : 0;
    lua_pop(L, 1);
    lua_Number y = (lua_toboolean(L, 3) ? lua_tonumber(L, 3) : 0) + rnum(L, e, K_Y) + rnum(L, e, K_DCY) + z;
    rget(L, e, K_FLX); rget(L, e, K_FLY);            /* 4: flx, 5: fly */
    if (rbool(L, e, K_OVL)) y = y - 1;
    rget(L, e, K_CLP);                               /* 6: clp */
    int clp = lua_toboolean(L, 6);
    if (clp) {
        gget(L, K_CLIP);
        rget(L, 6, K_X); rget(L, 6, K_Y); rget(L, 6, K_W); rget(L, 6, K_H);
        lua_call(L, 4, 0);
    }
    if (rnum(L, e, K_FR) > 0) {
        gget(L, K_SPR);
        rget(L, e, K_FR);
        lua_pushnumber(L, l_mathop(floor)(x));
        lua_pushnumber(L, l_mathop(floor)(y));
        lua_pushnumber(L, rnum(L, e, K_WW) / 16);
        lua_pushnumber(L, rnum(L, e, K_HH) / 16);
        lua_pushvalue(L, 4); lua_pushvalue(L, 5);
        lua_call(L, 7, 0);
    }
    rget(L, e, K_DR);
    if (lua_toboolean(L, -1)) { lua_pushvalue(L, e); lua_pushnumber(L, x); lua_pushnumber(L, y); lua_call(L, 3, 0); }
    else lua_pop(L, 1);
    if (clp) { gget(L, K_CLIP); lua_call(L, 0, 0); }
    gget(L, K_PAL_RST);
    if (g_fp[0] && lua_topointer(L, -1) == g_fp[0] && global_is(L, UV(1), "pal", g_fp[1]) &&
        global_is(L, UV(1), "palt", g_fp[2]) && global_is(L, UV(1), "sfillp", g_fp[3])) { lua_pop(L, 1); l_psp_pal_rst(L); }
    else lua_call(L, 0, 0);
    rget(L, e, K_ENTS);
    if (lua_toboolean(L, -1) && !rbool(L, e, K_CHILD_INVIS)) each_child(L, lua_gettop(L), K_DRE, 2, x, y);
    return 0;
}

/* toolkit.lua split(str, sep): pieces between occurrences of sep (plain), "" after a trailing sep; sep "" splits
   into characters (plus a final ""). The Lua version re-copies the rest of the string per piece (quadratic on lang files). */
static int l_split(lua_State *L)
{
    size_t n, sl;
    const char *s = luaL_checklstring(L, 1, &n), *sep = luaL_checklstring(L, 2, &sl);
    lua_newtable(L);
    int k = 1;
    size_t p = 0;
    while (p < n) {
        if (sl == 0) {
            lua_pushlstring(L, s + p, 1); lua_rawseti(L, -2, k++);
            if (++p >= n) { lua_pushliteral(L, ""); lua_rawseti(L, -2, k++); }
            continue;
        }
        const char *hit = NULL;
        for (size_t i = p; i + sl <= n; i++) if (s[i] == sep[0] && !memcmp(s + i, sep, sl)) { hit = s + i; break; }
        if (!hit) { lua_pushlstring(L, s + p, n - p); lua_rawseti(L, -2, k++); break; }
        lua_pushlstring(L, s + p, (size_t)(hit - (s + p)));
        lua_rawseti(L, -2, k++);
        p = (size_t)(hit - s) + sl;
        if (p >= n) { lua_pushliteral(L, ""); lua_rawseti(L, -2, k++); }
    }
    return 1;
}

/* match(s, "(.+):(%d+):(.+)") (lang.lua, every line of a language file): k = longest prefix such that the rest is
   ":" digits ":" something. Lua's backtracking matcher is quadratic per line on the PSP. */
static int l_match_kdp(lua_State *L)
{
    size_t n;
    const char *s = luaL_checklstring(L, 1, &n);
    for (size_t i = n; i-- > 1;) {           /* i = position of the first ':' (k = s[0..i-1], nonempty) */
        if (s[i] != ':') continue;
        size_t d = i + 1;
        while (d < n && s[d] >= '0' && s[d] <= '9') d++;
        if (d == i + 1 || d >= n || s[d] != ':' || d + 1 >= n) continue;
        lua_pushlstring(L, s, i);
        lua_pushlstring(L, s + i + 1, d - i - 1);
        lua_pushlstring(L, s + d + 1, n - d - 1);
        return 3;
    }
    lua_pushnil(L);
    return 1;
}

uint64_t plat_ticks_us(void);
static int l_psp_loading(lua_State *L) { plat_loading(lua_toboolean(L, 1) || lua_isnone(L, 1)); return 0; }
static int l_psp_log(lua_State *L) { fprintf(stderr, "[lua] %s\n", luaL_optstring(L, 1, "")); return 0; }
static int l_psp_trace(lua_State *L) { host_trace("lua %s", luaL_optstring(L, 1, "")); return 0; }
static int l_psp_us(lua_State *L) { lua_pushnumber(L, (lua_Number)plat_ticks_us()); return 1; }

/* psp_entity_fns() -> upe, dre bound to the globals table */
static int l_psp_entity_fns(lua_State *L)
{
    for (int f = 0; f < 2; f++) {
        lua_pushglobaltable(L);
        for (int k = 0; k < K_COUNT - 2; k++) lua_pushstring(L, KEYS[k]);
        lua_pushcclosure(L, f ? l_dre : l_upe, K_COUNT - 1);
    }
    return 2;
}

/* psp_has_file(name): a game data file exists (pack or data dir), e.g. an optional font */
static int l_psp_has_file(lua_State *L) { lua_pushboolean(L, vfs_exists(luaL_checkstring(L, 1))); return 1; }

#ifdef __PSP__
/* syslang() -> lang, country from the PSP system language (the game maps SUPPORTED_LANG[lang]) */
static int l_syslang(lua_State *L)
{
    static const char *codes[] = {"ja", "en", "fr", "es", "de", "it", "nl", "pt", "ru", "ko", "zh", "zh"};
    int v = 1;
    if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &v) < 0 || v < 0 || v > 11) v = 1;
    lua_pushstring(L, codes[v]);
    if (v == 10) lua_pushstring(L, "TW"); else if (v == 11) lua_pushstring(L, "CN"); else lua_pushnil(L);
    return 2;
}
#endif

void api_port_register(lua_State *L)
{
    static const luaL_Reg fns[] = {{"psp_pal_rst", l_psp_pal_rst}, {"psp_counters", l_psp_counters},
                                   {"psp_all", l_all}, {"psp_foreach", l_foreach}, {"psp_add", l_add}, {"psp_zmove", l_psp_zmove}, {"psp_hdist", l_psp_hdist}, {"quit", l_quit}, {"psp_srand", l_psp_srand}, {"psp_rnd", l_psp_rnd}, {"psp_irnd", l_psp_irnd}, {"psp_init_rng", l_psp_init_rng}, {"psp_buckets", l_psp_buckets}, {"psp_get_range", l_psp_get_range}, {"psp_gsa", l_psp_gsa}, {"psp_sq_hide", l_psp_sq_hide}, {"psp_blend_light", l_psp_blend_light}, {"psp_min", l_psp_min}, {"psp_max", l_psp_max}, {"psp_mid", l_psp_mid}, {"psp_ksort", l_psp_ksort}, {"psp_pal_inc", l_psp_pal_inc}, {"psp_soulkey", l_psp_soulkey}, {"psp_need_kv", l_psp_need_kv}, {"psp_cos", l_psp_cos}, {"psp_sin", l_psp_sin}, {"psp_sg_begin", l_psp_sg_begin}, {"psp_sg_pieces", l_psp_sg_pieces}, {"psp_sg_end", l_psp_sg_end}, {"psp_board_cache", l_psp_board_cache}, {"psp_fast_palrst", l_psp_fast_palrst},
                                   {"psp_del", l_del}, {"psp_entity_fns", l_psp_entity_fns},
                                   {"psp_us", l_psp_us}, {"psp_trace", l_psp_trace}, {"psp_log", l_psp_log}, {"psp_loading", l_psp_loading}, {"psp_track", l_psp_track}, {"psp_split", l_split},
                                   {"psp_match_kdp", l_match_kdp}, {"psp_has_file", l_psp_has_file}, {NULL, NULL}};
    (void)L;
    host_register(fns);
#ifdef __PSP__
    static const luaL_Reg psp_fns[] = {{"syslang", l_syslang}, {NULL, NULL}};
    host_register(psp_fns);
#endif
}
