/*
 * Dongle: what goes into an acknowledgement.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_build_ack           0x2A346
 *   air_send_ack_slot       0x2A9C0
 *   air_ack_block_data      0x35164
 *   radio_send_ack_payload  0x3C63C
 * All names in this file are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * All of this runs in the radio interrupt, after a packet has ended and before the
 * acknowledgement starts.
 */
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_radio.h"

#define DEVICE_HEADER_SLOT_BIT 0x04u /* in the first byte of a packet from the device */
#define ACK_SEQUENCE_SHIFT 4
#define ACK_SEQUENCE_MSK 0x70u

/*
 * Every pipe has two places for an answer to the device.  Bit 2 of the first byte
 * of the device's packet chooses which one is sent now.
 */
void air_build_ack(uint8_t first_byte, uint32_t pipe)
{
    if (first_byte & DEVICE_HEADER_SLOT_BIT) {
        air_send_ack_slot(pipe, 0x01u, 0);
    } else {
        air_send_ack_slot(pipe, 0x02u, 1);
    }
}

void air_send_ack_slot(uint32_t pipe, uint32_t mask, uint32_t slot)
{
    if (air_ack_payload_state[pipe] & mask) {
        const air_ack_slot_t *queued = &air_ack_payloads[pipe][slot];

        radio_send_ack_payload((uint8_t)pipe, air_ack_block_data(queued->block), queued->size);
    } else {
        /* Nothing to say: one byte with the lowest three bits of the counter of the
         * last packet accepted from the device. */
        uint8_t header = (uint8_t)((air_pipe_crypto[pipe].pktctr_to_host[0] << ACK_SEQUENCE_SHIFT) &
                                   ACK_SEQUENCE_MSK);

        /* Same buffer and counter as nrf_esb_write_payload. Do not touch S1
         * (PID/steering) or the cached/queued answer for another pipe. */
        uint8_t *out = cat_radio_ack_buffer((uint8_t)pipe);
        if (out) {
            out[0] = 1;
            out[2] = header;
            ++m_count_ack_payloads;
        }
    }
}

uint8_t *air_ack_block_data(uint32_t block)
{
    return air_ack_blocks[block - 1];
}

void radio_send_ack_payload(uint8_t pipe, const uint8_t *data, uint8_t length)
{
    nrf_esb_payload_t payload;

    /* Bound the local stack object before its first copy, not only the DMA
     * writer called below. An invalid answer must not reuse a stale length. */
    if (length > NRF_ESB_MAX_PAYLOAD_LENGTH) {
        uint8_t *ack = cat_radio_ack_buffer(pipe);
        if (ack) ack[0] = 0;
        return;
    }
    payload.length = length;
    payload.pipe = pipe;
    __aeabi_memcpy(payload.data, data, length);
    nrf_esb_write_payload(&payload);
}
