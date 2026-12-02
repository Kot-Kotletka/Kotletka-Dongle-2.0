/* Valve's USB factory DTM mode. The separate serialized UART-DTM entry is
 * intentionally nonfunctional in stock; see sdk_serialization.c. */
#include "nrf.h"
#include "app_error.h"
#include "app_usbd.h"
#include "app_usbd_cdc_acm.h"
#include "nrf_drv_clock.h"
#include "nrf_atomic.h"
#include "nrf_log.h"
#include "nrf_log_ctrl.h"
#include "ble_dtm.h"

extern volatile uint32_t dtm_retained_marker[2];
extern uint32_t board_strap_p1_03(void);
extern uint32_t wm_stock_sync_board_enabled(void);
extern void wm_stock_usb_build_serial(void);
extern void wm_stock_usb_set_pid(uint32_t);
extern void wm_stock_usb_set_product(const char *);
extern void nrf_delay_cycles(uint32_t);

static uint8_t dtm_rx_byte;
static nrf_atomic_u32_t dtm_rx_count;
static void dtm_cdc_event(const app_usbd_class_inst_t *, app_usbd_cdc_acm_user_event_t);
APP_USBD_CDC_ACM_GLOBAL_DEF(stock_dtm_cdc, dtm_cdc_event, 0, 1,
    NRF_DRV_USBD_EPIN2, NRF_DRV_USBD_EPIN1, NRF_DRV_USBD_EPOUT1, APP_USBD_CDC_COMM_PROTOCOL_AT_V250);

static void dtm_cdc_event(const app_usbd_class_inst_t *instance, app_usbd_cdc_acm_user_event_t event)
{
    switch (event) {
    case APP_USBD_CDC_ACM_USER_EVT_PORT_OPEN:
        NRF_LOG_INFO("EVT_PORT_OPEN");
        (void)app_usbd_cdc_acm_read(&stock_dtm_cdc, &dtm_rx_byte, 1);
        break;
    case APP_USBD_CDC_ACM_USER_EVT_PORT_CLOSE:
        NRF_LOG_INFO("EVT_PORT_CLOSE");
        dtm_rx_count = 0;
        break;
    case APP_USBD_CDC_ACM_USER_EVT_TX_DONE:
        NRF_LOG_INFO("EVT_TX_DONE");
        break;
    case APP_USBD_CDC_ACM_USER_EVT_RX_DONE:
        NRF_LOG_INFO("EVT_RX_DONE");
        dtm_rx_count = 1;
        dtm_rx_count += app_usbd_cdc_acm_rx_size(app_usbd_cdc_acm_class_get(instance));
        break;
    default: break;
    }
}

static void dtm_usb_event(app_usbd_event_type_t event) /* 0x3ad30 */
{
    switch (event) {
    case APP_USBD_EVT_STOPPED: app_usbd_disable(); break;
    case APP_USBD_EVT_POWER_DETECTED:
        NRF_LOG_INFO("USB power detected");
        if (!nrf_drv_usbd_is_enabled()) { app_usbd_enable(); }
        break;
    case APP_USBD_EVT_POWER_REMOVED:
        NRF_LOG_INFO("USB power removed");
        app_usbd_stop(); break;
    case APP_USBD_EVT_POWER_READY:
        NRF_LOG_INFO("USB ready");
        app_usbd_start(); break;
    default: break;
    }
}

static void dtm_feed_watchdog(void) /* 0x3c31c: stock deliberately visits 0..6 */
{
    if (NRF_WDT->RUNSTATUS) {
        for (unsigned i = 0; i < 7; ++i) {
            if (NRF_WDT->RREN & (1u << i)) { NRF_WDT->RR[i] = 0x6e524635; }
        }
    }
}

static void dtm_send_byte(uint32_t value)
{ (void)app_usbd_cdc_acm_write(&stock_dtm_cdc, &value, 1); }

static void dtm_loop(void)
{
    uint32_t previous = 0;
    uint16_t command = 0;
    bool second = false;
    if (dtm_init() != DTM_SUCCESS) { return; }
    for (;;) {
        dtm_feed_watchdog();
        while (app_usbd_event_queue_process()) { }
        uint32_t now = dtm_wait();
        if (!dtm_rx_count) { continue; }
        uint8_t byte = dtm_rx_byte;
        (void)nrf_atomic_u32_sub(&dtm_rx_count, 1);
        (void)app_usbd_cdc_acm_read(&stock_dtm_cdc, &dtm_rx_byte, 1);
        if (!second) { second = true; }
        else if (now <= previous + 21) {
            command |= byte;
            second = false;
            (void)dtm_cmd(command >> 14, (command >> 8) & 63, (command >> 2) & 63, command & 3);
            dtm_event_t event;
            if (dtm_event_get(&event)) {
                dtm_send_byte((event >> 8) & 255);
                nrf_delay_cycles(64000);
                nrf_delay_cycles(64000);
                dtm_send_byte(event & 255);
            }
            continue;
        }
        command = (uint16_t)byte << 8;
        previous = now;
    }
}

void dtm_main(void)
{
    NRF_NVMC->ICACHECNF = 1;
    dtm_retained_marker[0] = dtm_retained_marker[1] = 0;
    uint32_t error = nrf_log_init(NULL, 0x8000);
    if (error) { app_error_handler(error, 0xe9, (const uint8_t *)"DTM\\dtm.c"); }
    error = nrf_drv_clock_init();
    if (error) { app_error_handler(error, 0xec, (const uint8_t *)"DTM\\dtm.c"); }
    nrf_drv_clock_lfclk_request(NULL);
    while (!nrf_drv_clock_lfclk_is_running()) { }
    NRF_LOG_INFO("\r\n%sDTM STARTED", (uint32_t)"\x1b[0m");
    wm_stock_usb_build_serial();
    wm_stock_usb_set_pid(0x2105);
    /* Stock does not set the VID here; do not quietly fix its factory mode. */
    wm_stock_usb_set_product(board_strap_p1_03() ? "Valve VR Radio DTM" :
        (wm_stock_sync_board_enabled() ? "Valve VR Radio DTM (R)" : "Valve VR Radio DTM (L)"));
    static const app_usbd_config_t config = {.ev_state_proc = dtm_usb_event};
    error = app_usbd_init(&config);
    if (error) { app_error_handler(error, 0x10e, (const uint8_t *)"DTM\\dtm.c"); }
    error = app_usbd_class_append(app_usbd_cdc_acm_class_inst_get(&stock_dtm_cdc));
    if (error) { app_error_handler(error, 0x112, (const uint8_t *)"DTM\\dtm.c"); }
    error = app_usbd_power_events_enable();
    if (error) { app_error_handler(error, 0x117, (const uint8_t *)"DTM\\dtm.c"); }
    dtm_loop();
}
