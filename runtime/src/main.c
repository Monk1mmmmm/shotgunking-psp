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

int main(int argc, char **argv)
{
    int frames = plat_is_headless() ? 60 : -1, every = 0, first = 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--every") && i + 1 < argc) every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--first") && i + 1 < argc) first = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--zoom") && i + 1 < argc) plat_headless_zoom(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) plat_headless_wav(argv[++i]);
        else if (!strcmp(argv[i], "--psp")) WIN_PSP = GFX_HIRES = 1;
        else if (!strcmp(argv[i], "--psp-lores")) WIN_PSP = 1;   /* PSP view, 320x180 scaled (no 1.5x sheets) */
        else if (!strcmp(argv[i], "--psp-nearest")) WIN_PSP = WIN_PSP_NEAREST = 1;
        else if (!strcmp(argv[i], "--mouse") && i + 1 < argc) plat_headless_mouse(argv[++i]);
        else if (!strcmp(argv[i], "--hires-dir") && i + 1 < argc) { extern const char *HIRES_DIR; HIRES_DIR = argv[++i]; }
        else if (!strcmp(argv[i], "--pad")) plat_headless_pad(1);
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) plat_headless_press(argv[++i]);
    }
    plat_headless_config(dump, dump && !every ? 1 : every, first);
    audio_init(48000);
    if (host_init(argc, argv)) { fprintf(stderr, "boot failed\n"); return 1; }
    if (host_call_global("_init")) return 1;
    for (int f = 0; frames < 0 || f < frames; f++) {
        if (plat_should_quit()) break;
        plat_poll();
        input_frame_update();
        if (host_call_global("_update")) return 1;
        if (host_call_global("_draw")) return 1;
        win_present();
        time_turnover();
    }
    host_shutdown();
    plat_shutdown();
    return 0;
}
