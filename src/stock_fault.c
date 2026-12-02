/* Valve's fatal-error policy, 0x2ab44. Logs are drained before the final error
 * is queued; stock resets afterwards even in the diagnostic build. */
#include "nrf.h"
#include "air_host.h"

extern void nrf_log_panic(void);
extern const char *nrf_strerror_get(uint32_t code);
extern void nrf_log_frontend_std_5(uint32_t, const char *, uint32_t, uint32_t,
                                  uint32_t, uint32_t, uint32_t);

typedef struct {
    uint16_t line;
    const uint8_t *file;
} stock_assert_info_t;
typedef struct {
    uint32_t line;
    const uint8_t *file;
    uint32_t code;
} stock_error_info_t;

extern void app_error_handler(uint32_t code, uint32_t line, const uint8_t *file);
void assert_nrf_callback(uint16_t line, const uint8_t *file) /* 0x2d0fc */
{
    app_error_handler(0xdeadbeef, line, file);
}

void app_error_fault_handler(uint32_t id, uint32_t pc, uint32_t info)
{
    __disable_irq();
    nrf_log_panic();
    __NOP();
    while (nrf_log_frontend_dequeue()) { }
    switch (id) {
    case 1:
        nrf_log_frontend_std_0(AIR_LOG_ERROR, "SOFTDEVICE: ASSERTION FAILED");
        break;
    case 0x1001:
        nrf_log_frontend_std_0(AIR_LOG_ERROR, "SOFTDEVICE: INVALID MEMORY ACCESS");
        if (pc) { nrf_log_frontend_std_1(AIR_LOG_ERROR, "    pc = 0x%x", pc); }
        if (!info) {
            nrf_log_frontend_std_0(AIR_LOG_ERROR, "    RAM access violation");
        } else {
            const char *name = 0;
            switch (info - 1) {
            case 0: name = "    CLOCK/POWER"; break;
            case 1: name = "    RADIO"; break;
            case 8: name = "    TIMER0"; break;
            case 11: name = "    RTC0"; break;
            case 12: name = "    TEMP"; break;
            case 13: name = "    RNG"; break;
            case 14: name = "    ECB"; break;
            case 15: name = "    AAR"; break;
            case 25: name = "    EGU5/SWI5"; break;
            case 30: name = "    ACL"; break;
            }
            if (name) { nrf_log_frontend_std_0(AIR_LOG_ERROR, name); }
            else { nrf_log_frontend_std_1(AIR_LOG_ERROR, "    %d=????", info - 1); }
        }
        break;
    case 0x4002: {
        const stock_assert_info_t *error = (const void *)info;
        nrf_log_frontend_std_2(AIR_LOG_ERROR, "ASSERTION FAILED at %s:%u",
                               (uint32_t)error->file, error->line);
        break;
    }
    case 0x4001: {
        const stock_error_info_t *error = (const void *)info;
        nrf_log_frontend_std_5(AIR_LOG_ERROR, "ERROR %u [%s] at %s:%u\r\nPC at: 0x%08x",
            error->code, (uint32_t)nrf_strerror_get(error->code),
            (uint32_t)error->file, error->line, pc);
        nrf_log_frontend_std_0(AIR_LOG_ERROR, "End of error report");
        break;
    }
    default:
        nrf_log_frontend_std_1(AIR_LOG_ERROR, "UNKNOWN FAULT at 0x%08X", pc);
        break;
    }
    if (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) { __BKPT(0); }
    NVIC_SystemReset();
}

