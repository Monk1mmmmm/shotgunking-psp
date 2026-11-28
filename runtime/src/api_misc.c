/* Misc API: logging etc. Real implementations override stubs. */
#include "host.h"
#include <stdio.h>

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

void api_misc_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"log", l_log}, {"wlog", l_log}, {"rlog", l_log}, {"console_print", l_log},
        {NULL, NULL}};
    host_register(fns);
}
