/* Layouts used by the pinned short-enum Valve/Nordic USB ABI. The SDK-facing
 * translation unit checks these offsets against the real SDK structures. */
#ifndef STOCK_USB_TRANSPORT_H
#define STOCK_USB_TRANSPORT_H
#include <stdint.h>
#include <stddef.h>

typedef struct {
#ifdef STOCK_USB_SDK_BUILD
    __typeof__(((app_usbd_config_t *)0)->ev_isr_handler) isr;
    __typeof__(((app_usbd_config_t *)0)->ev_state_proc) state;
#else
    void (*isr)(const void *, uint32_t);
    void (*state)(uint32_t);
#endif
    uint8_t enable_sof;
} stock_usb_config_t;

typedef struct {
    uint8_t *data;
    uint32_t size;
} stock_usb_report_buffer_t;

typedef struct __attribute__((may_alias)) stock_hid_instance {
    void *data;
    const void *methods;
    uint8_t interface_count;
    uint8_t interface_number;
    uint8_t endpoint_count;
    uint8_t endpoint_offset;
    uint8_t endpoints[2];
    uint8_t pad[2];
    const void *subclass_descriptors;
    uint32_t subclass_count;
    uint8_t subclass_boot;
    uint8_t protocol;
    uint8_t pad2[2];
    stock_usb_report_buffer_t *input;
    const stock_usb_report_buffer_t *output;
    const void *hid_methods;
    uint32_t (*user_event)(const struct stock_hid_instance *, uint32_t);
    uint8_t *intervals;
    const void *queue;
} stock_hid_instance_t;
_Static_assert(sizeof(stock_hid_instance_t) == 52, "Stock HID instance ABI");
_Static_assert(offsetof(stock_hid_instance_t, output) == 0x20, "Stock OUT descriptor");

typedef struct {
    uint8_t event_type;
    uint8_t request_type;
    uint8_t request;
    uint8_t value_low;
    uint8_t value_high;
    uint8_t index_low;
    uint8_t index_high;
    uint8_t length_low;
    uint8_t length_high;
} stock_usb_setup_event_t;

extern stock_usb_config_t stock_usb_config;
extern uint8_t stock_usb_device_descriptor[18];
extern volatile uint8_t usb_started;
extern uint32_t usb_event_counts[10];
extern const char *usb_last_status_text;
extern const char usb_status_stall[], usb_status_nak[], usb_status_ack[];
extern const char usb_status_no_response[], usb_status_data[], usb_status_empty[];

uint32_t stock_hid_user_event(const stock_hid_instance_t *instance, uint32_t event);
uint32_t stock_hid_idle(const void *instance, uint32_t report_id);
uint32_t stock_hid_get_report(const stock_hid_instance_t *instance,
                              const stock_usb_setup_event_t *event);
void stock_usb_event(uint32_t event);
void wm_stock_usb_set_pid(uint32_t pid);
void wm_stock_usb_set_product(const char *product);
void wm_stock_usb_build_serial(void);
uint32_t board_strap_bridge(void);
const char *stock_feature_name(uint32_t command);
#ifndef STOCK_USB_SDK_BUILD
uint32_t nrf_log_push(const char *text);

/* SDK calls; full signatures/structure offsets are checked in the SDK adapter. */
uint32_t app_usbd_init(const void *config);
uint32_t app_usbd_class_append(const void *instance);
uint32_t app_usbd_power_events_enable(void);
uint32_t app_usbd_event_queue_process(void);
uint32_t hid_generic_idle_handler_set(const void *instance,
                                      uint32_t (*handler)(const void *, uint32_t));
uint32_t app_usbd_hid_generic_idle_report_set(const void *, const void *, size_t);
const void *app_usbd_hid_generic_in_report_get(const void *, size_t *);
const void *app_usbd_hid_generic_out_report_get(const void *, size_t *);
uint32_t app_usbd_core_setup_rsp(const void *setup, const void *data, size_t size);
uint32_t hid_generic_clear_buffer(const void *instance);
uint32_t app_usbd_core_state_get(void);
uint32_t nrf_drv_usbd_is_enabled(void);
void app_usbd_enable(void);
void app_usbd_start(void);
void app_usbd_stop(void);
#endif

#endif
