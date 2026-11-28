/* Desktop/PSP entry. --headless N runs N frames without a window. */
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    int frames = 60;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
    if (host_init(argc, argv)) { fprintf(stderr, "boot failed\n"); return 1; }
    if (host_call_global("_init")) return 1;
    for (int f = 0; f < frames; f++) {
        if (host_call_global("_update")) return 1;
        if (host_call_global("_draw")) return 1;
    }
    host_shutdown();
    return 0;
}
