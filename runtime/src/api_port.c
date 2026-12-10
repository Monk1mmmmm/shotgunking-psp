/* Port-only natives used by the platform patches (runtime/lua/psp*.lua) to replace hot game loops.
   Each one does exactly what the Lua it replaces does, in one call. */
#include "vfs.h"
#ifdef __PSP__
#include <psputility.h>
#endif
#include "host.h"
#include "plat.h"
#include "gfx.h"
#include "lstate.h"
#include "lobject.h"
#include "ltable.h"
#include <string.h>
#include <math.h>

/* game pal_rst(): pal(i,i) pal(i,i,1) for i=0..9, palt(1..9,false), palt(0,true), sfillp(1,0,1) */
static int l_psp_pal_rst(lua_State *L)
{
    for (int i = 0; i <= 9; i++) { ST->drawpal[i] = (uint8_t)i; DISP_PAL[i] = (uint8_t)i; }
    for (int i = 1; i <= 9; i++) ST->palt[i] = 0;
    ST->palt[0] = 1;
    ST->sfillp[1] = 1;   /* (0 << 16) | 1, as l_sfillp stores it */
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
    lua_getfield(L, env, k);
    int r = lua_topointer(L, -1) == p;
    lua_pop(L, 1);
    return r;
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

/* all(): if sav == ar[i] then i = i + 1 end; sav = ar[i]; return sav */
static int all_step(lua_State *L)
{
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
       K_W, K_H, K_FR, K_WW, K_HH, K_DR, K_CLIP, K_SPR, K_PAL_RST, K_CHILD_INVIS, K_DRE, K_COUNT };
static const char *const KEYS[] = {"t", "vx", "vy", "frict", "x", "y", "vz", "z", "we", "dcx", "dcy", "upd", "sync_upd",
    "c_sync", "twc", "ents", "rev_c", "life", "kl", "upe", "psp_tween", "blink", "c_blink", "invis", "flx", "fly", "ovl",
    "clp", "w", "h", "fr", "ww", "hh", "dr", "clip", "spr", "pal_rst", "child_invis", "dre"};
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
static void rsetn(lua_State *L, int t, int k, lua_Number v)
{
    TValue *o = fslot(L, t, k);
    if (!ttisnil(o)) { setnvalue(o, v); return; }   /* existing key: a number store needs no GC barrier */
    lua_pushvalue(L, UV(k)); lua_pushnumber(L, v); lua_rawset(L, t);
}
static void gget(lua_State *L, int k) { lua_pushvalue(L, UV(k)); lua_gettable(L, UV(1)); }
static lua_Number fmodf_lua(lua_Number a, lua_Number b) { return a - floor(a / b) * b; }

/* for v in all(tbl) do <global fn>(v, extra...) end, all() semantics as in l_foreach */
static void each_child(lua_State *L, int tbl, int fnkey, int nextra, lua_Number ex, lua_Number ey)
{
    lua_pushnil(L);
    int sav = lua_gettop(L);
    lua_Integer i = 1;
    for (;;) {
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

static int l_upe(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    keys_init(L);
    lua_settop(L, 1);
    const int e = 1;
    rsetn(L, e, K_T, rnum(L, e, K_T) + 1);
    lua_Number fr = rnum(L, e, K_FRICT);
    lua_Number vx = rnum(L, e, K_VX) * fr, vy = rnum(L, e, K_VY) * fr;
    rsetn(L, e, K_VX, vx); rsetn(L, e, K_VY, vy);
    rsetn(L, e, K_X, rnum(L, e, K_X) + vx);
    rsetn(L, e, K_Y, rnum(L, e, K_Y) + vy);
    if (rbool(L, e, K_VZ)) {
        lua_Number vz = rnum(L, e, K_VZ) * fr;
        rsetn(L, e, K_VZ, vz);
        rget(L, e, K_Z);
        lua_Number z = lua_toboolean(L, -1) ? lua_tonumber(L, -1) : 0;
        lua_pop(L, 1);
        rsetn(L, e, K_Z, z + vz);
        rsetn(L, e, K_VZ, vz + rnum(L, e, K_WE));
    } else rsetn(L, e, K_VY, vy + rnum(L, e, K_WE));
    lua_Number dcx = rnum(L, e, K_DCX) * .9, dcy = rnum(L, e, K_DCY) * .9;
    rsetn(L, e, K_DCX, dcx); rsetn(L, e, K_DCY, dcy);
    if (fabs(dcx) < 1) rsetn(L, e, K_DCX, 0);
    if (fabs(dcy) < 1) rsetn(L, e, K_DCY, 0);
    rget(L, e, K_UPD);
    if (lua_toboolean(L, -1)) { lua_pushvalue(L, e); lua_call(L, 1, 0); } else lua_pop(L, 1);
    if (rbool(L, e, K_SYNC_UPD) && rbool(L, e, K_C_SYNC)) {
        rget(L, e, K_SYNC_UPD); lua_pushvalue(L, e); lua_call(L, 1, 0);
    }
    if (rbool(L, e, K_TWC)) { gget(L, K_PSP_TWEEN); lua_pushvalue(L, e); lua_call(L, 1, 0); }
    rget(L, e, K_ENTS);
    if (lua_toboolean(L, -1)) each_child(L, lua_gettop(L), K_UPE, 0, 0, 0);
    lua_settop(L, 1);
    lua_pushcfunction(L, l_psp_counters);
    lua_pushvalue(L, e);
    rget(L, e, K_REV_C);
    lua_call(L, 2, 0);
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
        lua_pushnumber(L, floor(x));
        lua_pushnumber(L, floor(y));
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
                                   {"psp_all", l_all}, {"psp_foreach", l_foreach}, {"psp_add", l_add}, {"psp_zmove", l_psp_zmove}, {"psp_fast_palrst", l_psp_fast_palrst},
                                   {"psp_del", l_del}, {"psp_entity_fns", l_psp_entity_fns},
                                   {"psp_us", l_psp_us}, {"psp_trace", l_psp_trace}, {"psp_loading", l_psp_loading}, {"psp_track", l_psp_track}, {"psp_split", l_split},
                                   {"psp_match_kdp", l_match_kdp}, {"psp_has_file", l_psp_has_file}, {NULL, NULL}};
    (void)L;
    host_register(fns);
#ifdef __PSP__
    static const luaL_Reg psp_fns[] = {{"syslang", l_syslang}, {NULL, NULL}};
    host_register(psp_fns);
#endif
}
