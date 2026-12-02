/* Stock service-reset requests and expected bootloader/SoftDevice versions. */
#include "nrf.h"
#include "air_host.h"
#include "stock_platform.h"
#include "stock_usb.h"
#include "cat_fem.h"
#include "cat_boot_entry.h"

void stock_system_reset(void) /* 0x46a8c */
{
    while (nrf_log_frontend_dequeue()) {
    }
    for (uint32_t i = 0; i < 100; ++i) {
        nrf_delay_cycles(64000);
    }
    cat_fem_shutdown();
    __DSB();
    SCB->AIRCR = (SCB->AIRCR & 0x700u) | 0x05fa0004u;
    __DSB();
    for (;;) {
        __NOP();
    }
}

void dtm_reset_request(void) /* 0x4795c */
{
    nrf_log_frontend_std_0(AIR_LOG_INFO, "Resetting into DTM");
    dtm_retained_marker[0] = 0xfaceb00b;
    dtm_retained_marker[1] = 0xfeedbabe;
    stock_system_reset();
}

void emc_reset_request(void) /* 0x479a8 */
{
    nrf_log_frontend_std_0(AIR_LOG_INFO, "Resetting into EMC");
    dtm_retained_marker[0] = 0x28459045;
    dtm_retained_marker[1] = 0x27182818;
    stock_system_reset();
}

void bootloader_enter(void) /* 0x3c508 */
{
    cat_fem_shutdown();
    nrf_log_frontend_std_0(AIR_LOG_INFO, "Setting bootloader flag and resetting.");
    cat_mark_stock_dfu_entry();
    stock_system_reset();
}

uint32_t stock_image_stamp_valid(void) /* 0x46280, historical analysis name */
{
    /* This checks versions OUTSIDE the application. It is not an application
     * CRC check and is not a claim that an arbitrary bootloader is compatible. */
    uint32_t okay = *(const volatile uint32_t *)0x000ff00cu == 0x5c63ae9e;
    if (*(const volatile uint8_t *)0x00003000u <= 20 ||
        *(const volatile uint32_t *)0x00003014u != 0x005b9169) {
        okay = 0;
    }
    return okay;
}
