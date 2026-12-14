/* PSP platform: 480x272 8888 framebuffer (double-buffered in VRAM), sceCtrl as one virtual PS4 pad,
 * 44.1 kHz stereo audio thread, saves under ms0:/PSP/SAVEDATA/<SAVE_DIR>. Button map: docs/api/input_audio.md 1.4. */
#include "plat.h"
#include "hwprof.h"
#include "win.h"
#include "timing.h"
#include "input.h"
#include "audio.h"
#include "music_at3.h"
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspaudio.h>
#include <psppower.h>
#include <pspsdk.h>
#include <math.h>
#include <psprtc.h>
#include <pspdebug.h>
#include <pspgu.h>
#include <malloc.h>
#include "host.h"
#include "gfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- unused headless options ---- */
void plat_headless_config(const char *dir, int every, int first) { (void)dir; (void)every; (void)first; }
void plat_headless_zoom(int z) { (void)z; }
void plat_headless_wav(const char *path) { (void)path; }
void plat_headless_pad(int connected) { (void)connected; }
void plat_headless_mouse(const char *spec) { (void)spec; }
/* test hook (args.txt: --press "frame:button:len,..."): scripted presses added to the real pad, so the
   emulator can be driven without input. Buttons as in plat_headless.c; frames count plat_poll() calls. */
typedef struct { int frame, len; char what[16]; } Press;
static Press g_press[128];
static int g_npress, g_pollf;
void plat_headless_press(const char *spec)
{
    char buf[2048];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *t = strtok(buf, ","); t && g_npress < 128; t = strtok(NULL, ",")) {
        Press p = {0, 1, ""};
        if (sscanf(t, "%d:%15[^:]:%d", &p.frame, p.what, &p.len) >= 2) g_press[g_npress++] = p;
    }
}
int plat_is_headless(void) { return 0; }

static volatile int g_quit;
int plat_should_quit(void) { return g_quit; }

/* ---- HOME button exit ---- */
static int exit_cb(int a, int b, void *c) { (void)a; (void)b; (void)c; g_quit = 1; return 0; }
static int cb_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int id = sceKernelCreateCallback("exit", exit_cb, NULL);
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}

/* ---- audio thread ---- */
#define AUD_SAMPLES 1024
static int g_audch = -1;
static volatile int g_audrun;
static int audio_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    pspSdkDisableFPUExceptions();   /* per thread: see plat_init */
    static int16_t buf[2][AUD_SAMPLES * 2] __attribute__((aligned(64)));
    int k = 0;
    while (g_audrun) {
        uint64_t m0 = sceKernelGetSystemTimeWide();
        at3_service();   /* ATRAC3 music: decode ahead on the Media Engine, outside the audio lock */
        uint64_t m1 = sceKernelGetSystemTimeWide();
        g_prof_mix = 1;
        audio_mix(buf[k], AUD_SAMPLES);
        g_prof_mix = 0;
        { extern unsigned g_amix_us; g_amix_us += (unsigned)(sceKernelGetSystemTimeWide() - m1); }
        (void)m0;
        sceAudioOutputPannedBlocking(g_audch, PSP_AUDIO_VOLUME_MAX, PSP_AUDIO_VOLUME_MAX, buf[k]);
        k ^= 1;
    }
    return 0;
}

/* CPU clock (untested on real hardware). Auto: raise to 333/333/166 only when the clock we start at is lower, so a
   clock that a CFW or plugin set higher is never lowered. args.txt "clock=keep" leaves it alone; "clock=222|266|300|333"
   sets that value with bus = CPU/2. Before/after values go to the log (args.txt --log FILE), so a hardware log shows
   whether ARK's own clock setting overrides ours. */
static const char *g_clock_opt;
static int g_clock_logged;
void plat_psp_clock_opt(const char *v) { g_clock_opt = v; }
static void clock_setup(void)
{
    int cpu0 = scePowerGetCpuClockFrequencyInt(), bus0 = scePowerGetBusClockFrequencyInt();
    fprintf(stderr, "[clock] at start: cpu %d MHz, bus %d MHz (option: %s)\n", cpu0, bus0, g_clock_opt ? g_clock_opt : "auto");
    g_clock_logged = cpu0;
    int want = 333;
    if (g_clock_opt && !strcmp(g_clock_opt, "keep")) {
        fprintf(stderr, "[clock] clock=keep: left alone\n");
        return;
    }
    if (g_clock_opt) {
        int v = atoi(g_clock_opt);
        if (v == 222 || v == 266 || v == 300 || v == 333) want = v;
        else {
            fprintf(stderr, "[clock] unknown clock=%s (use keep, 222, 266, 300 or 333): using auto\n", g_clock_opt);
            g_clock_opt = NULL;
        }
    }
    if (!g_clock_opt && cpu0 >= want - 2) {   /* some firmwares read 333 back as 332 */
        fprintf(stderr, "[clock] already %d MHz (>= %d): left alone\n", cpu0, want);
        return;
    }
    int r = scePowerSetClockFrequency(want, want, want / 2);
    int cpu1 = scePowerGetCpuClockFrequencyInt(), bus1 = scePowerGetBusClockFrequencyInt();
    fprintf(stderr, "[clock] set %d/%d/%d -> result 0x%08x; now cpu %d MHz, bus %d MHz%s\n", want, want, want / 2, (unsigned)r,
            cpu1, bus1, cpu1 < want - 2 || cpu1 > want + 2 ? " (NOT what we asked: something else controls the clock)" : "");
    g_clock_logged = cpu1;
}
/* --perf reports: log the clock again whenever it differs from the last logged value (a plugin changing it later) */
void plat_psp_clock_check(void)
{
    int cpu = scePowerGetCpuClockFrequencyInt();
    if (cpu != g_clock_logged) {
        fprintf(stderr, "[clock] changed: cpu %d MHz, bus %d MHz (was %d)\n", cpu, scePowerGetBusClockFrequencyInt(), g_clock_logged);
        g_clock_logged = cpu;
    }
}

