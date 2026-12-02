/* The stock helper accepts a partial fill; it does not wait for more entropy. */
#include "air_host.h"

void nrf_drv_rng_bytes_available(uint8_t *available);
uint32_t nrf_drv_rng_rand(uint8_t *data, uint8_t size);
uint32_t nrf_drv_rng_init(const void *config);

uint32_t stock_rng_init(void) /* 0x46790 */
{
    return nrf_drv_rng_init(NULL);
}

uint32_t random_vector_generate(uint8_t *data, uint32_t size) /* 0x46772 */
{
    uint8_t available;
    nrf_drv_rng_bytes_available(&available);
    return nrf_drv_rng_rand(data, size < available ? size : available);
}
