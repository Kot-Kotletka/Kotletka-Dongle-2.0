/* Explicit isolated-test boundaries only. Production links the real runtime,
 * physical tick counter, key-layout helpers and watchdog/host operations. */
#include "nrf.h"
#include "air_host.h"
#include "cat_keys.h"
#include "cat_runtime.h"
uint8_t air_pairing_store_page, air_pairing_store_blank;
uint32_t air_count_store_compact, air_count_store_erase, air_count_store_write;
uint32_t test_watchdogs;
bool cat_runtime_radio_allowed(void) { return !cat_keys_error(); }
const uint8_t *air_pairing_store_record(uint32_t page, uint32_t record)
{ return (const void *)(0xd9000u + page*4096u + (record-1u)*25u); }
uint32_t air_pairing_store_is_blank(uint32_t page, uint32_t record)
{
    const uint8_t *p = air_pairing_store_record(page, record);
    for (uint32_t i = 0; i < 25; ++i) if (p[i] != 255) return 0;
    return 1;
}
void app_util_critical_region_enter(uint8_t *nested) { *nested = __get_PRIMASK(); __disable_irq(); }
void app_util_critical_region_exit(uint8_t nested) { __set_PRIMASK(nested); }
void air_host_stop(void) { air_host_running = 0; }
void air_host_start(void) { air_host_running = 1; }
void watchdog_feed(uint32_t channel) { (void)channel; ++test_watchdogs; }