static int g_inited;
static void plat_init(void)
{
    if (g_inited) return;
    g_inited = 1;
    /* The PSP FPU traps on invalid / divide-by-zero / overflow float ops by default: on hardware the game freezes
       and the console powers off (PPSSPP doesn't emulate the trap). Desktop C semantics instead: inf / NaN. */
    pspSdkDisableFPUExceptions();
    int th = sceKernelCreateThread("cb", cb_thread, 0x11, 0x1000, PSP_THREAD_ATTR_USER, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    clock_setup();   /* before the audio thread starts */
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    g_audch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, AUD_SAMPLES, PSP_AUDIO_FORMAT_STEREO);
    if (g_audch >= 0) {
        g_audrun = 1;
        /* higher priority than the game thread (0x20) so mixing never starves */
        int at = sceKernelCreateThread("audio", audio_thread, 0x12, 0x10000, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, NULL);
        if (at >= 0) sceKernelStartThread(at, 0, NULL);
    } else fprintf(stderr, "[psp] no audio channel\n");
    g_in.keys = NULL;
    g_in.nkeys = 0;
    g_in.pad.connected = 1;
    g_in.pad.type = "PS4";
}

void plat_shutdown(void)
{
    g_audrun = 0;
    sceKernelDelayThread(50000);
    if (g_audch >= 0) sceAudioChRelease(g_audch);
    sceKernelExitGame();
}

uint32_t plat_ticks(void) { plat_init(); return (uint32_t)(sceKernelGetSystemTimeWide() / 1000); }
void plat_delay(uint32_t ms) { g_prof_wait++; sceKernelDelayThreadCB(ms * 1000); g_prof_wait--; }

/* ---- video: the GE draws the 8-bit 2x screen buffer as a CLUT texture (no CPU colour conversion) ----
 * VRAM: two 512x272 8888 colour buffers. Frames are swapped at the next vblank without waiting for it. */
#define FB_STRIDE 512
#define FB_W 480
#define FB_H 272
static unsigned int __attribute__((aligned(64))) g_list[2][8192];
static uint32_t __attribute__((aligned(64))) g_clut[256], g_oclut[256];
static int g_gu, g_li;
static uint8_t *g_rgb;            /* fallback path (screen without 2x buffer): RGB888 compose */
static uint32_t *g_rgba;          /* ... converted to a 512-wide 8888 texture */

typedef struct { uint16_t u, v; int16_t x, y, z; } TVert;
static int g_open;      /* a GE renderer frame list is open (see gpu_open) */
static void *g_fb;      /* current draw (back) buffer, VRAM-relative */

static void gu_init(void)
{
    g_gu = 1;
    sceGuInit();
    sceGuStart(GU_DIRECT, g_list[0]);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, FB_STRIDE);
    sceGuDispBuffer(FB_W, FB_H, (void *)(FB_STRIDE * FB_H * 4), FB_STRIDE);
    sceGuOffset(2048 - FB_W / 2, 2048 - FB_H / 2);
    sceGuViewport(2048, 2048, FB_W, FB_H);
    sceGuScissor(0, 0, FB_W, FB_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuShadeModel(GU_FLAT);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

/* texture (src w x h) stretched to (dx,dy,dw,dh), drawn in 32-px source strips for the texture cache */
static void blit(int w, int h, int dx, int dy, int dw, int dh)
{
    for (int sx = 0; sx < w; sx += 32) {
        int sw = w - sx < 32 ? w - sx : 32;
        TVert *v = sceGuGetMemory(2 * sizeof(TVert));
        v[0].u = (uint16_t)sx; v[0].v = 0;
        v[0].x = (int16_t)(dx + sx * dw / w); v[0].y = (int16_t)dy; v[0].z = 0;
        v[1].u = (uint16_t)(sx + sw); v[1].v = (uint16_t)h;
        v[1].x = (int16_t)(dx + (sx + sw) * dw / w); v[1].y = (int16_t)(dy + dh); v[1].z = 0;
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
    }
}

static int tex_ok(const uint8_t *p, int stride) { return !((uintptr_t)p & 15) && !(stride & 15) && stride <= 512; }

static int pow2(int v) { int p = 1; while (p < v) p <<= 1; return p; }

/* ---- boot loading screen: from the moment the data is readable until the game's first frame, the five white
   pieces of YOUR gfx.png (pawn..queen, row y 432) hop in a wave on the game's background colour (palette
   colour 1), bottom right. Driven by plat_loading_tick() from file reads (the load is single-threaded). */
#include "img.h"
static int g_loading;
static uint32_t g_load_t0, g_load_last, g_load_bg;
static uint32_t __attribute__((aligned(64))) g_load_tex[16 * 128];   /* 128x16 8888: 5 pieces */
void plat_loading(int on)
{
    if (!on) { g_loading = 0; return; }
    if (g_load_bg) goto armed;   /* re-armed later in the boot (after the publisher logo): pieces already cut */
    int w, h;
    uint8_t *img = img_load_rgba("assets/gfx/gfx.png", &w, &h);
    if (!img || w < 80 || h < 448) { free(img); return; }
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 128; x++) {
            uint32_t c = 0;
            if (x < 80) {
                const uint8_t *p = img + ((size_t)(432 + y) * w + x) * 4;
                c = (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];   /* RGBA -> ABGR */
            }
            g_load_tex[y * 128 + x] = c;
        }
    free(img);
    uint32_t pal[4];
    uint32_t bg = img_unique_colors("assets/gfx/gfx.png", pal, 4) >= 2 ? pal[1] : 0;   /* ARGB */
    g_load_bg = 0xff000000u | (bg & 0xff) << 16 | (bg & 0xff00) | (bg >> 16 & 0xff);
    sceKernelDcacheWritebackRange(g_load_tex, sizeof g_load_tex);
armed:
    g_loading = 1;
    g_load_t0 = plat_ticks();
    g_load_last = 0;
    plat_loading_tick();
}
void plat_loading_tick(void)
{
    if (!g_loading || g_open) return;
    uint32_t now = plat_ticks();
    if (g_load_last && now - g_load_last < 33) return;
    g_load_last = now;
    if (!g_gu) gu_init();
    sceGuStart(GU_DIRECT, g_list[g_li]);
    g_li ^= 1;
    sceGuDrawBufferList(GU_PSM_8888, g_fb, FB_STRIDE);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuClearColor(g_load_bg);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexImage(0, 128, 16, 128, g_load_tex);
    sceGuTexFlush();
    float ph = (now - g_load_t0) / 700.0f;   /* one wave every 0.7 s */
    for (int i = 0; i < 5; i++) {
        float k = ph - i * 0.12f;
        k -= (int)k;
        int hop = k < 0.3f ? (int)(sinf(k / 0.3f * 3.14159265f) * 8) * 2 : 0;   /* 2x pixels */
        TVert *v = sceGuGetMemory(2 * sizeof(TVert));
        int x = FB_W - 16 - (5 - i) * 34, y = FB_H - 16 - 32 - hop;
        v[0].u = (uint16_t)(i * 16); v[0].v = 0; v[0].x = (int16_t)x; v[0].y = (int16_t)y; v[0].z = 0;
        v[1].u = (uint16_t)(i * 16 + 16); v[1].v = 16; v[1].x = (int16_t)(x + 32); v[1].y = (int16_t)(y + 32); v[1].z = 0;
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
    }
    sceGuDisable(GU_BLEND);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
    sceGuFinish();
    sceGuSync(0, 0);
    g_fb = sceGuSwapBuffers();
}

