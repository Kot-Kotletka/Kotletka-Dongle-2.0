/*
 * Dongle: a received packet on its way from nrf_esb to the code that uses it.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   nrf_esb_event_handler      0x420A0
 *   air_radio_event            0x29B88 (reached only from nrf_esb_event_handler)
 *   air_packet_counter_next    0x2A6B8
 *   air_ack_delivered          0x2A378
 *   air_ack_slot_free          0x29544
 *   air_ack_slot_set_sequence  0x2A1A0
 *   air_block_free             0x351EC
 * Names: nrf_esb_event_handler is the usual name of this function in Nordic's
 * examples and fits its place in the image; the others are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * All of this runs in the event interrupt of nrf_esb (SWI1, priority 3, the same
 * as the tick), after the acknowledgement has been chosen and sent by the radio
 * interrupt.  Nothing here can change what the device hears as the answer to the
 * packet being handled; it prepares the answers to the next ones.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"

/* The packet as nrf_esb gave it, read by the hal_nrf functions (hal_nrf.c). */
extern nrf_esb_payload_t hal_nrf_rx_payload;

/*
 * nrf_esb calls this for every packet it has kept.  It makes the event look like
 * an interrupt of the nRF24L01 radio for the code below, which was written for
 * that chip.
 */
void nrf_esb_event_handler(nrf_esb_evt_t const *p_event)
{
    switch (p_event->evt_id) {
    case 0: /* the SDK's "sent" and "failed": never raised by Valve's nrf_esb */
    case 1:
        break;
    case NRF_ESB_EVENT_RX_RECEIVED:
        if (nrf_esb_read_rx_payload(&hal_nrf_rx_payload)!=NRF_SUCCESS) break;
        hal_nrf_status = (uint8_t)(HAL_NRF_STATUS_RX_DR |
                                   ((hal_nrf_rx_payload.pipe & 7u) << HAL_NRF_STATUS_RX_P_NO_SHIFT));
        air_radio_event();
        break;
    default:
        break;
    }
}

/*
 * One received packet.
 *
 * A device pipe with valid keys: the packet counter is rebuilt from the three
 * bits in the header, the packet is decrypted and checked, and then handled by
 * its type (air_report.c, air_packets.c).  Pipe 1 goes to air_connect_packet.
 * Pipe 0 and device pipes without keys are ignored.
 */
void air_radio_event(void)
{
    uint8_t status = hal_nrf_clear_irq_flags_get_status();

    if (status & HAL_NRF_STATUS_RX_DR) {
        uint32_t pipe = (status >> HAL_NRF_STATUS_RX_P_NO_SHIFT) & 7u;
        uint32_t width = hal_nrf_read_rx_payload_width();

        /* An application packet needs its header and a real pipe-table slot.
         * This is after the RF ACK path: empty discovery probes may still be
         * acknowledged, but cannot turn width-1 into 255 or reuse stale data. */
        if (pipe < AIR_PIPE_COUNT && width != 0 && width <= NRF_ESB_MAX_PAYLOAD_LENGTH) {
            /* The first byte on the air is the header; the CCM layout wants the
             * length and an unused byte between it and the data. */
            hal_nrf_read_rx_payload(width, &air_rx_packet.unused);
            air_rx_packet.header = air_rx_packet.unused;
            air_rx_packet.length = (uint8_t)(width - 1u);
            air_rx_packet.unused = 0;

            if (pipe >= AIR_PIPE_FIRST_DEVICE && (air_pipe_crypto[pipe].state & AIR_PIPE_KEYS_VALID)) {
                air_pipe_crypto_t *link = &air_pipe_crypto[pipe];
                uint8_t counter[5];

                if (!air_packet_counter_next(counter, link->pktctr_to_host, air_rx_packet.header)) {
                    /*
                     * The counter bits are those of the last accepted packet, so
                     * for the cipher this is the same packet again.  (A repeat with
                     * the same PID and CRC never gets here: nrf_esb drops it.)  Only
                     * the news about our answers is taken from it; the link timeout
                     * is not restarted.
                     */
                    air_ccm_set(link->key, link->iv, link->pktctr_to_host);
                    if (air_ccm_decrypt_rx_packet()) {
                        air_ack_delivered(pipe, air_rx_packet.header);
                    }
                } else {
                    air_ccm_set(link->key, link->iv, counter);
                    if (air_ccm_decrypt_rx_packet()) {
                        uint32_t accepted = 1;

                        switch (air_rx_packet.header & AIR_HEADER_TYPE_MSK) {
                        case AIR_PACKET_REPORT:
                            air_report_push((uint8_t)(pipe - AIR_PIPE_FIRST_DEVICE));
                            break;
                        case AIR_PACKET_CONTROL:
                            air_control_packet(pipe);
                            break;
                        case AIR_PACKET_FRAGMENT:
                            accepted = air_fragment_packet(pipe);
                            break;
                        case AIR_PACKET_LAST_FRAGMENT:
                            air_last_fragment_packet(pipe);
                            break;
                        }
                        air_ack_delivered(pipe, air_rx_packet.header);

                        if (accepted) {
                            uint8_t nested;

                            link->pktctr_to_host[0] = counter[0];
                            link->pktctr_to_host[1] = counter[1];
                            link->pktctr_to_host[2] = counter[2];
                            link->pktctr_to_host[3] = counter[3];
                            link->pktctr_to_host[4] = counter[4];
                            /* The answers that wait must carry the new counter bits. */
                            nested = 0;
                            app_util_critical_region_enter(&nested);
                            air_ack_slot_set_sequence(pipe, AIR_ACK_SLOT0_QUEUED, 0);
                            air_ack_slot_set_sequence(pipe, AIR_ACK_SLOT1_QUEUED, 1);
                            app_util_critical_region_exit(nested);
                        }
                        link->timeout = AIR_LINK_TIMEOUT;
                    }
                }
            } else if (pipe == AIR_PIPE_CONNECT) {
                air_connect_packet();
            }
        }
    }
    NVIC_EnableIRQ(SWI1_EGU1_IRQn);
}

