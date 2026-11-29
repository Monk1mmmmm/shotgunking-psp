#ifndef PLAT_H
#define PLAT_H
void plat_headless_config(const char *dir, int every, int first);
void plat_headless_zoom(int z);
void plat_headless_pad(int connected);
void plat_headless_press(const char *spec);
void plat_poll(void);
#endif
