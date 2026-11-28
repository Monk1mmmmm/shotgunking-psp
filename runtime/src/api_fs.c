/* Filesystem API (PROVISIONAL until docs/api/system.md): paths are relative to the game root;
   reads fall back to the archive (data dir). */
#include "host.h"
#include "vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

static int is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static int is_reg(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }

/* file(path) -> string|nil ; file(path, str) -> write */
static int l_file(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
        size_t n; const char *s = luaL_tolstring(L, 2, &n);
        FILE *f = fopen(vfs_root_path(path), "wb");
        if (f) { fwrite(s, 1, n, f); fclose(f); }
        lua_pushboolean(L, f != NULL);
        return 1;
    }
    const char *hp = vfs_root_path(path);
    FILE *f = fopen(hp, "rb");
    if (f) {
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        char *b = malloc((size_t)n + 1);
        size_t got = fread(b, 1, (size_t)n, f); fclose(f);
        lua_pushlstring(L, b, got); free(b);
        return 1;
    }
    size_t n; char *b = vfs_read(path, &n);
    if (!b) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, b, n); free(b);
    return 1;
}

/* afile(path, str, enc) -> append? (GUESS: write whole file; enc ignored) */
static int l_afile(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    size_t n; const char *s = luaL_checklstring(L, 2, &n);
    FILE *f = fopen(vfs_root_path(path), "wb");
    if (f) { fwrite(s, 1, n, f); fclose(f); }
    lua_pushboolean(L, f != NULL);
    return 1;
}

/* ls(dir, ?) -> {names...} including "." and ".." */
static int l_ls(lua_State *L)
{
    const char *dir = luaL_optstring(L, 1, ".");
    lua_newtable(L);
    DIR *d = opendir(vfs_root_path(dir));
    if (!d) return 1;
    struct dirent *e; int k = 1;
    while ((e = readdir(d))) { lua_pushstring(L, e->d_name); lua_rawseti(L, -2, k++); }
    closedir(d);
    return 1;
}

static int l_isfile(lua_State *L)
{
    const char *p = luaL_checkstring(L, 1);
    lua_pushboolean(L, is_reg(vfs_root_path(p)) || vfs_exists(p));
    return 1;
}
static int l_isfolder(lua_State *L)
{
    lua_pushboolean(L, is_dir(vfs_root_path(luaL_checkstring(L, 1))));
    return 1;
}
static int l_mkdir(lua_State *L)
{
    lua_pushboolean(L, mkdir(vfs_root_path(luaL_checkstring(L, 1)), 0755) == 0);
    return 1;
}
static int l_rm(lua_State *L)
{
    lua_pushboolean(L, remove(vfs_root_path(luaL_checkstring(L, 1))) == 0);
    return 1;
}
static int l_desktop_path(lua_State *L) { lua_pushstring(L, vfs_root_path("")); return 1; }

/* C watch(ptrn, mode) - system.md 5.2: glob now and call the prelude's _watch_callback(ptrn, path, name) */
typedef struct { lua_State *L; const char *ptrn; } WatchCtx;
static void watch_cb(const char *path, const char *cap, void *ud)
{
    WatchCtx *w = ud;
    lua_State *L = w->L;
    lua_pushvalue(L, -1);              /* _watch_callback */
    lua_pushstring(L, w->ptrn);
    lua_pushstring(L, path);
    if (cap) lua_pushstring(L, cap); else lua_pushnil(L);
    lua_call(L, 3, 0);
}

static int l_watch(lua_State *L)
{
    if (lua_gettop(L) == 0) return 0;                       /* forced poll: nothing to do */
    const char *ptrn = luaL_checkstring(L, 1);
    lua_getglobal(L, "_S");
    lua_getfield(L, -1, "watch");
    if (lua_isnil(L, -1)) { lua_pop(L, 2); lua_getglobal(L, "watch"); lua_pushnil(L); lua_insert(L, -2); }
    int found = 0;
    for (int i = 1;; i++) {
        const char *nm = lua_getupvalue(L, -1, i);
        if (!nm) break;
        if (!strcmp(nm, "_watch_callback")) { found = 1; break; }
        lua_pop(L, 1);
    }
    if (!found) { lua_settop(L, 1); return 0; }
    WatchCtx w = {L, ptrn};
    vfs_glob(ptrn, watch_cb, &w);
    lua_settop(L, 1);
    return 0;
}

static int g_watch_on;
static int l_toggle_watch(lua_State *L) { int o = g_watch_on; g_watch_on = lua_toboolean(L, 1); lua_pushboolean(L, o); return 1; }
static int l_nop(lua_State *L) { return 0; }

void api_fs_register(lua_State *L)
{
    static const luaL_Reg fns[] = {
        {"file", l_file}, {"afile", l_afile}, {"ls", l_ls}, {"isfile", l_isfile},
        {"isfolder", l_isfolder}, {"mkdir", l_mkdir}, {"rm", l_rm},
        {"desktop_path", l_desktop_path}, {"pref_path", l_desktop_path},
        {"watch", l_watch}, {"toggle_watch", l_toggle_watch}, {"unwatch", l_nop}, {"watch_me", l_nop},
        {NULL, NULL}};
    host_register(fns);
}