/*
 * The 39-bit packet counter of the CCM cipher is not sent; the header carries its
 * lowest three bits.  This rebuilds the whole counter from the last accepted one:
 * the bits from the header replace the lowest three, and when they are lower than
 * before, the counter is taken to have gone round once.
 *
 * So this code follows the device only while the device's counter is at most
 * seven ahead of the last accepted packet.  Eight ahead looks like no change;
 * further ahead gives a counter that is 8 too low, and the MIC check fails.  The
 * acknowledgement carries the three bits of the last accepted counter back to the
 * device (air_send_ack_slot); what the device does with them is on its side.
 *
 * Returns 0 when the three bits have not changed.
 */
uint32_t air_packet_counter_next(uint8_t *counter, const uint8_t *last, uint32_t header)
{
    uint32_t sequence = (header & AIR_HEADER_SEQUENCE_MSK) >> AIR_HEADER_SEQUENCE_SHIFT;
    uint32_t last_sequence = last[0] & 7u;
    uint32_t low;

    if (last_sequence == sequence) {
        return 0;
    }
    low = (last[0] & ~7u) | sequence;
    counter[0] = (uint8_t)low;
    counter[1] = last[1];
    counter[2] = last[2];
    counter[3] = last[3];
    counter[4] = last[4];

    if (sequence < last_sequence) {
        low = (uint8_t)(low + 8u);
        counter[0] = (uint8_t)low;
        if (low == sequence && ++counter[1] == 0 && ++counter[2] == 0 && ++counter[3] == 0) {
            /* The top byte has 7 bits of the counter; bit 7 is the direction. */
            counter[4] = (uint8_t)(((counter[4] + 1u) & 0x7Fu) | (counter[4] & 0x80u));
        }
    }
    return 1;
}

/*
 * The device tells with one bit of every header which of the two answer places it
 * wants next (air_build_ack).  When the bit has been seen in both positions, the
 * device has moved on, so it has received the answer of the other place, and that
 * place is freed.
 */
void air_ack_delivered(uint32_t pipe, uint32_t header)
{
    uint8_t state = air_ack_payload_state[pipe];

    if (header & AIR_HEADER_ACK_TOGGLE) {
        state |= AIR_ACK_TOGGLE_SET_SEEN;
        air_ack_payload_state[pipe] = state;
        if (state & AIR_ACK_TOGGLE_CLEAR_SEEN) {
            air_ack_slot_free(pipe, AIR_ACK_SLOT1_QUEUED | AIR_ACK_TOGGLE_CLEAR_SEEN, 1);
        }
    } else {
        state |= AIR_ACK_TOGGLE_CLEAR_SEEN;
        air_ack_payload_state[pipe] = state;
        if (state & AIR_ACK_TOGGLE_SET_SEEN) {
            air_ack_slot_free(pipe, AIR_ACK_SLOT0_QUEUED | AIR_ACK_TOGGLE_SET_SEEN, 0);
        }
    }
}

/* The caller already owns the pool lock. A free block is a single list link. */
static void return_block_locked(uint32_t block)
{
    air_ack_block_data(block)[0] = air_block_free_head;
    air_block_free_head = (uint8_t)block;
}

void air_ack_slot_free(uint32_t pipe, uint32_t mask, uint32_t slot)
{
    air_ack_slot_t *queued = &air_ack_payloads[pipe][slot];
    /* RADIO may preempt SWI1: a QUEUED slot must always own its data. The
     * detach and constant-time return are one handoff, even inside a flush.
     * No payload copy, encryption or list traversal under this mask. */
    uint32_t irq_mask = __get_PRIMASK();
    __disable_irq();
    uint8_t block = queued->block;
    air_ack_payload_state[pipe] &= (uint8_t)~mask;
    queued->block = 0;
    if (block) return_block_locked(block);
    __set_PRIMASK(irq_mask);
}

/* Put the counter bits of the last accepted packet into an answer that waits. */
void air_ack_slot_set_sequence(uint32_t pipe, uint32_t mask, uint32_t slot)
{
    if (air_ack_payload_state[pipe] & mask) {
        uint8_t *data = air_ack_block_data(air_ack_payloads[pipe][slot].block);

        data[0] = (uint8_t)((data[0] & ~AIR_HEADER_SEQUENCE_MSK) |
                            ((air_pipe_crypto[pipe].pktctr_to_host[0] << AIR_HEADER_SEQUENCE_SHIFT) &
                             AIR_HEADER_SEQUENCE_MSK));
    }
}

/* The free 32-byte blocks form a list: the first byte of a free block is the
 * number of the next one. */
void air_block_free(uint32_t block)
{
    uint8_t nested = 0;

    app_util_critical_region_enter(&nested);
    return_block_locked(block);
    app_util_critical_region_exit(nested);
}
