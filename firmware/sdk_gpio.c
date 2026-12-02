/* Expose SDK inline GPIO leaves under the recovered application's call ABI. */
#define nrf_gpio_cfg_input stock_inline_gpio_cfg_input
#define nrf_gpio_pin_read stock_inline_gpio_pin_read
#include "nrf_gpio.h"
#include "nrfx_gpiote.h"
#undef nrf_gpio_cfg_input
#undef nrf_gpio_pin_read

/* Stock copies a padded 4-byte word; both functions read only its first three
 * bytes. GCC's short-enum structure itself has no trailing fourth byte. */
_Static_assert(sizeof(nrfx_gpiote_out_config_t) == 3, "Stock needs short-enum GPIO ABI");
_Static_assert(sizeof(nrfx_gpiote_in_config_t) == 3, "Stock needs short-enum GPIO ABI");
_Static_assert(offsetof(nrfx_gpiote_out_config_t, task_pin) == 2, "Output GPIO layout");
_Static_assert(offsetof(nrfx_gpiote_in_config_t, pull) == 1, "Input GPIO layout");

void nrf_gpio_cfg_input(uint32_t pin, uint32_t pull)
{
    stock_inline_gpio_cfg_input(pin, (nrf_gpio_pin_pull_t)pull);
}

uint32_t nrf_gpio_pin_read(uint32_t pin)
{
    return stock_inline_gpio_pin_read(pin);
}
