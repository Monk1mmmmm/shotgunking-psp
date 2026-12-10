/* Desktop/PSP entry. --headless N runs N frames without a window. */
#include "host.h"
#include "win.h"
#include "plat.h"
#include "timing.h"
#include "input.h"
#include "audio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __PSP__
#include <pspkernel.h>
#include <sys/stat.h>
#include "vfs.h"
PSP_MODULE_INFO("ShotgunKing", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
PSP_HEAP_SIZE_KB(-1024);   /* all user RAM but 1 MB (threads, audio) */
#define PSP_SAVE_DIR "ms0:/PSP/SAVEDATA/SHOTGUNKING"
#endif

static int g_perf, prof_from = -1;

int main(int argc, char **argv)
{
#ifdef __PSP__
    /* EBOOT dir mirrors the repo layout (tools/package_psp.py): extracted/{data,exe_lua,builtin_fonts},
       runtime/lua/psp.lua and lang/; saves go to SAVEDATA */
    static char *psp_argv[] = {"sugar", "--psp", "--perf", "--root", PSP_SAVE_DIR, NULL};
    argc = 5; argv = psp_argv;
    mkdir("ms0:/PSP/SAVEDATA", 0777);
    mkdir(PSP_SAVE_DIR, 0777);
    mkdir(PSP_SAVE_DIR "/save", 0777);
    vfs_set_root_ro(".");
    WIN_PSP = GFX_HIRES = 1;
#endif
    int frames = plat_is_headless() ? 60 : -1, every = 0, first = 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--every") && i + 1 < argc) every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--first") && i + 1 < argc) first = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--zoom") && i + 1 < argc) plat_headless_zoom(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) plat_headless_wav(argv[++i]);
        else if (!strcmp(argv[i], "--psp")) WIN_PSP = GFX_HIRES = 1;          /* PSP: 2x buffer + runtime/lua/psp.lua */
        else if (!strcmp(argv[i], "--psp-view")) WIN_PSP = WIN_PSP_NEAREST = 1; /* 480x272 presentation only, no patch */
        else if (!strcmp(argv[i], "--mouse") && i + 1 < argc) plat_headless_mouse(argv[++i]);
        else if (!strcmp(argv[i], "--pad")) plat_headless_pad(1);
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) plat_headless_press(argv[++i]);
        else if (!strcmp(argv[i], "--perf")) g_perf = 1;
        else if (!strcmp(argv[i], "--luaprof") && i + 1 < argc) prof_from = atoi(argv[++i]);
    }
    plat_headless_config(dump, dump && !every ? 1 : every, first);
    #ifdef __PSP__
    audio_init(44100);
#else
    audio_init(48000);
#endif
    if (host_init(argc, argv)) { plat_fatal("boot failed (see stderr)"); return 1; }
    if (host_call_global("_init")) return 1;
    fprintf(stderr, "[perf] boot done at %u ms\n", (unsigned)plat_ticks());
    uint32_t pu = 0, pd = 0, pp = 0, pmax = 0;
    for (int f = 0; frames < 0 || f < frames; f++) {
        if (plat_should_quit()) break;
        if (f == prof_from) host_prof_start();
        uint32_t t0 = plat_ticks();
        plat_poll();
        input_frame_update();
        if (host_call_global("_update")) { plat_fatal("Lua error in _update (see stderr)"); return 1; }
        uint32_t t1 = plat_ticks();
        if (host_call_global("_draw")) { plat_fatal("Lua error in _draw (see stderr)"); return 1; }
        uint32_t t2 = plat_ticks();
        win_present();
        uint32_t t3 = plat_ticks();
        pu += t1 - t0; pd += t2 - t1; pp += t3 - t2;
        if (t3 - t0 > pmax) pmax = t3 - t0;
        if (g_perf && f % 300 == 299) {
            fprintf(stderr, "[perf] f%d avg ms: update %.1f draw %.1f present %.1f | worst %u | lua %d KB\n", f + 1,
                    pu / 300.0, pd / 300.0, pp / 300.0, (unsigned)pmax, lua_gc(G_L, LUA_GCCOUNT, 0));
            pu = pd = pp = pmax = 0;
        }
        time_turnover();
    }
    host_prof_report();
    host_shutdown();
    plat_shutdown();
    return 0;
}
