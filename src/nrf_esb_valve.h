/*
 * nrf_esb (Nordic nRF5 SDK 15.2, components/proprietary_rf/esb) as Valve built it
 * into the dongle.
 *
 * Source image: temp_app_stamped.bin (stock "Valve VR Radio" firmware).
 *
 * Valve kept only the receiver role (PRX).  Names without a note are the SDK's own;
 * the image keeps the linker's alphabetical order of function names, which pins
 * them down. Names marked "Valve" are invented here. Original addresses in
 * reference/names.txt of Watchman Stock Firmware are harness-only; the device build owns its storage.
 */
#ifndef NRF_ESB_VALVE_H
#define NRF_ESB_VALVE_H

#include <stdbool.h>
#include <stdint.h>

#ifndef NRF_SUCCESS
#define NRF_SUCCESS 0u
#define NRF_ERROR_INVALID_PARAM 7u
#define NRF_ERROR_NULL 14u
#define NRF_ERROR_BUSY 17u
#endif

#ifndef NRF_ERROR_INVALID_LENGTH
#define NRF_ERROR_INVALID_LENGTH 12u
#endif

#define NRF_ESB_PIPE_COUNT 8
#define NRF_ESB_MAX_PAYLOAD_LENGTH 32
#define NRF_ESB_MAX_RF_CHANNEL 100u

/* The transmitter states of the SDK are gone, so the numbers differ from the SDK. */
typedef enum {
    NRF_ESB_STATE_IDLE = 0,
    NRF_ESB_STATE_PRX = 1,
    NRF_ESB_STATE_PRX_SEND_ACK = 2,
} nrf_esb_mainstate_t;

#define NRF_ESB_EVENT_RX_RECEIVED 2u

typedef struct {
    uint8_t evt_id;
    uint32_t tx_attempts;
} nrf_esb_evt_t;

typedef void (*nrf_esb_event_handler_t)(nrf_esb_evt_t const *p_event);

/* The SDK's configuration; the enumerations take one byte each in the image. */
enum { NRF_ESB_PROTOCOL_ESB = 0, NRF_ESB_PROTOCOL_ESB_DPL = 1 };
enum { NRF_ESB_MODE_PTX = 0, NRF_ESB_MODE_PRX = 1 };
enum { NRF_ESB_CRC_OFF = 0, NRF_ESB_CRC_8BIT = 1, NRF_ESB_CRC_16BIT = 2 };

typedef struct {
    uint8_t protocol;
    uint8_t mode;
    nrf_esb_event_handler_t event_handler;
    uint8_t bitrate;         /* value of the radio's MODE register */
    uint8_t crc;
    uint8_t tx_output_power; /* value of the radio's TXPOWER register */
    uint16_t retransmit_delay;
    uint16_t retransmit_count;
    uint8_t tx_mode;
    uint8_t radio_irq_priority;
    uint8_t event_irq_priority;
    uint8_t payload_length;
    bool selective_auto_ack;
} nrf_esb_config_t;
_Static_assert(sizeof(nrf_esb_config_t) == 24, "layout of the image");

typedef struct {
    uint8_t length;
    uint8_t pipe;
    int8_t rssi;
    uint8_t noack;
    uint8_t pid;
    uint8_t data[NRF_ESB_MAX_PAYLOAD_LENGTH];
} nrf_esb_payload_t;

typedef struct {
    uint16_t crc;
    uint8_t pid;
} pipe_info_t;

/* Valve: the addresses as air_host gave them, most significant byte last on the
 * air; byte 0 of pipe 0 and 1 is the prefix. */
typedef struct {
    uint8_t pipe0[5];
    uint8_t pipe1[5];
    uint8_t prefix[6]; /* pipes 2 to 7 */
} esb_pipe_addresses_t;

typedef struct {
    uint8_t base_addr_p0[4];
    uint8_t base_addr_p1[4];
    uint8_t pipe_prefixes[8];
    uint8_t num_pipes;
    uint8_t addr_length;
    uint8_t rx_pipes_enabled;
    uint8_t rf_channel;
} nrf_esb_address_t;

