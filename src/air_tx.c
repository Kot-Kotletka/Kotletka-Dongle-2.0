/*
 * Dongle: messages for the device, from a request to an answer that waits.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_tx_service         0x2A1E0
 *   air_counter_increment  0x2A304
 *   air_tx_is_busy         0x2A35C
 *   air_tx_drop            0x2A3A8
 *   air_tx_message_free    0x2A3D4
 *   air_tx_list_free       0x2A408
 *   air_tx_is_empty        0x2A424
 *   air_tx_take            0x2A438
 *   air_tx_put             0x2A4F4
 *   air_host_send          0x2A57C
 *   air_ccm_encrypt        0x3EF6C
 * All names in this file are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py). The unit test supplies the encryption result at the
 * cipher boundary. The independent device build uses reconstructed AEAD glue
 * and the pinned Nordic CryptoCell library, not the original application.
 *
 * The dongle never transmits on its own: all it can say to a device goes into the
 * acknowledgement of a packet of that device.  A message waits in the list of its
 * pipe (air_tx_put), the main loop encrypts it and moves it to one of the two
 * answer places of the pipe (air_tx_service), and the radio interrupt sends the
 * place the device asks for (air_build_ack).  Everything here runs in the main
 * loop.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"

/* Add a message to the list of a pipe.  Returns 0 when there is no memory for it. */
uint32_t air_tx_put(uint32_t pipe, const void *data, uint32_t size, uint32_t type)
{
    uint8_t nested = 0;
    uint32_t number;

    /* TX-LENGTH-001: reserve one header byte, plus four MIC bytes on the
     * encrypted device pipe. Reject before allocating or indexing a pipe. */
    if (pipe >= AIR_PIPE_COUNT || size == 0 ||
        size > (pipe >= AIR_PIPE_FIRST_DEVICE
                    ? AIR_FRAGMENT_SIZE : NRF_ESB_MAX_PAYLOAD_LENGTH - 1u)) {
        return 0;
    }
    app_util_critical_region_enter(&nested);
    number = air_message_alloc();
    if (number != 0) {
        air_message_t *message = air_message(number);
        uint32_t block = air_block_alloc();

        message->block = (uint8_t)block;
        if (block != 0) {
            __aeabi_memcpy(air_ack_block_data(block), data, size);
            message->size = (uint8_t)size;
            message->type = (uint8_t)type;
            message->next = 0;
            if (air_tx_tail[pipe] != 0) {
                air_message(air_tx_tail[pipe])->next = (uint8_t)number;
            } else {
                air_tx_head[pipe] = (uint8_t)number;
            }
            air_tx_tail[pipe] = (uint8_t)number;
            app_util_critical_region_exit(nested);
            return 1;
        }
        air_message_free(number);
    }
    app_util_critical_region_exit(nested);
    return 0;
}

/*
 * A message of any length for a device: cut into packets of 27 bytes, all of them
 * queued or none.  The USB side calls this with what the PC wants the device to
 * get.
 */
uint32_t air_host_send(uint32_t pipe, const uint8_t *data, uint32_t size)
{
    uint8_t nested = 0;
    uint8_t tail;

    app_util_critical_region_enter(&nested);
    tail = air_tx_tail[pipe];
    for (;;) {
        if (size > AIR_FRAGMENT_SIZE) {
            if (!air_tx_put(pipe, data, AIR_FRAGMENT_SIZE, AIR_PACKET_FRAGMENT)) {
                break;
            }
            size = (uint8_t)(size - AIR_FRAGMENT_SIZE);
            data += AIR_FRAGMENT_SIZE;
            continue;
        }
        if (!air_tx_put(pipe, data, size, AIR_PACKET_LAST_FRAGMENT)) {
            break;
        }
        app_util_critical_region_exit(nested);
        return 1;
    }
    /* No memory: take back what this call has queued. */
    if (tail != 0) {
        air_tx_list_free(air_message(tail)->next);
        air_message(tail)->next = 0;
        air_tx_tail[pipe] = tail;
    } else {
        air_tx_drop(pipe);
    }
    app_util_critical_region_exit(nested);
    return 0;
}

/* Take the first message off the list of a pipe; 0 when the list is empty. */
uint32_t air_tx_take(uint32_t pipe)
{
    uint8_t nested = 0;
    uint32_t number;

    app_util_critical_region_enter(&nested);
    number = air_tx_head[pipe];
    if (number != 0) {
        uint8_t next = air_message(number)->next;

        air_tx_head[pipe] = next;
        if (next == 0) {
            air_tx_tail[pipe] = 0;
        }
    }
    app_util_critical_region_exit(nested);
    return number;
}

/* Give back a message and the block it still owns. */
void air_tx_message_free(uint32_t number)
{
    uint8_t nested = 0;

    app_util_critical_region_enter(&nested);
    if (number != 0) {
        air_message_t *message = air_message(number);

        if (message->block != 0) {
            air_block_free(message->block);
            message->block = 0;
        }
        air_message_free(number);
    }
    app_util_critical_region_exit(nested);
}

void air_tx_list_free(uint32_t number)
{
    while (number != 0) {
        uint8_t next = air_message(number)->next;

        air_tx_message_free(number);
        number = next;
    }
}

