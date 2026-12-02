/* Stock console temperature read, 0x3c3a8. Sign-extends the ten-bit TEMP value
 * and truncates quarter degrees toward zero, like the ARM routine. */
#include "nrf.h"
int32_t stock_temperature_read(void)
{
    NRF_TEMP->TASKS_START = 1;
    while (!NRF_TEMP->EVENTS_DATARDY) { }
    NRF_TEMP->EVENTS_DATARDY = 0;
    uint32_t sign = NRF_TEMP->TEMP;
    int32_t value = NRF_TEMP->TEMP;
    if (sign & 0x200) { value |= (int32_t)0xfffffc00; }
    value /= 4;
    NRF_TEMP->TASKS_STOP = 1;
    return value;
}
