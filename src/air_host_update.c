/*
 * Dongle: the main-loop part of the air layer: who is connected, who may connect.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_host_update           0x29ED4
 *   air_host_stop             0x29D5C
 *   air_host_new_challenge    0x291D4
 *   air_pipe_flush            0x29508
 *   air_pending_free          0x29578
 *   air_host_count_connected  0x29900
 *   air_pairing_schedule      0x29930
 *   air_host_take_wakeup      0x29B00
 *   air_host_offer_put        0x29B18
 *   air_counter_reset         0x2A604
 *   air_host_set_connecting   0x2A630
 *   air_host_set_pairing      0x2A658
 *   air_pipe_set_enabled      0x2A690
 *   air_host_listen_update    0x2A994
 *   air_report_link_lost      0x2ADF4
 * Names: air_host_stop is Valve's (log text); the others are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * The three pipes the air layer knows:
 *   0  the address every dongle has ("VORTY").  Listened to only while pairing is
 *      on.  The acknowledgement carries the dongle's offer; what the device sends
 *      here is not looked at.
 *   1  the dongle's own address.  Listened to while no device is connected.
 *      Requests to connect arrive here (air_connect_packet).
 *   2  the one device.  The tables have room for no other.
 */
#include "nrf.h"
#include "cat_hop.h"
#include "cat_rx_handoff.h"
#include "air_host.h"
#include "nrf_esb_valve.h"

#define AIR_LOG_ERROR 0x000D0001u

/*
 * Called by every pass of the main loop.  The tick sets air_update_window; this
 * function serves one tick and clears it.  A tick that is not served before the
 * next one is lost for everything below (air_tick only logs it), so the times
 * counted here stretch when the main loop is slow.
 */
