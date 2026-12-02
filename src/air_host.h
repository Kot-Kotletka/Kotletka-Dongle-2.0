/*
 * Valve's "air" layer of the dongle: the code between the radio (nrf_esb) and USB.
 *
 * Source image: temp_app_stamped.bin (stock "Valve VR Radio" firmware).
 *
 * Names that the firmware console prints are Valve's own; the rest are invented
 * (Watchman Stock Firmware, reference/names.txt says which is which). Only the differential harness binds
 * variables to original addresses; firmware/stock_state.c owns device storage.
 */
#ifndef AIR_HOST_H
#define AIR_HOST_H

#include <stddef.h>
#include <stdint.h>

#define AIR_TICK_US 1500u
#define AIR_HOP_COUNT 7u
#define AIR_LOG_INFO 0x000D0003u /* nrf_log: module 13, severity 3 */
#define AIR_LOG_ERROR 0x000D0001u

/* air_debug_flags */
#define AIR_DEBUG_LINK_EVENTS 0x04u  /* report what happens to the links: a tick the main loop
                                        did not serve, time-outs, pairing, connections */
#define AIR_DEBUG_MAIN_LOOP_RUNS 0x40u /* report ticks with fewer than 10 main-loop passes */

/* Per pipe: what the console prints as key, iv, "pktctr to host", "pktctr to device". */
typedef struct {
    uint8_t key[16];
    uint8_t iv[8];
    uint8_t pktctr_to_host[5];   /* counter of the last packet accepted from the device */
    uint8_t pktctr_to_device[5];
    uint8_t state;               /* AIR_PIPE_... below */
    uint16_t timeout;            /* in rounds of AIR_TIMEOUT_ROUND_TICKS ticks; 0: not running */
} air_pipe_crypto_t;
_Static_assert(sizeof(air_pipe_crypto_t) == 0x26, "layout of the image");

/* An answer waiting to be sent to the device inside an acknowledgement. */
typedef struct {
    uint8_t block; /* number of the 32-byte block with the data, from 1 */
    uint8_t size;
} air_ack_slot_t;

#define GFR_NONE 0xFFu

/*
 * A packet in the layout of the CCM peripheral (CCM data structure): header,
 * length, one unused byte, data.  On the air the unused byte is absent.
 */
typedef struct {
    uint8_t header;
    uint8_t length;   /* of data; after decryption, without the 4 bytes of the MIC */
    uint8_t unused;
    uint8_t data[31];
} air_packet_t;

/* air_packet_t.header of a packet from the device */
#define AIR_HEADER_TYPE_MSK 0x03u
#define AIR_HEADER_ACK_TOGGLE 0x04u    /* flips when the device has got an answer from us */
#define AIR_HEADER_SEQUENCE_SHIFT 4    /* lowest three bits of the device's packet counter */
#define AIR_HEADER_SEQUENCE_MSK 0x70u
#define AIR_HEADER_AUTHENTICATED 0x83u /* the bits the MIC covers */

enum {
    AIR_PACKET_REPORT = 0,   /* a report for the PC */
    AIR_PACKET_CONTROL = 1,
    AIR_PACKET_FRAGMENT = 2, /* part of a long message, more follow */
    AIR_PACKET_LAST_FRAGMENT = 3,
};

/* First data byte of a control packet, in either direction. */
enum {
    AIR_CONTROL_KEY = 1,           /* from the device: 16 bytes, the key to use from now on */
    AIR_CONTROL_NUM_CONNECTED = 3, /* from the dongle: how many devices it is connected to */
    AIR_CONTROL_VERSION = 4,       /* both ways: protocol version, two unused bytes, build time */
};

