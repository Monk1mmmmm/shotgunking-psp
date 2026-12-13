#include <sys/stat.h>
#include <ctype.h>
#include <stdarg.h>
#include "host.h"
#include "plat.h"
#include "vfs.h"
#include "win.h"
#include "timing.h"
#include "input.h"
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

/* sugar_step(): one whole engine iteration (present what was drawn, sleep to the frame boundary, poll input).
   Blocking loops (the intro splash) call it instead of returning to the main loop. */
static int l_sugar_step(lua_State *L)
{
    (void)L;
    win_present();
    time_turnover();
    if (plat_should_quit()) { host_shutdown(); plat_shutdown(); exit(0); }
    plat_poll();
    input_frame_update();
    return 0;
}

static void register_stubs(lua_State *L)
{
    for (const char **n = api_names; *n; n++) {
        lua_pushstring(L, *n);
        lua_pushboolean(L, 0);
        lua_pushcclosure(L, stub_fn, 2);
        lua_setglobal(L, *n);
    }
}

/* --apitime: every native is wrapped to accumulate its own time and call count (reported with --perf) */
int g_apitime;
#define API_MAX 512
static struct { const char *name; lua_CFunction f; uint64_t us; uint32_t n; uint32_t sv[6]; } g_api[API_MAX];
static int g_napi;
/* SUGAR_SURVEY=1 with --apitime: per native, how often it ran with draw state a GPU renderer must handle:
   0 blend table not identity, 1 sfillp pattern set (any colour), 2 offscreen target, 3 half mode,
   4 fillp set, 5 drawpal not identity (0..15) */
#include "gfx.h"
static int g_survey = -1;
static void survey(int i)
{
    if (g_survey < 0) g_survey = getenv("SUGAR_SURVEY") != NULL;
    if (!g_survey || !ST || !ST->target) return;
    if (!ST->blend_identity) g_api[i].sv[0]++;
    for (int c = 0; c < 256; c++) if ((ST->sfillp[c] >> 16) != 0) { g_api[i].sv[1]++; break; }
    if (!ST->target->hpx) g_api[i].sv[2]++;
    if (HS_HALF) g_api[i].sv[3]++;
    if (ST->fillp) g_api[i].sv[4]++;
    for (int c = 0; c < 16; c++) if (ST->drawpal[c] != c) { g_api[i].sv[5]++; break; }
}

static int api_timed(lua_State *L)
{
    int i = (int)lua_tointeger(L, lua_upvalueindex(1));
    survey(i);
    uint64_t t0 = plat_ticks_us();
    int r = g_api[i].f(L);
    g_api[i].us += plat_ticks_us() - t0;
    g_api[i].n++;
    return r;
}
static int api_cmp(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)((const char *)a + 2 * sizeof(void *)),
                   y = *(const uint64_t *)((const char *)b + 2 * sizeof(void *));
    return x < y ? 1 : x > y ? -1 : 0;
}
void host_api_report(int frames)
{
    if (!g_apitime || !g_napi) return;
    static int order[API_MAX];
    uint64_t tot = 0;
    for (int i = 0; i < g_napi; i++) { order[i] = i; tot += g_api[i].us; }
    for (int i = 0; i < g_napi; i++)       /* selection sort by time, indices only */
        for (int j = i + 1; j < g_napi; j++) if (g_api[order[j]].us > g_api[order[i]].us) { int t = order[i]; order[i] = order[j]; order[j] = t; }
    fprintf(stderr, "[api] natives total %.2f ms/frame over %d frames\n", tot / 1000.0 / frames, frames);
    for (int k = 0; k < 15 && k < g_napi; k++) {
        int i = order[k];
        if (!g_api[i].n) break;
        fprintf(stderr, "[api]   %-12s %6.2f ms/frame %6.1f calls/frame\n", g_api[i].name, g_api[i].us / 1000.0 / frames,
                g_api[i].n / (double)frames);
    }
    if (g_survey > 0)
        for (int i = 0; i < g_napi; i++) {
            uint32_t *v = g_api[i].sv;
            if (g_api[i].n && (v[0] | v[1] | v[2] | v[3] | v[4] | v[5]))
                fprintf(stderr, "[survey] %-12s n %6u blend %5u sfillp %5u offscr %5u half %5u fillp %5u pal %5u\n",
                        g_api[i].name, g_api[i].n, v[0], v[1], v[2], v[3], v[4], v[5]);
        }
    for (int i = 0; i < g_napi; i++) { g_api[i].us = 0; g_api[i].n = 0; memset(g_api[i].sv, 0, sizeof g_api[i].sv); }
    (void)api_cmp;
}

