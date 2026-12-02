/* RFX2401C CAT: RXEN=P0.22, TXEN=P0.24 via GPIOTE7 SET/CLR, as in v1.3.22.
 * HMD removal leaves no normal CAT SDK GPIOTE allocations. Do not claim PPI0:
 * its direct-TX user is factory DTM, which deliberately bypasses CAT setup.
 * Recheck configured tasks/routes before claiming; release before SoftDevice.
 */
#include "nrf.h"
#include "cat_config.h"
#include "cat_fem.h"
#include "nrf_esb_valve.h"

extern bool nrf_sdh_is_enabled(void);
static uint32_t requested, owned, error, suspended, pins_owned;
#define RXEN (1u << 22)
#define TXEN (1u << 24)
#define CONFIG7 0x1803u

uint32_t cat_fem_error(void) { return error; }
void cat_fem_reset(void)
{
    requested = CAT_FIXED_RFX2401C || ((cat_config.committed.word[CAT_CFG_VALUE] >> 8) & 255u) == 1;
    owned = error = suspended = pins_owned = 0;
}

static bool task7(uint32_t address)
{
    return address == (uint32_t)&NRF_GPIOTE->TASKS_OUT[7] ||
        address == (uint32_t)&NRF_GPIOTE->TASKS_SET[7] ||
        address == (uint32_t)&NRF_GPIOTE->TASKS_CLR[7];
}

static bool foreign_route(void)
{
    if (NRF_GPIOTE->INTENSET & (1u << 7)) return true;
    #pragma GCC unroll 7
    for (uint32_t i = 0; i < 7; ++i) {
        uint32_t config = NRF_GPIOTE->CONFIG[i];
        uint32_t pin = (config >> GPIOTE_CONFIG_PSEL_Pos) & 63u;
        if ((config & GPIOTE_CONFIG_MODE_Msk) && (pin == 22 || pin == 24)) return true;
    }
    uint32_t channels = NRF_PPI->CHEN;
    while (channels) {
        uint32_t channel = (uint32_t)__builtin_ctz(channels);
        channels &= channels - 1;
        if (task7(NRF_PPI->FORK[channel].TEP) ||
            (channel < 20 && (task7(NRF_PPI->CH[channel].TEP) ||
             NRF_PPI->CH[channel].EEP == (uint32_t)&NRF_GPIOTE->EVENTS_IN[7]))) return true;
    }
    return false;
}

bool cat_fem_prepare_rx(void)
{
    if (!requested) return true;
    if (error || suspended || nrf_sdh_is_enabled()) return false;
    if (owned) {
        if (NRF_GPIOTE->CONFIG[7] == CONFIG7 && !foreign_route()) return true;
        error = 2; return false;
    }
    if (NRF_GPIOTE->CONFIG[7] || foreign_route()) { error = 1; return false; }
    NRF_P0->OUTCLR = TXEN;
    NRF_P0->OUTSET = RXEN;
    NRF_P0->DIRSET = RXEN | TXEN;
    NRF_GPIOTE->CONFIG[7] = CONFIG7;
    owned = pins_owned = 1;
    return true;
}

void cat_fem_receive(void)
{
    if (owned && NRF_GPIOTE->CONFIG[7] == CONFIG7) NRF_GPIOTE->TASKS_CLR[7] = 1;
}

static void pause(bool shutdown)
{
    if (!requested) return; /* Bare CAT/stock/DTM have no FEM lifecycle to change. */
    suspended = 1;
    if (nrf_sdh_is_enabled()) return;
    if (owned && NRF_GPIOTE->CONFIG[7] != CONFIG7) {
        error = 2; owned = 0; return; /* Never rewrite a foreign GPIOTE owner. */
    }
    if (owned) {
        NRF_GPIOTE->TASKS_CLR[7] = 1;
        NRF_GPIOTE->CONFIG[7] = 0;
    }
    owned = 0;
    if (!pins_owned || error) return;
    /* Releasing GPIOTE does not justify floating its CMOS control inputs.
     * SD handoff preserves the overlay's RX-on/TX-off GPIO state. Explicit
     * reset/DFU instead drives BOTH low, including after an earlier handoff. */
    NRF_P0->OUTCLR = TXEN | (shutdown ? RXEN : 0u);
    if (!shutdown) NRF_P0->OUTSET = RXEN;
    NRF_P0->DIRSET = RXEN | TXEN;
}

void cat_fem_suspend(void) { pause(false); }
void cat_fem_shutdown(void) { pause(true); }

void cat_fem_resume(void) { if (!nrf_sdh_is_enabled()) suspended = 0; }

static void rfx_rx(void);
static void rfx_tx(void)
{
    NRF_GPIOTE->TASKS_CLR[7] = 1;
    /* This restores PA state BEFORE the bounded deferred-hop callback. */
    on_radio_disabled_rx_ack();
    if (on_radio_disabled == on_radio_disabled_rx) on_radio_disabled = rfx_rx;
}

static void rfx_rx(void)
{
    if (NRF_RADIO->CRCSTATUS) NRF_GPIOTE->TASKS_SET[7] = 1;
    on_radio_disabled_rx();
    if (on_radio_disabled == on_radio_disabled_rx_ack) on_radio_disabled = rfx_tx;
}

void (*cat_fem_rx_callback(void))(void)
{ return owned ? rfx_rx : on_radio_disabled_rx; }