/* air_pipe_crypto_t.state */
#define AIR_PIPE_KEYS_VALID 0x01u       /* a device is connected on this pipe */
#define AIR_PIPE_TIMED_OUT 0x02u        /* the timeout has run out; the main loop has to act */
#define AIR_PIPE_TELL_CONNECTED 0x04u   /* AIR_CONTROL_NUM_CONNECTED is to be sent */
#define AIR_PIPE_UP_REPORTED 0x08u
#define AIR_PIPE_VERSION_SENT 0x10u     /* AIR_CONTROL_VERSION has been queued */
#define AIR_PIPE_MESSAGE_SKIPPED 0x80u  /* a long message did not fit: ignore the rest of it */

#define AIR_PIPE_COUNT 3u         /* entries in the tables of the air layer: pipes 0, 1 and 2 */
#define AIR_PIPE_PAIRING 0u       /* the address every dongle has: devices looking for a dongle */
#define AIR_PIPE_CONNECT 1u       /* the dongle's own address: requests to connect */
#define AIR_PIPE_FIRST_DEVICE 2u
/*
 * The main loop serves one tick at a time and counts the timeouts down once in a
 * round of eight ticks: 12 ms.  (Valve's own arithmetic says the same:
 * air_pairing_schedule turns milliseconds into rounds as ms * 1000 / 12000.)
 */
#define AIR_TIMEOUT_ROUND_TICKS 8u
/* Of a device pipe; restarted by every accepted packet: 41 rounds, 492 ms. */
#define AIR_LINK_TIMEOUT 41u

/* air_ack_payload_state[pipe] */
#define AIR_ACK_SLOT0_QUEUED 0x01u
#define AIR_ACK_SLOT1_QUEUED 0x02u
#define AIR_ACK_TOGGLE_SET_SEEN 0x04u   /* a packet with AIR_HEADER_ACK_TOGGLE has come */
#define AIR_ACK_TOGGLE_CLEAR_SEEN 0x08u /* a packet without it has come */

/* What is known about the device of a pipe ("deviceid", "build_timestamp" and
 * "protocol_version" are the console's words). */
typedef struct {
    uint8_t device_id[8];
    uint32_t build_timestamp;
    uint8_t protocol_version;
    uint8_t pending[2]; /* blocks with the parts of a long message received so far, 0 = none */
    uint8_t unused;
} air_pipe_device_t;
_Static_assert(sizeof(air_pipe_device_t) == 0x10, "layout of the image");

/*
 * A message waiting for a free answer place.  Messages of a pipe form a list.
 * The pool has AIR_MESSAGE_COUNT of them for all pipes; numbers start at 1.
 */
typedef struct {
    uint8_t next;  /* number of the next message of the list, 0 = none */
    uint8_t size;
    uint8_t type;  /* AIR_PACKET_... */
    uint8_t block; /* number of the 32-byte block with the data */
} air_message_t;

#define AIR_MESSAGE_COUNT 20
#define AIR_BLOCK_COUNT 16
#define AIR_FRAGMENT_SIZE 27u /* data bytes of an encrypted packet: 32 - header - MIC */

/* A report waiting for USB. */
#define AIR_REPORT_DATA_SIZE 27
typedef struct {
    uint8_t time_high;
    uint8_t length;
    uint8_t data[AIR_REPORT_DATA_SIZE];
} air_report_t;
_Static_assert(sizeof(air_report_t) == 29, "layout of the image");

#define AIR_REPORT_RING_SIZE 4u /* one place stays empty: three reports at most */
#define USB_HID_REPORT_BUFFER_SIZE 65

#define USB_REPORT_ONE 0x23u    /* report number: one air_report_t */
#define USB_REPORT_TWO 0x24u    /* two of them */
#define USB_REPORT_STATUS 0x26u /* one byte: air_report_status */

/* The block the CCM peripheral reads its key from (CCM configuration data structure). */
typedef struct {
    uint8_t key[16];
    uint8_t packet_counter[5]; /* 39 bits */
    uint8_t ignored[3];
    uint8_t direction;         /* one bit */
    uint8_t iv[8];
} air_ccm_config_t;
_Static_assert(sizeof(air_ccm_config_t) == 33, "layout of the peripheral");