/* ---------- HUD draw-call recording (psp.lua psp_inter, Roman OK'd 30 fps side panels) ----------
 * The draw/draw-state natives below are registered behind rec_wrap. While recording (psp_hud_rec(true) ..
 * psp_hud_rec(false)) each call is stored with its arguments (nil/boolean/number/string; anything else spoils
 * the recording). psp_hud_play() on the next drawn frame makes the same native calls without running the
 * game's HUD Lua: the result is exactly the previous frame's HUD. Every other drawn frame records again. */
static const char *const REC_NAMES[] = {
    "camera", "tcamera", "clip", "color", "pal", "palt", "palette", "blend", "fillp", "sfillp", "cls", "pset", "line",
    "rect", "rectfill", "circ", "circfill", "rrect", "rrectfill", "tri", "trifill", "oval", "ovalfill", "psp_half",
    "target", "spritesheet", "spr", "sspr", "aspr", "asspr", "sset", "print", "print_col", "bprint", "bprint_col",
    "font", "psp_pal_rst", "psp_sfillp_rst", NULL};
#define REC_MAX 2048
#define RARG_MAX 12288
typedef struct { lua_CFunction f; uint16_t a0, n; } RecCall;
typedef struct { uint8_t t; uint16_t len; union { lua_Number n; int b; const char *s; } v; } RecArg;
static RecCall g_rc[REC_MAX];
static RecArg g_ra[RARG_MAX];
static int g_nrc, g_nra, g_nrs, g_rec_on, g_rec_bad, g_rec_ok, g_rec_avail, g_rec_ref = LUA_NOREF;
static unsigned g_rec_seq;
unsigned g_draw_seq;   /* main.c: +1 before each _draw */
int g_hud_every = 2;   /* --hudevery N: run the HUD Lua on 1 drawn frame in N (1 = every frame) */

static void rec_push(lua_State *L, lua_CFunction f)
{
    int n = lua_gettop(L);
    if (g_rec_bad || g_nrc >= REC_MAX || g_nra + n > RARG_MAX) { g_rec_bad = 1; return; }
    RecCall *c = &g_rc[g_nrc++];
    c->f = f; c->a0 = (uint16_t)g_nra; c->n = (uint16_t)n;
    for (int i = 1; i <= n; i++) {
        RecArg *a = &g_ra[g_nra++];
        a->t = (uint8_t)lua_type(L, i);
        switch (a->t) {
        case LUA_TNIL: break;
        case LUA_TBOOLEAN: a->v.b = lua_toboolean(L, i); break;
        case LUA_TNUMBER: a->v.n = lua_tonumber(L, i); break;
        case LUA_TSTRING: {
            size_t len;
            a->v.s = lua_tolstring(L, i, &len);
            if (len > 65535) { g_rec_bad = 1; return; }
            a->len = (uint16_t)len;
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_rec_ref);   /* anchor the string until the next recording */
            lua_pushvalue(L, i);
            lua_rawseti(L, -2, ++g_nrs);
            lua_pop(L, 1);
            break;
        }
        default: g_rec_bad = 1; return;
        }
    }
}
int rec_wrap_fn(lua_State *L)   /* rec_wrap; not static: hwprof.c looks through it */
{
    lua_CFunction f = (lua_CFunction)lua_touserdata(L, lua_upvalueindex(1));
    if (g_rec_on) rec_push(L, f);
    return f(L);
}
int host_rec_active(void) { return g_rec_on; }   /* a HUD recording is running */
#define rec_wrap rec_wrap_fn
static int rec_listed(const char *name)
{
    for (int i = 0; REC_NAMES[i]; i++) if (!strcmp(REC_NAMES[i], name)) return 1;
    return 0;
}
/* psp_hud_rec(on): start / end a recording. Returns true when recording is available. */
static int l_psp_hud_rec(lua_State *L)
{
    if (lua_toboolean(L, 1)) {
        if (g_rec_ref == LUA_NOREF) { lua_newtable(L); g_rec_ref = luaL_ref(L, LUA_REGISTRYINDEX); }
        g_nrc = g_nra = 0;
        g_nrs = 0;
        g_rec_bad = !g_rec_avail || g_hud_every < 2;
        g_rec_on = 1;
        g_rec_ok = 0;
    } else {
        g_rec_on = 0;
        g_rec_ok = !g_rec_bad;
        g_rec_seq = g_draw_seq;
    }
    lua_pushboolean(L, g_rec_avail);
    return 1;
}
/* psp_hud_play(): on the drawn frames after a good recording (up to g_hud_every-1 of them), replay it and
   return true; else return false (the caller runs the HUD and records it) */
