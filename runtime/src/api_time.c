/* Time API (system.md 3). Clock source: plat_ticks() (headless = virtual 16 ms/frame). */
#include "host.h"
#include "timing.h"
#include <math.h>
#include <time.h>

static uint32_t start_ms, last_ms, limit_ms = 16;
static double g_dt = 0.033;
static uint32_t ring_raw[64], ring_frame[64];
static int ring_i;

void time_reset(void) { start_ms = last_ms = plat_ticks(); }
uint32_t time_limit_ms(void) { return limit_ms; }

/* The limiter sleeps to an absolute frame boundary (next_ms), so frames that ran late (a slow draw) are paid
   back by the following quick ones (e.g. update-only frames under frameskip) instead of every frame taking at
   least limit_ms: with a relative sleep the skipping loop in main.c never caught up and always drew 1 frame in 3. */
static uint32_t next_ms;
/* --virtclock (PSP speed tests): game time advances one frame (limit_ms) per frame and nothing sleeps, so a run
   plays the same frames whatever the speed and builds can be compared frame for frame (with --frameskip 0) */
int g_virtclock;
static uint32_t vclock;
uint32_t time_game_ms(void) { return g_virtclock ? vclock : plat_ticks(); }
void time_turnover(void)
{
    if (g_virtclock) { vclock += limit_ms ? limit_ms : 16; ring_i = (ring_i + 1) & 63; ring_raw[ring_i] = ring_frame[ring_i] = limit_ms; g_dt = limit_ms / 1000.0; last_ms = vclock; next_ms = plat_ticks(); return; }
    uint32_t now = plat_ticks(), raw = now - last_ms, frame;
    ring_i = (ring_i + 1) & 63;
    ring_raw[ring_i] = raw;
    if (!limit_ms) { frame = raw; last_ms = now; next_ms = now; }
    else {
        if (!next_ms || (int32_t)(now - next_ms) > 100) next_ms = now;   /* first frame / hopelessly behind */
        next_ms += limit_ms;
        if ((int32_t)(next_ms - now) > 0) {
            plat_delay(next_ms - now);
            uint32_t now2 = plat_ticks();
            frame = now2 - last_ms; last_ms = now2;
        } else { frame = raw; last_ms = now; }
    }
    ring_frame[ring_i] = frame;
    g_dt = frame / 1000.0;
}

uint32_t time_next_ms(void) { return next_ms; }
void time_resync(uint32_t ms) { next_ms = ms; }
static int l_t(lua_State *L) { lua_pushnumber(L, g_virtclock ? vclock / 1000.0 : (plat_ticks() - start_ms) / 1000.0); return 1; }
static int l_dt(lua_State *L) { lua_pushnumber(L, g_dt); return 1; }
static int l_fst(lua_State *L) { lua_pushnumber(L, last_ms / 1000.0); return 1; }
static int l_fps(lua_State *L)
{
    uint32_t s = 0;
    for (int i = 0; i < 64; i++) s += ring_frame[i];
    lua_pushnumber(L, 64000.0 / (1 + s));
    return 1;
}
static int l_aft(lua_State *L)
{
    uint32_t s = 0;
    for (int i = 0; i < 64; i++) s += ring_raw[i];
    lua_pushnumber(L, s / 64.0 / 1000.0);
    return 1;
}
static int l_fpslimit(lua_State *L)
{
    double n = lua_tonumber(L, 1);
    int r = (int)floor(n + 0.5);
    limit_ms = r > 0 ? (uint32_t)(1000 / r) : 0;
    return 0;
}
static int l_freeze(lua_State *L)
{
    uint32_t ms = (uint32_t)floor(lua_tonumber(L, 1) * 1000 + 0.5);
    plat_delay(ms);
    last_ms += ms;
    return 0;
}
static int l_sleep(lua_State *L) { plat_delay((uint32_t)floor(lua_tonumber(L, 1) * 1000 + 0.5)); return 0; }
#include "plat.h"
/* headless: fixed epoch so runs (RNG seed) are reproducible */
int g_fixed_epoch;   /* --fixedseed (PSP tests) */
/* rawtime(): Unix seconds. With float Lua numbers (PSP) 1.7e9 only comes out in 128 s steps, and the game's one
   use is the RNG seed (bxor(flr(t()*1000), rawtime())), so the clock barely changed the seed between boots. The
   float build returns the low 24 bits of the clock instead: exact in a float, and a new value every second. The
   fixed test epoch (1700000000, a multiple of 128) is exact either way and stays as it was. */
static int l_rawtime(lua_State *L)
{
    if (plat_is_headless() || g_fixed_epoch) { lua_pushnumber(L, (lua_Number)1700000000.0); return 1; }
#if defined(LUA_NUMBER_FLOAT)
    lua_pushnumber(L, (lua_Number)(int32_t)((uint32_t)time(NULL) & 0xffffffu));
#else
    lua_pushnumber(L, (double)time(NULL));
#endif
    return 1;
}
static int push_tm(lua_State *L, struct tm *t)
{
    lua_pushinteger(L, t->tm_sec); lua_pushinteger(L, t->tm_min); lua_pushinteger(L, t->tm_hour);
    lua_pushinteger(L, t->tm_mday); lua_pushinteger(L, t->tm_mon + 1); lua_pushinteger(L, t->tm_year + 1900);
    lua_pushinteger(L, t->tm_wday);
    return 7;
}
static int l_ltime(lua_State *L) { time_t e = lua_gettop(L) ? (time_t)lua_tonumber(L, 1) : time(NULL); return push_tm(L, localtime(&e)); }
static int l_gtime(lua_State *L) { time_t e = lua_gettop(L) ? (time_t)lua_tonumber(L, 1) : time(NULL); return push_tm(L, gmtime(&e)); }
static int l_perf(lua_State *L) { lua_pushinteger(L, 0); return 1; }

void api_time_register(lua_State *L)
{
    (void)L;
    static const luaL_Reg fns[] = {
        {"t", l_t}, {"time", l_t}, {"dt", l_dt}, {"delta", l_dt}, {"fst", l_fst}, {"fps", l_fps},
        {"aft", l_aft}, {"fpslimit", l_fpslimit}, {"freeze", l_freeze}, {"sleep", l_sleep},
        {"rawtime", l_rawtime}, {"ltime", l_ltime}, {"gtime", l_gtime}, {"perf", l_perf},
        {NULL, NULL}};
    host_register(fns);
}