/* ---- GE renderer: the game's 2x screen buffer is a 512x272 8888 buffer in VRAM holding the palette index in
   red. Sprite runs are T8 textures of the surfaces' own pixels through a CLUT built from the draw state
   (sfillp colour -> palt -> drawpal; alpha 0 = transparent), fills are flat quads, both batched and merged
   (consecutive rows of a sprite become one quad). The software code still decides every pixel (clipping,
   rotation, patterns): the GE only puts them in place. Reads (pget, blend tables) wait for the GE and use VRAM
   directly. At present the buffer is drawn as a T32 texture through the display CLUT. */
#define IDX_OFF (FB_STRIDE * FB_H * 4 * 2)
#define GLIST_WORDS (64 * 1024)
static unsigned int __attribute__((aligned(64))) g_glist[GLIST_WORDS];
static int g_gpu_on = 1, g_mode;          /* mode: 0 none, 1 textured (T8 + CLUT), 2 flat, 3 fill pattern (8888) */
static uint32_t g_frame = 1, g_clutv;
static int g_clut_ok;
static int g_pat_ok;                       /* the loaded pattern texture is g_pat_key's */
static uint32_t g_pat_key[3];
static const void *g_tptr;
static int g_ttw, g_tth, g_tstride;
typedef struct { uint32_t c; int16_t x, y, z, pad; } CVert;
#define MAXQ 1024
static TVert g_tv[2 * MAXQ];
static CVert g_cv[2 * MAXQ];
static int g_nq;
static uint32_t g_listgen = 1;   /* bumped per GE list: Surface.glist marks the surfaces it textures from */
static int g_rot_used;   /* rotated-sprite texture arena (gpu_rot): free again once the GE has run the list */
void plat_gpu(int on) { g_gpu_on = on; }
/* --shots f1,f2,...: write the 2x screen's palette indices of those presented frames to shot_<f>.raw (480x272),
   to compare the GE and software renderers frame for frame */
static int g_shots[32], g_nshots, g_presents;
void plat_shots(const char *spec)
{
    char buf[512];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *t = strtok(buf, ","); t && g_nshots < 32; t = strtok(NULL, ",")) g_shots[g_nshots++] = atoi(t);
}
static void shot_frame(Surface *s)
{
    g_presents++;
    for (int i = 0; i < g_nshots; i++) {
        if (g_shots[i] != g_presents || !s->hpx || s->hw > FB_W || s->hh > FB_H) continue;
        static uint8_t row[FB_W];
        char nm[32];
        snprintf(nm, sizeof nm, "shot_%d.raw", g_presents);
        FILE *f = fopen(nm, "wb");
        if (!f) return;
        for (int y = 0; y < s->hh; y++) {
            for (int x = 0; x < s->hw; x++)
                row[x] = s->gpu ? (uint8_t)((uint32_t *)(0x44000000u + IDX_OFF))[y * FB_STRIDE + x] : s->hpx[y * s->hw + x];
            fwrite(row, 1, (size_t)s->hw, f);
        }
        fclose(f);
    }
}
static uint32_t *vram_idx(void) { return (uint32_t *)(0x44000000u + IDX_OFF); }

