#ifndef TIMING_H
#define TIMING_H
#include <stdint.h>
uint32_t plat_ticks(void);        /* ms */
uint64_t plat_ticks_us(void);     /* us, for profiling */
void plat_delay(uint32_t ms);
void time_reset(void);
void time_turnover(void);
uint32_t time_limit_ms(void);     /* frame limiter period, 0 = none */
uint32_t time_game_ms(void);      /* game clock in ms: plat_ticks, or the virtual one (--virtclock) */
uint32_t time_next_ms(void);      /* limiter: when the frame that just ended was due to end */
void time_resync(uint32_t ms);    /* limiter: restart its clock (frame due to start at ms) */
#endif
