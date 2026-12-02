/*
 * Dongle: start-up and the main loop.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   main  0x3EFC4
 * Name: the firmware's own assert texts give the file, "main.c".
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py) with every function it calls replaced by a recorder.
 * That checks the order of the calls, their arguments and what main does with
 * their answers; it does not run the functions called.
 *
 * What runs where while the dongle works:
 *   radio interrupt, priority 2    receive a packet, send the acknowledgement
 *   tick interrupt, priority 3     next channel, restart the radio (air_tick)
 *   nrf_esb event, priority 3      decrypt, queue a report (nrf_esb_event_handler)
 *   USB interrupt, priority 6      puts events into a queue
 *   main loop                      everything below
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "app.h"
#include "cat_runtime.h"

#define APP_LOG_INFO 0x000D0003u
#define APP_LOG_WARNING 0x000D0002u
#define APP_LOG_ERROR 0x000D0001u

#define APP_ERROR_CHECK_AT(code, line)                                \
    do {                                                              \
        uint32_t check_ = (code);                                     \
        if (check_ != NRF_SUCCESS) {                                  \
            app_error_handler(check_, (line), (const uint8_t *)"main.c"); \
        }                                                             \
    } while (0)

/* A register of the TEMP peripheral that the header of the chip does not name. */
#define TEMP_UNNAMED_504 (*(volatile uint32_t *)0x4000C504u)

#define CLI_PROCESS_EVERY_PASSES 0x4000u

void main(void)
{
    uint32_t err_code;
    uint32_t reset_reason;

    if (dtm_requested()) {
        dtm_main();
    }

    NRF_POWER->TASKS_CONSTLAT = 1;
    NRF_NVMC->ICACHECNF = NVMC_ICACHECNF_CACHEEN_Enabled;

    err_code = nrf_drv_clock_init();
    if (err_code != NRF_SUCCESS && err_code != NRF_ERROR_MODULE_ALREADY_INITIALIZED) {
        app_error_handler(err_code, 0x5B, (const uint8_t *)"main.c");
    }
    nrf_drv_clock_hfclk_request(NULL);
    nrf_drv_clock_lfclk_request(NULL);
    while (!nrf_drv_clock_lfclk_is_running()) {
    }
    while (!nrf_drv_clock_hfclk_is_running()) {
    }

    cat_runtime_boot(); /* Resolve interrupted erases before USB/radio/key access. */

    APP_ERROR_CHECK_AT(nrfx_gpiote_init(), 0x6C);
    serialization_preinit();
    APP_ERROR_CHECK_AT(app_timer_init(), 0x76);
    APP_ERROR_CHECK_AT(nrf_log_init(NULL, 0x8000), 0x7E);
    nrf_log_default_backends_init();
    nrf_log_frontend_std_1(APP_LOG_INFO, "%s\r\nAPPLICATION STARTED", (uint32_t)"\x1b[0m");
    nrf_log_frontend_std_0(APP_LOG_INFO, " INFO LEVEL");
    nrf_log_frontend_std_0(APP_LOG_WARNING, " WARNING LEVEL");
    nrf_log_frontend_std_0(APP_LOG_ERROR, " ERROR LEVEL");
    nrf_log_frontend_dequeue();
    print_versions();
    TEMP_UNNAMED_504 = 0;

    cli_init();
    APP_ERROR_CHECK_AT(nrf_mpu_init(), 0xCA);
    APP_ERROR_CHECK_AT(nrf_stack_guard_init(), 0xCB);
    support_log_init();

    reset_reason = NRF_POWER->RESETREAS;
    cli_set_reset_reason(reset_reason);
    nrf_log_frontend_std_1(APP_LOG_INFO, "Reset reason: 0x%08x", reset_reason);
    NRF_POWER->RESETREAS = 0xFFFFFFFF;
    nrf_log_frontend_dequeue();

    air_pools_init();
    stock_rng_init();
    APP_ERROR_CHECK_AT(nrf_crypto_init(), 0xDC);
    APP_ERROR_CHECK_AT(nrf_mem_init(), 0xDD);
    while (nrf_log_frontend_dequeue()) {
    }

    serialization_init();
    usb_init();
    usb_hid_init();
    nrf_log_frontend_std_0(APP_LOG_INFO, "*** Enabling serialization");
    APP_ERROR_CHECK_AT(serialization_start(), 0xF7);

    air_requests_reset();
    air_timer_init(); /* Timebase must exist before USB can start the radio. */
    usb_start();
    cli_start();
    air_host_init();  /* the radio does not: air_host_start comes with USB */
    nrf_log_frontend_dequeue();
    watchdog_start();

    for (;;) {
        main_loop_passes++;
        watchdog_feed(0);
        cat_runtime_service();

        /* The air layer: once per pass while active, or while suspended with the
         * radio left on. */
        if (!app_suspended) {
            nrf_atomic_u32_add(&air_main_loop_runs, 1);
            air_host_update();
        } else {
            if (app_suspended_radio_on) {
                nrf_atomic_u32_add(&air_main_loop_runs, 1);
                air_host_update();
            } else {
                app_suspended_idle();
            }
            if (app_suspended_radio_on && air_host_take_wakeup()) {
                hal_usb_wakeup();
            }
        }

        /*
         * USB: all the events that wait.  Reports of the device are handed to USB
         * here and only here: once after every USB event that was handled, and
         * never in a pass without one.
         */
        while (app_usbd_event_queue_process()) {
            if (!app_suspended) {
                air_report_send();
            }
        }

        if ((main_loop_passes & (CLI_PROCESS_EVERY_PASSES - 1u)) == 0) {
            cli_process();
        }
        nrf_log_frontend_dequeue(); /* one log line per pass */
        serialization_service();
    }
}
