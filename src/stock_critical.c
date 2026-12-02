/* Valve's app_util_platform.c differs from unmodified Nordic SDK 15.2.
 * With SoftDevice OFF it masks every IRQ and uses a nesting count. With it ON
 * it preserves SoftDevice IRQs and saves the application NVIC masks. Both paths
 * are required: always using the SDK's SD mask leaves RADIO/TIMER unprotected
 * while the proprietary radio runs without the SoftDevice.
 */
#include "nrf.h"
#include "air_host.h"

extern uint32_t stock_critical_depth;
extern uint32_t stock_nvic_state[3];
uint32_t nrf_sdh_is_enabled(void);
void assert_nrf_callback(uint16_t line, const uint8_t *file);

uint8_t privilege_level_get(void) /* 0x46758 */
{
    if (__get_IPSR() & 0x1ffu) {
        return 1;
    }
    return (__get_CONTROL() & 1u) == 0;
}

uint8_t current_int_priority_get(void) /* 0x3a466 */
{
    uint32_t vector = __get_IPSR() & 0x1ffu;
    if (vector == 0) {
        return 15;
    }
    int8_t irq = (int8_t)(vector - 16u);
    if (irq < 0) {
        return *(const volatile uint8_t *)(0xe000ed14u + ((uint8_t)irq & 15u)) >> 5;
    }
    return NVIC->IP[(uint8_t)irq] >> 5;
}

void app_util_disable_irq(void) /* 0x2d0d8 */
{
    __disable_irq();
    ++stock_critical_depth;
}

void app_util_enable_irq(void) /* 0x2d0e8 */
{
    if (--stock_critical_depth == 0) {
        __enable_irq();
    }
}

void app_util_critical_region_enter(uint8_t *nested) /* 0x2cfb0 */
{
    if (privilege_level_get() != 1) {
        assert_nrf_callback(0x49, (const uint8_t *)"SDK15.2\\components\\libraries\\util\\app_util_platform.c");
    }
    if (!nrf_sdh_is_enabled()) {
        app_util_disable_irq();
        return;
    }
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    uint8_t was_nested = 1;
    if (stock_nvic_state[2] == 0) {
        stock_nvic_state[2] = 1;
        stock_nvic_state[0] = NVIC->ICER[0] & 0xbdff06fcu;
        NVIC->ICER[0] = 0xbdff06fcu;
        stock_nvic_state[1] = NVIC->ICER[1];
        NVIC->ICER[1] = 0xffffffffu;
        was_nested = 0;
    }
    *nested = was_nested;
    if (mask == 0) {
        __enable_irq();
    }
}

void app_util_critical_region_exit(uint8_t nested) /* 0x2d04c */
{
    if (privilege_level_get() != 1) {
        assert_nrf_callback(0x62, (const uint8_t *)"SDK15.2\\components\\libraries\\util\\app_util_platform.c");
    }
    if (!nrf_sdh_is_enabled()) {
        app_util_enable_irq();
        return;
    }
    if (stock_nvic_state[2] != 0 && nested == 0) {
        uint32_t mask = __get_PRIMASK();
        __disable_irq();
        NVIC->ISER[0] = stock_nvic_state[0];
        NVIC->ISER[1] = stock_nvic_state[1];
        stock_nvic_state[2] = 0;
        if (mask == 0) {
            __enable_irq();
        }
    }
}
