/* Valve feature-report protocol. Length/status semantics match stock, not CAT. */
#ifndef STOCK_USB_H
#define STOCK_USB_H

#include <stdint.h>

enum stock_feature_result {
    STOCK_FEATURE_WAIT = 0,
    STOCK_FEATURE_DATA = 4,
    STOCK_FEATURE_COMPLETE = 5,
};

extern uint32_t gfr_get_calls;
extern uint32_t gfr_last_no_device_call;
extern uint32_t gfr_last_wait_call;
extern uint8_t usb_boot_request_key[4];
extern const uint8_t usb_pairing_erase_key[4];
/* Adjacent serial[15] and product[25], as used by stock's device-info reply. */
extern uint8_t usb_identity_text[40];
extern uint8_t serialization_state[3];

uint32_t air_host_device_connected(uint32_t device);
uint32_t wm_stock_hid_report_parser(uint32_t report_id, uint32_t interface,
                                   const uint8_t *data);
uint32_t usb_feature_get(uint32_t report_id, uint32_t interface,
                         const uint8_t **data, uint8_t *length);
void app_enter_active_state(void);
void app_enter_suspend_state(uint32_t leave_radio_on);
void air_host_shutdown(void);
uint32_t serialization_is_running(void);
void serialization_schedule_start(void);
void serialization_schedule_stop(void);
void radio_set_parameter(uint32_t first, uint32_t second);
void bootloader_enter(void);
void dtm_reset_request(void);
void emc_reset_request(void);
uint32_t stock_image_stamp_valid(void);
uint32_t cli_response_read(uint8_t *data, uint32_t capacity);
uint32_t cli_command_write(const uint8_t *data, uint32_t length);
uint32_t nrf_sdh_is_enabled(void);
void nrf_log_frontend_std_2(uint32_t level, const char *text, uint32_t first,
                           uint32_t second);
void __aeabi_memclr4(void *data, uint32_t size);

#endif