static int l_psp_hud_play(lua_State *L)
{
    if (g_rec_on || !g_rec_ok || g_draw_seq - g_rec_seq >= (unsigned)g_hud_every || g_draw_seq == g_rec_seq) {
        lua_pushboolean(L, 0);
        return 1;
    }
    for (int k = 0; k < g_nrc; k++) {
        const RecCall *c = &g_rc[k];
        lua_settop(L, 0);
        for (int i = 0; i < c->n; i++) {
            const RecArg *a = &g_ra[c->a0 + i];
            switch (a->t) {
            case LUA_TBOOLEAN: lua_pushboolean(L, a->v.b); break;
            case LUA_TNUMBER: lua_pushnumber(L, a->v.n); break;
            case LUA_TSTRING: lua_pushlstring(L, a->v.s, a->len); break;
            default: lua_pushnil(L); break;
            }
        }
        c->f(L);
    }
    lua_settop(L, 0);
    lua_pushboolean(L, 1);
    return 1;
}

void host_register(const luaL_Reg *fns)
{
    for (; fns->name; fns++) {
        if (!g_apitime && rec_listed(fns->name)) {
            lua_pushlightuserdata(G_L, (void *)fns->func);
            lua_pushcclosure(G_L, rec_wrap, 1);
            lua_setglobal(G_L, fns->name);
            g_rec_avail = 1;
            continue;
        }
        if (g_apitime && g_napi < API_MAX) {
            g_api[g_napi].name = fns->name; g_api[g_napi].f = fns->func;
            lua_pushinteger(G_L, g_napi++);
            lua_pushcclosure(G_L, api_timed, 1);
        } else lua_pushcfunction(G_L, fns->func);
        lua_setglobal(G_L, fns->name);
    }
}

static int l_is_table(lua_State *L) { lua_pushboolean(L, lua_istable(L, 1)); return 1; }

/* ---------- 5.1 env shims on 5.2 _ENV ----------
 * setfenv(0,t)/getfenv(0): "thread env" (registry sugar_tenv) = _ENV given to chunks loaded by require.
 * getfenv()/getfenv(n): _ENV upvalue of the function at level n (default 1).
 * setfenv(f,t): rebinds f's _ENV upvalue to a private cell holding t (doesn't touch siblings). */
static int find_env_upval(lua_State *L, int fidx)
{
    const char *nm;
    for (int i = 1; (nm = lua_getupvalue(L, fidx, i)); i++) {
        lua_pop(L, 1);
        if (!strcmp(nm, "_ENV")) return i;
    }
    return 0;
}
static void push_tenv(lua_State *L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "sugar_tenv");
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushglobaltable(L); }
}
static int l_getfenv(lua_State *L)
{
    if (lua_isfunction(L, 1)) lua_pushvalue(L, 1);
    else {
        int lvl = (int)luaL_optinteger(L, 1, 1);
        if (lvl == 0) { push_tenv(L); return 1; }
        lua_Debug ar;
        if (!lua_getstack(L, lvl, &ar)) return luaL_argerror(L, 1, "invalid level");
        lua_getinfo(L, "f", &ar);
    }
    int fi = lua_gettop(L), up = lua_iscfunction(L, fi) ? 0 : find_env_upval(L, fi);
    if (up) lua_getupvalue(L, fi, up); else push_tenv(L);
    return 1;
}
static int l_setfenv(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TTABLE);
    if (lua_isnumber(L, 1)) {
        int lvl = (int)lua_tointeger(L, 1);
        if (lvl == 0) { lua_pushvalue(L, 2); lua_setfield(L, LUA_REGISTRYINDEX, "sugar_tenv"); return 0; }
        lua_Debug ar;
        if (!lua_getstack(L, lvl, &ar)) return luaL_argerror(L, 1, "invalid level");
        lua_getinfo(L, "f", &ar);
        lua_replace(L, 1);
    }
    luaL_checktype(L, 1, LUA_TFUNCTION);
    int up = lua_iscfunction(L, 1) ? 0 : find_env_upval(L, 1);
    if (up) {
        /* fresh 1-upvalue closure as the cell */
        luaL_loadstring(L, "return _ENV");
        lua_pushvalue(L, 2);
        lua_setupvalue(L, -2, 1);
        lua_upvaluejoin(L, 1, up, -1, 1);
        lua_pop(L, 1);
    }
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

