/* Desktop platform: SDL3 window (nearest, letterboxed), keyboard/mouse/gamepad, audio stream. */
#include "plat.h"
#include "win.h"
#include "timing.h"
#include "input.h"
#include "audio.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static int g_tw, g_th, g_quit, g_inited, g_win_screen_w;
static SDL_Gamepad *g_pad;
static SDL_AudioStream *g_aud;
#define SC_ANY SDL_SCANCODE_COUNT           /* "k:anypress" */
static unsigned char g_keys[SDL_SCANCODE_COUNT + 1];

static void audio_cb(void *ud, SDL_AudioStream *s, int additional, int total)
{
    static int16_t buf[4096 * 2];
    int frames = additional / 4;
    while (frames > 0) {
        int n = frames > 4096 ? 4096 : frames;
        audio_mix(buf, n);
        SDL_PutAudioStreamData(s, buf, n * 4);
        frames -= n;
    }
}

static void plat_init(void)
{
    if (g_inited) return;
    g_inited = 1;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "[sdl] init failed: %s\n", SDL_GetError());
        exit(1);
    }
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, audio_rate()};
    g_aud = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_cb, NULL);
    if (g_aud) SDL_ResumeAudioStreamDevice(g_aud);
    else fprintf(stderr, "[sdl] no audio: %s\n", SDL_GetError());
    g_in.keys = g_keys;
    g_in.nkeys = SC_ANY + 1;
}

/* ---- unused headless options ---- */
void plat_headless_config(const char *dir, int every, int first) { (void)dir; (void)every; (void)first; }
void plat_headless_zoom(int z) { (void)z; }
void plat_headless_wav(const char *path) { (void)path; }
void plat_headless_pad(int connected) { (void)connected; }
void plat_headless_mouse(const char *spec) { (void)spec; }
void plat_headless_press(const char *spec) { (void)spec; }
int plat_is_headless(void) { return 0; }
int plat_should_quit(void) { return g_quit; }

void plat_shutdown(void)
{
    if (g_aud) SDL_DestroyAudioStream(g_aud);
    if (g_pad) SDL_CloseGamepad(g_pad);
    if (g_tex) SDL_DestroyTexture(g_tex);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    SDL_Quit();
}

uint32_t plat_ticks(void) { plat_init(); return (uint32_t)SDL_GetTicks(); }
void plat_delay(uint32_t ms) { SDL_Delay(ms); }

/* ---- video ---- */
void plat_present(Window *w)
{
    plat_init();
    Surface *s = w->screen;
    g_win_screen_w = s->w;
    if (!g_win) {
        int sc = w->scale > 0 ? (int)w->scale : 3;
        if (sc < 3) sc = 3;
        int ww = WIN_PSP ? 960 : s->w * sc, wh = WIN_PSP ? 544 : s->h * sc;
        if (!SDL_CreateWindowAndRenderer(w->name[0] ? w->name : "Sugar", ww, wh, SDL_WINDOW_RESIZABLE, &g_win, &g_ren)) {
            fprintf(stderr, "[sdl] window failed: %s\n", SDL_GetError());
            exit(1);
        }
        SDL_SetRenderVSync(g_ren, 0);
    }
    int W, H;
    win_compose_size(&W, &H);
    if (!g_tex || g_tw != W || g_th != H) {
        if (g_tex) SDL_DestroyTexture(g_tex);
        g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, W, H);
        SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_NEAREST);
        if (WIN_PSP) SDL_SetRenderLogicalPresentation(g_ren, W, H, SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
        else SDL_SetRenderLogicalPresentation(g_ren, s->w, s->h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        g_tw = W; g_th = H;
    }
    SDL_SetWindowTitle(g_win, w->name);
    void *pix; int pitch;
    if (SDL_LockTexture(g_tex, NULL, &pix, &pitch)) {
        uint8_t *rgb = malloc((size_t)W * H * 3);
        win_compose_rgb_at(rgb, W, H);
        for (int y = 0; y < H; y++) memcpy((uint8_t *)pix + (size_t)y * pitch, rgb + (size_t)y * W * 3, (size_t)W * 3);
        free(rgb);
        SDL_UnlockTexture(g_tex);
    }
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_RenderTexture(g_ren, g_tex, NULL, NULL);
    SDL_RenderPresent(g_ren);
}

/* ---- input ---- */
int plat_key_from_name(const char *name)
{
    static const struct { const char *s, *sdl; } alias[] = {
        {"lshift", "Left Shift"}, {"rshift", "Right Shift"}, {"lalt", "Left Alt"}, {"ralt", "Right Alt"},
        {"lctrl", "Left Ctrl"}, {"rctrl", "Right Ctrl"}, {"kp_plus", "Keypad +"}, {"kp_minus", "Keypad -"},
        {"pageup", "PageUp"}, {"pagedown", "PageDown"}, {"enter", "Return"}, {"esc", "Escape"}, {NULL, NULL}};
    if (!strcmp(name, "anypress")) return SC_ANY;
    for (int i = 0; alias[i].s; i++) if (!strcmp(alias[i].s, name)) name = alias[i].sdl;
    SDL_Scancode sc = SDL_GetScancodeFromName(name);
    return sc == SDL_SCANCODE_UNKNOWN ? -1 : (int)sc;
}

