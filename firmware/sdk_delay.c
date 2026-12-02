/* Same cycle-count loop as the SDK inline leaf used by the stock image. */
#include <stdint.h>

__attribute__((naked)) void nrf_delay_cycles(uint32_t cycles __attribute__((unused)))
{
    __asm__ volatile (
        "1: subs r0, r0, #3\n"
        "bhi 1b\n"
        "bx lr\n"
    );
}
