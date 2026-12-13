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
#include <malloc.h>
#include <pspsysmem.h>
#include <sys/stat.h>
#include "vfs.h"
PSP_MODULE_INFO("ShotgunKing", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
PSP_HEAP_SIZE_KB(-1);             /* negative: all free user RAM but the threshold below (cglue ignores the value) */
PSP_HEAP_THRESHOLD_SIZE_KB(2048);  /* kept out of the heap for the kernel (threads, I/O, audio); default is 512 KB */
#define PSP_SAVE_DIR "ms0:/PSP/SAVEDATA/SHOTGUNKING"
#endif

static int g_memlog, g_perf, g_slowms = 40, prof_from = -1, g_skip, g_nskip, gc_pause, gc_stepmul;

int main(int argc, char **argv)
{
#ifdef __PSP__
    fprintf(stderr, "[perf] start: kernel free %d KB\n", (int)(sceKernelTotalFreeMemSize() >> 10));
    /* EBOOT dir mirrors the repo layout (tools/package_psp.py): extracted/{data,exe_lua,builtin_fonts},
       runtime/lua/psp.lua and lang/; saves go to SAVEDATA */
    /* optional args.txt next to the EBOOT: extra command-line options (testing: --apitime, --frameskip 0 ...) */
    static char *psp_argv[32] = {"sugar", "--psp", "--perf", "--frameskip", "2", "--root", PSP_SAVE_DIR,
                                 "--bccache", PSP_SAVE_DIR "/luac"};
    argc = 9;
    static char extra[8192];
    FILE *af = fopen("args.txt", "r");
    if (af) {
        size_t n = fread(extra, 1, sizeof extra - 1, af);
        fclose(af);
        extra[n] = 0;
        for (char *t = strtok(extra, " \t\r\n"); t && argc < 31; t = strtok(NULL, " \t\r\n")) psp_argv[argc++] = t;
    }
    argv = psp_argv;
    mkdir("ms0:/PSP/SAVEDATA", 0777);
    mkdir(PSP_SAVE_DIR, 0777);
    mkdir(PSP_SAVE_DIR "/save", 0777);
    vfs_set_root_ro(".");
    WIN_PSP = GFX_HIRES = 1;
#else
    vfs_set_root_ro("game");   /* desktop: the user's own lang/ lives in game/ */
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
        else if (!strcmp(argv[i], "--memlog") && i + 1 < argc) g_memlog = atoi(argv[++i]);   /* live Lua KB after a full GC every N frames (leak check) */
        else if (!strcmp(argv[i], "--slowms") && i + 1 < argc) g_slowms = atoi(argv[++i]);   /* slow update/draw lines from N ms */
        else if (!strcmp(argv[i], "--spike") && i + 1 < argc) { extern int g_spike_thr; g_spike_thr = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--hudevery") && i + 1 < argc) { extern int g_hud_every; g_hud_every = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--spiketop") && i + 1 < argc) { extern int g_spike_top; g_spike_top = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--virtclock")) { extern int g_virtclock; g_virtclock = 1; }
        else if (!strcmp(argv[i], "--nogpu")) plat_gpu(0);
        else if (!strcmp(argv[i], "--gpu")) plat_gpu(1);
        else if (!strcmp(argv[i], "--shots") && i + 1 < argc) plat_shots(argv[++i]);
        else if (!strcmp(argv[i], "--fixedseed")) { extern int g_fixed_epoch; g_fixed_epoch = 1; }
        else if (!strcmp(argv[i], "--apitime")) g_apitime = 1;
        else if (!strcmp(argv[i], "--gcpause") && i + 1 < argc) gc_pause = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--gcstepmul") && i + 1 < argc) gc_stepmul = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frameskip") && i + 1 < argc) g_skip = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--luaprof") && i + 1 < argc) prof_from = atoi(argv[++i]);
    }
    plat_headless_config(dump, dump && !every ? 1 : every, first);
    #ifdef __PSP__
    audio_init(44100);
#else
    audio_init(48000);
#endif
    if (host_init(argc, argv)) { plat_fatal("boot failed (see stderr)"); return 1; }
    fprintf(stderr, "[perf] host_init done at %u ms\n", (unsigned)plat_ticks());
#ifdef __PSP__
    fprintf(stderr, "[perf] kernel free %d KB (max block %d KB)\n", (int)(sceKernelTotalFreeMemSize() >> 10), (int)(sceKernelMaxFreeMemSize() >> 10));
#endif
    if (prof_from == 0) host_prof_start();   /* --luaprof 0: include _init */
    if (host_call_global("_init")) return 1;
    fprintf(stderr, "[perf] boot done at %u ms\n", (unsigned)plat_ticks());
#ifdef __PSP__
    /* Lua's default (collect at 2x live) let the heap reach the arena's end on the board, and a failed allocation
       then ran an emergency full collection: a ~75 ms freeze every few seconds. Collect sooner, in steadier steps. */
    if (!gc_pause) gc_pause = 140;
    if (!gc_stepmul) gc_stepmul = 300;
