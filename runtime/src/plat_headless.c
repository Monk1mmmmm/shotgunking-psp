/* Headless platform: no window; dumps composed frames to PNG when requested. */
#include "plat.h"
#include "win.h"
#include "pngout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_frame, g_dump_every, g_dump_first, g_zoom = 1;
void plat_headless_zoom(int z) { g_zoom = z < 1 ? 1 : z > 8 ? 8 : z; }
static const char *g_dump_dir;

void plat_headless_config(const char *dir, int every, int first) { g_dump_dir = dir; g_dump_every = every; g_dump_first = first; }

#include "audio.h"
static FILE *g_wav;
static uint32_t g_wav_frames;
static void wav_header(void)
{
    uint32_t rate = (uint32_t)audio_rate(), bytes = g_wav_frames * 4;
    uint8_t h[44] = "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\0\0\0\0\0\0\0\0\x04\0\x10\0data";
    uint32_t v[] = {36 + bytes, rate, rate * 4, bytes};
    int at[] = {4, 24, 28, 40};
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) h[at[i] + k] = (uint8_t)(v[i] >> (8 * k));
    fseek(g_wav, 0, SEEK_SET);
    fwrite(h, 1, 44, g_wav);
    fseek(g_wav, 0, SEEK_END);
}
void plat_headless_wav(const char *path) { g_wav = fopen(path, "wb"); if (g_wav) wav_header(); }
int plat_is_headless(void) { return 1; }
int plat_should_quit(void) { return 0; }
void plat_shutdown(void) { if (g_wav) { wav_header(); fclose(g_wav); g_wav = NULL; } }

void plat_present(Window *w)
{
    int f = g_frame++;
    if (g_wav) {
        static int16_t buf[48000 * 2];
        int n = audio_rate() / 60;
        audio_mix(buf, n);
        fwrite(buf, 4, (size_t)n, g_wav);
        g_wav_frames += (uint32_t)n;
    }
    if (!g_dump_dir || g_dump_every <= 0 || f < g_dump_first || (f - g_dump_first) % g_dump_every) return;
    int SW, SH;
    win_compose_size(&SW, &SH);
    uint8_t *rgb = malloc((size_t)SW * SH * 3);
    win_compose_rgb_at(rgb, SW, SH);
    char p[512];
    snprintf(p, sizeof p, "%s/frame_%05d.png", g_dump_dir, f);
    if (g_zoom > 1) {
        int Z = g_zoom, W = SW * Z, H = SH * Z;
        uint8_t *big = malloc((size_t)W * H * 3);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                memcpy(big + ((size_t)y * W + x) * 3, rgb + ((size_t)(y / Z) * SW + x / Z) * 3, 3);
        png_write_rgb(p, big, W, H);
        free(big);
    } else png_write_rgb(p, rgb, SW, SH);
    free(rgb);
}

/* virtual clock: delay advances time, so the frame limiter yields exactly 16 ms/frame */
#include "timing.h"
static uint32_t g_vticks = 1000;
uint32_t plat_ticks(void) { return g_vticks; }
void plat_delay(uint32_t ms) { g_vticks += ms; }

/* ---- input: no keyboard; optional scripted virtual pad ---- */
#include "input.h"
#include <string.h>
int plat_key_from_name(const char *name) { (void)name; return 0; }

/* script entries "frame:button[:len]" with button = a b x y start back lshoulder rshoulder up down left right
   or axis rx+ rx- ry+ ry- ltrig rtrig */
typedef struct { int frame, len; char what[16]; } Press;
static Press g_press[16384];
static int g_npress, g_poll_frame;

void plat_headless_pad(int connected) { g_in.pad.connected = connected; g_in.pad.type = "PS4"; }
void plat_headless_press(const char *spec)
{
    char *buf = strdup(spec);                  /* long fuzz scripts: no fixed cap on the spec */
    if (!buf) return;
    for (char *t = strtok(buf, ","); t && g_npress < 16384; t = strtok(NULL, ",")) {
        Press p = {0, 2, ""};
        if (sscanf(t, "%d:%15[^:]:%d", &p.frame, p.what, &p.len) >= 2) g_press[g_npress++] = p;
    }
    free(buf);
}

/* scripted mouse: "frame:x:y[:buttons]" (game pixels); holds until the next entry */
typedef struct { int frame, x, y, b; } MouseEv;
static MouseEv g_mouse[256];
static int g_nmouse;
void plat_headless_mouse(const char *spec)
{
    char buf[2048];
    snprintf(buf, sizeof buf, "%s", spec);
    char *sv = NULL;
    for (char *t = strtok_r(buf, ",", &sv); t && g_nmouse < 256; t = strtok_r(NULL, ",", &sv)) {
        MouseEv m = {0, 0, 0, 0};
        if (sscanf(t, "%d:%d:%d:%d", &m.frame, &m.x, &m.y, &m.b) >= 3) g_mouse[g_nmouse++] = m;
    }
}

void plat_poll(void)
{
    int f = g_poll_frame++;
    g_in.mouse_moved = 0;
    for (int i = 0; i < g_nmouse; i++) {
        if (g_mouse[i].frame == f) g_in.mouse_moved = 1;
        if (g_mouse[i].frame <= f) { g_in.mouse_x = (float)g_mouse[i].x; g_in.mouse_y = (float)g_mouse[i].y; g_in.mouse_btn = g_mouse[i].b; }
    }
    memset(g_in.pad.btn, 0, sizeof g_in.pad.btn);
    memset(g_in.pad.axis, 0, sizeof g_in.pad.axis);
    static const struct { const char *n; int b; } bm[] = {
        {"a", PB_A}, {"b", PB_B}, {"x", PB_X}, {"y", PB_Y}, {"start", PB_START}, {"back", PB_BACK},
        {"lshoulder", PB_LSHOULDER}, {"rshoulder", PB_RSHOULDER}, {"lstickb", PB_LSTICKB}, {"up", PB_DUP}, {"down", PB_DDOWN},
        {"left", PB_DLEFT}, {"right", PB_DRIGHT}, {"touchpad", PB_TOUCHPAD}, {NULL, 0}};
    static const struct { const char *n; int a; } am[] = {
        {"rx-", PA_RLEFT}, {"rx+", PA_RRIGHT}, {"ry-", PA_RUP}, {"ry+", PA_RDOWN}, {"ltrig", PA_LTRIG}, {"rtrig", PA_RTRIG}, {NULL, 0}};
    for (int i = 0; i < g_npress; i++) {
        if (f < g_press[i].frame || f >= g_press[i].frame + g_press[i].len) continue;
        for (int k = 0; bm[k].n; k++) if (!strcmp(bm[k].n, g_press[i].what)) g_in.pad.btn[bm[k].b] = 1;
        for (int k = 0; am[k].n; k++) if (!strcmp(am[k].n, g_press[i].what)) g_in.pad.axis[am[k].a] = 1;
    }
}

void plat_fatal(const char *msg) { fprintf(stderr, "error: %s\n", msg); }

#include <time.h>
uint64_t plat_ticks_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000; }

void plat_loading(int on) { (void)on; }
void plat_loading_tick(void) {}
void plat_gpu(int on) { (void)on; }
void plat_gpu_stats(unsigned *waits, unsigned *us) { *waits = *us = 0; }
void plat_shots(const char *spec) { (void)spec; }