static void gpu_batch_flush(void)
{
    if (!g_nq) return;
    if (g_mode == 1 || g_mode == 3) {
        TVert *v = sceGuGetMemory(2 * g_nq * sizeof(TVert));
        memcpy(v, g_tv, 2 * g_nq * sizeof(TVert));
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2 * g_nq, 0, v);
    } else {
        CVert *v = sceGuGetMemory(2 * g_nq * sizeof(CVert));
        memcpy(v, g_cv, 2 * g_nq * sizeof(CVert));
        sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2 * g_nq, 0, v);
    }
    g_nq = 0;
    if (sceGuCheckList() > (int)(sizeof g_glist) - 64 * 1024) {   /* list nearly full: run it, carry on */
        sceGuFinish();
        sceGuSync(0, 0);
        g_open = 0;
        g_rot_used = 0;
    }
}
static void gpu_open(void)
{
    if (g_open) return;
    if (!g_gu) gu_init();
    sceGuStart(GU_DIRECT, g_glist);
    sceGuDrawBufferList(GU_PSM_8888, (void *)IDX_OFF, FB_STRIDE);
    sceGuScissor(0, 0, FB_W, FB_H);
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_DITHER);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuAlphaFunc(GU_GREATER, 0, 0xff);
    sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
    g_open = 1; g_mode = 0; g_clut_ok = 0; g_tptr = NULL; g_nq = 0; g_pat_ok = 0;
    g_listgen++;
}
static unsigned g_gwaits, g_gwait_us;   /* --perf: CPU waits for the GE (the emulator does not time the GE) */
void plat_gpu_stats(unsigned *waits, unsigned *us) { *waits = g_gwaits; *us = g_gwait_us; g_gwaits = g_gwait_us = 0; }
static void gpu_sync(void)
{
    if (!g_open) return;
    gpu_batch_flush();
    if (!g_open) { g_rot_used = 0; return; }
    sceGuFinish();
    uint64_t t0 = sceKernelGetSystemTimeWide();
    g_prof_wait++;
    sceGuSync(0, 0);
    g_prof_wait--;
    g_gwaits++; g_gwait_us += (unsigned)(sceKernelGetSystemTimeWide() - t0);
    g_open = 0;
    g_rot_used = 0;
}
static void gpu_mode(int m)
{
    gpu_open();
    if (g_mode == m) return;
    gpu_batch_flush();
    gpu_open();
    if (m == 3 || g_mode == 3) {   /* the pattern texture is 8888: texture state is re-set on the way in and out */
        sceGuTexMode(m == 3 ? GU_PSM_8888 : GU_PSM_T8, 0, 0, 0);
        if (m != 3) sceGuTexWrap(GU_CLAMP, GU_CLAMP);
        g_tptr = NULL; g_pat_ok = 0;
    }
    if (m == 1 || m == 3) { sceGuEnable(GU_TEXTURE_2D); sceGuEnable(GU_ALPHA_TEST); }
    else { sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_ALPHA_TEST); }
    g_mode = m;
}
void gpu_target_changed(Surface *s)
{
    /* CPU draws elsewhere now: wait for the GE only if its pending work textures from that surface (the HD text
       overlay is drawn into for every lprint: a wait each time stalled the CPU ~8 times a frame) */
    if (s != ST->target && g_open && s && s->glist == g_listgen) gpu_sync();
    if (s && !s->gpu) s->gwb = 0;                 /* its pixels change: write them back before the next use */
}
void gpu_dirty(Surface *s)
{
    if (g_open && s->gwb) gpu_sync();
    s->gwb = 0;
}
void gpu_clear(int c)
{
    gpu_mode(2);
    gpu_batch_flush();
    gpu_open();
    sceGuClearColor(0xff000000u | (uint32_t)c);
    sceGuClear(GU_COLOR_BUFFER_BIT);
}
int gpu_get(int x, int y)
{
    gpu_sync();
    return (int)(vram_idx()[y * FB_STRIDE + x] & 0xff);
}
void gpu_set(int x, int y, int c)
{
    gpu_sync();
    vram_idx()[y * FB_STRIDE + x] = 0xff000000u | (uint32_t)c;
}
void gpu_fill(int x0, int y0, int x1, int y1, int c)
{
    if (x0 >= FB_W || y0 >= FB_H) return;
    if (x1 > FB_W) x1 = FB_W;
    if (y1 > FB_H) y1 = FB_H;
    uint32_t col = 0xff000000u | (uint32_t)c;
    if (!g_open && (x1 - x0) * (y1 - y0) <= 16) {
        /* the GE is idle (a pget just waited for it): a pixel or two straight into VRAM, so the next pget needs no
           wait (the aiming dots alternate pget and pset) */
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) vram_idx()[y * FB_STRIDE + x] = col;
        return;
    }
    gpu_mode(2);
    if (g_nq) {   /* merge with the previous quad: same colour, continues it down or right */
        CVert *a = &g_cv[2 * g_nq - 2], *b = a + 1;
        if (a->c == col && a->x == x0 && b->x == x1 && b->y == y0) { b->y = (int16_t)y1; return; }
        if (a->c == col && a->y == y0 && b->y == y1 && b->x == x0) { b->x = (int16_t)x1; return; }
    }
    if (g_nq == MAXQ) gpu_batch_flush();
    gpu_mode(2);
    CVert *a = &g_cv[2 * g_nq], *b = a + 1;
    a->c = b->c = col;
    a->x = (int16_t)x0; a->y = (int16_t)y0; a->z = 0;
    b->x = (int16_t)x1; b->y = (int16_t)y1; b->z = 0;
    g_nq++;
}
/* fill pattern span (fillp, identity blend, 2x buffer): buffer px (x0,y0)-(x1,y1) as one textured quad. The
   texture is the 4x4 pattern at 2x (8x8 texels, colour = palette index, alpha 0 = the pattern's transparent bits),
   repeated over the buffer with u,v = buffer coordinates, so texel (u,v) is game pixel (u/2, v/2)'s pattern bit,
   exactly what gfx_plot picks. Replaces one 2x2 quad per pixel. */
