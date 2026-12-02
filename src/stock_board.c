/* Stock strap detection, 0x3e32c..0x3e442. Pin ordering is observable. */
#include "stock_platform.h"
#include "app.h"

void board_straps_init(void)
{
    nrf_gpio_cfg_input(33, 3); /* P1.01, pull-up */
    nrf_gpio_cfg_input(34, 3);
    nrf_gpio_cfg_input(24, 3);
    nrf_gpio_cfg_input(35, 3);
    nrf_gpio_cfg_input(36, 3);
    nrf_delay_cycles(64000);
    board_straps.revision = nrf_gpio_pin_read(33) == 0;
    board_straps.revision += (nrf_gpio_pin_read(34) == 0) << 1;
    board_straps.p0_24_grounded = nrf_gpio_pin_read(24) == 0;
    board_straps.p1_03_grounded = nrf_gpio_pin_read(35) == 0;
    board_straps.p1_04_grounded = nrf_gpio_pin_read(36) == 0;
    board_straps.initialized = 1;
}

uint32_t board_strap_p1_03(void)
{
    if (!board_straps.initialized) {
        board_straps_init();
    }
    return board_straps.p1_03_grounded;
}

uint32_t wm_stock_sync_board_enabled(void)
{
    if (!board_straps.initialized) {
        board_straps_init();
    }
    return (board_straps.p1_03_grounded ^ 1u) & board_straps.p0_24_grounded;
}

uint32_t board_strap_bridge(void) /* 0x3e410; distinct from the XOR predicate */
{
    if (!board_straps.initialized) {
        board_straps_init();
    }
    return board_straps.p0_24_grounded & ~board_straps.p1_03_grounded;
}

uint32_t board_is_hmd_radio(void)
{
    if (!board_straps.initialized) {
        board_straps_init();
    }
    return (board_straps.p0_24_grounded | board_straps.p1_04_grounded |
            board_straps.p1_03_grounded) ^ 1u;
}
