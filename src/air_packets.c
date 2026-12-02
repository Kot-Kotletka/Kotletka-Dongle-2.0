/*
 * Dongle: what a received packet does, by pipe and type (reports apart: air_report.c).
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_connect_packet        0x2965C
 *   air_control_packet        0x297E4
 *   air_last_fragment_packet  0x2985C
 *   air_fragment_packet       0x2A470
 *   air_message_to_usb        0x2AE1C
 * All names in this file are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py). Persistent records are implemented in
 * stock_pairing_store.c and exercised by test_platform.py and
 * test_pairing_flow_native.py, including a source-linked RAM-reset sequence.
 *
 * All of this is called from air_radio_event (air_rx.c), in the event interrupt.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"

#define CONNECT_HELLO 0   /* header of a packet on pipe 1: a paired device names itself */
#define CONNECT_PAIR 1    /* request to connect, encrypted with the key every device has */
#define CONNECT_KNOWN 2   /* request to connect, encrypted with the key stored for the device */

/* Data of a request to connect. */
#define REQUEST_SIZE 17u          /* at least: address[5], device id[8], device's random bytes[4] */
#define REQUEST_DEVICE_ID 5
#define REQUEST_DEVICE_RANDOM 13

/* Where the offer keeps the address byte with the pipe number: header, challenge[8], address. */
#define OFFER_ADDRESS (1 + 8)

/*
 * A packet on pipe 1, the dongle's own address.
 *
 * To connect, a device first hears the dongle's offer (air_host_offer_put) as the
 * answer to any packet, and then sends a request encrypted with the eight random
 * bytes of that offer as IV.  The request must repeat the dongle's address.  The
 * key is the one all devices and dongles have (pairing; only while pairing is on)
 * or the key stored in flash for this device, which the device selects by sending
 * its id in a hello packet first.
 *
 * A request that decrypts and names this dongle connects the device at once, on
 * the pipe the offer named.  The session IV is four bytes of the dongle's random
 * bytes and four of the device's.  A request that decrypts but is too short or
 * names another dongle makes the dongle draw new random bytes.
 */
void air_connect_packet(void)
{
    const uint8_t *key;
    const uint8_t *offer;
    air_pipe_crypto_t *link;
    air_pipe_device_t *device;
    uint32_t pipe;
    uint32_t index;

    /* Nothing is accepted unless the offer is in its answer place. */
    if (!(air_ack_payload_state[AIR_PIPE_CONNECT] & AIR_ACK_SLOT1_QUEUED) ||
        air_ack_payloads[AIR_PIPE_CONNECT][1].block == 0) {
        return;
    }

    if (air_rx_packet.header == CONNECT_HELLO) {
        if (air_rx_packet.length >= sizeof(device->device_id)) {
            key = air_pairing_store_find(air_rx_packet.data);
            if (key != NULL) {
                __aeabi_memcpy(air_pipe_crypto[AIR_PIPE_CONNECT].key, key, 16);
                air_connect_req_seen = 1;
            }
        }
        return;
    }
    if (air_rx_packet.header == CONNECT_PAIR) {
        if (!air_pairing_enabled) {
            return;
        }
        key = air_pipe_crypto[AIR_PIPE_PAIRING].key;
    } else if (air_rx_packet.header == CONNECT_KNOWN) {
        if (!air_connect_req_seen) {
            return;
        }
        key = air_pipe_crypto[AIR_PIPE_CONNECT].key;
    } else {
        return;
    }

    /* The counter is that of pipe 0, which nothing advances. */
    air_ccm_set(key, air_pipe_crypto[AIR_PIPE_CONNECT].iv,
                air_pipe_crypto[AIR_PIPE_PAIRING].pktctr_to_host);
    if (!air_ccm_decrypt_rx_packet()) {
        return;
    }
    if (air_rx_packet.length < REQUEST_SIZE) {
        air_host_new_challenge();
        return;
    }
    offer = air_ack_block_data(air_ack_payloads[AIR_PIPE_CONNECT][1].block);
    if (memcmp(air_rx_packet.data, air_host_address, sizeof(air_host_address)) != 0) {
        air_host_new_challenge();
        return;
    }

    pipe = offer[OFFER_ADDRESS] & 7u;
    link = &air_pipe_crypto[pipe];
    for (index = 0; index < 4; index++) {
        link->iv[index] = offer[1 + index];
        link->iv[4 + index] = air_rx_packet.data[REQUEST_DEVICE_RANDOM + index];
    }
    air_host_new_challenge();
    __aeabi_memcpy(link->key,
                   air_rx_packet.header == CONNECT_PAIR ? air_pipe_crypto[AIR_PIPE_PAIRING].key
                                                         : air_pipe_crypto[AIR_PIPE_CONNECT].key,
                   sizeof(link->key));
    air_pipe_flush(pipe);
    air_counter_reset(pipe);
    link->state = AIR_PIPE_KEYS_VALID;
    link->timeout = AIR_LINK_TIMEOUT;

    device = &air_pipe_device[pipe];
    for (index = 0; index < sizeof(device->device_id); index++) {
        device->device_id[index] = air_rx_packet.data[REQUEST_DEVICE_ID + index];
    }
    device->build_timestamp = 0;
    device->protocol_version = 0;

    if (pipe == AIR_PIPE_FIRST_DEVICE) {
        /* A fresh IV/key is a new duplicate-history domain. Do not let the
         * first KEY packet match the previous session's CRC/PID and replay its
         * cached ACK. Keep pipe 0/1 history so assignment retries still work. */
        uint32_t mask = __get_PRIMASK();
        __disable_irq();
        m_rx_pipe_info[pipe].pid = UINT8_MAX;
        radio_pipe_enable(pipe);
        __set_PRIMASK(mask);
    } else radio_pipe_enable(pipe);
    air_cancel_pairing = 1;
    air_host_wakeup_pending = 1;
    air_host_set_all_flags |= AIR_PIPE_TELL_CONNECTED;
    if (air_debug_flags & AIR_DEBUG_LINK_EVENTS) {
        nrf_log_frontend_std_1(AIR_LOG_INFO, "*** CONNECTED on pipe: %d", pipe);
    }
}