void gpu_pattern(int x0, int y0, int x1, int y1, unsigned pat, int c1, int c2, int two)
{
    if (x0 >= FB_W || y0 >= FB_H) return;
    if (x1 > FB_W) x1 = FB_W;
    if (y1 > FB_H) y1 = FB_H;
    gpu_mode(3);
    uint32_t key0 = pat & 0xffff, key1 = (uint32_t)(c1 & 0xff) | (uint32_t)(c2 & 0xff) << 8, key2 = (uint32_t)two;
    if (!g_pat_ok || g_pat_key[0] != key0 || g_pat_key[1] != key1 || g_pat_key[2] != key2) {
        gpu_batch_flush();
        gpu_open();
        uint32_t *t = sceGuGetMemory(8 * 8 * 4 + 64);
        t = (uint32_t *)(((uintptr_t)t + 63) & ~(uintptr_t)63);
        for (int v = 0; v < 8; v++)
            for (int u = 0; u < 8; u++) {
                int bit = (pat >> ((((v >> 1) & 3) << 2) | ((u >> 1) & 3))) & 1;
                t[v * 8 + u] = bit ? (two ? 0xff000000u | (uint32_t)(c2 & 0xff) : 0) : 0xff000000u | (uint32_t)(c1 & 0xff);
            }
        sceGuTexImage(0, 8, 8, 8, t);
        sceGuTexWrap(GU_REPEAT, GU_REPEAT);
        sceGuTexFlush();
        g_pat_key[0] = key0; g_pat_key[1] = key1; g_pat_key[2] = key2; g_pat_ok = 1;
    }
    if (g_nq) {   /* the same span continued on the next row(s): extend the previous quad */
        TVert *a = &g_tv[2 * g_nq - 2], *b = a + 1;
        if (a->x == x0 && b->x == x1 && b->y == y0) { b->y = (int16_t)y1; b->v = (uint16_t)y1; return; }
    }
    if (g_nq == MAXQ) gpu_batch_flush();
    gpu_mode(3);
    TVert *a = &g_tv[2 * g_nq], *b = a + 1;
    a->u = (uint16_t)x0; a->v = (uint16_t)y0; a->x = (int16_t)x0; a->y = (int16_t)y0; a->z = 0;
    b->u = (uint16_t)x1; b->v = (uint16_t)y1; b->x = (int16_t)x1; b->y = (int16_t)y1; b->z = 0;
    g_nq++;
}
/* the texture for source column range [ua, ub) of row sy of surface sh: sets it when it changed */
static int gpu_tex(Surface *sh, int ua, int ub, int sy, int *ox, int *oy)
{
    const uint8_t *data = sh->px;
    int stride = sh->w;
    if ((sh->w & 15) || ((uintptr_t)sh->px & 15)) {   /* odd width: a 16-aligned copy */
        int tw = (sh->w + 15) & ~15;
        if (!sh->gtex || sh->gtw != tw) { free(sh->gtex); sh->gtex = memalign(64, (size_t)tw * sh->h); sh->gtw = tw; sh->gwb = 0; }
        if (!sh->gtex) return 0;
        if (!sh->gwb)
            for (int y = 0; y < sh->h; y++) memcpy(sh->gtex + (size_t)y * tw, sh->px + (size_t)y * sh->w, (size_t)sh->w);
        data = sh->gtex; stride = tw;
    }
    sh->glist = g_listgen;
    if (!sh->gwb) {   /* CPU wrote its pixels (load, drawn into, sset): write them back once */
        sceKernelDcacheWritebackRange((void *)data, (unsigned)(stride * sh->h));
        sh->gwb = 1;
    }
    int bx = ub > 512 ? ua & ~15 : 0, by = sy >= 512 ? sy & ~7 : 0;
    const uint8_t *p = data + (size_t)by * stride + bx;
    int tw = stride - bx > 512 ? 512 : pow2(stride - bx), th = sh->h - by > 512 ? 512 : pow2(sh->h - by);
    if (tw > 512) tw = 512;
    if (p != g_tptr || tw != g_ttw || th != g_tth || stride != g_tstride) {
        gpu_batch_flush();
        gpu_open();
        sceGuTexImage(0, tw, th, stride, p);
        sceGuTexFlush();
        g_tptr = p; g_ttw = tw; g_tth = th; g_tstride = stride;
    }
    *ox = bx; *oy = by;
    return 1;
}
/* textured quad: source texels [u0,u1) x [v0,v1) of sh (u0 > u1 / v0 > v1: mirrored), to buffer px (x0,y0)-(x1,y1) */
static void gpu_quad(Surface *sh, int u0, int v0, int u1, int v1, int x0, int y0, int x1, int y1)
{
    if (x0 >= FB_W || y0 >= FB_H) return;
    gpu_mode(1);
    int ox, oy;
    if (!gpu_tex(sh, u0 < u1 ? u0 : u1, u0 < u1 ? u1 : u0, v0 < v1 ? v0 : v1, &ox, &oy)) return;
    if (!g_clut_ok || g_clutv != ST->pal_ver) {   /* CLUT of the draw state: loaded only when it differs */
        static uint32_t cur[256], last[256];
        int n = (PAL_N + 7) & ~7;
        if (n < 16) n = 16;
        if (n > 256) n = 256;
        for (int i = 0; i < n; i++) {
            uint8_t e = (uint8_t)ST->sfillp[i];
            cur[i] = ST->palt[e] ? 0 : 0xff000000u | ST->drawpal[e];
        }
        if (!g_clut_ok || memcmp(cur, last, (size_t)n * 4)) {
            gpu_batch_flush();
            gpu_open();
            uint32_t *c = sceGuGetMemory((unsigned)n * 4 + 64);
            c = (uint32_t *)(((uintptr_t)c + 63) & ~(uintptr_t)63);
            memcpy(c, cur, (size_t)n * 4);
            memcpy(last, cur, (size_t)n * 4);
            sceGuClutLoad(n / 8, c);
            g_clut_ok = 1;
        }
        g_clutv = ST->pal_ver;
    }
    u0 -= ox; u1 -= ox; v0 -= oy; v1 -= oy;
    if (g_nq) {   /* the next row(s) of the same sprite: extend the previous quad */
        TVert *a = &g_tv[2 * g_nq - 2], *b = a + 1;
        int h = y1 - y0;
        if (a->u == u0 && b->u == u1 && a->x == x0 && b->x == x1 && b->y == y0) {
            if (v1 > v0 && b->v > a->v && v0 == b->v) { b->v = (uint16_t)v1; b->y = (int16_t)y1; return; }   /* down */
            if (v1 == v0 + 1 && b->v == a->v + 1 && v0 == a->v - 1 && b->y - a->y == h) {                   /* up */
                a->v = (uint16_t)(a->v + 1); b->v = (uint16_t)v0; b->y = (int16_t)y1; return;
            }
            if (v1 == v0 + 1 && b->v < a->v && v0 == b->v - 1) { b->v = (uint16_t)v0; b->y = (int16_t)y1; return; }
        }
    }
    if (g_nq == MAXQ) gpu_batch_flush();
    gpu_mode(1);
    TVert *a = &g_tv[2 * g_nq], *b = a + 1;
    a->u = (uint16_t)u0; a->v = (uint16_t)v0; a->x = (int16_t)x0; a->y = (int16_t)y0; a->z = 0;
    b->u = (uint16_t)u1; b->v = (uint16_t)v1; b->x = (int16_t)x1; b->y = (int16_t)y1; b->z = 0;
    g_nq++;
}
void gpu_run(const uint8_t *src, int step, int n, int bx, int by, int scale)
{
    Surface *sh = ST->sheet;
    if (!sh || n <= 0) return;
    size_t off = (size_t)(src - sh->px);
    int sy = (int)(off / (unsigned)sh->w), sx = (int)(off % (unsigned)sh->w);
    gpu_quad(sh, step > 0 ? sx : sx + 1, sy, step > 0 ? sx + n : sx + 1 - n, sy + 1, bx, by, bx + n * scale, by + scale);
}
/* a whole clipped sprite rectangle (spr / sspr unscaled): source (sx,sy) w x h, to target px (tx,ty) */
int gpu_rect(int sx, int sy, int w, int h, int fx, int fy, int tx, int ty)
{
    Surface *sh = ST->sheet, *T = ST->target;
    if (!sh || !T->gpu || ST->sfillp_npat || !ST->blend_identity) return 0;
    if (sx < 0 || sy < 0 || sx + w > sh->w || sy + h > sh->h || w <= 0 || h <= 0) return 0;
    int x0 = HX(tx), y0 = HY(ty), x1 = HX(tx + w), y1 = HY(ty + h);
    if (x0 < 0 || y0 < 0 || x1 > T->hw || y1 > T->hh) return 0;
    gpu_quad(sh, fx ? sx + w : sx, fy ? sy + h : sy, fx ? sx : sx + w, fy ? sy : sy + h, x0, y0, x1, y1);
    return 1;
}
/* rotated sprite (surf.c rotated_blit): w x h texels at target (x0,y0), mask = texel present. Copied to an arena
   the GE reads when it runs the list; one textured quad per run of present texels per row (rows of the same run
   merge in gpu_quad). The CLUT is the draw state's, as for any sprite. */