/* Records of paired devices in flash. */
#define AIR_PAIRING_STORE 0x000D9000u
#define AIR_PAIRING_RECORD_SIZE 25u

/* Valve's own names. */
extern uint8_t air_update_window; /* set by every tick, cleared when the main loop has served it */
extern uint8_t air_host_running;
extern uint8_t air_host_expected_pipe;
extern uint8_t air_host_factory_reset_pending;
extern uint8_t air_schedule_pairing;        /* a request to switch pairing on or off... */
extern uint8_t air_schedule_pairing_enable; /* ...and which of the two */
extern uint16_t air_pairing_timeout;        /* in rounds of 12 ms */
extern uint8_t air_pairing_enabled;         /* pipe 0 is listened to */
extern uint8_t air_connecting_enabled;      /* pipe 1 is listened to */
extern uint8_t air_connect_req_seen;        /* a known device has said hello on pipe 1 */
extern uint8_t air_cancel_pairing;
extern uint8_t air_host_wakeup_pending;     /* a device has connected: wake the PC if it sleeps */
extern uint8_t air_host_num_connected;
extern uint8_t air_host_set_all_flags;      /* state bits to set on every device pipe */
extern uint8_t air_channel_phase; /* index of the current channel in air_hop_table */

/* Invented names. */
extern uint8_t air_hop_table[AIR_HOP_COUNT];
extern uint8_t air_host_initialized;
extern uint8_t air_host_address[5];     /* of pipe 1; byte 0 is the first one on the air */
extern uint32_t air_random_state;
extern uint8_t air_pairing_store_page;  /* which of the two flash pages is in use */
extern uint8_t air_pairing_store_blank; /* both pages are empty */
extern uint8_t air_debug_flags;
extern uint32_t air_main_loop_runs;  /* main-loop passes since the last tick */
extern uint8_t air_ack_payload_state[]; /* per pipe: bit 0 - slot 0 holds an answer, bit 1 - slot 1 */
extern air_ack_slot_t air_ack_payloads[][2];
extern uint8_t air_ack_blocks[][32];
extern air_pipe_crypto_t air_pipe_crypto[];
extern uint8_t gfr_report_id;
extern uint8_t gfr_state;
extern uint8_t gfr_ticks_left;
extern uint8_t report_time_high;
extern uint16_t report_time_phase;
extern uint8_t report_time_low;     /* first data byte of the last report: the device's time */
extern air_packet_t air_rx_packet;  /* the packet being handled, decrypted in place */
extern air_ccm_config_t air_ccm_config;
extern uint8_t air_block_free_head; /* number of the first free 32-byte block, 0 = none */
extern uint8_t air_message_free_head;
extern air_message_t air_messages[AIR_MESSAGE_COUNT];
extern uint8_t air_tx_head[AIR_PIPE_COUNT]; /* per pipe: first and last message that waits */
extern uint8_t air_tx_tail[AIR_PIPE_COUNT];
extern air_pipe_device_t air_pipe_device[AIR_PIPE_COUNT];
extern uint8_t air_timeout_round;   /* ticks served in the current round, 0 to 7 */
extern const uint32_t firmware_build_time; /* seconds since 1970, in the header of the image */
/* The reply of the device to a "get feature report" of the PC (stock_usb_features.c). */
extern uint8_t usb_feature_buffer[64];
extern uint8_t usb_feature_command; /* first byte of the last feature report handled */
extern uint8_t gfr_reply_state;     /* 0: usb_feature_buffer holds the reply; 0xFF: none */
extern uint8_t usb_unused_008;      /* only ever written */
extern uint8_t air_reports_enabled; /* set by the PC through a feature report */
extern uint8_t air_report_status;   /* not 0: tell the PC this instead of reports */
extern uint8_t air_report_write;
extern uint8_t air_report_read;
extern air_report_t air_report_ring[AIR_REPORT_RING_SIZE];
/* Counters. */
extern uint32_t air_count_report_fill[AIR_REPORT_RING_SIZE]; /* [n]: a report came while n waited;
                                                               [3] counts reports thrown away */
