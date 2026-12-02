/* RX-HANDOFF-001: RADIO is the sole producer; SWI1 the sole consumer.
 * The reader owns its slot through the LAST byte copied, then publishes release.
 * No masking/spinning/retry loop in the copy. Never replace a queued packet.
 * This is the RF->software queue, NOT the separate USB report ring.
 */
#include "nrf.h"
#include "air_host.h"
#include "cat_rx_handoff.h"

static nrf_esb_payload_t rx_handoff_slots[CAT_RX_HANDOFF_CAPACITY];
static volatile uint32_t rx_handoff_produced, rx_handoff_consumed;
static uint8_t latest_rssi;
volatile uint32_t cat_rx_handoff_full, cat_rx_handoff_discarded;
_Static_assert((CAT_RX_HANDOFF_CAPACITY & (CAT_RX_HANDOFF_CAPACITY-1u)) == 0,
               "RX handoff capacity must be a power of two");

uint32_t cat_rx_handoff_pending(void)
{
    /* SWI's consumer cannot change underneath itself. A cold CLI reader can
     * be interrupted by it, so retry a changed release index without masking. */
    uint32_t first,end;
    do {
        first=rx_handoff_consumed; end=rx_handoff_produced;
        __DMB();
    } while (first!=rx_handoff_consumed);
    return end-first;
}
bool cat_rx_handoff_has_space(void) { return rx_handoff_produced-rx_handoff_consumed < CAT_RX_HANDOFF_CAPACITY; }
uint8_t cat_rx_handoff_rssi(void) { return latest_rssi; }

uint32_t cat_rx_handoff_push(uint8_t pipe, uint8_t pid)
{
    uint32_t length=m_rx_payload_buffer[0], at=rx_handoff_produced;
    if (length>NRF_ESB_MAX_PAYLOAD_LENGTH) return NRF_ERROR_INVALID_LENGTH;
    if (at-rx_handoff_consumed>=CAT_RX_HANDOFF_CAPACITY) return NRF_ERROR_BUSY;
    nrf_esb_payload_t *slot=&rx_handoff_slots[at & (CAT_RX_HANDOFF_CAPACITY-1u)];
    slot->length=(uint8_t)length;
    __aeabi_memcpy(slot->data,&m_rx_payload_buffer[2],length);
    slot->pipe=pipe; slot->pid=pid;
    slot->noack=!(m_rx_payload_buffer[1]&1u);
    slot->rssi=(int8_t)NRF_RADIO->RSSISAMPLE;
    /* Diagnostic ACK completion must use the RX sample even after a session
     * flush, or after the consumer already released this queue entry. */
    latest_rssi=(uint8_t)slot->rssi;
    __DMB();
    rx_handoff_produced=at+1u;
    ++m_count_rx_events; /* Existing successful-publication counter, not another hot statistic. */
    return NRF_SUCCESS;
}

uint32_t cat_rx_handoff_read(nrf_esb_payload_t *out)
{
    if (!out) return NRF_ERROR_NULL;
    uint32_t at=rx_handoff_consumed;
    if (at==rx_handoff_produced) return NRF_ERROR_BUSY;
    __DMB();
    const nrf_esb_payload_t *slot=&rx_handoff_slots[at & (CAT_RX_HANDOFF_CAPACITY-1u)];
    /* The writer cannot reclaim this slot until consumed advances. */
    if (slot->length>NRF_ESB_MAX_PAYLOAD_LENGTH) {
        /* Keep RX-LENGTH-001's defensive bound even for corrupted private RAM. */
        out->length=NRF_ESB_MAX_PAYLOAD_LENGTH+1u; out->pipe=AIR_PIPE_FIRST_DEVICE;
        __DMB(); rx_handoff_consumed=at+1u; ++m_count_rx_reads;
        return NRF_ERROR_INVALID_LENGTH;
    }
    out->length=slot->length; out->pipe=slot->pipe; out->rssi=slot->rssi;
    out->pid=slot->pid; out->noack=slot->noack;
    __aeabi_memcpy(out->data,slot->data,slot->length);
    __DMB();
    rx_handoff_consumed=at+1u;
    ++m_count_rx_reads;
    return NRF_SUCCESS;
}

void cat_rx_handoff_reset(void)
{
    uint32_t mask=__get_PRIMASK();
    __disable_irq();
    uint32_t end=rx_handoff_produced;
    cat_rx_handoff_discarded+=end-rx_handoff_consumed;
    __DMB();
    rx_handoff_consumed=end;
    __set_PRIMASK(mask);
}
