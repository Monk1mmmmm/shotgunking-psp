/* Audio API. Spec: docs/api/input_audio.md 2.2 */
#include "host.h"
#include "audio.h"
#include "vfs.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint8_t vb(double v) { return v <= 0 ? 0 : v >= 1 ? 128 : (uint8_t)lrint(128 * v); }

typedef struct { int music; double vol; } LoadCtx;
static void glob_load(const char *path, const char *cap, void *ud)
{
    LoadCtx *c = ud;
    audio_load(c->music, cap ? cap : path, path, c->vol);
}

/* newsfx(pattern [,vol]) -> count | newsfx(name, file [,vol]) -> name */
static int newx(lua_State *L, int music)
{
    const char *a = luaL_checkstring(L, 1);
    if (lua_type(L, 2) == LUA_TSTRING) {
        Sample *s = audio_load(music, a, lua_tostring(L, 2), luaL_optnumber(L, 3, 1));
        lua_pushstring(L, s ? s->name : "");
        return 1;
    }
    LoadCtx c = {music, luaL_optnumber(L, 2, 1)};
    lua_pushinteger(L, vfs_glob(a, glob_load, &c));
    return 1;
}
static int l_newsfx(lua_State *L) { return newx(L, 0); }
static int l_newmus(lua_State *L) { return newx(L, 1); }
static int l_delsfx(lua_State *L) { audio_delete(0, luaL_checkstring(L, 1)); return 0; }
static int l_delmus(lua_State *L) { audio_delete(1, luaL_checkstring(L, 1)); return 0; }

static int lenx(lua_State *L, int music)
{
    Sample *s = audio_find(music, luaL_checkstring(L, 1));
    if (!s) fprintf(stderr, "[error] Cannot find %s '%s'.\n", music ? "music" : "sfx", lua_tostring(L, 1));
    lua_pushnumber(L, s ? (double)s->frames / s->rate : 0);
    return 1;
}
static int l_sfxlen(lua_State *L) { return lenx(L, 0); }
static int l_muslen(lua_State *L) { return lenx(L, 1); }

static int volx(lua_State *L, int music)
{
    if (lua_gettop(L) == 0) { lua_pushnumber(L, audio_get_global(music) / 128.0); return 1; }
    double v = lua_isboolean(L, 1) ? 0 : lua_tonumber(L, 1);
    if (lua_gettop(L) >= 2 && lua_isstring(L, 2)) {
        Sample *s = audio_find(music, lua_tostring(L, 2));
        if (s) s->vol = vb(v);
        return 0;
    }
    audio_set_global(music, vb(v));
    return 0;
}
static int l_sfxvol(lua_State *L) { return volx(L, 0); }
static int l_musvol(lua_State *L) { return volx(L, 1); }

static int pan_of(double p) { return p <= -1 ? -127 : p > 1 ? 127 : (int)lrint(127 * p); }
static uint32_t speed_of(double s) { return s == 1 ? 0x10000 : s <= 65535 ? (uint32_t)lrint(65536 * s) : 0xFFFF0000u; }

static int l_sfx(lua_State *L)
{
    int n = lua_gettop(L);
    Sample *s = audio_find(0, luaL_checkstring(L, 1));
    int ch = lua_isnoneornil(L, 2) ? -1 : (int)lua_tonumber(L, 2);
    double vol = 1, pan = 0, speed = 1;
    if (n >= 3) { vol = lua_tonumber(L, 3); pan = lua_tonumber(L, 4); }
    if (n >= 5) speed = lua_tonumber(L, 5);
    if (!s || vol <= 0 || speed <= 0) { lua_pushinteger(L, -1); return 1; }
    lua_pushinteger(L, audio_sfx(s, ch, vb(vol), pan_of(pan), speed_of(speed)));
    return 1;
}