extern uint32_t air_count_report_passes; /* main-loop passes that sent reports */
extern uint32_t air_count_report_one;    /* USB reports with one air report */
extern uint32_t air_count_report_two;
extern uint32_t air_count_ccm;           /* runs of the CCM peripheral */
/* USB side (port\gd_usb.c). */
extern uint8_t usb_hid_report_buffers[2][USB_HID_REPORT_BUFFER_SIZE];
extern uint32_t usb_hid_report_toggle;   /* which of the two buffers was handed out last */
extern uint8_t *usb_hid_report;          /* the buffer being filled */
extern uint8_t usb_hid_report_size;
extern const uint8_t usb_hid_generic[];  /* app_usbd_hid_generic_t instance */
extern const uint8_t usb_hid_in_queue[]; /* nrf_queue_t: reports the USB stack has not sent yet */

void TIMER3_IRQHandler(void);
void air_tick(void);
void air_tick_timers(void);
void air_tick_irq_enable(void);
void air_tick_irq_mask_for_pipe(uint32_t pipe);
void air_build_ack(uint8_t first_byte, uint32_t pipe);
void air_send_ack_slot(uint32_t pipe, uint32_t mask, uint32_t slot);
uint8_t *air_ack_block_data(uint32_t block);
void radio_send_ack_payload(uint8_t pipe, const uint8_t *data, uint8_t length);
void air_host_init(void);
void air_host_start(void);
void air_host_address_init(void);
void air_hop_table_make(const uint8_t *address, uint8_t *table);
uint32_t air_random(void);
void air_random_skip(uint32_t count);
const uint8_t *air_pairing_store_record(uint32_t second_page, uint32_t record);
uint32_t air_pairing_store_is_blank(uint32_t second_page, uint32_t record);
void air_pairing_store_select(void);
void air_timer_init(void);
void air_radio_event(void);
uint32_t air_packet_counter_next(uint8_t *counter, const uint8_t *last, uint32_t header);
void air_ack_delivered(uint32_t pipe, uint32_t header);
void air_ack_slot_free(uint32_t pipe, uint32_t mask, uint32_t slot);
void air_ack_slot_set_sequence(uint32_t pipe, uint32_t mask, uint32_t slot);
void air_control_packet(uint32_t pipe);
uint32_t air_fragment_packet(uint32_t pipe);
void air_last_fragment_packet(uint32_t pipe);
void air_connect_packet(void);
void air_block_free(uint32_t block);
uint32_t air_block_alloc(void);
air_message_t *air_message(uint32_t number);
uint32_t air_message_alloc(void);
void air_message_free(uint32_t number);
void air_blocks_init(void);
void air_pools_init(void);
uint32_t air_tx_put(uint32_t pipe, const void *data, uint32_t size, uint32_t type);
uint32_t air_host_send(uint32_t pipe, const uint8_t *data, uint32_t size);
uint32_t air_tx_take(uint32_t pipe);
void air_tx_message_free(uint32_t number);
void air_tx_list_free(uint32_t number);
void air_tx_drop(uint32_t pipe);
uint32_t air_tx_is_busy(uint32_t pipe);
void air_tx_service(uint32_t pipe);
void air_counter_increment(uint8_t *counter);
void air_counter_reset(uint32_t pipe);
void air_ccm_encrypt(const air_ccm_config_t *config, air_packet_t *packet);
void air_pending_free(uint32_t pipe);
void air_host_update(void);
void air_host_stop(void);
uint32_t air_host_count_connected(void);
void air_host_set_pairing(uint32_t enable);
void air_host_set_connecting(uint32_t enable);
void air_host_listen_update(void);
void air_pairing_schedule(uint32_t enable, uint32_t timeout_ms);
void air_pipe_set_enabled(uint32_t pipe, uint32_t enable);
void air_pipe_flush(uint32_t pipe);
void air_host_new_challenge(void);
void air_host_offer_put(uint32_t pipe);
uint32_t air_host_take_wakeup(void);
void air_report_link_lost(uint32_t device);
void air_message_to_usb(uint32_t device, const uint8_t *message, uint32_t length);
void air_ccm_config_fill(const uint8_t *key, const uint8_t *iv, const uint8_t *counter,
                         air_ccm_config_t *config);
