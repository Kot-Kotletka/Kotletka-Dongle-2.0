/* Stock 0x2916a / 0x291a4. This is not an optimized/channel-selected ID. */
#include "nrf.h"
#include "air_host.h"
#include "stock_platform.h"
#include "cat_config.h"

uint64_t wm_stock_ficr_to_watchman_id(uint32_t low, uint32_t high)
{
    uint32_t index = ((low & 0xffffu) * 560u) >> 16;
    uint32_t upper = ((low >> 16) | (high << 16)) & 0x00cfffffu;
    return ((uint64_t)upper << 16) + watchman_id_table[index];
}

uint64_t wm_get_watchman_id(uint8_t *id)
{
    uint32_t high = (NRF_FICR->DEVICEADDR[1] & 0xffffu) | 0xc000u;
    uint32_t low = NRF_FICR->DEVICEADDR[0];
    /* Only the validated committed snapshot is public. DTM enters before CAT
     * config initialization and therefore keeps the physical stock identity. */
    if (cat_config.committed.word[CAT_CFG_MAGIC] == CAT_CONFIG_MAGIC) {
        high = (cat_config.effective_high & 0xffffu) | 0xc000u;
        low = cat_config.effective_low;
    }
    uint64_t value = wm_stock_ficr_to_watchman_id(low, high);
    if (id != NULL) {
        for (uint32_t byte = 0; byte < 5; ++byte) {
            id[byte] = (uint8_t)(value >> ((4u - byte) * 8u));
        }
    }
    return value;
}