static const char *pad_type(SDL_Gamepad *p)
{
    switch (SDL_GetGamepadType(p)) {
    case SDL_GAMEPAD_TYPE_PS3: return "PS3";
    case SDL_GAMEPAD_TYPE_PS4: return "PS4";
    case SDL_GAMEPAD_TYPE_PS5: return "PS5";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "SwitchPro";
    case SDL_GAMEPAD_TYPE_XBOX360: return "Xbox360";
    default: return "XboxOne";
    }
}

static float axisf(SDL_GamepadAxis a, int neg)
{
    float v = SDL_GetGamepadAxis(g_pad, a) / 32767.0f;
    if (neg) v = -v;
    return v > 0 ? (v > 1 ? 1 : v) : 0;
}

void plat_poll(void)
{
    plat_init();
    SDL_Event e;
    int moved = 0;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: g_quit = 1; break;
        case SDL_EVENT_MOUSE_MOTION: moved = 1; break;
        case SDL_EVENT_KEY_DOWN:
            if (e.key.scancode == SDL_SCANCODE_F2 && !e.key.repeat && WIN_PSP) {
                WIN_PSP_NEAREST = !WIN_PSP_NEAREST;
                fprintf(stderr, "[psp] scaler: %s\n", WIN_PSP_NEAREST ? "nearest" : "sharp-bilinear");
            }
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (!g_pad) g_pad = SDL_OpenGamepad(e.gdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (g_pad && SDL_GetGamepadID(g_pad) == e.gdevice.which) { SDL_CloseGamepad(g_pad); g_pad = NULL; }
            break;
        default: break;
        }
    }
    int n;
    const bool *ks = SDL_GetKeyboardState(&n);
    int any = 0;
    for (int i = 0; i < n && i < SC_ANY; i++) { g_keys[i] = ks[i]; any |= ks[i]; }
    g_keys[SC_ANY] = (unsigned char)any;

    float mx, my;
    SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);
    if (g_ren) SDL_RenderCoordinatesFromWindow(g_ren, mx, my, &mx, &my);
    if (WIN_PSP && g_win && g_win_screen_w) {   /* PSP view coords -> game pixels */
        mx = mx * g_win_screen_w / 480.0f;
        my = (my - 1) * g_win_screen_w / 480.0f;
    }
    g_in.mouse_x = mx; g_in.mouse_y = my;
    g_in.mouse_moved = moved;
    g_in.mouse_btn = ((mb & SDL_BUTTON_LMASK) ? 1 : 0) | ((mb & SDL_BUTTON_RMASK) ? 2 : 0) | ((mb & SDL_BUTTON_MMASK) ? 4 : 0);

    PadState *p = &g_in.pad;
    memset(p->btn, 0, sizeof p->btn);
    memset(p->axis, 0, sizeof p->axis);
    p->connected = g_pad != NULL;
    if (!g_pad) return;
    p->type = pad_type(g_pad);
    static const SDL_GamepadButton bm[PB_COUNT] = {
        SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
        SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
        SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
        SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
        SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_TOUCHPAD};
    for (int i = 0; i < PB_COUNT; i++) p->btn[i] = SDL_GetGamepadButton(g_pad, bm[i]);
    p->axis[PA_LLEFT] = axisf(SDL_GAMEPAD_AXIS_LEFTX, 1);
    p->axis[PA_LRIGHT] = axisf(SDL_GAMEPAD_AXIS_LEFTX, 0);
    p->axis[PA_LUP] = axisf(SDL_GAMEPAD_AXIS_LEFTY, 1);
    p->axis[PA_LDOWN] = axisf(SDL_GAMEPAD_AXIS_LEFTY, 0);
    p->axis[PA_RLEFT] = axisf(SDL_GAMEPAD_AXIS_RIGHTX, 1);
    p->axis[PA_RRIGHT] = axisf(SDL_GAMEPAD_AXIS_RIGHTX, 0);
    p->axis[PA_RUP] = axisf(SDL_GAMEPAD_AXIS_RIGHTY, 1);
    p->axis[PA_RDOWN] = axisf(SDL_GAMEPAD_AXIS_RIGHTY, 0);
    p->axis[PA_LTRIG] = axisf(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
    p->axis[PA_RTRIG] = axisf(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
}

void plat_fatal(const char *msg)
{
    fprintf(stderr, "error: %s\n", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Shotgun King", msg, NULL);
}

uint64_t plat_ticks_us(void) { return SDL_GetTicksNS() / 1000; }

void plat_loading(int on) { (void)on; }
void plat_loading_tick(void) {}
void plat_gpu(int on) { (void)on; }
void plat_gpu_stats(unsigned *waits, unsigned *us) { *waits = *us = 0; }
void plat_shots(const char *spec) { (void)spec; }