void air_ccm_set(const uint8_t *key, const uint8_t *iv, const uint8_t *counter);
uint32_t air_ccm_decrypt_rx_packet(void);
uint32_t ccm_decrypt(const air_ccm_config_t *config, uint8_t *out, uint8_t *in);
void air_report_push(uint32_t device);
void air_report_send(void);
uint8_t *usb_hid_report_buffer_get(void);
void usb_hid_report_send(const uint8_t *report, uint32_t size);
uint32_t usb_hid_in_queue_is_empty(void);

/* The interface of Nordic's driver for the nRF24L01, kept by Valve on top of nrf_esb. */
#define HAL_NRF_STATUS_RX_DR 0x40u /* STATUS register of the nRF24L01: a packet has come */
#define HAL_NRF_STATUS_RX_P_NO_SHIFT 1
extern uint8_t hal_nrf_status;
uint8_t hal_nrf_clear_irq_flags_get_status(void);
uint8_t hal_nrf_read_rx_payload_width(void);
void hal_nrf_read_rx_payload(uint32_t length, uint8_t *destination);
void hal_nrf_flush_rx(void);
void hal_nrf_flush_tx(void);
uint32_t hal_nrf_set_address(uint32_t pipe, const uint8_t *p_addr);
void hal_nrf_set_prefix(uint32_t pipe, uint32_t prefix);
uint32_t radio_pipe_disable(uint32_t pipe);
uint32_t radio_pipe_enable(uint32_t pipe);
void ccm_init(void);

/* Not recovered yet: called in the original image. */
uint32_t wm_stock_sync_board_enabled(void); /* name used by the Unified overlay */
/* software AES-CCM of nrf_crypto: `out` gets the header, the length plus 4, and data with MIC */
void ccm_soft_encrypt(const air_ccm_config_t *config, air_packet_t *out, const air_packet_t *in);
uint32_t random_vector_generate(uint8_t *p_buff, uint32_t size); /* the SDK example's name */
/* flash records of paired devices: the key of the device with this id, or NULL / write one */
const uint8_t *air_pairing_store_find(const uint8_t *device_id);
void air_pairing_store_write(const uint8_t *device_id, const uint8_t *key);
uint32_t board_strap_p1_03(void); /* P1.03 is tied to ground */
uint64_t wm_get_watchman_id(uint8_t *id); /* name used by the Unified overlay */

/* SDK and C library. */
#ifndef STOCK_SDK_BUILD
void nrf_log_frontend_std_0(uint32_t severity_mid, const char *p_str);
void nrf_log_frontend_std_1(uint32_t severity_mid, const char *p_str, uint32_t val0);
void nrf_log_frontend_std_2(uint32_t severity_mid, const char *p_str, uint32_t val0,
                            uint32_t val1);
uint32_t nrf_atomic_u32_fetch_store(uint32_t *p_data, uint32_t value);
uint32_t nrf_atomic_u32_fetch_add(uint32_t *p_data, uint32_t value);
uint32_t nrf_log_frontend_dequeue(void);
void app_util_critical_region_enter(uint8_t *p_nested);
void app_util_critical_region_exit(uint8_t nested);
#endif
#ifndef STOCK_SDK_BUILD
uint32_t nrf_queue_is_empty(const void *p_queue);
#endif
uint32_t app_usbd_hid_generic_in_report_set(const void *p_generic, const void *p_buf, uint32_t size);
void __aeabi_memcpy(void *dest, const void *src, size_t n);
int memcmp(const void *left, const void *right, size_t n);

#endif