void air_host_update(void)
{
    air_pipe_crypto_t *link;
    uint32_t pipe;
    uint8_t nested;
    union {
        uint8_t bytes[8];
        uint32_t words[2];
    } message;

    /* Only main consumes this one-bit mailbox; the ISRs only set it.
     * Clear a pending event at the start of its service. A tick posted
     * after an empty read, or after the clear, belongs to a later pass.
     * Multiple posts before the clear still coalesce. */
    volatile uint8_t *const window = &air_update_window;
    const bool update_due = *window != 0;
    if (update_due) {
        *window = 0;

        /* Device pipes are served in turn, one per tick.  There is one. */
        air_host_expected_pipe++;
        if (air_host_expected_pipe == AIR_PIPE_COUNT) {
            air_host_expected_pipe = AIR_PIPE_FIRST_DEVICE;
        }

        /* The timeouts: pipe n in tick n of a round. */
        air_timeout_round++;
        if (air_timeout_round == AIR_TIMEOUT_ROUND_TICKS) {
            air_timeout_round = 0;
        }
        if (air_timeout_round < AIR_PIPE_COUNT) {
            pipe = air_timeout_round;
            link = &air_pipe_crypto[pipe];
            uint32_t irq_mask = __get_PRIMASK();
            bool expired_now = false;
            __disable_irq();
            if (link->timeout != 0 && --link->timeout == 0) {
                link->state |= AIR_PIPE_TIMED_OUT;
                expired_now = true;
            }
            __set_PRIMASK(irq_mask);
            if (expired_now && (air_debug_flags & AIR_DEBUG_LINK_EVENTS)) {
                nrf_log_frontend_std_1(AIR_LOG_INFO, "timed out pipe %d", pipe);
            }
        }
    }

    /* Pairing: the timeout of pipe 0 ends it; so does a device that connects. */
    if (air_pairing_enabled && (air_pipe_crypto[AIR_PIPE_PAIRING].state & AIR_PIPE_TIMED_OUT)) {
        if (air_debug_flags & AIR_DEBUG_LINK_EVENTS) {
            nrf_log_frontend_std_0(AIR_LOG_INFO, "Pairing timed out");
        }
        air_cancel_pairing = 1;
        air_pipe_crypto[AIR_PIPE_PAIRING].state &= (uint8_t)~AIR_PIPE_TIMED_OUT;
    }
    if (air_cancel_pairing) {
        air_pipe_crypto[AIR_PIPE_PAIRING].timeout = 0;
        air_cancel_pairing = 0;
        air_host_set_pairing(0);
        air_host_listen_update();
    } else if (air_schedule_pairing) {
        air_schedule_pairing = 0;
        /* PAIR-TIMEOUT-001: a request of the PC starts from a quiet pipe 0.  Stock
         * leaves the timer of pipe 0 running when pairing ends other than by that
         * timer (a stop from the PC, a device that connects); it runs out later
         * with pairing off, and the stale TIMED_OUT then cancels the next search
         * in the pass after it is switched on.  Only the main loop writes pipe 0. */
        air_pipe_crypto[AIR_PIPE_PAIRING].timeout = 0;
        air_pipe_crypto[AIR_PIPE_PAIRING].state &= (uint8_t)~AIR_PIPE_TIMED_OUT;
        if (air_schedule_pairing_enable && air_host_count_connected() != 1) {
            air_pipe_crypto[AIR_PIPE_PAIRING].timeout = air_pairing_timeout;
            if (air_debug_flags & AIR_DEBUG_LINK_EVENTS) {
                nrf_log_frontend_std_0(AIR_LOG_INFO, "Pairing started");
            }
        }
        air_host_set_pairing(air_schedule_pairing_enable);
    }

    if (!update_due) {
        return;
    }

    pipe = air_host_expected_pipe;
    link = &air_pipe_crypto[pipe];
    bool expire_link = false;
    if (link->state & AIR_PIPE_TIMED_OUT) {
        /*
         * Nothing accepted from the device for AIR_LINK_TIMEOUT rounds: the dongle
         * forgets the connection.  The pipe is closed, its keys and counters stop
         * being used, everything queued for the device is thrown away, and the PC
         * is told (air_report_link_lost).  Listening on pipe 1 comes back below,
         * in air_host_listen_update; the device has to connect anew.
         */
        nested = 0;
        app_util_critical_region_enter(&nested);
        /* LINK-TIMEOUT-001: RX may have refreshed timeout after the flag was
         * set or while we were entering this existing critical section. */
        if (link->timeout == 0) {
            link->state = 0;
            link->timeout = 0;
            air_pipe_set_enabled(pipe, 0);
            air_pipe_flush(pipe);
            expire_link = true;
        } else {
            link->state &= (uint8_t)~AIR_PIPE_TIMED_OUT;
        }
        app_util_critical_region_exit(nested);
    }
    if (expire_link) {
        air_host_set_all_flags |= AIR_PIPE_TELL_CONNECTED;
        air_host_new_challenge();
        air_report_link_lost((uint8_t)(pipe - AIR_PIPE_FIRST_DEVICE));
    } else {
        /* Once after connecting: tell the device when this firmware was built. */
        if ((link->state & (AIR_PIPE_VERSION_SENT | AIR_PIPE_KEYS_VALID)) == AIR_PIPE_KEYS_VALID) {
            message.words[0] = 0;
            message.bytes[0] = AIR_CONTROL_VERSION;
            message.bytes[1] = 0;
            message.words[1] = firmware_build_time;
            if (air_tx_put(pipe, &message, 8, AIR_PACKET_CONTROL)) {
                air_pipe_crypto[air_host_expected_pipe].state |= AIR_PIPE_VERSION_SENT;
            }
        }
        pipe = air_host_expected_pipe;
        link = &air_pipe_crypto[pipe];
        if ((link->state & (AIR_PIPE_VERSION_SENT | AIR_PIPE_UP_REPORTED | AIR_PIPE_KEYS_VALID)) ==
            (AIR_PIPE_VERSION_SENT | AIR_PIPE_KEYS_VALID)) {
            link->state |= AIR_PIPE_UP_REPORTED;
        }
        /* After any change: tell the device how many devices are connected. */
        pipe = air_host_expected_pipe;
        link = &air_pipe_crypto[pipe];
        if (link->state & AIR_PIPE_TELL_CONNECTED) {
            uint32_t queued = 1;

            if (link->state & AIR_PIPE_KEYS_VALID) {
                message.bytes[0] = AIR_CONTROL_NUM_CONNECTED;
                message.bytes[1] = (uint8_t)air_host_count_connected();
                queued = air_tx_put(pipe, &message, 2, AIR_PACKET_CONTROL);
            }
            if (queued) {
                air_pipe_crypto[air_host_expected_pipe].state &= (uint8_t)~AIR_PIPE_TELL_CONNECTED;
            }
        }
    }

    air_tx_service(air_host_expected_pipe);
    air_host_listen_update();
    /* Pipes 0 and 1 always have the offer ready as their answer. */
    if (air_pairing_enabled && !air_tx_is_busy(AIR_PIPE_PAIRING)) {
        air_host_offer_put(AIR_PIPE_PAIRING);
    }
    if (air_connecting_enabled && !air_tx_is_busy(AIR_PIPE_CONNECT)) {
        air_host_offer_put(AIR_PIPE_CONNECT);
    }
    air_tx_service(AIR_PIPE_PAIRING);
    air_tx_service(AIR_PIPE_CONNECT);

    if (air_host_set_all_flags != 0) {
        uint8_t flags = air_host_set_all_flags;

        for (pipe = AIR_PIPE_FIRST_DEVICE; pipe < AIR_PIPE_COUNT; pipe++) {
            air_pipe_crypto[pipe].state |= flags;
        }
        air_host_set_all_flags = 0;
    }
}

