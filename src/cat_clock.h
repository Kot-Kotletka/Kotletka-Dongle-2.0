#ifndef CAT_CLOCK_H
#define CAT_CLOCK_H
#include <stdbool.h>
#include <stdint.h>

/* CAT-only timebase: TIMER3 COMPARE0 -> PPI3 -> TIMER1 COUNT, 32-bit.
 * CC0 is a software capture; CC1 latches the tick of a USB SOF (PPI6 fork).
 * Release before SoftDevice/DTM ownership. No TIMER1 interrupt is used.
 */
bool cat_clock_begin(void);
void cat_clock_end(void);
bool cat_clock_active(void);
uint32_t cat_clock_now(void);
uint32_t cat_clock_last_tick(void);
uint32_t cat_clock_elapsed_ticks(void);

#endif
