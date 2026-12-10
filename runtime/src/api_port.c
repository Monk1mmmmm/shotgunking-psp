/* Port-only natives used by the platform patches (runtime/lua/psp*.lua) to replace hot game loops.
   Each one does exactly what the Lua it replaces does, in one call. */
#include "host.h"
#include "gfx.h"
#include <string.h>

/* game pal_rst(): pal(i,i) pal(i,i,1) for i=0..9, palt(1..9,false), palt(0,true), sfillp(1,0,1) */
static int l_psp_pal_rst(lua_State *L)
{
    for (int i = 0; i <= 9; i++) { ST->drawpal[i] = (uint8_t)i; DISP_PAL[i] = (uint8_t)i; }
    for (int i = 1; i <= 9; i++) ST->palt[i] = 0;
    ST->palt[0] = 1;
    ST->sfillp[1] = 1;   /* (0 << 16) | 1, as l_sfillp stores it */
    return 0;
}

/* upe() counters: for every key "c_*" of e: n = n + (rev and 1 or -1); e[k] = n > 0 and n or nil */
static int l_psp_counters(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_Number d = lua_toboolean(L, 2) ? 1 : -1;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        size_t kl;
        if (lua_type(L, -2) == LUA_TSTRING) {
            const char *k = lua_tolstring(L, -2, &kl);
            if (kl >= 2 && k[0] == 'c' && k[1] == '_') {
                if (!lua_isnumber(L, -1)) return luaL_error(L, "attempt to perform arithmetic on field '%s'", k);
                lua_Number n = lua_tonumber(L, -1) + d;
                lua_pushvalue(L, -2);
                if (n > 0) lua_pushnumber(L, n); else lua_pushnil(L);
                lua_rawset(L, 1);
            }
        }
        lua_pop(L, 1);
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

void api_port_register(lua_State *L)
{
    static const luaL_Reg fns[] = {{"psp_pal_rst", l_psp_pal_rst}, {"psp_counters", l_psp_counters},
                                   {"psp_all", l_all}, {"psp_foreach", l_foreach}, {"psp_add", l_add},
                                   {"psp_del", l_del}, {NULL, NULL}};
    (void)L;
    host_register(fns);
}