/* The radio off, the connection forgotten.  (USB suspend and the console call this.) */
void air_host_stop(void)
{
    uint8_t nested;
    uint32_t pipe;

    nrf_log_frontend_std_0(AIR_LOG_INFO, "air_host_stop");
    if (!air_host_running) {
        nrf_log_frontend_std_0(AIR_LOG_ERROR, "air_host_stop called when not running");
        return;
    }
    nested = 0;
    app_util_critical_region_enter(&nested);
    air_host_running = 0;
    cat_hop_cancel();
    nrf_esb_halt();
    cat_rx_handoff_reset(); /* Explicit stop, NOT ordinary per-hop halt. */
    /* A packet that waits for the event handler is dropped. */
    NVIC->ICER[0] = 1u << SWI1_EGU1_IRQn;
    __DSB();
    __ISB();
    NVIC->ICPR[0] = 1u << SWI1_EGU1_IRQn;
    NVIC->ISER[0] = 1u << SWI1_EGU1_IRQn;
    air_host_wakeup_pending = 0;
    air_pairing_enabled = 0;
    air_connecting_enabled = 0;
    radio_pipe_disable(0xFF);
    for (pipe = AIR_PIPE_FIRST_DEVICE; pipe < AIR_PIPE_COUNT; pipe++) {
        air_pipe_crypto[pipe].state = 0;
        air_pipe_crypto[pipe].timeout = 0;
        air_pipe_flush(pipe);
        air_report_link_lost((uint8_t)(pipe - AIR_PIPE_FIRST_DEVICE));
    }
    app_util_critical_region_exit(nested);
}

/*
 * Eight new random bytes for the offer, and the offers that wait are withdrawn.
 * The bytes live in the IV field of pipe 1.  A request to connect is encrypted
 * with them, so a recorded request is of no use after this.
 */
void air_host_new_challenge(void)
{
    random_vector_generate(air_pipe_crypto[AIR_PIPE_CONNECT].iv, 8);
    air_pipe_flush(AIR_PIPE_PAIRING);
    air_pipe_flush(AIR_PIPE_CONNECT);
    air_connect_req_seen = 0;
}

/* Throw away all that waits on a pipe, in either direction. */
void air_pipe_flush(uint32_t pipe)
{
    uint8_t nested = 0;

    app_util_critical_region_enter(&nested);
    air_tx_drop(pipe);
    air_ack_slot_free(pipe, AIR_ACK_SLOT0_QUEUED | AIR_ACK_TOGGLE_SET_SEEN, 0);
    air_ack_slot_free(pipe, AIR_ACK_SLOT1_QUEUED | AIR_ACK_TOGGLE_CLEAR_SEEN, 1);
    air_pending_free(pipe);
    app_util_critical_region_exit(nested);
}

/* Drop the parts of a long message from the device received so far. */
void air_pending_free(uint32_t pipe)
{
    air_pipe_device_t *device = &air_pipe_device[pipe];
    uint8_t nested = 0;
    uint32_t place;

    app_util_critical_region_enter(&nested);
    for (place = 0; place < sizeof(device->pending); place++) {
        if (device->pending[place] != 0) {
            air_block_free(device->pending[place]);
            device->pending[place] = 0;
        }
    }
    app_util_critical_region_exit(nested);
}

uint32_t air_host_count_connected(void)
{
    uint8_t count = 0;
    uint32_t pipe;

    for (pipe = AIR_PIPE_FIRST_DEVICE; pipe < AIR_PIPE_COUNT; pipe++) {
        if (air_pipe_crypto[pipe].state & AIR_PIPE_KEYS_VALID) {
            count++;
        }
    }
    return count;
}

/* A request of the PC to start or to end pairing; air_host_update carries it out. */
void air_pairing_schedule(uint32_t enable, uint32_t timeout_ms)
{
    air_schedule_pairing = 1;
    air_schedule_pairing_enable = (uint8_t)enable;
    air_pairing_timeout = (uint16_t)(timeout_ms * 1000u / (AIR_TIMEOUT_ROUND_TICKS * AIR_TICK_US));
}

uint32_t air_host_take_wakeup(void)
{
    if (air_host_wakeup_pending) {
        air_host_wakeup_pending = 0;
        return 1;
    }
    return 0;
}

/*
 * The offer, the answer to any packet on pipe 0 or 1: the eight random bytes of
 * the moment, and the dongle's address with the number of the pipe the device is
 * to use in its lowest three bits (on pipe 0: no number).  21 bytes, not
 * encrypted.
 */