/* A control packet of the connected device: the first data byte says what it is. */
void air_control_packet(uint32_t pipe)
{
    air_pipe_device_t *device = &air_pipe_device[pipe];
    air_pipe_crypto_t *link = &air_pipe_crypto[pipe];

    if (air_rx_packet.length == 0) {
        return;
    }
    if (air_rx_packet.data[0] == AIR_CONTROL_KEY) {
        /*
         * The device gives the key for all that follows.  It is used from the
         * next packet on, with both counters back at zero, and it is written to
         * flash together with the device's id: this is what "paired" means.
         * (The counter of the packet that brought the key is stored into the link
         * after this by air_radio_event.)
         */
        if (air_rx_packet.length == 1 + sizeof(link->key)) {
            __aeabi_memcpy(link->key, &air_rx_packet.data[1], sizeof(link->key));
            air_pipe_flush(pipe);
            air_counter_reset(pipe);
            air_pairing_store_write(device->device_id, &air_rx_packet.data[1]);
            link->state |= AIR_PIPE_TELL_CONNECTED;
        }
    } else if (air_rx_packet.data[0] == AIR_CONTROL_VERSION && air_rx_packet.length >= 8) {
        device->build_timestamp = (uint32_t)air_rx_packet.data[4] | (uint32_t)air_rx_packet.data[5] << 8 |
                                  (uint32_t)air_rx_packet.data[6] << 16 |
                                  (uint32_t)air_rx_packet.data[7] << 24;
        device->protocol_version = air_rx_packet.data[1];
    }
}

/*
 * A part of a long message, with more to follow: kept in a block until the last
 * part comes.  Two parts can be kept; a third one makes the dongle drop the whole
 * message.
 *
 * Returns 0 when no block is free.  Then air_radio_event does not take over the
 * packet counter, the acknowledgements go on carrying the old counter bits, and
 * the packet is expected again.
 */
uint32_t air_fragment_packet(uint32_t pipe)
{
    air_pipe_crypto_t *link = &air_pipe_crypto[pipe];
    air_pipe_device_t *device = &air_pipe_device[pipe];
    uint32_t block;
    uint32_t place;

    if (link->state & AIR_PIPE_MESSAGE_SKIPPED) {
        return 1;
    }
    block = air_block_alloc();
    if (block == 0) {
        return 0;
    }
    for (place = 0; place < sizeof(device->pending); place++) {
        if (device->pending[place] == 0) {
            air_ack_block_data(block)[0] = air_rx_packet.length;
            __aeabi_memcpy(air_ack_block_data(block) + 1, air_rx_packet.data, air_rx_packet.length);
            device->pending[place] = (uint8_t)block;
            return 1;
        }
    }
    link->state |= AIR_PIPE_MESSAGE_SKIPPED;
    air_block_free(block);
    air_pending_free(pipe);
    return 1;
}

/* The last (or only) part of a long message: put the parts together, hand them on. */
void air_last_fragment_packet(uint32_t pipe)
{
    air_pipe_crypto_t *link = &air_pipe_crypto[pipe];
    air_pipe_device_t *device = &air_pipe_device[pipe];
    uint8_t message[84]; /* three times AIR_FRAGMENT_SIZE and three more */
    uint8_t *end = message;
    uint32_t place;

    if (link->state & AIR_PIPE_MESSAGE_SKIPPED) {
        link->state &= (uint8_t)~AIR_PIPE_MESSAGE_SKIPPED;
        return;
    }
    __aeabi_memclr4(message, sizeof(message));
    for (place = 0; place < sizeof(device->pending); place++) {
        uint8_t block = device->pending[place];

        if (block != 0) {
            uint8_t size = air_ack_block_data(block)[0];

            __aeabi_memcpy(end, air_ack_block_data(block) + 1, size);
            end += size;
            air_block_free(block);
            device->pending[place] = 0;
        }
    }
    __aeabi_memcpy(end, air_rx_packet.data, air_rx_packet.length);
    air_message_to_usb((uint8_t)(pipe - AIR_PIPE_FIRST_DEVICE), message,
                       (uint8_t)(end + air_rx_packet.length - message));
}

/*
 * A long message of the device is the reply to a "get feature report" of the PC:
 * it goes into the buffer the USB side answers that request from.  (Reports of
 * the device do not come this way: air_report_push.)
 */
void air_message_to_usb(uint32_t device, const uint8_t *message, uint32_t length)
{
    uint8_t nested;

    if (device != 0) {
        return;
    }
    nested = 0;
    app_util_critical_region_enter(&nested);
    if (length > sizeof(usb_feature_buffer) - 1) {
        length = sizeof(usb_feature_buffer) - 1;
    }
    __aeabi_memcpy(&usb_feature_buffer[1], message, length);
    usb_feature_buffer[0] = gfr_report_id < 0x80 ? gfr_report_id : 0xFF;
    gfr_reply_state = 0;
    if (message[0] == 0x94) {
        usb_feature_command = 0x94;
    }
    app_util_critical_region_exit(nested);
}
