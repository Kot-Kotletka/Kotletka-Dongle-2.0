/* Owned application storage. Unlike the differential harness, a device build
 * allocates these objects with the linker; no PROVIDE of old stock RAM addresses.
 * Initializers were read from the stock startup copy/decompression records.
 */
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "app.h"
#include "stock_platform.h"
#include "stock_usb.h"

uint32_t main_loop_passes;
uint8_t app_suspended = 1;
uint8_t app_suspended_radio_on;
uint32_t air_main_loop_runs;
uint32_t stock_debug_flags_word = 1;
extern uint8_t air_debug_flags __attribute__((alias("stock_debug_flags_word")));
stock_board_straps_t board_straps;
uint32_t stock_critical_depth;
uint32_t stock_nvic_state[3];
/* SDK inline NVIC functions and Valve critical regions must share one state. */
extern uint32_t nrf_nvic_state[3] __attribute__((alias("stock_nvic_state")));

uint8_t air_schedule_pairing;
uint8_t air_schedule_pairing_enable;
uint8_t air_timeout_round;
uint8_t air_update_window;
uint8_t air_pairing_enabled;
uint8_t air_connecting_enabled;
uint8_t air_connect_req_seen;
uint8_t air_host_wakeup_pending;
uint8_t air_cancel_pairing;
uint8_t air_host_expected_pipe;
uint8_t air_host_num_connected;
uint8_t air_host_set_all_flags;
uint8_t air_host_running;
uint8_t air_host_initialized;
uint8_t air_host_factory_reset_pending;
uint8_t air_channel_phase;
uint16_t air_pairing_timeout;
uint8_t air_ack_payload_state[AIR_PIPE_COUNT];
uint8_t air_host_address[5] = {0xff, 0xff, 0xff, 0xff, 0xff};
uint8_t air_hop_table[AIR_HOP_COUNT] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
uint8_t air_pairing_store_page;
uint8_t air_pairing_store_blank;
uint8_t air_tx_head[AIR_PIPE_COUNT];
uint8_t air_tx_tail[AIR_PIPE_COUNT];
uint32_t air_random_state = 1;
uint8_t air_block_free_head;
uint8_t air_message_free_head;
air_message_t air_messages[AIR_MESSAGE_COUNT];
uint8_t air_ack_blocks[AIR_BLOCK_COUNT][32];
air_ack_slot_t air_ack_payloads[AIR_PIPE_COUNT][2];
air_pipe_crypto_t air_pipe_crypto[AIR_PIPE_COUNT];
air_pipe_device_t air_pipe_device[AIR_PIPE_COUNT];

uint8_t usb_unused_008;
uint8_t usb_feature_command;
uint8_t gfr_reply_state;
uint8_t gfr_report_id;
uint8_t gfr_state;
uint8_t gfr_ticks_left;
uint8_t air_reports_enabled;
uint8_t air_report_status;
uint8_t report_time_high;
uint8_t report_time_low;
uint8_t air_report_write;
uint8_t air_report_read;
uint16_t report_time_phase;
uint8_t usb_boot_request_key[4] = {'z', 'o', 't', '!'};
uint32_t gfr_get_calls;
uint32_t gfr_last_no_device_call = 0xffffffffu;
uint32_t gfr_last_wait_call = 0xffffffffu;
uint8_t usb_feature_buffer[64];
air_report_t air_report_ring[AIR_REPORT_RING_SIZE];
uint8_t usb_hid_report_buffers[2][USB_HID_REPORT_BUFFER_SIZE];
uint32_t usb_hid_report_toggle;
uint8_t *usb_hid_report;
uint8_t usb_hid_report_size;
uint8_t usb_identity_text[40];
uint8_t serialization_state[3] = {1, 0, 0};

uint8_t m_esb_initialized;
uint8_t m_nrf_esb_mainstate;
uint8_t m_ack_timing_fix;
uint8_t m_soft_window_close_fix;
uint8_t m_steering_enabled = 1;
uint8_t m_early_guard_widened;
uint32_t m_radio_shorts_common = 0x113;
void (*on_radio_disabled)(void);
void (*update_rf_payload_format)(uint32_t);
uint32_t m_steering_target = 200;
uint32_t m_tx_power_default = 0xfc;
uint32_t m_tx_power_on_time = 4;
uint32_t m_on_time_streak;
nrf_esb_event_handler_t m_event_handler;
uint32_t m_pids[2];
nrf_esb_address_t m_esb_addr = {
    .base_addr_p0 = {0xe7, 0xe7, 0xe7, 0xe7},
    .base_addr_p1 = {0xc2, 0xc2, 0xc2, 0xc2},
    .pipe_prefixes = {0xe7, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8},
    .num_pipes = 0, .addr_length = 5, .rx_pipes_enabled = 0, .rf_channel = 2,
};
nrf_esb_config_t m_config_local;
uint8_t m_tx_payload_buffer[34];
uint8_t m_rx_payload_buffer[34];
pipe_info_t m_rx_pipe_info[NRF_ESB_PIPE_COUNT];
esb_pipe_addresses_t m_pipe_addresses;
uint8_t hal_nrf_status;
nrf_esb_payload_t hal_nrf_rx_payload;

/* Original scratch occupies 43 bytes before hal_nrf_rx_payload. Aligning the
 * owned EasyDMA object does not alter its address-independent contents. */
_Alignas(4) uint8_t ccm_scratch[43];
_Alignas(4) air_ccm_config_t air_ccm_config;
_Alignas(4) air_packet_t air_rx_packet;
uint32_t air_count_report_passes;
uint32_t air_count_report_one;
uint32_t air_count_report_two;
uint32_t air_count_report_fill[AIR_REPORT_RING_SIZE];
uint32_t air_count_ccm;
uint32_t m_count_ack_payloads;
uint32_t m_count_rx_reads;
uint32_t m_count_rx_events;
uint32_t m_count_rx;
uint32_t m_count_crc_bad;
uint32_t m_count_repeats;
uint32_t air_count_store_compact;
uint32_t air_count_store_erase;
uint32_t air_count_store_write;

/* Deliberately not part of .bss: service mode survives a system reset. */
__attribute__((section(".retained.dtm"))) volatile uint32_t dtm_retained_marker[2];

const nrf_esb_config_t air_esb_config_default = {
    .protocol = NRF_ESB_PROTOCOL_ESB_DPL, .mode = NRF_ESB_MODE_PRX,
    .event_handler = 0, .bitrate = 0, .crc = NRF_ESB_CRC_16BIT,
    .tx_output_power = 4, .retransmit_delay = 250, .retransmit_count = 3,
    .tx_mode = 0, .radio_irq_priority = 1, .event_irq_priority = 2,
    .payload_length = 32, .selective_auto_ack = false,
};
const uint8_t air_pairing_key[16] = {
    0x88, 0x20, 0x2c, 0xba, 0x5a, 0x44, 0x4f, 0x4a,
    0x71, 0x28, 0xae, 0xfb, 0xe3, 0x9b, 0xa1, 0x1b,
};
const uint8_t usb_pairing_erase_key[4] = {'w', 'i', 'p', 'e'};
uint32_t stock_mem_available;
uint8_t stock_mem_initialized;
uint32_t stock_cli_previous_sof;
uint32_t stock_cli_in_histogram[5];
const uint32_t stock_cli_checksum_word = 0xffffffffu;

/* Kept in the stock image-header position by the device linker. */
__attribute__((section(".stock_build_stamp"))) const uint32_t firmware_build_time = 0x5ce89cd4;