char host_last_error[1024];

/* a boot error: to stderr, and kept for plat_fatal (error.txt / PSP screen), since hardware has no stderr without --log */
static void host_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(host_last_error, sizeof host_last_error, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", host_last_error);
}

/* --trace: crash breadcrumbs for hardware (no debugger there). Each line is appended to trace.txt and the file
   closed again, so it survives a hard freeze. Lines are only written for a while after a screen or music change. */
int g_trace, g_trace_left;
void host_trace(const char *fmt, ...)
{
    if (!g_trace || g_trace_left <= 0) return;
    FILE *f = fopen("trace.txt", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}
void host_trace_arm(const char *what)
{
    if (!g_trace) return;
    g_trace_left = 600;
    host_trace("== %s", what);
}

static int pcall_tb(lua_State *L, int nargs, int nres)
{
    int base = lua_gettop(L) - nargs;
    lua_pushcfunction(L, msgh);
    lua_insert(L, base);
    int r = lua_pcall(L, nargs, nres, base);
    lua_remove(L, base);
    if (r) {
        const char *e = lua_tostring(L, -1);
        fprintf(stderr, "[lua error] %s\n", e ? e : "?");
        snprintf(host_last_error, sizeof host_last_error, "%s", e ? e : "(non-string error)");
        lua_pop(L, 1);
    }
    return r;
}

/* platform source patches (--srcpatch file.lua returning {{file=, old=, new= [, all=true]}, ...}): plain-text
   replacements applied to game files as they load. The old text must occur exactly once (every occurrence with
   all=true), else the patch is skipped with a warning. */
static char *apply_src_patches(lua_State *L, const char *name, char *src, size_t *n)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "src_patches");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return src; }
    int np = (int)lua_rawlen(L, -1);
    for (int i = 1; i <= np; i++) {
        lua_rawgeti(L, -1, i);
        lua_getfield(L, -1, "file");
        int mine = lua_isstring(L, -1) && !strcmp(lua_tostring(L, -1), name);
        lua_pop(L, 1);
        if (mine && memchr(src, '\r', *n)) {   /* CRLF sources: drop CRs (same line numbers for Lua) */
            size_t j = 0;
            for (size_t k = 0; k < *n; k++) if (src[k] != '\r') src[j++] = src[k];
            src[j] = 0; *n = j;
        }
        if (mine && getenv("SUGAR_NOFAST")) {   /* A/B check of the speed patches: keep only layout ones */
            lua_getfield(L, -1, "layout"); mine = lua_toboolean(L, -1); lua_pop(L, 1);
        }
        if (mine) {
            size_t ol, nl;
            lua_getfield(L, -1, "old"); const char *old = lua_tolstring(L, -1, &ol);
            lua_getfield(L, -2, "new"); const char *nw = lua_tolstring(L, -1, &nl);
            lua_getfield(L, -3, "all"); int every = lua_toboolean(L, -1); lua_pop(L, 1);
            char *at = old && ol ? strstr(src, old) : NULL;
            if (!at || (!every && strstr(at + 1, old))) {
                fprintf(stderr, "[srcpatch] %s #%d: anchor %s, skipped\n", name, i, at ? "not unique" : "not found");
            } else if (nw) {
                while (at) {
                    size_t pre = (size_t)(at - src), post = *n - pre - ol;
                    char *r = malloc(pre + nl + post + 1);
                    memcpy(r, src, pre); memcpy(r + pre, nw, nl); memcpy(r + pre + nl, at + ol, post);
                    r[pre + nl + post] = 0;
                    free(src); src = r; *n = pre + nl + post;
                    at = every ? strstr(src + pre + nl, old) : NULL;
                }
            }
            lua_pop(L, 2);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return src;
}

/* bytecode cache (PSP: --bccache DIR): compiling the game's ~30k lines takes ~1 s on the PSP. The compiled chunk
   is saved under DIR keyed by a hash of the (patched) source and this build; later boots load it instead. */
static const char *g_bc_dir;
static uint32_t fnv1a(const void *p, size_t n, uint32_t h)
{
    const unsigned char *c = p;
    for (size_t i = 0; i < n; i++) { h ^= c[i]; h *= 16777619u; }
    return h;
}
static int bc_writer(lua_State *L, const void *p, size_t sz, void *ud) { (void)L; return fwrite(p, 1, sz, (FILE *)ud) != sz; }
static int bc_cache_load(lua_State *L, const char *name, const char *src, size_t n, const char *chunk)
{
    if (!g_bc_dir) return luaL_loadbuffer(L, src, n, chunk);
    static const char stamp[] = __DATE__ " " __TIME__;
    uint32_t h = fnv1a(stamp, sizeof stamp, fnv1a(src, n, 2166136261u));
    char path[600], fn[300];
    size_t k = 0;
    for (const char *q = name; *q && k < sizeof fn - 1; q++) fn[k++] = isalnum((unsigned char)*q) ? *q : '_';
    fn[k] = 0;
    snprintf(path, sizeof path, "%s/%s.%08x.luac", g_bc_dir, fn, (unsigned)h);
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long m = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *bc = m > 0 ? malloc((size_t)m) : NULL;
        int ok = bc && fread(bc, 1, (size_t)m, f) == (size_t)m;
        fclose(f);
        if (ok && luaL_loadbufferx(L, bc, (size_t)m, chunk, "b") == LUA_OK) { free(bc); return LUA_OK; }
        free(bc);
        lua_settop(L, lua_gettop(L) - (ok ? 1 : 0));   /* drop the load error message, recompile below */
        remove(path);
    }
    int r = luaL_loadbuffer(L, src, n, chunk);
    /* a new build or source: drop this file's older caches (each update left ~1 MB behind on the memory stick) */
    DIR *d = opendir(g_bc_dir);
    if (d) {
        struct dirent *e;
        size_t fl = strlen(fn);
        char old[600];
        while ((e = readdir(d))) {
            const char *nm = e->d_name;
            if (!strncmp(nm, fn, fl) && nm[fl] == '.' && strlen(nm) == fl + 14 && !strcmp(nm + fl + 9, ".luac")) {
                snprintf(old, sizeof old, "%s/%s", g_bc_dir, nm);
                remove(old);
            }
        }
        closedir(d);
    }
    if (r == LUA_OK && (f = fopen(path, "wb"))) {
        int bad = lua_dump(L, bc_writer, f);
        if (fclose(f) || bad) remove(path);
    }
    return r;
}

