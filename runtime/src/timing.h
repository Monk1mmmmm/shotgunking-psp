#ifndef TIMING_H
#define TIMING_H
#include <stdint.h>
uint32_t plat_ticks(void);        /* ms */
uint64_t plat_ticks_us(void);     /* us, for profiling */
void plat_delay(uint32_t ms);
void time_reset(void);
void time_turnover(void);
uint32_t time_limit_ms(void);     /* frame limiter period, 0 = none */
#endif
