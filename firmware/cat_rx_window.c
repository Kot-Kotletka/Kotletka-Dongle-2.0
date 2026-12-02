/* Bounded RX guard, always on: a hop tick that falls inside a reception in
 * progress (ADDRESS seen in PRX) is deferred until that packet ends with an
 * ACK, a rejection or a halt. No-ADDRESS packets are not observable here.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_rx_window.h"

static volatile struct {
    uint32_t ready, seen;
} rx_window;

static void clear_packet(void)
{
    rx_window.seen = 0;
}

void cat_rx_window_reset(void)
{
    rx_window.ready = 0;
    clear_packet();
    rx_window.ready = 1;
}

void cat_rx_window_begin(void)
{
    if (!rx_window.ready) return;
    clear_packet();
    /* Sticky TX ADDRESS/END must not be mistaken for a new in-flight RX.
     * Called before RXEN, or in the existing ACK->RX ramp-up callback. */
    NRF_RADIO->EVENTS_ADDRESS = 0;
    NRF_RADIO->EVENTS_END = 0;
}

/* Called from the RAM-resident ADDRESS branch, after the stock power write.
 * Keep it RAM-resident as well, and never call a flash function from here. */
__attribute__((section(".ramfunc.rx_window_address"))) void cat_rx_window_address(void)
{
    if (!rx_window.ready || rx_window.seen || m_nrf_esb_mainstate != NRF_ESB_STATE_PRX) return;
    rx_window.seen = 1;
}

void cat_rx_window_reject(void)
{
    clear_packet(); /* RX was restarted: an old ADDRESS is no longer active. */
}

bool cat_rx_window_active(void)
{
    if (!rx_window.ready || m_nrf_esb_mainstate != NRF_ESB_STATE_PRX) return false;
    if (!rx_window.seen && NRF_RADIO->EVENTS_ADDRESS) {
        /* ADDRESS whose interrupt has not been served yet: a packet in progress. */
        rx_window.seen = 1;
    }
    return rx_window.seen != 0;
}
