/* Lua host: state, Sugar prelude, API registration, game callbacks. */
#ifndef HOST_H
#define HOST_H
#include "lua.h"
#include "lauxlib.h"

extern lua_State *G_L;

int  host_init(int argc, char **argv);  /* create state, register API, run prelude + main file */
int  host_call_global(const char *fn);  /* call _init/_update/_draw if defined; 0 ok, -1 error */
void host_shutdown(void);
void host_prof_start(void);
void host_prof_frame(int f);   /* Lua sampling profiler (--luaprof) */
void host_prof_report(void);
extern int g_apitime;          /* --apitime: time every native */
void host_api_report(int frames);

/* registration helper for API modules: overrides stubs */
void host_register(const luaL_Reg *fns);
int host_rec_active(void);   /* HUD draw-call recording on (natives that bypass recorded calls must not run) */

/* modules */
void api_misc_register(lua_State *L);
void api_fs_register(lua_State *L);
void api_gfx_register(lua_State *L);
void api_spr_register(lua_State *L);
void api_time_register(lua_State *L);
void api_input_register(lua_State *L);
void api_text_register(lua_State *L);
void api_audio_register(lua_State *L);
void api_port_register(lua_State *L);
extern char host_last_error[1024];
extern int g_trace, g_trace_left;
void host_trace(const char *fmt, ...);   /* --trace breadcrumbs (trace.txt), see host.c */
void host_trace_arm(const char *what);   /* last Lua error + traceback, for the fatal screen */

#endif