#endif
    if (gc_pause) lua_gc(G_L, LUA_GCSETPAUSE, gc_pause);
    if (gc_stepmul) lua_gc(G_L, LUA_GCSETSTEPMUL, gc_stepmul);
    uint32_t pu = 0, pd = 0, pp = 0, pmax = 0, umax = 0;
    int ndraw = 0, next_rep = 299, last_rep = 0;
    /* frameskip (PSP): the game logic is frame-based at fpslimit (60), so when a frame runs late the next
       _draw is skipped (up to g_skip in a row) to keep the game at full speed; input is polled per update */
    int skipped = 0;
    double due = plat_ticks();
    for (int f = 0; frames < 0 || f < frames; f++) {
        if (plat_should_quit()) break;
        if (f == prof_from && f) host_prof_start();
        uint32_t t0 = plat_ticks();
        host_prof_frame(f);
        if (g_trace_left > 0) { host_trace("f%d update", f); g_trace_left--; }
        plat_poll();
        input_frame_update();
        int ukb0 = g_perf ? lua_gc(G_L, LUA_GCCOUNT, 0) : 0;
        if (host_call_global("_update")) { plat_fatal("Lua error in _update (see stderr)"); return 1; }
        uint32_t t1 = plat_ticks();
        if (g_perf && t1 - t0 > (uint32_t)g_slowms) fprintf(stderr, "[perf] slow update f%d: %u ms, lua %d -> %d KB\n", f, (unsigned)(t1 - t0), ukb0, lua_gc(G_L, LUA_GCCOUNT, 0));
        if (t1 - t0 > umax) umax = t1 - t0;
        uint32_t lim = time_limit_ms();
        due += lim;
        if (lim && g_skip && skipped < g_skip && t1 > due + 2) {
            skipped++; g_nskip++;
            pu += t1 - t0;
            time_turnover();
            due = time_next_ms();   /* one clock: the limiter's (it slept to it, or is behind it) */
            continue;
        }
        if (t1 > due + 50) { due = t1; time_resync(t1 - lim); }   /* hopelessly behind: resync, don't burst */
        skipped = 0;
        if (g_trace_left > 0) host_trace("f%d draw", f);
        int kb0 = g_perf ? lua_gc(G_L, LUA_GCCOUNT, 0) : 0;
        { extern unsigned g_draw_seq; g_draw_seq++; }
        if (host_call_global("_draw")) { plat_fatal("Lua error in _draw (see stderr)"); return 1; }
        uint32_t t2 = plat_ticks();
        if (g_perf && t2 - t1 > (uint32_t)g_slowms) fprintf(stderr, "[perf] slow draw f%d: %u ms, lua %d -> %d KB\n", f, (unsigned)(t2 - t1), kb0, lua_gc(G_L, LUA_GCCOUNT, 0));
        if (g_trace_left > 0) host_trace("f%d present", f);
        win_present();
        uint32_t t3 = plat_ticks();
        pu += t1 - t0; pd += t2 - t1; pp += t3 - t2; ndraw++;
        if (t3 - t0 > pmax) pmax = t3 - t0;
        if (g_perf && f >= next_rep) {
            next_rep += 300;
            fprintf(stderr, "[perf] f%d avg ms: update %.1f draw %.1f present %.1f | drawn %d/%d | worst %u (update %u) | lua %d KB\n",
                    f + 1, pu / (double)(f + 1 - last_rep), pd / (double)(ndraw ? ndraw : 1), pp / (double)(ndraw ? ndraw : 1), ndraw, f + 1 - last_rep,
                    (unsigned)pmax, (unsigned)umax, lua_gc(G_L, LUA_GCCOUNT, 0));
            host_api_report(f + 1 - last_rep);
#ifdef __PSP__
            struct mallinfo mi = mallinfo();
            fprintf(stderr, "[perf] heap in use %.1f MB (arena %.1f MB), kernel free %.1f MB\n", mi.uordblks / 1048576.0,
                    mi.arena / 1048576.0, sceKernelTotalFreeMemSize() / 1048576.0);
#endif
            pu = pd = pp = pmax = umax = 0; ndraw = 0; last_rep = f + 1;
        }
        if (g_memlog && f % g_memlog == g_memlog - 1) {
            uint32_t g0 = plat_ticks();
            lua_gc(G_L, LUA_GCCOLLECT, 0);
            fprintf(stderr, "[mem] f%d live %d KB (full gc %u ms)\n", f + 1, lua_gc(G_L, LUA_GCCOUNT, 0), (unsigned)(plat_ticks() - g0));
        }
        time_turnover();
        if (lim) due = time_next_ms();   /* limiter slept to the frame boundary: same clock for 'due' */
    }
    host_prof_report();
    host_shutdown();
    plat_shutdown();
    return 0;
}
