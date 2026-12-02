/* A single selected CAT power supplies every stock TX/ACK cache. Factory DTM
 * never initializes this policy and keeps its independent Nordic test controls.
 */
#include "nrf.h"
#include "nrf_esb_valve.h"
#include "cat_config.h"
#include "cat_power.h"

extern bool nrf_sdh_is_enabled(void);
static uint32_t enabled;

/* ADDRESS IRQ executes from RAM; keep this callee there as well. */
__attribute__((section(".ramfunc.radio_irq")))
void cat_power_radio_write(uint32_t requested)
{
    uint32_t channel = NRF_RADIO->FREQUENCY;
    NRF_RADIO->TXPOWER = (int8_t)requested > 0 && channel <= 64u && (channel & 31u) == 0 ? 0 : requested;
}

bool cat_power_apply(int32_t dbm)
{
    if (!cat_power_valid(dbm) || nrf_sdh_is_enabled()) return false;
    uint32_t value = (uint8_t)dbm;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    m_tx_power_default = value;
    m_tx_power_on_time = value;
    m_config_local.tx_output_power = value;
    enabled = 1;
    /* A transmission which has already ramped up finishes with its old setting.
     * RX/recovery/ACK-complete use the new cache before any following TX.
     * Do not reconfigure power in the middle of an active transmission. */
    if (NRF_RADIO->STATE < RADIO_STATE_STATE_TxRu) cat_power_radio_write(value);
    __set_PRIMASK(mask);
    return true;
}

void cat_power_restore_committed(void)
{
    if (cat_config.committed.word[CAT_CFG_MAGIC] == CAT_CONFIG_MAGIC)
        (void)cat_power_apply((int8_t)(cat_config.committed.word[CAT_CFG_VALUE] >> 16));
}

uint32_t cat_power_initial_value(uint32_t stock_value)
{
    return enabled ? m_tx_power_default : stock_value;
}
