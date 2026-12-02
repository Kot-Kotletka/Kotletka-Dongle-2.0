/* Source-owned USB instance. No pointers into the reference image. */
#include "app_usbd.h"
#include "app_usbd_hid_generic.h"
#include "nrf_queue.h"
#define STOCK_USB_SDK_BUILD
#include "stock_usb_transport.h"
#include "cat_runtime.h"
#include "cat_diagnostic_usb.h"

extern const uint8_t stock_usb_report_descriptor[CAT_USB_REPORT_DESCRIPTOR_SIZE];
static const app_usbd_hid_subclass_desc_t stock_report = {
    sizeof(stock_usb_report_descriptor), APP_USBD_DESCRIPTOR_REPORT, stock_usb_report_descriptor,
};
static const app_usbd_hid_subclass_desc_t *stock_reports[] = {&stock_report};

static ret_code_t stock_sdk_user_event(app_usbd_class_inst_t const *instance,
                                      app_usbd_hid_user_event_t event)
{
    return stock_hid_user_event((const stock_hid_instance_t *)instance, event);
}

ret_code_t stock_hid_sdk_get_report(app_usbd_class_inst_t const *instance,
                                    app_usbd_setup_evt_t const *event)
{
    return stock_hid_get_report((const stock_hid_instance_t *)instance,
                                (const stock_usb_setup_event_t *)event);
}

#define STOCK_ENDPOINTS() (APP_USBD_EP_WITH_INTERVAL(NRF_DRV_USBD_EPIN1, 2), \
                          APP_USBD_EP_WITH_INTERVAL(NRF_DRV_USBD_EPOUT1, 16))
APP_USBD_HID_GENERIC_GLOBAL_DEF(usb_hid_generic, 0, stock_sdk_user_event,
    STOCK_ENDPOINTS(), stock_reports, 32, 64, APP_USBD_HID_SUBCLASS_NONE, APP_USBD_HID_PROTO_GENERIC);

/* Existing radio-report code refers to this queue by its recovered name. */
extern const nrf_queue_t usb_hid_in_queue __attribute__((alias("usb_hid_generic_queue")));

static void stock_cat_usb_isr(app_usbd_internal_evt_t const *event, bool queued)
{
    (void)queued;
    if (event->app_evt.type == APP_USBD_EVT_DRV_SOF) cat_runtime_usb_sof();
}

static void stock_sdk_state_event(app_usbd_event_type_t event) { stock_usb_event(event); }

stock_usb_config_t stock_usb_config = {.isr = stock_cat_usb_isr, .state = stock_sdk_state_event, .enable_sof = 1};
volatile uint8_t usb_started;
uint32_t usb_event_counts[10];
const char usb_status_stall[] = "STALL";
const char usb_status_nak[] = "NAK";
const char usb_status_ack[] = "ACK";
const char usb_status_no_response[] = "NO_RESPONSE";
const char usb_status_data[] = "DATA";
const char usb_status_empty[] = "EMPTY_RESPONSE";
static const char usb_status_unknown[] = "????";
const char *usb_last_status_text = usb_status_unknown;

_Static_assert(sizeof(usb_hid_generic) == sizeof(stock_hid_instance_t), "HID instance ABI");
_Static_assert(offsetof(__typeof__(usb_hid_generic), specific.inst.hid_inst.p_rep_buffer_out) == 0x20,
                "HID output buffer offset");
_Static_assert(offsetof(__typeof__(usb_hid_generic), specific.inst.hid_inst.user_event_handler) == 0x28,
                "HID completion callback offset");
_Static_assert(sizeof(app_usbd_setup_evt_t) == sizeof(stock_usb_setup_event_t), "USB setup ABI");
_Static_assert(sizeof(app_usbd_config_t) == sizeof(stock_usb_config_t), "USB configuration ABI");
_Static_assert(offsetof(app_usbd_config_t, enable_sof) == offsetof(stock_usb_config_t, enable_sof), "SOF ABI");
_Static_assert(APP_USBD_EVT_STARTED == 13 && APP_USBD_EVT_STATE_CHANGED == 15, "USB event ABI");
_Static_assert(NRF_QUEUE_MODE_OVERFLOW == 0, "Stock HID queue overwrite policy");
