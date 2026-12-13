/* hwprof.h -- sampling profiler for real PSP hardware (--hwprof), see hwprof.c */
#ifndef HWPROF_H
#define HWPROF_H
extern volatile int g_prof_wait;    /* game thread blocked (GPU sync, vblank, limiter sleep, mixer lock): counter */
extern volatile int g_prof_mix;     /* the mixer thread is mixing */
extern volatile int g_prof_phase;   /* main loop: 0 other, 1 update, 2 draw, 3 present */
void hwprof_start(void);
void hwprof_report(void);
#endif