static int load_vfs_chunk(lua_State *L, const char *name)
{
    size_t n;
    char *src = vfs_read(name, &n);
    if (!src) src = vfs_read_root(name, &n);
    if (!src) return luaL_error(L, "require failed: cannot find '%s'", name);
    src = apply_src_patches(L, name, src, &n);
#ifndef __PSP__
    if (getenv("SUGAR_DUMPSRC")) {   /* write the patched sources (line numbers of --luaprof) */
        char dp[600]; const char *b = strrchr(name, '/');
        snprintf(dp, sizeof dp, "%s/%s", getenv("SUGAR_DUMPSRC"), b ? b + 1 : name);
        FILE *df = fopen(dp, "wb"); if (df) { fwrite(src, 1, n, df); fclose(df); }
    }
#endif
    char chunk[300];
    snprintf(chunk, sizeof chunk, "@%s", name);
    int r = bc_cache_load(L, name, src, n, chunk);
    free(src);
    if (r) return lua_error(L);
    push_tenv(L);
    lua_setupvalue(L, -2, 1);
    return 0;
}

/* require(path [,once]) - system.md 2: append .lua, no caching unless once, archive then disk, returns all values */
static int l_require(lua_State *L)
{
    const char *p = luaL_checkstring(L, 1);
    size_t n = strlen(p);
    char name[512];
    snprintf(name, sizeof name, (n >= 4 && !strcmp(p + n - 4, ".lua")) ? "%s" : "%s.lua", p);
    if (lua_toboolean(L, 2)) {
        lua_getfield(L, LUA_REGISTRYINDEX, "sugar_loaded");
        lua_getfield(L, -1, name);
        if (lua_toboolean(L, -1)) return 0;
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, name);
        lua_pop(L, 1);
    }
    lua_settop(L, 0);
    load_vfs_chunk(L, name);
    lua_call(L, 0, LUA_MULTRET);
    return lua_gettop(L);
}