int g_nomusic;   /* --nomusic: test switch (music calls do nothing) */
static int l_music(lua_State *L)
{
    if (g_nomusic) { lua_pushinteger(L, -1); return 1; }
    if (lua_gettop(L) == 0) { audio_music_stop_all(); return 0; }
    Sample *s = NULL;
    if (lua_isstring(L, 1) && *lua_tostring(L, 1)) {
        s = audio_find(1, lua_tostring(L, 1));
        if (!s) { fprintf(stderr, "[error] Cannot find music '%s'.\n", lua_tostring(L, 1)); lua_pushinteger(L, -1); return 1; }
    }
    int ch = lua_isnoneornil(L, 2) ? -1 : (int)lua_tonumber(L, 2);
    int loop = lua_toboolean(L, 3);
    double fade = lua_isnumber(L, 4) ? lua_tonumber(L, 4) : 0;
    int sync = lua_isnumber(L, 5) ? (int)lua_tonumber(L, 5) : -2;
    double start = lua_isnumber(L, 6) ? lua_tonumber(L, 6) : 0;
    lua_pushinteger(L, audio_music(s, ch, loop, fade, sync, start));
    return 1;
}

static int l_nxtmusic(lua_State *L)
{
    if (g_nomusic) { lua_pushinteger(L, -1); return 1; }
    Sample *s = audio_find(1, luaL_checkstring(L, 1));
    int ch = lua_isnoneornil(L, 2) ? -1 : (int)lua_tonumber(L, 2);
    if (ch > 16) { fprintf(stderr, "[error] nxtmusic call failed: %d is not a valid channel.\n", ch); lua_pushinteger(L, -1); return 1; }
    if (!s) { fprintf(stderr, "[error] Cannot find music '%s'.\n", lua_tostring(L, 1)); lua_pushinteger(L, -1); return 1; }
    lua_pushinteger(L, audio_nxtmusic(s, ch, lua_toboolean(L, 3)));
    return 1;
}

static void chnl_one(lua_State *L, int ch, const char *p, double v)
{
    if (!strcmp(p, "volume")) audio_chnl_set(ch, 0, vb(v));
    else if (!strcmp(p, "pan")) audio_chnl_set(ch, 1, pan_of(v));
    else if (!strcmp(p, "speed")) audio_chnl_set(ch, 2, v <= 0 ? 0 : (int)speed_of(v));
    else luaL_error(L, "chnlfx: unknown parameter '%s'", p);
}
static int l_chnlfx(lua_State *L)
{
    const char *p = luaL_checkstring(L, 2);
    double v = luaL_checknumber(L, 3);
    audio_lock();
    if (lua_istable(L, 1)) {
        int n = (int)lua_rawlen(L, 1);
        for (int i = 1; i <= n; i++) { lua_rawgeti(L, 1, i); chnl_one(L, (int)lua_tonumber(L, -1), p, v); lua_pop(L, 1); }
    } else chnl_one(L, (int)luaL_checknumber(L, 1), p, v);
    audio_unlock();
    return 0;
}
static int l_chnlprog(lua_State *L) { lua_pushnumber(L, audio_chnlprog((int)luaL_checknumber(L, 1))); return 1; }

/* lockaudio may be left held across Lua calls; track depth so unlockaudio never over-releases */
static int g_lua_locks;
static int l_lockaudio(lua_State *L) { audio_lock(); g_lua_locks++; return 0; }
static int l_unlockaudio(lua_State *L) { if (g_lua_locks > 0) { g_lua_locks--; audio_unlock(); } return 0; }

void api_audio_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"newsfx", l_newsfx}, {"newmus", l_newmus}, {"delsfx", l_delsfx}, {"delmus", l_delmus},
        {"sfxlen", l_sfxlen}, {"muslen", l_muslen}, {"sfxvol", l_sfxvol}, {"musvol", l_musvol},
        {"sfx", l_sfx}, {"music", l_music}, {"nxtmusic", l_nxtmusic}, {"chnlfx", l_chnlfx},
        {"chnlprog", l_chnlprog}, {"lockaudio", l_lockaudio}, {"unlockaudio", l_unlockaudio},
        {NULL, NULL}};
    host_register(fns);
}