static uint8_t __attribute__((aligned(64))) g_rot_arena[192 * 1024];
int gpu_rot(const uint8_t *buf, const uint8_t *mask, int w, int h, int x0, int y0)
{
    Surface *T = ST->target;
    if (!T->gpu || ST->sfillp_npat || !ST->blend_identity || w <= 0 || h <= 0) return 0;
    if (HX(x0) < 0 || HY(y0) < 0 || HX(x0 + w) > T->hw || HY(y0 + h) > T->hh) return 0;
    int stride = (w + 15) & ~15, th = 1;
    while (th < h) th <<= 1;
    int need = (stride * th + 63) & ~63;   /* the texture is read as a power-of-two height */
    if (need > (int)sizeof g_rot_arena) return 0;
    if (g_rot_used + need > (int)sizeof g_rot_arena) gpu_sync();
    uint8_t *p = g_rot_arena + g_rot_used;
    g_rot_used += need;
    for (int y = 0; y < h; y++) memcpy(p + y * stride, buf + y * w, (size_t)w);
    Surface tx;
    memset(&tx, 0, sizeof tx);
    tx.w = stride; tx.h = h; tx.px = p;
    for (int y = 0; y < h; y++) {
        const uint8_t *m = mask + y * w;
        for (int a = 0; a < w;) {
            if (!m[a]) { a++; continue; }
            int b = a;
            while (b < w && m[b]) b++;
            gpu_quad(&tx, a, y, b, y + 1, HX(x0 + a), HY(y0 + y), HX(x0 + b), HY(y0 + y + 1));
            a = b;
        }
    }
    return 1;
}
/* screen surface <-> GE: switch on while the 2x buffer fits the display; content carried over */
static void gpu_attach(Surface *s)
{
    int want = g_gpu_on && s->hpx && s->hw <= FB_W && s->hh <= FB_H;
    if (want == s->gpu) return;
    fprintf(stderr, "[gpu] screen %dx%d (2x %dx%d): GE renderer %s\n", s->w, s->h, s->hw, s->hh, want ? "on" : "off");
    gpu_sync();
    uint32_t *v = vram_idx();
    for (int y = 0; y < s->hh; y++)
        for (int x = 0; x < s->hw; x++) {
            if (want) v[y * FB_STRIDE + x] = 0xff000000u | s->hpx[y * s->hw + x];
            else s->hpx[y * s->hw + x] = (uint8_t)v[y * FB_STRIDE + x];
        }
    s->gpu = want;
}

void plat_present(Window *w)
{
    g_loading = 0;   /* the game draws from now on */
    plat_init();
    if (!g_gu) gu_init();
    Surface *s = w->screen, *o = w->overlay;
    if (s->gpu) gpu_sync();
    shot_frame(s);
    for (int i = 0; i < 256; i++) {
        uint32_t c = PAL_RGB[DISP_PAL[i]];   /* ARGB -> ABGR */
        g_clut[i] = 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff);
    }
    sceKernelDcacheWritebackRange(g_clut, sizeof g_clut);

    sceGuStart(GU_DIRECT, g_list[g_li]);
    g_li ^= 1;
    sceGuDrawBufferList(GU_PSM_8888, g_fb, FB_STRIDE);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuClearColor(0xff000000);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);

    int W = 0, H = 0, ox = 0, oy = 0;
    /* the 2x buffer (board screen) or a native screen that fits (intro 480x272): 1:1, centred.
       A 2x buffer larger than the display (320x180 screens): its panned 480x272 window, copied out */
    static uint8_t *pan, *opan;
    uint8_t *tp = s->hpx ? s->hpx : s->px, *op = o ? o->px : NULL;
    int tw = s->hpx ? s->hw : s->w, th = s->hpx ? s->hh : s->h, ts = tw;
    int ow = o ? o->w : 0, oh = o ? o->h : 0, os = ow;
    if (s->hpx && (tw > FB_W || th > FB_H)) {
        if (!pan) { pan = memalign(64, 512 * FB_H); opan = memalign(64, 512 * FB_H); }
        if (pan && opan) {
            win_pan_window(pan, o ? opan : NULL);
            tp = pan; tw = FB_W; th = FB_H; ts = 512;
            if (o) { op = opan; ow = FB_W; oh = FB_H; os = 512; }
        }
    }
    int gpu = tw <= FB_W && th <= FB_H && tex_ok(tp, ts);
    int tpsm = GU_PSM_T8;
    if (s->gpu) {   /* GE renderer: the index buffer in VRAM is the texture (index in red) */
        tp = (uint8_t *)sceGeEdramGetAddr() + IDX_OFF; ts = FB_STRIDE; tw = s->hw; th = s->hh; tpsm = GU_PSM_T32; gpu = 1;
    }
    if (gpu) {
        W = tw; H = th; ox = (FB_W - W) / 2; oy = (FB_H - H) / 2;
        if (W < FB_W || H < FB_H) {   /* border in the window's background colour */
            uint32_t c = w->bgcol >= 0 ? g_clut[w->bgcol & 255] : 0xff000000u;
            sceGuClearColor(c);
            sceGuClear(GU_COLOR_BUFFER_BIT);
        }
        if (!s->gpu) sceKernelDcacheWritebackRange(tp, (unsigned)(ts * th));
        sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
        sceGuClutLoad(256 / 8, g_clut);
        sceGuTexMode(tpsm, 0, 0, 0);
        sceGuTexImage(0, pow2(W), pow2(H), ts, tp);
        sceGuTexFlush();
        blit(W, H, ox, oy, W, H);
        if (o && tex_ok(op, os) && oh <= 512) {   /* overlay: key colour transparent, scaled to the screen */
            for (int i = 0; i < 256; i++) g_oclut[i] = i == w->overlay_key ? 0 : g_clut[i];
            sceKernelDcacheWritebackRange(g_oclut, sizeof g_oclut);
            sceKernelDcacheWritebackRange(op, (unsigned)(os * oh));
            sceGuEnable(GU_ALPHA_TEST);
            sceGuAlphaFunc(GU_GREATER, 0, 0xff);
            sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
            sceGuClutLoad(256 / 8, g_oclut);
            sceGuTexMode(GU_PSM_T8, 0, 0, 0);
            sceGuTexImage(0, pow2(ow), pow2(oh), os, op);
            sceGuTexFlush();
            blit(ow, oh, ox, oy, W, H);
            sceGuDisable(GU_ALPHA_TEST);
            sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
            sceGuClutLoad(256 / 8, g_clut);
            sceGuTexMode(tpsm, 0, 0, 0);
            sceGuTexImage(0, pow2(W), pow2(H), ts, tp);
            sceGuTexFlush();
        }
        if (w->flash > 0) {   /* brighten: dst + src * flash */
            int f = (int)(w->flash * 255);
            if (f > 255) f = 255;
            unsigned fix = (unsigned)(f | f << 8 | f << 16);
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, fix, 0xffffff);
            blit(W, H, ox, oy, W, H);
            sceGuDisable(GU_BLEND);
        }
    } else {   /* CPU compose fallback */
        win_compose_size(&W, &H);
        if (W > FB_W) W = FB_W;
        if (H > FB_H) H = FB_H;
        if (!g_rgb) { g_rgb = malloc(FB_W * FB_H * 3); g_rgba = memalign(64, FB_STRIDE * FB_H * 4); }
        win_compose_rgb_at(g_rgb, W, H);
        for (int y = 0; y < H; y++) {
            const uint8_t *sp = g_rgb + (size_t)y * W * 3;
            uint32_t *d = g_rgba + (size_t)y * FB_STRIDE;
            for (int x = 0; x < W; x++, sp += 3) d[x] = 0xff000000u | (uint32_t)sp[2] << 16 | (uint32_t)sp[1] << 8 | sp[0];
        }
        sceKernelDcacheWritebackRange(g_rgba, FB_STRIDE * FB_H * 4);
        sceGuTexMode(GU_PSM_8888, 0, 0, 0);
        sceGuTexImage(0, 512, 512, FB_STRIDE, g_rgba);
        sceGuTexFlush();
        blit(W, H, (FB_W - W) / 2, (FB_H - H) / 2, W, H);
    }
    sceGuFinish();
    sceGuSync(0, 0);
    g_fb = sceGuSwapBuffers();   /* shown from the next vblank; no wait */
    g_frame++;
    gpu_attach(s);
}

