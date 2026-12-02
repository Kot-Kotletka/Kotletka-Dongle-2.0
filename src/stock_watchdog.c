/* Stock 0x3c304 and 0x3c358. Five-second watchdog, channel zero. */
#include "nrf.h"
#include "app.h"
extern int SEGGER_RTT_printf(unsigned channel, const char *text, ...);

void watchdog_feed(uint32_t channel)
{
    NRF_WDT->RR[channel] = 0x6e524635u;
}

void watchdog_start(void)
{
    NVIC->IP[WDT_IRQn] = 0x40;
    NVIC->ICPR[0] = 1u << WDT_IRQn;
    NVIC->ISER[0] = 1u << WDT_IRQn;
    NRF_WDT->INTENSET = 1;
    if (NRF_WDT->RUNSTATUS != 0) {
        return;
    }
    NRF_WDT->CONFIG = 0;
    NRF_WDT->CRV = 0x28000;
    NRF_WDT->RREN |= 1;
    NRF_WDT->TASKS_START = 1;
}

void WDT_IRQHandler(void) /* 0x2887c */
{
    if (NRF_WDT->INTENSET & 1u) {
        __disable_irq();
        SEGGER_RTT_printf(0, "\r\n\r\n%s!!! WDT%s\r\n\r\n", "\x1b[4;41m", "\x1b[0m");
        NRF_WDT->EVENTS_TIMEOUT = 0;
        volatile uint32_t readback = NRF_WDT->EVENTS_TIMEOUT;
        (void)readback;
    }
}
