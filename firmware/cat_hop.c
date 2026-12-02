/* Defer one physical hop until the current ACK ends. Logical hop time still
 * advances; a missing completion is escaped at the very next timer callback.
 * Phase publication, ACK-state decision and radio halt form one transaction.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_hop.h"
#include "cat_rx_window.h"

static volatile uint32_t pending;

void cat_hop_cancel(void) { pending = 0; }

void cat_hop_tick(uint32_t elapsed)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    air_channel_phase = (air_channel_phase + elapsed % AIR_HOP_COUNT) % AIR_HOP_COUNT;
    if (!air_host_running) {
        pending = 0;
        __set_PRIMASK(mask);
        return;
    }
    bool ack_active = m_nrf_esb_mainstate == NRF_ESB_STATE_PRX_SEND_ACK;
    if (!pending && (ack_active || cat_rx_window_active())) {
        pending = ack_active ? 1u : 2u;
        __set_PRIMASK(mask);
    } else {
        pending = 0;
        (void)nrf_esb_halt();
        __set_PRIMASK(mask);
        nrf_esb_open_current_hop();
    }
    if (air_update_window && (air_debug_flags & AIR_DEBUG_LINK_EVENTS))
        nrf_log_frontend_std_0(AIR_LOG_INFO, "!!! air update didn't run");
    air_update_window = 1;
}

void cat_hop_after_ack(void)
{
    if (!pending) return;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    pending = 0;
    if (!air_host_running) { __set_PRIMASK(mask); return; }
    (void)nrf_esb_halt();
    __set_PRIMASK(mask);
    nrf_esb_open_current_hop();
    /* Only cat_hop_tick publishes the protocol tick. Finishing its
     * deferred RF operation does not publish a second main-loop update. */
}

bool cat_hop_rx_deferred(void) { return pending == 2; }
void cat_hop_after_rx_rejected(void)
{
    /* CRC/early/length rejection has no ACK callback. Do not leave its deferred
     * hop waiting for a callback that will never happen. */
    if (pending == 2) cat_hop_after_ack();
}
