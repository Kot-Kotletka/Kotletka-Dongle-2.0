/* Valve gd_serialization.c glue. This owns no proprietary-radio changes.
 * 0x3bf74, 0x3bfe0, 0x3c0f8, 0x3c130, 0x461da, 0x48480, 0x488b8. */
#include "nrf.h"
#include "app_error.h"
#include "app_scheduler.h"
#include "app_timer.h"
#include "app_usbd.h"
#include "nrf_sdh.h"
#include "nrf_log.h"
#include "nrf_log_ctrl.h"
#include "ser_hal_transport.h"
#include "ser_conn_handlers.h"
#include "conn_ble_gap_sec_keys.h"
#include "conn_ble_user_mem.h"
#include "conn_ble_l2cap_sdu_pool.h"
#include "dtm_uart.h"
#include "stock_serialization_hooks.h"
#include "cat_clock.h"
#include "cat_runtime.h"
#include "cat_fem.h"
#include "cat_radio.h"
#include "cat_control.h"
#include "cat_sync.h"

extern uint8_t serialization_state[3];
extern void air_host_shutdown(void);
extern void app_enter_suspend_state(uint32_t radio_on);
extern void app_enter_active_state(void);
extern void watchdog_feed(uint32_t channel);
extern void air_report_send(void);
extern void cli_process_rtt(void);

STATIC_ASSERT(NRF_SDH_BLE_EVT_BUF_SIZE == 508);
static uint32_t scheduler_buffer[CEIL_DIV(APP_SCHED_BUF_SIZE(508, 16), 4)];

void serialization_init(void)
{
    uint32_t error = app_sched_init(508, 16, scheduler_buffer);
    if (error) { app_error_handler(error, 0xaf, (const uint8_t *)"port\\gd_serialization.c"); }
}

uint32_t serialization_start(void)
{ return ser_hal_transport_open(ser_conn_hal_transport_event_handle); }

static void serialization_idle(void)
{
    if (cat_runtime_active()) cat_control_service();
    if (!nrf_log_frontend_dequeue()) { (void)nrf_sdh_is_enabled(); }
    cli_process_rtt();
    air_report_send();
    while (app_usbd_event_queue_process()) { }
}

static void serialization_no_memory(void)
{
    NRF_LOG_ERROR("SZ  on_no_mem");
    serialization_idle();
}

static void serialization_loop(void)
{
    serialization_state[1] = 1;
    NVIC_DisableIRQ(RADIO_IRQn);
    /* Stock 0x3bfec passes IRQ 15 (CCM/AAR), not RTC0 (11). ccm_init
     * enables that NVIC bit even though peripheral interrupt sources are off;
     * SoftDevice rejects enable with 0x1001 unless it is disabled here. */
    NVIC_DisableIRQ(CCM_AAR_IRQn);
    NVIC_DisableIRQ(SWI1_EGU1_IRQn);
    NRF_LOG_INFO("SZ  about to nrf_sdh_enable_request");
    uint32_t error = nrf_sdh_enable_request();
    if (error) { app_error_handler(error, 0x86, (const uint8_t *)"port\\gd_serialization.c"); }
    ser_conn_on_no_mem_handler_set(serialization_no_memory);
    NRF_LOG_INFO("SZ  about to enter loop");
    while (serialization_state[0]) {
        watchdog_feed(0);
        app_sched_execute();
        if (nrf_sdh_is_suspended() && app_sched_queue_space_get() > 8) { nrf_sdh_resume(); }
        error = ser_conn_rx_process();
        if (error) { app_error_handler(error, 0xa1, (const uint8_t *)"port\\gd_serialization.c"); }
        serialization_idle();
    }
    (void)nrf_sdh_disable_request();
    serialization_state[1] = 0;
    NRF_LOG_INFO("SZ  leaving serialization loop");
}

void serialization_service(void)
{
    if (serialization_state[2]) {
        if (!cat_runtime_keys_writable()) return;
        if (cat_runtime_active()) { cat_sync_suspend(); cat_clock_end(); }
        air_host_shutdown();
        if (cat_runtime_active()) { cat_fem_suspend(); cat_radio_release(); }
        app_enter_suspend_state(0);
        serialization_loop();
        if (cat_runtime_active() && cat_control_pending()) { serialization_state[2] = 0; return; }
        if (cat_runtime_active()) { (void)cat_clock_begin(); cat_sync_resume(); cat_fem_resume(); }
        app_enter_active_state();
        serialization_state[2] = 0;
    }
}

/* The soft reset (0x48480, 0x488b8, 0x472ec) and the generic command decoder
 * are Nordic's own files now: firmware/vendor/serialization/
 * ser_conn_reset_cmd_decoder.c and ser_conn_handlers.c (see provenance.json). */
STATIC_ASSERT(sizeof(ser_ble_gap_conn_keyset_t) == 300);
STATIC_ASSERT(sizeof(sercon_ble_user_mem_t) == 76);

uint32_t dtm_start(app_uart_stream_comm_params_t params)
{
    (void)params;
    /* The stock UART-DTM entry 0x3acbc is exactly `b .`. This is distinct from
     * its functional USB-DTM boot mode (dtm_main), which is reconstructed. */
    for (;;) { __NOP(); }
}
