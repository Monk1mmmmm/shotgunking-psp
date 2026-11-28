#ifndef TIMING_H
#define TIMING_H
#include <stdint.h>
uint32_t plat_ticks(void);        /* ms */
void plat_delay(uint32_t ms);
void time_reset(void);
void time_turnover(void);
#endif