/* --- SDK state --- */
extern uint8_t m_esb_initialized;
extern uint8_t m_nrf_esb_mainstate;
extern uint32_t m_radio_shorts_common;
extern void (*on_radio_disabled)(void);
extern nrf_esb_event_handler_t m_event_handler;
extern nrf_esb_address_t m_esb_addr;
extern uint8_t m_tx_payload_buffer[NRF_ESB_MAX_PAYLOAD_LENGTH + 2]; /* the acknowledgement */
extern uint8_t m_rx_payload_buffer[NRF_ESB_MAX_PAYLOAD_LENGTH + 2];
extern pipe_info_t m_rx_pipe_info[NRF_ESB_PIPE_COUNT];
extern nrf_esb_config_t m_config_local;
extern uint32_t m_pids[2]; /* uint8_t[8] in the SDK; only ever cleared, as two words */
extern void (*update_rf_payload_format)(uint32_t payload_length);
extern esb_pipe_addresses_t m_pipe_addresses; /* Valve */

/* --- Valve state inside nrf_esb.c.  The first four are switches of the firmware
 * console; the text in quotes is what the console calls them.  Defaults are the
 * values in the image's initial RAM. --- */
extern uint8_t m_ack_timing_fix;        /* "Ack timing fix": TIFS = 136 instead of 0; default 0 */
extern uint8_t m_soft_window_close_fix; /* "Soft window close fix": the tick waits for the
                                           acknowledgement on every pipe; default 0 */
extern uint8_t m_steering_enabled;      /* "Steering bit sending"; default 1 */
extern uint32_t m_steering_target;      /* "Steering target", microseconds; default 200 */
extern uint8_t m_early_guard_widened;   /* a packet was refused as too early */
extern uint32_t m_tx_power_default;     /* TXPOWER register value; default 0xFC = -4 dBm */
extern uint32_t m_tx_power_on_time;     /* TXPOWER register value; default 4 = +4 dBm */
extern uint32_t m_on_time_streak;       /* packets in a row that were not too early */
extern uint32_t m_count_ack_payloads;   /* acknowledgements prepared */
extern uint32_t m_count_rx_reads;       /* packets taken by the layer above */
extern uint32_t m_count_rx_events;      /* packets handed to the layer above */
extern uint32_t m_count_rx;             /* packets received, any CRC */
extern uint32_t m_count_crc_bad;
extern uint32_t m_count_repeats;        /* same packet again: the tracker missed our acknowledgement */

/* Arrival time of a packet: TIMER3 is cleared by the tick and captured into CC[5]
 * at the radio ADDRESS event (PPI channel 2), 48 microseconds after the packet
 * started at 1 Mbit/s. */
#define ARRIVAL_US (NRF_TIMER3->CC[5])

#define EARLY_GUARD_US 179u        /* earlier packets are not acknowledged */
#define EARLY_GUARD_WIDENED_US 184u
#define ON_TIME_MARGIN_US 6u       /* m_steering_target + 6: last moment for full power */
#define ACK_TIMING_FIX_TIFS_US 136u

void RADIO_IRQHandler(void);
void SWI1_EGU1_IRQHandler(void);
void on_radio_disabled_rx(void);
void on_radio_disabled_rx_ack(void);
void clear_events_restart_rx(void);
uint32_t nrf_esb_start_rx(void);
/* CAT only: reopen the current table entry after a completed radio halt. */
void nrf_esb_open_current_hop(void);
uint32_t nrf_esb_halt(void);                      /* Valve */
uint32_t nrf_esb_set_rf_channel(uint32_t channel);
uint32_t nrf_esb_write_payload(nrf_esb_payload_t const *p_payload);
uint32_t nrf_esb_read_rx_payload(nrf_esb_payload_t *p_payload);
uint32_t rx_fifo_push_rfbuf(uint8_t pipe, uint8_t pid);
uint32_t nrf_esb_init(nrf_esb_config_t const *p_config);
uint32_t nrf_esb_disable(void);
uint32_t nrf_esb_set_pipe_address(uint32_t pipe, const uint8_t *p_addr); /* Valve */
uint32_t nrf_esb_pipes_disable(uint32_t mask);                           /* Valve */
void nrf_esb_event_handler(nrf_esb_evt_t const *p_event);                /* in air_rx.c */
void reset_fifos(void);
bool update_radio_parameters(void);
void update_radio_tx_power(void);
void update_rf_payload_format_esb_dpl(uint32_t payload_length);
uint32_t bytewise_bit_swap(uint32_t inp);
void __aeabi_memclr4(void *dest, uint32_t n);

#endif