/* Forget every message that waits for a pipe. */
void air_tx_drop(uint32_t pipe)
{
    uint8_t nested = 0;

    app_util_critical_region_enter(&nested);
    air_tx_list_free(air_tx_head[pipe]);
    air_tx_head[pipe] = 0;
    air_tx_tail[pipe] = 0;
    app_util_critical_region_exit(nested);
}

static uint32_t air_tx_is_empty(uint32_t pipe)
{
    return air_tx_head[pipe] == 0;
}

/* Something for the device of this pipe still waits, in the list or in an answer place. */
uint32_t air_tx_is_busy(uint32_t pipe)
{
    if (air_tx_is_empty(pipe) &&
        (air_ack_payload_state[pipe] & (AIR_ACK_SLOT0_QUEUED | AIR_ACK_SLOT1_QUEUED)) == 0) {
        return 0;
    }
    return 1;
}

/* One step of the 39-bit packet counter; bit 7 of the last byte, the direction, stays. */
void air_counter_increment(uint8_t *counter)
{
    if (++counter[0] == 0 && ++counter[1] == 0 && ++counter[2] == 0 && ++counter[3] == 0) {
        counter[4] = (uint8_t)(((counter[4] + 1u) & 0x7Fu) | (counter[4] & 0x80u));
    }
}

/* In place.  The length grows by the four bytes of the MIC. */
void air_ccm_encrypt(const air_ccm_config_t *config, air_packet_t *packet)
{
    air_packet_t plain;

    __aeabi_memcpy(&plain, packet, sizeof(plain));
    ccm_soft_encrypt(config, packet, &plain);
}

/*
 * Move the first message of a pipe to an answer place, if the place it has to go
 * to is empty.
 *
 * The two places are used in turn.  On a device pipe the turn is the lowest bit
 * of the counter of packets to the device: the counter is advanced, the message is
 * encrypted with it, and its lowest bit names the place.  So a second message can
 * be prepared while the first still waits to be heard, and no more than that.
 * Pipes 0 and 1 are not encrypted and always use place 1.
 *
 * The first byte of the answer: the type of the message, the place in bit 2 (the
 * device repeats this bit in its packets once it has heard the answer, see
 * air_ack_delivered), and the lowest three bits of the counter of the last packet
 * accepted from the device.
 */
void air_tx_service(uint32_t pipe)
{
    air_pipe_crypto_t *link = &air_pipe_crypto[pipe];
    uint8_t *counter = link->pktctr_to_device;
    uint8_t mask = (counter[0] & 1u) ? AIR_ACK_SLOT0_QUEUED : AIR_ACK_SLOT1_QUEUED;
    air_packet_t packet;
    air_ccm_config_t config;
    air_message_t *message;
    air_ack_slot_t *queued;
    uint32_t number;
    uint32_t encrypted;
    uint32_t slot;
    uint8_t *ack_data;
    uint32_t irq_mask;

    if (air_ack_payload_state[pipe] & mask) {
        return;
    }
    number = air_tx_take(pipe);
    if (number == 0) {
        return;
    }
    if (pipe == AIR_PIPE_PAIRING || pipe == AIR_PIPE_CONNECT) {
        encrypted = 0;
        slot = 1;
    } else {
        encrypted = 1;
        air_counter_increment(counter);
        slot = counter[0] & 1u;
    }
    queued = &air_ack_payloads[pipe][slot];

    message = air_message(number);
    packet.header = (uint8_t)(message->type | ((link->pktctr_to_host[0] << AIR_HEADER_SEQUENCE_SHIFT) &
                                               AIR_HEADER_SEQUENCE_MSK));
    if (slot) {
        packet.header |= AIR_HEADER_ACK_TOGGLE;
    }
    packet.length = message->size;
    __aeabi_memcpy(packet.data, air_ack_block_data(message->block), packet.length);
    if (encrypted) {
        air_ccm_config_fill(link->key, link->iv, counter, &config);
        air_ccm_encrypt(&config, &packet);
    }

    /* On the air the data follow the header at once: the block gets them so. */
    packet.unused = packet.header;
    ack_data = air_ack_block_data(message->block);
    __aeabi_memcpy(ack_data, &packet.unused, packet.length + 1u);

    /* ACK-PUBLISH-001: an RX interrupt may have advanced the incoming sequence
     * while encryption/copying ran. Sequence bits are outside the authenticated
     * header mask, as in air_ack_slot_set_sequence. Refresh and publish together;
     * no encryption, payload copy or pool traversal belongs inside this lock. */
    irq_mask = __get_PRIMASK();
    __disable_irq();
    ack_data[0] = (uint8_t)((ack_data[0] & ~AIR_HEADER_SEQUENCE_MSK) |
                            ((link->pktctr_to_host[0] << AIR_HEADER_SEQUENCE_SHIFT) &
                             AIR_HEADER_SEQUENCE_MSK));
    queued->block = message->block;
    queued->size = (uint8_t)(packet.length + 1u);
    message->block = 0;
    air_ack_payload_state[pipe] = (uint8_t)(
        (air_ack_payload_state[pipe] & (slot ? ~AIR_ACK_TOGGLE_CLEAR_SEEN : ~AIR_ACK_TOGGLE_SET_SEEN)) | mask);
    __set_PRIMASK(irq_mask);
    air_tx_message_free(number);
    NVIC->ISER[0] = 1u << SWI1_EGU1_IRQn;
}