/* ---- input ---- */
int plat_key_from_name(const char *name) { (void)name; return -1; }

/* analog nub 0..255 (center ~128) -> two half-axes 0..1 with a deadzone */
static void nub(unsigned char v, float *neg, float *pos)
{
    float f = ((int)v - 128) / 127.0f, dz = 0.25f;
    if (f > 1) f = 1;
    if (f < -1) f = -1;
    float a = f < 0 ? -f : f;
    a = a < dz ? 0 : (a - dz) / (1 - dz);
    *neg = f < 0 ? a : 0;
    *pos = f > 0 ? a : 0;
}

/* Select alone (tap) = info (back + touchpad, one frame on release); Select held + L/R = L1/R1 (wands/souls,
   pages), Select held + Square = L3 (danger display) */
static int g_sel_used, g_sel_prev;
/* souls on a tap of L (psp.lua says when the soul menu can open: g_soulkey_ok, via psp_soulkey()).
   L stays "unsafe" (hold): it turns on at once when nothing could open (no souls, a menu...), else after
   SOUL_TAP_US held or as soon as another button goes down with it. A tap (released earlier, alone) toggles the
   menu: R1 ("rightPage", the game's hold-to-pick) is held for the game until X (pick) is released, O, L again,
   or the menu can no longer be open. */
