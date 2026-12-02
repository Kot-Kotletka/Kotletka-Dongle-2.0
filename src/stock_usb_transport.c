/* Valve USB application layer, reconstructed from the pinned stock image. */
#include "air_host.h"
#include "app.h"
#include "stock_platform.h"
#include "stock_usb.h"
#include "stock_usb_transport.h"

void assert_nrf_callback(uint16_t line, const uint8_t *file);

/* USB-PRODUCT-001: normal CAT branding; factory DTM keeps its stock product. */
static const char cat_usb_product[] = "Kotletka Dongle 2.0";
_Static_assert(sizeof(cat_usb_product) <= sizeof(usb_identity_text) - 15,
               "CAT USB product including NUL must fit the existing identity buffer");

static void wm_stock_usb_set_vid(uint32_t vid) /* 0x2bf80 */
{
    stock_usb_device_descriptor[8] = vid;
    stock_usb_device_descriptor[9] = vid >> 8;
}

void wm_stock_usb_set_pid(uint32_t pid) /* 0x2bf74 */
{
    stock_usb_device_descriptor[10] = pid;
    stock_usb_device_descriptor[11] = pid >> 8;
}

void wm_stock_usb_set_product(const char *product) /* 0x48fd4 */
{
    uint8_t *dest = usb_identity_text + 15;
    do {
        *dest++ = *product;
    } while (*product++ != 0);
}

static void serial_text(uint64_t id, char first, char middle, char last)
{
    char text[15];
    for (uint32_t i = 0; i < 10; ++i) {
        uint32_t nibble = (id >> ((9u - i) * 4u)) & 15u;
        text[i] = nibble < 10 ? '0' + nibble : 'A' + nibble - 10;
    }
    text[10] = '-';
    text[11] = first;
    text[12] = middle;
    text[13] = last;
    text[14] = 0;
    uint32_t pushed = nrf_log_push(text);
    nrf_log_frontend_std_1(AIR_LOG_INFO, ">>> SERIAL NUMBER %s", pushed);
    /* Stock copies strlen bytes, without rewriting the trailing NUL. */
    for (uint32_t i = 0; i < 14; ++i) {
        usb_identity_text[i] = text[i];
    }
}

/* Preserve physical strap-derived serials for the separate factory DTM path. */
void wm_stock_usb_build_serial(void) /* 0x47850 */
{
    uint64_t id = wm_get_watchman_id(NULL);
    char last = board_strap_bridge() ? 'B' : board_is_hmd_radio() ? 'M' : 'X';
    char first = board_strap_p1_03() ? 'D' : wm_stock_sync_board_enabled() ? 'R' : 'L';
    serial_text(id, first, 'Y', last);
}

void usb_init(void) /* 0x3c264 */
{
    wm_stock_usb_set_product(cat_usb_product);
    serial_text(wm_get_watchman_id(NULL), 'C', 'A', 'T');
    wm_stock_usb_set_vid(0x28de);
    wm_stock_usb_set_pid(0x2102);
    for (uint32_t i = 0; i < 1000; ++i) {
        nrf_delay_cycles(64000);
    }
    uint32_t result = app_usbd_init(&stock_usb_config);
    if (result != 0) {
        app_error_handler(result, 0x379, (const uint8_t *)"port\\gd_usb.c");
    }
}

void usb_hid_init(void) /* 0x3c13c */
{
    uint32_t result = hid_generic_idle_handler_set(usb_hid_generic, stock_hid_idle);
    if (result != 0) {
        app_error_handler(result, 0x29b, (const uint8_t *)"port\\gd_usb.c");
    }
    result = app_usbd_class_append(usb_hid_generic);
    if (result != 0) {
        app_error_handler(result, 0x29c, (const uint8_t *)"port\\gd_usb.c");
    }
}

void usb_start(void) /* 0x3c188 */
{
    uint32_t result = app_usbd_power_events_enable();
    if (result != 0) {
        app_error_handler(result, 0x348, (const uint8_t *)"port\\gd_usb.c");
    }
    while (usb_started == 0) {
        while (app_usbd_event_queue_process()) {
        }
    }
}

uint32_t stock_hid_idle(const void *instance, uint32_t report_id) /* 0x3e448 */
{
    (void)instance;
    if (report_id != 0) {
        return 6;
    }
    const uint8_t report[2] = {0xbe, 0xef};
    nrf_log_frontend_std_0(AIR_LOG_INFO, "******************** IDLE");
    return app_usbd_hid_generic_idle_report_set(usb_hid_generic, report, sizeof(report));
}

uint32_t stock_hid_get_report(const stock_hid_instance_t *instance,
                              const stock_usb_setup_event_t *event) /* 0x3d5b4 */
{
    if (instance == NULL) {
        assert_nrf_callback(0x5f, (const uint8_t *)
            "SDK15.2\\components\\libraries\\usbd\\class\\hid\\generic\\app_usbd_hid_generic.c");
    }
    const void *buffer = NULL;
    size_t size = 0;
    if (event->value_high == 1) {
        buffer = app_usbd_hid_generic_in_report_get(instance, &size);
    } else if (event->value_high == 2) {
        buffer = app_usbd_hid_generic_out_report_get(instance, &size);
    } else if (event->value_high == 3) {
        const uint8_t *feature = NULL;
        uint8_t length;
        if (usb_feature_get(event->value_low, event->index_low, &feature, &length) != STOCK_FEATURE_DATA) {
            return 6;
        }
        buffer = feature;
        size = length;
    } else {
        return 6;
    }
    return app_usbd_core_setup_rsp(&event->request_type, buffer, size);
}

uint32_t stock_hid_user_event(const stock_hid_instance_t *instance, uint32_t event) /* 0x3defc */
{
    if (event == 0 || event == 1) {
        (void)hid_generic_clear_buffer(instance);
        nrf_log_frontend_std_0(AIR_LOG_INFO, event == 0 ? "SET_BOOT_PROTO" : "SET_REPORT_PROTO");
        return 0;
    }
    if (event != 2) {
        return 0;
    }
    uint8_t *report = instance->output->data;
    uint32_t result = wm_stock_hid_report_parser(report[0], 0, report + 1);
    switch (result) {
    case 0: usb_last_status_text = usb_status_stall; break;
    case 1: usb_last_status_text = usb_status_nak; break;
    case 2: usb_last_status_text = usb_status_ack; break;
    case 3: usb_last_status_text = usb_status_no_response; break;
    case 4: usb_last_status_text = usb_status_data; break;
    case 5: usb_last_status_text = usb_status_empty; break;
    default: break;
    }
    report = instance->output->data;
    if (air_debug_flags & 8u) {
        if (report[1] == 0xff) {
            const char *name = stock_feature_name(report[2]);
            nrf_log_frontend_std_2(AIR_LOG_INFO, "SFR %s, %s", (uint32_t)name, (uint32_t)usb_last_status_text);
        } else {
            nrf_log_frontend_std_2(AIR_LOG_INFO, "SFR %x, %s", report[1], (uint32_t)usb_last_status_text);
        }
    }
    return result == 0 ? 1 : 0;
}
