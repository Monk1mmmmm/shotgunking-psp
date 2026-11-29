/* Misc API: logging etc. Real implementations override stubs. */
#include "host.h"
#include <stdio.h>
#include <string.h>

static int l_log(lua_State *L)
{
    int n = lua_gettop(L);
    for (int i = 1; i <= n; i++) {
        fputs(luaL_tolstring(L, i, NULL), stdout);
        lua_pop(L, 1);
        if (i < n) fputc(' ', stdout);
    }
    fputc('\n', stdout);
    return 0;
}

/* Offline platform services (system.md): steam("init") -> false so the game sets STEAM=false;
   steamws/steamlb/discord unreachable then. GIF recording is a dev hotkey feature: no-op. */
static int l_false(lua_State *L) { lua_pushboolean(L, 0); return 1; }
static int l_none(lua_State *L) { return 0; }
static int l_steamws(lua_State *L)
{
    const char *c = luaL_optstring(L, 1, "");
    if (!strcmp(c, "subbed")) { lua_newtable(L); return 1; }
    if (!strcmp(c, "error")) { lua_pushliteral(L, ""); return 1; }
    return l_false(L);
}

void api_misc_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"log", l_log}, {"wlog", l_log}, {"rlog", l_log}, {"console_print", l_log},
        {"steam", l_false}, {"steamws", l_steamws}, {"steamlb", l_none}, {"discord", l_none},
        {"newgif", l_none}, {"endgif", l_none}, {"gif", l_none}, {"gifframe", l_none},
        {NULL, NULL}};
    host_register(fns);
}
