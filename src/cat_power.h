#ifndef CAT_POWER_H
#define CAT_POWER_H
#include <stdbool.h>
#include <stdint.h>

bool cat_power_apply(int32_t dbm);
void cat_power_restore_committed(void);
uint32_t cat_power_initial_value(uint32_t stock_value);

/* Every stock TX/ACK power write. Positive power is capped at 0 dBm on
 * 2400/2432/2464 MHz (channels 0/32/64, measured TX defect). Requested and
 * persisted power are unchanged. Factory DTM/SoftDevice use their own paths.
 */
void cat_power_radio_write(uint32_t requested);

#endif
