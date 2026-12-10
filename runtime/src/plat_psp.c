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
#include <psprtc.h>
#include <pspdebug.h>
#include <pspgu.h>
#include <malloc.h>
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
void plat_headless_press(const char *spec) { (void)spec; }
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

void plat_present(Window *w)
{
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
    int gpu = s->hpx && s->hw <= FB_W && tex_ok(s->hpx, s->hw);
    if (gpu) {
        W = s->hw; H = s->hh; ox = (FB_W - W) / 2; oy = (FB_H - H) / 2;
        sceKernelDcacheWritebackRange(s->hpx, (unsigned)(s->hw * s->hh));
        sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
        sceGuClutLoad(256 / 8, g_clut);
        sceGuTexMode(GU_PSM_T8, 0, 0, 0);
        sceGuTexImage(0, pow2(W), pow2(H), s->hw, s->hpx);
        sceGuTexFlush();
        blit(W, H, ox, oy, W, H);
        if (o && tex_ok(o->px, o->w) && o->h <= 512) {   /* overlay: key colour transparent, scaled to the screen */
            for (int i = 0; i < 256; i++) g_oclut[i] = i == w->overlay_key ? 0 : g_clut[i];
            sceKernelDcacheWritebackRange(g_oclut, sizeof g_oclut);
            sceKernelDcacheWritebackRange(o->px, (unsigned)(o->w * o->h));
            sceGuEnable(GU_ALPHA_TEST);
            sceGuAlphaFunc(GU_GREATER, 0, 0xff);
            sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
            sceGuClutLoad(256 / 8, g_oclut);
            sceGuTexImage(0, pow2(o->w), pow2(o->h), o->w, o->px);
            sceGuTexFlush();
            blit(o->w, o->h, ox, oy, W, H);
            sceGuDisable(GU_ALPHA_TEST);
            sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
            sceGuClutLoad(256 / 8, g_clut);
            sceGuTexImage(0, pow2(W), pow2(H), s->hw, s->hpx);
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
    g_in.mouse_moved = 0;
    g_in.mouse_btn = 0;
}

void plat_fatal(const char *msg)
{
    plat_init();
    if (g_gu) { sceGuDisplay(GU_FALSE); sceGuTerm(); g_gu = 0; }
    fprintf(stderr, "error: %s\n", msg);
    pspDebugScreenInit();
    pspDebugScreenSetXY(0, 2);
    pspDebugScreenPrintf("Shotgun King\n\n%s\n\nPress X to exit.", msg);
    SceCtrlData c;
    for (int i = 0; i < 6000 && !g_quit; i++) {   /* ~100 s */
        sceCtrlPeekBufferPositive(&c, 1);
        if (c.Buttons & PSP_CTRL_CROSS) break;
        sceDisplayWaitVblankStart();
    }
    plat_shutdown();
}

uint64_t plat_ticks_us(void) { return sceKernelGetSystemTimeWide(); }
