/* Physical ADDR0 RX, unchanged on-air address and logical pipe 2.
 * ADDR0-DEFAULT-ON-001: on by default since 2026-10-17. Nordic gives
 * ADDR1..7 a ~3 dB worse sensitivity than ADDR0. Pairing, discovery and
 * multi-pipe states keep the stock address slots. CAT_ADDR0_ENABLED=0 builds
 * the stock mapping for an A/B image; there is no runtime command.
 * Each logical pipe keeps its own ACK bytes, including repeat history.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_radio.h"

#ifndef CAT_ADDR0_ENABLED
#define CAT_ADDR0_ENABLED 1
#endif
static struct {
    uint32_t ready, requested, active, saved_base, saved_prefix;
    uint8_t ack[AIR_PIPE_COUNT][36];
} cat_radio;

void cat_radio_reset(void)
{
    uint32_t *words = (void *)&cat_radio;
    for (uint32_t i = 0; i < sizeof(cat_radio)/4; ++i) words[i] = 0;
    cat_radio.requested = CAT_ADDR0_ENABLED != 0;
    cat_radio.ready = 1;
}

uint8_t *cat_radio_ack_buffer(uint32_t pipe)
{
    if (!cat_radio.ready) return m_tx_payload_buffer;
    return pipe < AIR_PIPE_COUNT ? cat_radio.ack[pipe] : NULL;
}

uint32_t cat_radio_logical_pipe(uint32_t physical)
{ return physical == 0 && cat_radio.active ? AIR_PIPE_FIRST_DEVICE : physical; }
/* Inverse of the mapping in cat_radio_rx_mask, for host pages that report RX
 * addresses: the coordinator reads bit 0 as the discovery pipe. */
uint32_t cat_radio_logical_mask(uint32_t physical)
{ return cat_radio.active && (physical & 1u) ? (physical & ~1u) | 4u : physical; }

/* Caller is replacing ALL hardware address registers from the logical shadow. */
void cat_radio_address_changed(void) { cat_radio.active = 0; }

void cat_radio_release(void)
{
    if (!cat_radio.active || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) return;
    uint32_t prefixes = NRF_RADIO->PREFIX0;
    if (NRF_RADIO->BASE0 == NRF_RADIO->BASE1 &&
        (prefixes & 255u) == ((prefixes >> 16) & 255u)) {
        NRF_RADIO->BASE0 = cat_radio.saved_base;
        NRF_RADIO->PREFIX0 = (prefixes & ~255u) | cat_radio.saved_prefix;
    }
    cat_radio.active = 0;
}

uint32_t cat_radio_rx_mask(uint32_t logical)
{
    if (!cat_radio.ready || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) return logical;
    /* The last requested enable value survives auto-close. Only a pending
     * transition or a currently open pairing window needs the stock slots. */
    bool eligible = cat_radio.requested && (logical & ~2u) == 4u &&
        !air_schedule_pairing && !air_pairing_enabled;
    if (!eligible) { cat_radio_release(); return logical; }
    uint32_t prefixes = NRF_RADIO->PREFIX0;
    if (!cat_radio.active) {
        cat_radio.saved_base = NRF_RADIO->BASE0;
        cat_radio.saved_prefix = prefixes & 255u;
    }
    NRF_RADIO->BASE0 = NRF_RADIO->BASE1;
    NRF_RADIO->PREFIX0 = (prefixes & ~255u) | ((prefixes >> 16) & 255u);
    cat_radio.active = 1;
    return (logical & ~4u) | 1u;
}
