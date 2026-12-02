/* Stock support.c, 0x3a3bc / 0x3a418. Crash logging is opt-in via UICR. */
#include "nrf.h"
#include "app_error.h"
#include "nrf_log_backend_flash.h"
#include "nrf_log_ctrl.h"
#include "nrf_fstorage_nvmc.h"

NRF_LOG_BACKEND_CRASHLOG_DEF(stock_crash_log);

void support_log_init(void)
{
    uint32_t error = nrf_log_backend_flash_init(&nrf_fstorage_nvmc);
    if (error) {
        app_error_handler(error, 0x1c5, (const uint8_t *)"port\\gd_support.c");
    }
    if (*(const volatile uint32_t *)0x10001080 == 0x7fffffffu) {
        int32_t id = nrf_log_backend_add(&stock_crash_log, NRF_LOG_SEVERITY_INFO);
        if (id < 0) {
            app_error_handler(0, 0x1cd, (const uint8_t *)"port\\gd_support.c");
        }
        nrf_log_backend_enable(&stock_crash_log);
    }
}
