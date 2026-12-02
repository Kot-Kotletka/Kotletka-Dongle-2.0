/* Source-built application startup. No call into the original Valve image. */
#include <stdint.h>
#include "nrf.h"

extern uint32_t __StackTop;
extern uint32_t __data_load__, __data_start__, __data_end__;
extern uint32_t __bss_start__, __bss_end__;
extern void main(void);
extern void SystemInit(void);

typedef void (*handler_t)(void);
void Reset_Handler(void);

/* Only unused vectors may resolve to this handler. build_device_objects.py
 * reports the active-vector closure separately; a weak trap is not a driver.
 * Stock unused vectors (e.g. 0x26424) are b ., not a WFE/WFI sleep loop. */
void Default_Handler(void)
{
    for (;;) { }
}

#define UNUSED_IRQ(name) void name(void) __attribute__((weak, alias("Default_Handler")))
UNUSED_IRQ(NMI_Handler);
UNUSED_IRQ(HardFault_Handler);
UNUSED_IRQ(MemoryManagement_Handler);
UNUSED_IRQ(BusFault_Handler);
UNUSED_IRQ(UsageFault_Handler);
UNUSED_IRQ(SVC_Handler);
UNUSED_IRQ(DebugMon_Handler);
UNUSED_IRQ(PendSV_Handler);
UNUSED_IRQ(SysTick_Handler);
UNUSED_IRQ(POWER_CLOCK_IRQHandler);
UNUSED_IRQ(RADIO_IRQHandler);
UNUSED_IRQ(UARTE0_UART0_IRQHandler);
UNUSED_IRQ(SPIM0_SPIS0_TWIM0_TWIS0_SPI0_TWI0_IRQHandler);
UNUSED_IRQ(SPIM1_SPIS1_TWIM1_TWIS1_SPI1_TWI1_IRQHandler);
UNUSED_IRQ(NFCT_IRQHandler);
UNUSED_IRQ(GPIOTE_IRQHandler);
UNUSED_IRQ(SAADC_IRQHandler);
UNUSED_IRQ(TIMER0_IRQHandler);
UNUSED_IRQ(TIMER1_IRQHandler);
UNUSED_IRQ(TIMER2_IRQHandler);
UNUSED_IRQ(RTC0_IRQHandler);
UNUSED_IRQ(TEMP_IRQHandler);
UNUSED_IRQ(RNG_IRQHandler);
UNUSED_IRQ(ECB_IRQHandler);
UNUSED_IRQ(CCM_AAR_IRQHandler);
UNUSED_IRQ(WDT_IRQHandler);
UNUSED_IRQ(RTC1_IRQHandler);
UNUSED_IRQ(QDEC_IRQHandler);
UNUSED_IRQ(COMP_LPCOMP_IRQHandler);
UNUSED_IRQ(SWI0_EGU0_IRQHandler);
UNUSED_IRQ(SWI1_EGU1_IRQHandler);
UNUSED_IRQ(SWI2_EGU2_IRQHandler);
UNUSED_IRQ(SWI3_EGU3_IRQHandler);
UNUSED_IRQ(SWI4_EGU4_IRQHandler);
UNUSED_IRQ(SWI5_EGU5_IRQHandler);
UNUSED_IRQ(TIMER3_IRQHandler);
UNUSED_IRQ(TIMER4_IRQHandler);
UNUSED_IRQ(PWM0_IRQHandler);
UNUSED_IRQ(PDM_IRQHandler);
UNUSED_IRQ(MWU_IRQHandler);
UNUSED_IRQ(PWM1_IRQHandler);
UNUSED_IRQ(PWM2_IRQHandler);
UNUSED_IRQ(SPIM2_SPIS2_SPI2_IRQHandler);
UNUSED_IRQ(RTC2_IRQHandler);
UNUSED_IRQ(I2S_IRQHandler);
UNUSED_IRQ(FPU_IRQHandler);
UNUSED_IRQ(USBD_IRQHandler);
UNUSED_IRQ(UARTE1_IRQHandler);
UNUSED_IRQ(QSPI_IRQHandler);
UNUSED_IRQ(CRYPTOCELL_IRQHandler);
UNUSED_IRQ(PWM3_IRQHandler);
UNUSED_IRQ(SPIM3_IRQHandler);

__attribute__((section(".isr_vector"), used))
const handler_t stock_vectors[64] = {
    (handler_t)&__StackTop, Reset_Handler, NMI_Handler, HardFault_Handler,
    MemoryManagement_Handler, BusFault_Handler, UsageFault_Handler, 0, 0, 0, 0,
    SVC_Handler, DebugMon_Handler, 0, PendSV_Handler, SysTick_Handler,
    POWER_CLOCK_IRQHandler, RADIO_IRQHandler, UARTE0_UART0_IRQHandler,
    SPIM0_SPIS0_TWIM0_TWIS0_SPI0_TWI0_IRQHandler,
    SPIM1_SPIS1_TWIM1_TWIS1_SPI1_TWI1_IRQHandler, NFCT_IRQHandler,
    GPIOTE_IRQHandler, SAADC_IRQHandler, TIMER0_IRQHandler, TIMER1_IRQHandler,
    TIMER2_IRQHandler, RTC0_IRQHandler, TEMP_IRQHandler, RNG_IRQHandler,
    ECB_IRQHandler, CCM_AAR_IRQHandler, WDT_IRQHandler, RTC1_IRQHandler,
    QDEC_IRQHandler, COMP_LPCOMP_IRQHandler, SWI0_EGU0_IRQHandler,
    SWI1_EGU1_IRQHandler, SWI2_EGU2_IRQHandler, SWI3_EGU3_IRQHandler,
    SWI4_EGU4_IRQHandler, SWI5_EGU5_IRQHandler, TIMER3_IRQHandler, TIMER4_IRQHandler,
    PWM0_IRQHandler, PDM_IRQHandler, 0, 0, MWU_IRQHandler, PWM1_IRQHandler,
    PWM2_IRQHandler, SPIM2_SPIS2_SPI2_IRQHandler, RTC2_IRQHandler, I2S_IRQHandler,
    FPU_IRQHandler, USBD_IRQHandler, UARTE1_IRQHandler, QSPI_IRQHandler,
    CRYPTOCELL_IRQHandler, 0, 0, PWM3_IRQHandler, 0, SPIM3_IRQHandler,
};

void Reset_Handler(void)
{
    /* Stock reset 0x2641c calls SystemInit before its C runtime entry 0x26200.
     * SystemInit must not depend on initialized .data/.bss. Its peripheral
     * setup precedes RAM initialization, including the copied RADIO handler. */
    SystemInit();
    const uint32_t *source = &__data_load__;
    for (uint32_t *dest = &__data_start__; dest < &__data_end__; ++dest) {
        *dest = *source++;
    }
    for (uint32_t *dest = &__bss_start__; dest < &__bss_end__; ++dest) {
        *dest = 0;
    }
    /* Keep the MBR/SoftDevice exception forwarding installed by the bootloader.
     * Stock SystemInit/Reset do not overwrite VTOR. Pointing VTOR directly at
     * the application would route SoftDevice SVCs into our default handler. */
    main();
    Default_Handler();
}
