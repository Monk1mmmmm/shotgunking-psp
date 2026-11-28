#include "host.h"
#include "vfs.h"
#include "lualib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

lua_State *G_L;
int luaopen_bit(lua_State *L);

/* ---------- stubs: every native the exe registers, logs on first call ---------- */
static int stub_fn(lua_State *L)
{
    lua_pushvalue(L, lua_upvalueindex(2));
    if (!lua_toboolean(L, -1)) {
        fprintf(stderr, "[stub] %s (%d args)\n", lua_tostring(L, lua_upvalueindex(1)), lua_gettop(L) - 1);
        lua_pushboolean(L, 1);
        lua_replace(L, lua_upvalueindex(2));
    }
    return 0;
}

static const char *api_names[] = {
#define X(n) #n,
#include "api_list.h"
#undef X
    NULL};

static void register_stubs(lua_State *L)
{
    for (const char **n = api_names; *n; n++) {
        lua_pushstring(L, *n);
        lua_pushboolean(L, 0);
        lua_pushcclosure(L, stub_fn, 2);
        lua_setglobal(L, *n);
    }
}

void host_register(const luaL_Reg *fns)
{
    for (; fns->name; fns++) {
        lua_pushcfunction(G_L, fns->func);
        lua_setglobal(G_L, fns->name);
    }
}

/* ---------- 5.1 env shims (only thread env 0 / no-arg used; mods sandbox unsupported) ---------- */
static int l_getfenv(lua_State *L)
{
    lua_pushglobaltable(L);
    return 1;
}
static int l_setfenv(lua_State *L)
{
    static int warned;
    if (!warned++) fprintf(stderr, "[warn] setfenv ignored (mod sandbox unsupported)\n");
    lua_settop(L, 1);
    return 1;
}

/* ---------- loading ---------- */
static int msgh(lua_State *L)
{
    const char *m = lua_tostring(L, 1);
    luaL_traceback(L, L, m ? m : "(non-string error)", 1);
    return 1;
}

static int pcall_tb(lua_State *L, int nargs, int nres)
{
    int base = lua_gettop(L) - nargs;
    lua_pushcfunction(L, msgh);
    lua_insert(L, base);
    int r = lua_pcall(L, nargs, nres, base);
    lua_remove(L, base);
    if (r) {
        fprintf(stderr, "[lua error] %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    return r;
}

static int load_vfs_chunk(lua_State *L, const char *name)
{
    size_t n;
    char *src = vfs_read(name, &n);
    if (!src) return luaL_error(L, "file not found: '%s'", name);
    char chunk[300];
    snprintf(chunk, sizeof chunk, "@%s", name);
    int r = luaL_loadbuffer(L, src, n, chunk);
    free(src);
    if (r) return lua_error(L);
    return 0;
}

/* require(path): run file from game data once, cache result (GUESS until spec'd) */
static int l_require(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, "sugar_loaded");
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    load_vfs_chunk(L, name);
    lua_call(L, 0, 1);
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushboolean(L, 1); }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name);
    return 1;
}

static int run_host_file(lua_State *L, const char *path)
{
    if (luaL_loadfile(L, path)) {
        fprintf(stderr, "[lua error] %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
        return -1;
    }
    return pcall_tb(L, 0, 0) ? -1 : 0;
}

static int cmpstr(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void register_natives(lua_State *L, int nargs_start, int argc, char **argv);

/* run every *.lua in dir in name order (prelude chunks extracted from the exe).
   Engine order: chunk 1 wipes _G to a whitelist, THEN natives are registered, then the wrapper chunks run. */
static int run_prelude_dir(lua_State *L, const char *dir, int nargs_start, int argc, char **argv)
{
    DIR *d = opendir(dir);
    if (!d) { fprintf(stderr, "[host] no prelude dir %s\n", dir); return -1; }
    char *names[64]; int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 64) {
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcmp(e->d_name + l - 4, ".lua")) names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof *names, cmpstr);
    int rc = 0;
    for (int i = 0; i < n; i++) {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        if (run_host_file(L, p)) rc = -1;
        if (i == 0) register_natives(L, nargs_start, argc, argv);
        free(names[i]);
    }
    return rc;
}

static void register_natives(lua_State *L, int nargs_start, int argc, char **argv)
{
    register_stubs(L);
    lua_pushcfunction(L, l_require); lua_setglobal(L, "require");
    api_misc_register(L);
    api_fs_register(L);
    lua_newtable(L);
    for (int i = nargs_start, k = 1; i < argc; i++, k++) { lua_pushstring(L, argv[i]); lua_rawseti(L, -2, k); }
    lua_setglobal(L, "EXE_ARGS");
}

int host_init(int argc, char **argv)
{
    const char *data = "extracted/data", *prelude = "extracted/exe_lua", *main_file = "code.lua";
    int nargs_start = argc;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--prelude") && i + 1 < argc) prelude = argv[++i];
        else if (!strcmp(argv[i], "--main") && i + 1 < argc) main_file = argv[++i];
        else if (!strcmp(argv[i], "--root") && i + 1 < argc) vfs_set_root(argv[++i]);
        else if (!strcmp(argv[i], "--")) { nargs_start = i + 1; break; }
    }
    vfs_init(data);

    lua_State *L = G_L = luaL_newstate();
    luaL_openlibs(L);
    luaL_requiref(L, "bit", luaopen_bit, 1);
    lua_pop(L, 1);
    lua_pushcfunction(L, l_getfenv); lua_setglobal(L, "getfenv");
    lua_pushcfunction(L, l_setfenv); lua_setglobal(L, "setfenv");
    lua_getglobal(L, "table"); lua_getfield(L, -1, "unpack"); lua_setglobal(L, "unpack"); lua_pop(L, 1);
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "sugar_loaded");

    if (run_prelude_dir(L, prelude, nargs_start, argc, argv)) return -1;

    /* _S: snapshot of the Sugar API after prelude (GUESS: shallow copy of globals) */
    lua_newtable(L);
    lua_pushglobaltable(L);
    lua_pushnil(L);
    while (lua_next(L, -2)) { lua_pushvalue(L, -2); lua_insert(L, -2); lua_rawset(L, -5); }
    lua_pop(L, 1);
    lua_setglobal(L, "_S");

    lua_getglobal(L, "require");
    lua_pushstring(L, main_file);
    return pcall_tb(L, 1, 0) ? -1 : 0;
}

int host_call_global(const char *fn)
{
    lua_getglobal(G_L, fn);
    if (!lua_isfunction(G_L, -1)) { lua_pop(G_L, 1); return 0; }
    return pcall_tb(G_L, 0, 0) ? -1 : 0;
}

void host_shutdown(void)
{
    if (G_L) lua_close(G_L);
    G_L = NULL;
}
