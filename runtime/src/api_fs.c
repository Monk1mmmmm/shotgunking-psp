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

void api_fs_register(lua_State *L)
{
    static const luaL_Reg fns[] = {
        {"file", l_file}, {"afile", l_afile}, {"ls", l_ls}, {"isfile", l_isfile},
        {"isfolder", l_isfolder}, {"mkdir", l_mkdir}, {"rm", l_rm},
        {"desktop_path", l_desktop_path}, {"pref_path", l_desktop_path},
        {NULL, NULL}};
    host_register(fns);
}
