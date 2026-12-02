/* Test boundary only; no device image links this file. */
#include <stdbool.h>
#include <stdint.h>
uint32_t test_softdevice_enabled;
bool nrf_sdh_is_enabled(void) { return test_softdevice_enabled != 0; }
uint32_t test_tick, test_clock_lost;
__attribute__((weak)) uint32_t cat_clock_now(void) { return test_tick; }
__attribute__((weak)) bool cat_clock_active(void) { return !test_clock_lost; }
__attribute__((weak)) uint32_t cat_clock_last_tick(void) { return test_tick; }

/* Radio calls are boundaries here. Their real implementations are covered by
 * test_cat_radio_stop / test_stock / the full source-linked power tests. */
uint8_t air_host_running, m_nrf_esb_mainstate;
uint32_t test_halts, test_starts;
/* Stock ACK counters (new packets, repeats), advanced by tests that model a link. */
uint32_t m_count_rx_events, m_count_repeats;
uint32_t nrf_esb_halt(void) { ++test_halts; m_nrf_esb_mainstate = 0; return 0; }
uint32_t nrf_esb_start_rx(void) { ++test_starts; m_nrf_esb_mainstate = 1; return 0; }