static int run_host_file(lua_State *L, const char *path)
{
    if (luaL_loadfile(L, path)) {
        host_err("[lua error] %s", lua_tostring(L, -1));
        lua_pop(L, 1);
        return -1;
    }
    return pcall_tb(L, 0, 0) ? -1 : 0;
}

/* platform patch: chunk gets the real debug library as ... (the prelude hides it from game code) */
static int run_patch_file(lua_State *L, const char *path)
{
    if (luaL_loadfile(L, path)) {
        host_err("[lua error] %s", lua_tostring(L, -1));
        lua_pop(L, 1);
        return -1;
    }
    lua_getfield(L, LUA_REGISTRYINDEX, "port_debug");
    return pcall_tb(L, 1, 0) ? -1 : 0;
}

static int cmpstr(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void register_natives(lua_State *L, int nargs_start, int argc, char **argv);

/* run every *.lua in dir in name order (prelude chunks extracted from the exe).
   Engine order: chunk 1 wipes _G to a whitelist, THEN natives are registered, then the wrapper chunks run. */
static int run_prelude_dir(lua_State *L, const char *dir, int nargs_start, int argc, char **argv)
{
    DIR *d = opendir(dir);
    if (!d) {
        host_err("[host] no prelude dir %s\nThe game folder is incomplete: copy the whole PSP/GAME/SHOTGUNKING folder "
                 "made by tools/package_psp.py (extracted/exe_lua, extracted/builtin_fonts, lang/).", dir);
        return -1;
    }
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
    (void)nargs_start; (void)argc; (void)argv;
    register_stubs(L);
    lua_pushcfunction(L, l_require); lua_setglobal(L, "require");
    api_misc_register(L);
    api_fs_register(L);
    api_gfx_register(L);
    api_spr_register(L);
    api_time_register(L);
    api_input_register(L);
    api_text_register(L);
    api_audio_register(L);
    api_port_register(L);
    /* the shipped exe runs the game as an export: data.lua then boots to the menu with DEV off */
    lua_pushboolean(L, 1); lua_setglobal(L, "IN_EXPORT");
    lua_register(L, "sugar_step", l_sugar_step);
    lua_register(L, "psp_hud_rec", l_psp_hud_rec);
    lua_register(L, "psp_hud_play", l_psp_hud_play);
}

/* ---------- Lua sampling profiler (--luaprof): count hook, self + inclusive samples per function ---------- */
#define PROF_MAX 4096
static struct { char key[96]; unsigned self, incl; } g_prof[PROF_MAX];
static int g_nprof, g_prof_on;
static unsigned g_prof_samples;
static int prof_slot(const char *k)
{
    for (int i = 0; i < g_nprof; i++) if (!strcmp(g_prof[i].key, k)) return i;
    if (g_nprof >= PROF_MAX) return -1;
    snprintf(g_prof[g_nprof].key, sizeof g_prof[0].key, "%s", k);
    return g_nprof++;
}
static void prof_hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    lua_Debug d;
    int seen[32], ns = 0;
    g_prof_samples++;
    for (int lv = 0; lv < 32 && lua_getstack(L, lv, &d); lv++) {
        lua_getinfo(L, "Sn", &d);
        char k[96];
        if (d.what[0] == 'C') snprintf(k, sizeof k, "[C] %s", d.name ? d.name : "?");
        else snprintf(k, sizeof k, "%s:%d %s", d.short_src, d.linedefined, d.name ? d.name : "");
        int i = prof_slot(k);
        if (i < 0) continue;
        if (lv == 0) g_prof[i].self++;
        int dup = 0;
        for (int j = 0; j < ns; j++) if (seen[j] == i) dup = 1;
        if (!dup) { g_prof[i].incl++; seen[ns++] = i; }
    }
}
static int prof_cmp(const void *a, const void *b)
{
    const unsigned *x = (const unsigned *)((const char *)a + 96), *y = (const unsigned *)((const char *)b + 96);
    return (int)y[1] - (int)x[1];
}
void host_prof_report(void)
{
    if (!g_prof_on || !g_prof_samples) return;
    qsort(g_prof, (size_t)g_nprof, sizeof g_prof[0], prof_cmp);
    fprintf(stderr, "[luaprof] %u samples; inclusive%% self%% function\n", g_prof_samples);
    for (int i = 0; i < g_nprof && i < 70; i++)
        fprintf(stderr, "[luaprof] %5.1f %5.1f %s\n", 100.0 * g_prof[i].incl / g_prof_samples,
                100.0 * g_prof[i].self / g_prof_samples, g_prof[i].key);
}
/* per-frame spikes (with --luaprof): frames whose Lua sample count is over SUGAR_SPIKE print their top functions */
static unsigned g_fr_self[PROF_MAX], g_fr_incl[PROF_MAX], g_fr_samples;
int g_spike_thr = -1, g_spike_top = -1;   /* --spiketop N: functions listed per heavy frame */
int g_spike_thr_unused;   /* --spike N (PSP args.txt) or SUGAR_SPIKE */
void host_prof_frame(int f)
{
    int thr = g_spike_thr;
    if (thr < 0) { const char *e = getenv("SUGAR_SPIKE"); thr = g_spike_thr = e ? atoi(e) : 0; }
    if (!g_prof_on || !thr) return;
    unsigned n = g_prof_samples - g_fr_samples;
    if (n >= (unsigned)thr) {
        fprintf(stderr, "[spike] frame %d: %u samples\n", f, n);
        static unsigned d[PROF_MAX];
        for (int i = 0; i < g_nprof; i++) d[i] = g_prof[i].incl - g_fr_incl[i];
        int top = g_spike_top;
        if (top < 0) { const char *e = getenv("SUGAR_SPIKE_TOP"); top = g_spike_top = e ? atoi(e) : 14; }
        for (int k = 0; k < top; k++) {
            int bi = -1;
            for (int i = 0; i < g_nprof; i++) if (d[i] && (bi < 0 || d[i] > d[bi])) bi = i;
            if (bi < 0) break;
            fprintf(stderr, "[spike]   %4u incl %4u self %s\n", d[bi], g_prof[bi].self - g_fr_self[bi], g_prof[bi].key);
            d[bi] = 0;
        }
    }
    for (int i = 0; i < g_nprof; i++) { g_fr_self[i] = g_prof[i].self; g_fr_incl[i] = g_prof[i].incl; }
    g_fr_samples = g_prof_samples;
}
void host_prof_start(void)
{
    g_prof_on = 1;
    lua_sethook(G_L, prof_hook, LUA_MASKCOUNT, 997);
}

