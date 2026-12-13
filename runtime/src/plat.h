#ifndef PLAT_H
#define PLAT_H
void plat_headless_config(const char *dir, int every, int first);
void plat_headless_zoom(int z);
void plat_headless_wav(const char *path);  /* mix audio 1/60 s per frame into a WAV */
void plat_shutdown(void);
int  plat_is_headless(void);
int  plat_should_quit(void);
void plat_headless_pad(int connected);
void plat_headless_mouse(const char *spec);
void plat_headless_press(const char *spec);
void plat_poll(void);
void plat_gpu(int on);
void plat_gpu_stats(unsigned *waits, unsigned *us);   /* GE waits (and time in them) since the last call */
void plat_shots(const char *spec);   /* PSP test: dump frames' indices */         /* PSP: GE renderer on/off (--nogpu) */
void plat_loading(int on);    /* boot loading animation until the first present (PSP; no-op elsewhere) */
void plat_loading_tick(void);
void plat_psp_clock_opt(const char *v);  /* PSP: args.txt clock=keep|222|266|300|333 (default: raise to 333 if lower) */
void plat_psp_clock_check(void);         /* PSP: log the CPU clock if it changed since last logged */
void plat_fatal(const char *msg);  /* show an error to the player (stderr / PSP screen), wait for a key */
#endif