int g_soulkey_ok;
#define SOUL_TAP_US 250000
void plat_poll(void)
{
    plat_init();
    SceCtrlData c;
    sceCtrlPeekBufferPositive(&c, 1);
    unsigned b = c.Buttons;
    {   /* --press psp_NAME = a raw PSP button (goes through the mapping below, unlike the game names) */
        static const struct { const char *n; unsigned m; } rm[] = {
            {"psp_l", PSP_CTRL_LTRIGGER}, {"psp_r", PSP_CTRL_RTRIGGER}, {"psp_cross", PSP_CTRL_CROSS},
            {"psp_circle", PSP_CTRL_CIRCLE}, {"psp_square", PSP_CTRL_SQUARE}, {"psp_triangle", PSP_CTRL_TRIANGLE},
            {"psp_select", PSP_CTRL_SELECT}, {"psp_up", PSP_CTRL_UP}, {"psp_down", PSP_CTRL_DOWN},
            {"psp_left", PSP_CTRL_LEFT}, {"psp_right", PSP_CTRL_RIGHT}, {NULL, 0}};
        for (int i = 0; i < g_npress; i++) {
            if (g_pollf < g_press[i].frame || g_pollf >= g_press[i].frame + g_press[i].len) continue;
            for (int k = 0; rm[k].n; k++) if (!strcmp(rm[k].n, g_press[i].what)) b |= rm[k].m;
        }
    }
    PadState *p = &g_in.pad;
    memset(p->btn, 0, sizeof p->btn);
    memset(p->axis, 0, sizeof p->axis);
    p->connected = 1;
    p->type = "PS4";
    int sel = (b & PSP_CTRL_SELECT) != 0;
    p->btn[PB_A] = (b & PSP_CTRL_CROSS) != 0;
    p->btn[PB_B] = (b & PSP_CTRL_CIRCLE) != 0;
    p->btn[PB_X] = (b & PSP_CTRL_SQUARE) != 0;
    p->btn[PB_Y] = (b & PSP_CTRL_TRIANGLE) != 0;
    p->btn[PB_START] = (b & PSP_CTRL_START) != 0;
    p->btn[PB_DUP] = (b & PSP_CTRL_UP) != 0;
    p->btn[PB_DDOWN] = (b & PSP_CTRL_DOWN) != 0;
    p->btn[PB_DLEFT] = (b & PSP_CTRL_LEFT) != 0;
    p->btn[PB_DRIGHT] = (b & PSP_CTRL_RIGHT) != 0;
    /* a trigger pressed with Select held stays the shoulder button (L1/R1) until it is released, whatever
       Select does meanwhile (souls: hold Select+R, aim, release R) */
    static int lat_l, lat_r, prev_lt, prev_rt;
    int lt = (b & PSP_CTRL_LTRIGGER) != 0, rt = (b & PSP_CTRL_RTRIGGER) != 0;
    if (!lt) lat_l = 0;
    if (!rt) lat_r = 0;
    if (sel && lt && !prev_lt) { lat_l = 1; g_sel_used = 1; }   /* only a fresh press: a held trigger stays a trigger */
    if (sel && rt && !prev_rt) { lat_r = 1; g_sel_used = 1; }
    prev_lt = lt; prev_rt = rt;
    /* Select+Square = L3 (the danger display toggle), the same way */
    static int lat_sq, prev_sq;
    int sq = p->btn[PB_X];
    if (!sq) lat_sq = 0;
    if (sel && sq && !prev_sq) { lat_sq = 1; g_sel_used = 1; }
    prev_sq = sq;
    if (lat_sq) { p->btn[PB_X] = 0; p->btn[PB_LSTICKB] = 1; }
    /* L alone: unsafe (hold) or the soul menu (tap) */
    static int l_on, l_unsafe, soul_open, soul_x;
    static uint64_t l_t0;
    unsigned others = b & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE | PSP_CTRL_SQUARE | PSP_CTRL_TRIANGLE | PSP_CTRL_RTRIGGER |
                           PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT | PSP_CTRL_START);
    int lfree = lt && !lat_l;
    if (lfree && !l_on) { l_on = 1; l_unsafe = !g_soulkey_ok || others; l_t0 = sceKernelGetSystemTimeWide(); }
    if (lfree && !l_unsafe && (others || sceKernelGetSystemTimeWide() - l_t0 >= SOUL_TAP_US)) l_unsafe = 1;
    if (!lt && l_on) {
        l_on = 0;
        if (!l_unsafe && g_soulkey_ok) { soul_open = !soul_open; soul_x = 0; }
    }
    if (soul_open) {
        if (!g_soulkey_ok || p->btn[PB_B]) soul_open = 0;
        else if (p->btn[PB_A]) soul_x = 1;
        else if (soul_x) soul_open = 0;     /* X released: the pick is made, let R1 go as the game expects */
        if (p->btn[PB_B] && !soul_open) p->btn[PB_B] = 0;   /* O only closes the menu */
    }
    if (lat_l) p->btn[PB_LSHOULDER] = 1; else p->axis[PA_LTRIG] = (lfree && l_unsafe) ? 1.0f : 0.0f;
    if (lat_r || soul_open) p->btn[PB_RSHOULDER] = 1;
    if (!lat_r) p->axis[PA_RTRIG] = rt ? 1.0f : 0.0f;
    if (!sel) {
        if (g_sel_prev && !g_sel_used) p->btn[PB_BACK] = p->btn[PB_TOUCHPAD] = 1;
        g_sel_used = 0;
    }
    g_sel_prev = sel;
    nub(c.Lx, &p->axis[PA_RLEFT], &p->axis[PA_RRIGHT]);
    nub(c.Ly, &p->axis[PA_RUP], &p->axis[PA_RDOWN]);
    static const struct { const char *n; int b; } bm[] = {
        {"a", PB_A}, {"b", PB_B}, {"x", PB_X}, {"y", PB_Y}, {"start", PB_START}, {"back", PB_BACK},
        {"touchpad", PB_TOUCHPAD}, {"lshoulder", PB_LSHOULDER}, {"rshoulder", PB_RSHOULDER}, {"lstickb", PB_LSTICKB}, {"up", PB_DUP},
        {"down", PB_DDOWN}, {"left", PB_DLEFT}, {"right", PB_DRIGHT}, {NULL, 0}};
    static const struct { const char *n; int a; } am[] = {
        {"rx-", PA_RLEFT}, {"rx+", PA_RRIGHT}, {"ry-", PA_RUP}, {"ry+", PA_RDOWN}, {"ltrig", PA_LTRIG}, {"rtrig", PA_RTRIG}, {NULL, 0}};
    for (int i = 0; i < g_npress; i++) {
        if (g_pollf < g_press[i].frame || g_pollf >= g_press[i].frame + g_press[i].len) continue;
        for (int k = 0; bm[k].n; k++) if (!strcmp(bm[k].n, g_press[i].what)) p->btn[bm[k].b] = 1;
        for (int k = 0; am[k].n; k++) if (!strcmp(am[k].n, g_press[i].what)) p->axis[am[k].a] = 1;
    }
    g_pollf++;
    g_in.mouse_moved = 0;
    g_in.mouse_btn = 0;
}

void plat_fatal(const char *msg)
{
    plat_init();
    if (g_gu) { sceGuDisplay(GU_FALSE); sceGuTerm(); g_gu = 0; }
    fprintf(stderr, "error: %s\n", msg);
    fflush(stderr);   /* --log file: plat_shutdown exits without flushing */
    /* the user has no stderr on hardware: keep the error next to the EBOOT and show it */
    FILE *lf = fopen("error.txt", "w");
    if (lf) { fprintf(lf, "%s\n%s\n", msg, host_last_error); fclose(lf); }
    pspDebugScreenInit();
    pspDebugScreenSetXY(0, 1);
    pspDebugScreenPrintf("Shotgun King\n\n%s\n\n%.900s\n\nSaved to error.txt. Press X to exit.", msg, host_last_error);
    SceCtrlData c;
    int up = 0;   /* X is the confirm button: if it is still held from the press that led here, wait for its release
                     first, or the message closes before it can be read */
    for (int i = 0; i < 6000 && !g_quit; i++) {   /* ~100 s */
        sceCtrlPeekBufferPositive(&c, 1);
        if (!(c.Buttons & PSP_CTRL_CROSS)) up = 1;
        else if (up) break;
        sceDisplayWaitVblankStart();
    }
    plat_shutdown();
}

uint64_t plat_ticks_us(void) { return sceKernelGetSystemTimeWide(); }
