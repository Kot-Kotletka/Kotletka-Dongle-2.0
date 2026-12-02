/*
 * Dongle: what main() ties together.
 *
 * Source image: temp_app_stamped.bin (stock "Valve VR Radio" firmware).
 *
 * main itself is in main.c. Implementations come from reconstructed application
 * code and the pinned Nordic SDK. The differential harness may use the reference
 * for missing implementations; the independent build must not. Addresses and
 * name provenance are recorded in reference/names.txt of Watchman Stock Firmware.
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>

#define NRF_ERROR_MODULE_ALREADY_INITIALIZED 0x85u

/* --- state of the application (invented names) --- */
extern uint32_t main_loop_passes;
/*
 * The firmware's log calls the two states "app_enter_suspend_state" and
 * "app_enter_active_state".  The application starts suspended and becomes active
 * when the PC has configured the USB device; then air_host_start runs.  Going
 * back to suspended stops the air layer (air_host_stop) unless the radio is to
 * stay on.  (The two functions that switch the state are not recovered.)
 */
extern uint8_t app_suspended;
extern uint8_t app_suspended_radio_on; /* suspended, but the radio listens: a device may wake the PC */

/* --- Nordic SDK --- */
void app_error_handler(uint32_t error_code, uint32_t line_num, const uint8_t *p_file_name);
uint32_t nrf_drv_clock_init(void);
void nrf_drv_clock_hfclk_request(void *p_handler_item);
void nrf_drv_clock_lfclk_request(void *p_handler_item);
uint32_t nrf_drv_clock_hfclk_is_running(void);
uint32_t nrf_drv_clock_lfclk_is_running(void);
uint32_t nrfx_gpiote_init(void);
uint32_t nrf_log_init(void *timestamp_func, uint32_t timestamp_freq);
void nrf_log_default_backends_init(void);
uint32_t nrf_mpu_init(void);
uint32_t nrf_stack_guard_init(void);
/* Stock wrapper 0x46790 calls nrf_drv_rng_init(NULL), not the power driver. */
uint32_t stock_rng_init(void);
uint32_t nrf_crypto_init(void);
uint32_t nrf_mem_init(void);
uint32_t nrf_atomic_u32_add(uint32_t *p_data, uint32_t value);
/* Handle one queued USB event; 0 when none was waiting. */
uint32_t app_usbd_event_queue_process(void);

/* --- Valve (names invented, except hal_usb_wakeup, which the log prints) --- */
uint32_t dtm_requested(void);     /* a mark left in RAM before the reset asks for the radio test mode */
void dtm_main(void);
uint32_t board_is_hmd_radio(void); /* no strap at all: the radio inside a headset */
void serialization_preinit(void);  /* empty */
void serialization_init(void);
uint32_t serialization_start(void);
void serialization_service(void);
uint32_t app_timer_init(void); /* Stock 0x2b0c4: SDK app_timer, not a custom clock. */
void print_versions(void);
void cli_init(void);
void cli_start(void);
void cli_process(void);
void cli_set_reset_reason(uint32_t reason);
void support_log_init(void);
void air_pools_init(void);
void usb_init(void);
void usb_hid_init(void);
void usb_start(void);
void air_requests_reset(void);
void watchdog_start(void);
void watchdog_feed(uint32_t channel);
void air_host_update(void);
uint32_t air_host_take_wakeup(void);
void app_suspended_idle(void);     /* empty */
void hal_usb_wakeup(void);

#endif
