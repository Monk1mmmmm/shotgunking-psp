/* PSP platform: 480x272 8888 framebuffer (double-buffered in VRAM), sceCtrl as one virtual PS4 pad,
 * 44.1 kHz stereo audio thread, saves under ms0:/PSP/SAVEDATA/<SAVE_DIR>. Button map: docs/api/input_audio.md 1.4. */
#include "plat.h"
#include "win.h"
#include "timing.h"
#include "input.h"
#include "audio.h"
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
        audio_mix(buf[k], AUD_SAMPLES);
        sceAudioOutputPannedBlocking(g_audch, PSP_AUDIO_VOLUME_MAX, PSP_AUDIO_VOLUME_MAX, buf[k]);
        k ^= 1;
    }
    return 0;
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
    scePowerSetClockFrequency(333, 333, 166);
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
void plat_delay(uint32_t ms) { sceKernelDelayThreadCB(ms * 1000); }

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
    if (!g_loading) return;
    uint32_t now = plat_ticks();
    if (g_load_last && now - g_load_last < 33) return;
    g_load_last = now;
    if (!g_gu) gu_init();
    sceGuStart(GU_DIRECT, g_list[g_li]);
    g_li ^= 1;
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
    sceGuSwapBuffers();
}

void plat_present(Window *w)
{
    g_loading = 0;   /* the game draws from now on */
    plat_init();
    if (!g_gu) gu_init();
    Surface *s = w->screen, *o = w->overlay;
    for (int i = 0; i < 256; i++) {
        uint32_t c = PAL_RGB[DISP_PAL[i]];   /* ARGB -> ABGR */
        g_clut[i] = 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff);
    }
    sceKernelDcacheWritebackRange(g_clut, sizeof g_clut);

    sceGuStart(GU_DIRECT, g_list[g_li]);
    g_li ^= 1;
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
    if (gpu) {
        W = tw; H = th; ox = (FB_W - W) / 2; oy = (FB_H - H) / 2;
        if (W < FB_W || H < FB_H) {   /* border in the window's background colour */
            uint32_t c = w->bgcol >= 0 ? g_clut[w->bgcol & 255] : 0xff000000u;
            sceGuClearColor(c);
            sceGuClear(GU_COLOR_BUFFER_BIT);
        }
        sceKernelDcacheWritebackRange(tp, (unsigned)(ts * th));
        sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
        sceGuClutLoad(256 / 8, g_clut);
        sceGuTexMode(GU_PSM_T8, 0, 0, 0);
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
            sceGuTexImage(0, pow2(ow), pow2(oh), os, op);
            sceGuTexFlush();
            blit(ow, oh, ox, oy, W, H);
            sceGuDisable(GU_ALPHA_TEST);
            sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
            sceGuClutLoad(256 / 8, g_clut);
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
    sceGuSwapBuffers();   /* shown from the next vblank; no wait */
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

/* Select alone (tap) = info (back + touchpad, one frame on release); Select held + L/R = page left/right */
static int g_sel_used, g_sel_prev;
void plat_poll(void)
{
    plat_init();
    SceCtrlData c;
    sceCtrlPeekBufferPositive(&c, 1);
    unsigned b = c.Buttons;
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
    if (sel) {
        if (b & PSP_CTRL_LTRIGGER) { p->btn[PB_LSHOULDER] = 1; g_sel_used = 1; }
        if (b & PSP_CTRL_RTRIGGER) { p->btn[PB_RSHOULDER] = 1; g_sel_used = 1; }
    } else {
        p->axis[PA_LTRIG] = (b & PSP_CTRL_LTRIGGER) ? 1.0f : 0.0f;
        p->axis[PA_RTRIG] = (b & PSP_CTRL_RTRIGGER) ? 1.0f : 0.0f;
        if (g_sel_prev && !g_sel_used) p->btn[PB_BACK] = p->btn[PB_TOUCHPAD] = 1;
        g_sel_used = 0;
    }
    g_sel_prev = sel;
    nub(c.Lx, &p->axis[PA_RLEFT], &p->axis[PA_RRIGHT]);
    nub(c.Ly, &p->axis[PA_RUP], &p->axis[PA_RDOWN]);
    static const struct { const char *n; int b; } bm[] = {
        {"a", PB_A}, {"b", PB_B}, {"x", PB_X}, {"y", PB_Y}, {"start", PB_START}, {"back", PB_BACK},
        {"touchpad", PB_TOUCHPAD}, {"lshoulder", PB_LSHOULDER}, {"rshoulder", PB_RSHOULDER}, {"up", PB_DUP},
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
    /* the user has no stderr on hardware: keep the error next to the EBOOT and show it */
    FILE *lf = fopen("error.txt", "w");
    if (lf) { fprintf(lf, "%s\n%s\n", msg, host_last_error); fclose(lf); }
    pspDebugScreenInit();
    pspDebugScreenSetXY(0, 1);
    pspDebugScreenPrintf("Shotgun King\n\n%s\n\n%.900s\n\nSaved to error.txt. Press X to exit.", msg, host_last_error);
    SceCtrlData c;
    for (int i = 0; i < 6000 && !g_quit; i++) {   /* ~100 s */
        sceCtrlPeekBufferPositive(&c, 1);
        if (c.Buttons & PSP_CTRL_CROSS) break;
        sceDisplayWaitVblankStart();
    }
    plat_shutdown();
}

uint64_t plat_ticks_us(void) { return sceKernelGetSystemTimeWide(); }