int host_init(int argc, char **argv)
{
    const char *data = "extracted/data", *prelude = "extracted/exe_lua", *main_file = "code.lua";
    const char *patches[8], *srcpatch = NULL; int npatch = 0;
    int nargs_start = argc;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--prelude") && i + 1 < argc) prelude = argv[++i];
        else if (!strcmp(argv[i], "--main") && i + 1 < argc) main_file = argv[++i];
        else if (!strcmp(argv[i], "--patch") && i + 1 < argc && npatch < 8) patches[npatch++] = argv[++i];
        else if (!strcmp(argv[i], "--psp") && npatch < 8) { patches[npatch++] = "runtime/lua/psp.lua"; srcpatch = "runtime/lua/psp_src.lua"; }
        else if (!strcmp(argv[i], "--bccache") && i + 1 < argc) { g_bc_dir = argv[++i]; mkdir(g_bc_dir, 0777); }
        else if (!strcmp(argv[i], "--trace")) { g_trace = 1; remove("trace.txt"); }
        else if (!strcmp(argv[i], "--srcpatch") && i + 1 < argc) srcpatch = argv[++i];
        else if (!strcmp(argv[i], "--root") && i + 1 < argc) vfs_set_root(argv[++i]);
        else if (!strcmp(argv[i], "--")) { nargs_start = i + 1; break; }
    }
    vfs_init(data);
    if (!vfs_exists(main_file)) {
        char msg[512];
        snprintf(msg, sizeof msg, "Game data not found (%s/%s).\nPut data.sgr, shotgun_king.exe and lang/ from your "
                 "Steam install in game/,\nthen run tools/prepare_game.py (PSP: tools/package_psp.py).", data, main_file);
        plat_fatal(msg);
        return -1;
    }
    win_init();
    plat_loading(1);
    time_reset();

    lua_State *L = G_L = luaL_newstate();
    luaL_openlibs(L);
    lua_pushcfunction(L, l_is_table); lua_setglobal(L, "is_table");
    luaL_requiref(L, "bit", luaopen_bit, 1);
    lua_pop(L, 1);
    lua_pushcfunction(L, l_getfenv); lua_setglobal(L, "getfenv");
    lua_pushcfunction(L, l_setfenv); lua_setglobal(L, "setfenv");
    lua_getglobal(L, "table"); lua_getfield(L, -1, "unpack"); lua_setglobal(L, "unpack"); lua_pop(L, 1);
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "sugar_loaded");
    lua_getglobal(L, "debug"); lua_setfield(L, LUA_REGISTRYINDEX, "port_debug");
    int nofast = getenv("SUGAR_NOFAST") != NULL;   /* A/B check of the speed patches */
    if (srcpatch) {
        if (luaL_loadfile(L, srcpatch) || lua_pcall(L, 0, 1, 0)) {
            fprintf(stderr, "[lua error] %s\n", lua_tostring(L, -1));
            lua_pop(L, 1);
        } else lua_setfield(L, LUA_REGISTRYINDEX, "src_patches");
    }

    if (run_prelude_dir(L, prelude, nargs_start, argc, argv)) return -1;
    /* PSP: native versions of the prelude's list helpers (same semantics, no VM work per element) */
    if (srcpatch && !nofast && luaL_dostring(L, "all=psp_all foreach=psp_foreach add=psp_add del=psp_del min=psp_min max=psp_max mid=psp_mid cos=psp_cos sin=psp_sin")) {
        fprintf(stderr, "[lua error] %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    /* the prelude's RNG in C (api_port.c): same sequence; required with float Lua numbers, whose 24-bit mantissa
       cannot hold its 32-bit state */
#if defined(LUA_NUMBER_FLOAT)
    int native_rng = 1;
#else
    int native_rng = srcpatch && !nofast;
#endif
    if (native_rng && luaL_dostring(L, "srand=psp_srand rnd=psp_rnd irnd=psp_irnd init_rng=psp_init_rng")) {
        fprintf(stderr, "[lua error] %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    /* final engine chunk (system.md 1.2.6) */
    if (luaL_dostring(L, "init_rng() init_rng=nil _S={} _O={} for k,v in pairs(_G) do "
                         "if sub(k,1,3)=='_o_' then _O[sub(k,4)]=v _G[k]=nil else _S[k]=v end end")) {
        host_err("[lua error] final chunk: %s", lua_tostring(L, -1));
        return -1;
    }
    lua_newtable(L);
    for (int i = 0; i < argc; i++) {
        if (i > 0 && i < nargs_start) continue;
        lua_pushstring(L, argv[i]);
        lua_rawseti(L, -2, i == 0 ? 0 : i - nargs_start + 1);
    }
    lua_setglobal(L, "EXE_ARGS");

    fprintf(stderr, "[perf] prelude done at %u ms\n", (unsigned)plat_ticks());
    lua_getglobal(L, "require");
    lua_pushstring(L, main_file);
    if (pcall_tb(L, 1, 0)) return -1;
    fprintf(stderr, "[perf] main chunk done at %u ms\n", (unsigned)plat_ticks());
    for (int i = 0; i < npatch; i++) if (run_patch_file(L, patches[i])) return -1;
    return 0;
}

int host_call_global(const char *fn)
{
    lua_getglobal(G_L, fn);
    if (!lua_isfunction(G_L, -1)) { lua_pop(G_L, 1); return 0; }
    if (pcall_tb(G_L, 0, 0)) return -1;
    /* system.md 1.3: then lib_call(name) runs _lib<name>.* (hdtext overlay, hoard autosave...) */
    lua_getglobal(G_L, "lib_call");
    if (!lua_isfunction(G_L, -1)) { lua_pop(G_L, 1); return 0; }
    lua_pushstring(G_L, fn);
    return pcall_tb(G_L, 1, 0) ? -1 : 0;
}

void host_shutdown(void)
{
    if (G_L) lua_close(G_L);
    G_L = NULL;
}