void air_host_offer_put(uint32_t pipe)
{
    struct {
        uint8_t challenge[8];
        uint8_t address[5];
        uint8_t zero[8];
    } offer;
    uint32_t free_pipe = 0;
    uint32_t index;

    if (pipe == AIR_PIPE_CONNECT) {
        for (free_pipe = AIR_PIPE_FIRST_DEVICE; free_pipe < AIR_PIPE_COUNT; free_pipe++) {
            if (!(air_pipe_crypto[free_pipe].state & AIR_PIPE_KEYS_VALID)) {
                break;
            }
        }
        if (free_pipe == AIR_PIPE_COUNT) {
            free_pipe = 0;
        }
    }
    for (index = 0; index < sizeof(offer.challenge); index++) {
        offer.challenge[index] = air_pipe_crypto[AIR_PIPE_CONNECT].iv[index];
    }
    for (index = 0; index < sizeof(offer.address); index++) {
        offer.address[index] = air_host_address[index];
    }
    for (index = 0; index < sizeof(offer.zero); index++) {
        offer.zero[index] = 0;
    }
    offer.address[0] |= (uint8_t)free_pipe;
    air_tx_put(pipe, &offer, sizeof(offer), AIR_PACKET_REPORT);
}

/* Both packet counters of a pipe start from zero; bit 7 marks the direction to the device. */
void air_counter_reset(uint32_t pipe)
{
    air_pipe_crypto_t *link = &air_pipe_crypto[pipe];
    uint32_t index;

    for (index = 0; index < sizeof(link->pktctr_to_host); index++) {
        link->pktctr_to_host[index] = 0;
        link->pktctr_to_device[index] = 0;
    }
    link->pktctr_to_device[4] = 0x80;
}

/* Listen on pipe 1 or not.  Switching it on makes a new challenge. */
void air_host_set_connecting(uint32_t enable)
{
    if (air_connecting_enabled != enable) {
        air_connecting_enabled = (uint8_t)enable;
        if (enable) {
            air_host_new_challenge();
            /* PAIR-SESSION-001: only a newly opened connecting session, not
             * every challenge reset. Successful assignment also changes the
             * challenge and must retain its outstanding retry ACK. */
            uint32_t irq_mask = __get_PRIMASK();
            __disable_irq();
            m_rx_pipe_info[AIR_PIPE_PAIRING].pid = UINT8_MAX;
            m_rx_pipe_info[AIR_PIPE_CONNECT].pid = UINT8_MAX;
            __set_PRIMASK(irq_mask);
        }
        air_pipe_set_enabled(AIR_PIPE_CONNECT, enable);
    }
}

/* Listen on pipe 0 or not.  Never while a device is connected. */
void air_host_set_pairing(uint32_t enable)
{
    uint8_t on = (enable && air_host_count_connected() != 1) ? 1 : 0;

    if (air_pairing_enabled != on) {
        air_pairing_enabled = on;
        if (on) {
            air_host_set_connecting(1);
        }
        air_pipe_set_enabled(AIR_PIPE_PAIRING, on);
    }
}

/*
 * The set of pipes changes in nrf_esb's table only (hal_nrf.c); the radio takes
 * it over when it is started next, at the following tick.  The event interrupt
 * is held off meanwhile.
 */
void air_pipe_set_enabled(uint32_t pipe, uint32_t enable)
{
    NVIC->ICER[0] = 1u << SWI1_EGU1_IRQn;
    if (enable) {
        radio_pipe_enable(pipe);
    } else {
        radio_pipe_disable(pipe);
    }
    NVIC->ISER[0] = 1u << SWI1_EGU1_IRQn;
}

/* Pipe 1 is listened to exactly while the device pipe has no device. */
void air_host_listen_update(void)
{
    uint32_t count = air_host_count_connected();

    air_host_num_connected = (uint8_t)count;
    air_host_set_connecting(count != 1);
    if (!air_connecting_enabled) {
        air_host_set_pairing(0);
    }
}

/*
 * Tell the PC that the device is gone: report 0x26 with the value 1 instead of
 * reports (air_report_send), and the reply the PC may be waiting for will not
 * come.
 */
void air_report_link_lost(uint32_t device)
{
    if (device==0) cat_rx_handoff_reset();
    if (device == 0) {
        uint32_t fence_mask=__get_PRIMASK();
        __disable_irq();
        air_report_read=air_report_write; /* Only the session that just ended. */
        air_report_status=1;
        __set_PRIMASK(fence_mask);
        if (gfr_state == 0) {
            gfr_state = GFR_NONE;
            gfr_report_id = 0;
        }
        if (gfr_reply_state == 0) {
            gfr_reply_state = 0xFF;
        }
        usb_unused_008 = 0;
    }
}
