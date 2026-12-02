/*
 * Dongle: setting up the air layer: radio parameters, addresses, channels, timer.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_host_init                0x299A8
 *   air_host_start               0x29CBC
 *   air_host_address_init        0x29964
 *   air_hop_table_make           0x295B4
 *   air_random                   0x291FC
 *   air_random_skip              0x2A722
 *   air_pairing_store_select     0x293B4
 *   air_pairing_store_is_blank   0x293E4
 *   air_pairing_store_record     0x2921C
 *   air_timer_init               0x2A8CC
 * Names: air_host_init and air_host_start are Valve's (log texts); the others are
 * invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_runtime.h"
#include "cat_clock.h"
#include "cat_sync.h"

#define AIR_LOG_ERROR 0x000D0001u /* nrf_log: module 13, severity 1 */

#define AIR_RADIO_IRQ_PRIORITY 2
#define AIR_EVENT_IRQ_PRIORITY 3 /* the same as the tick */
#define AIR_TICK_IRQ_PRIORITY 3

/*
 * nrf_esb as the air layer wants it: receiver, variable length, 16-bit CRC,
 * +4 dBm, 32 bytes.  The two interrupt priorities and the bit rate are set by
 * air_host_init.
 */
extern const nrf_esb_config_t air_esb_config_default;
/* The key a device and a dongle share before they are paired; the same in every dongle. */
extern const uint8_t air_pairing_key[16];

/*
 * Once after reset, from main.  The radio stays off until air_host_start.
 */
void air_host_init(void)
{
    nrf_esb_config_t config;
    if (!cat_runtime_radio_allowed()) return;

    nrf_log_frontend_std_0(AIR_LOG_INFO, "air_host_init");
    if (air_host_running) {
        nrf_log_frontend_std_0(AIR_LOG_ERROR, "air_host_init called on running air host");
        return;
    }
    if (air_host_initialized) {
        return;
    }
    air_host_initialized = 1;

    nrf_esb_halt();
    ccm_init();
    __aeabi_memclr4(&air_ccm_config, sizeof(air_ccm_config));

    __aeabi_memcpy(&config, &air_esb_config_default, sizeof(config));
    config.event_handler = nrf_esb_event_handler;
    config.radio_irq_priority = AIR_RADIO_IRQ_PRIORITY;
    config.bitrate = RADIO_MODE_MODE_Nrf_1Mbit;
    config.event_irq_priority = AIR_EVENT_IRQ_PRIORITY;
    nrf_esb_init(&config);

    air_host_factory_reset_pending = 0;
    air_host_address_init();

    __aeabi_memclr4(air_pipe_crypto, AIR_PIPE_COUNT * sizeof(air_pipe_crypto_t));
    __aeabi_memcpy(air_pipe_crypto[0].key, air_pairing_key, sizeof(air_pairing_key));
    air_host_expected_pipe = AIR_PIPE_FIRST_DEVICE;
    air_pairing_store_select();
    air_ack_payload_state[0] = 0;
    air_ack_payload_state[1] = 0;
    air_ack_payload_state[2] = 0;

    /*
     * Pipe 0: one address for all dongles.  Pipe 1: this dongle's own address.
     * Pipes 2 to 5: the same with the lowest three bits of the first byte counting
     * 2 to 5.  All pipes are off until something enables them.
     */
    radio_pipe_disable(0xFF);
    hal_nrf_set_address(0, (const uint8_t *)"VORTY");
    hal_nrf_set_address(1, air_host_address);
    hal_nrf_set_prefix(2, air_host_address[0] | 2u);
    hal_nrf_set_prefix(3, air_host_address[0] | 3u);
    hal_nrf_set_prefix(4, air_host_address[0] | 4u);
    hal_nrf_set_prefix(5, air_host_address[0] | 5u);
}

/* Start listening.  From now on every tick restarts the radio on the next channel. */
void air_host_start(void)
{
    uint8_t nested;
    if (!cat_runtime_radio_allowed()) return;

    nrf_log_frontend_std_0(AIR_LOG_INFO, "air_host_start");
    if (air_host_running) {
        nrf_log_frontend_std_0(AIR_LOG_ERROR, "air_host_start called when already running");
        return;
    }
    if (!air_host_initialized) {
        air_host_init();
    }
    nested = 0;
    app_util_critical_region_enter(&nested);
    hal_nrf_flush_rx();
    hal_nrf_flush_tx();
    nrf_esb_start_rx();
    air_host_running = 1;
    app_util_critical_region_exit(nested);
}

/*
 * The dongle's radio address and its seven channels, both from the serial number
 * of the chip (wm_get_watchman_id reads FICR.DEVICEADDR).
 */
void air_host_address_init(void)
{
    uint8_t address[8];
    uint8_t hops[8];
    uint32_t index;

    wm_get_watchman_id(address);
    address[0] &= (uint8_t)~7u; /* the lowest three bits are the pipe number */
    for (index = 0; index < sizeof(air_host_address); index++) {
        air_host_address[index] = address[index];
    }
    air_hop_table_make(address, hops);
    for (index = 0; index < AIR_HOP_COUNT; index++) {
        air_hop_table[index] = hops[index];
    }
}

/*
 * Seven channels from the address.  (The device has to arrive at the same seven.)
 *
 * The band from 2402 to 2478 MHz is cut into seven pieces of 11 MHz and one
 * channel is drawn in each: channel = 2 + 11 * piece + (0..10).  A channel less
 * than 5 MHz above the one before it is moved up to 5 MHz above; that never takes
 * it out of its piece, so the limit of 80 for the last channel never acts.  Then
 * the order is shuffled.
 *
 * The random numbers come from a 32-bit shift register seeded with the address,
 * so two dongles whose addresses differ have unrelated tables: nothing here
 * keeps their channels apart.
 */
void air_hop_table_make(const uint8_t *address, uint8_t *table)
{
    uint32_t seed = ((uint32_t)address[1] << 24 | (uint32_t)address[2] << 16 |
                     (uint32_t)address[3] << 8 | address[4]) ^ address[0];
    uint32_t index;

    air_random_state = seed;
    if (seed == 0) {
        air_random_state = 1;
    }

    for (index = 0; index < AIR_HOP_COUNT; index++) {
        table[index] = (uint8_t)(air_random() % 11u + index * 11u + 2u);
        air_random_skip(3);
    }
    for (index = 1; index < AIR_HOP_COUNT; index++) {
        uint8_t gap = (uint8_t)(table[index] - table[index - 1]);

        if (gap < 5) {
            table[index] = (uint8_t)(table[index] + (5u - gap));
        }
    }
    if (table[AIR_HOP_COUNT - 1] > 80) {
        table[AIR_HOP_COUNT - 1] = 80;
    }
    /* The last step of a full shuffle, for place 1, is not made. */
    for (index = AIR_HOP_COUNT - 1; index > 1; index--) {
        uint32_t other = (uint8_t)(air_random() % (index + 1u));
        uint8_t channel = table[index];

        table[index] = table[other];
        table[other] = channel;
        air_random_skip(3);
    }
}

/* Galois shift register, x^32 + x^31 + x^29 + x + 1. */
uint32_t air_random(void)
{
    uint32_t state = air_random_state;

    state = (state >> 1) ^ (-(state & 1u) & 0xD0000001u);
    air_random_state = state;
    return state;
}

/* `count`: 1 to 256 (0 means 256). */
void air_random_skip(uint32_t count)
{
    do {
        air_random();
        count = (count - 1u) & 0xFFu;
    } while (count != 0);
}

/*
 * Paired devices are remembered in two flash pages, one of which is in use.
 * A record is 25 bytes; records are numbered from 1.
 */
const uint8_t *air_pairing_store_record(uint32_t second_page, uint32_t record)
{
    uint32_t page = second_page ? NRF_FICR->CODEPAGESIZE : 0;

    return (const uint8_t *)(AIR_PAIRING_STORE - AIR_PAIRING_RECORD_SIZE + page +
                             record * AIR_PAIRING_RECORD_SIZE);
}

uint32_t air_pairing_store_is_blank(uint32_t second_page, uint32_t record)
{
    const uint8_t *byte = air_pairing_store_record(second_page, record);
    uint32_t left;

    for (left = AIR_PAIRING_RECORD_SIZE; left != 0; left--) {
        if (*byte++ != 0xFF) {
            return 0;
        }
    }
    return 1;
}

/* Which of the two pages holds the records. */
void air_pairing_store_select(void)
{
    air_pairing_store_page = 1;
    air_pairing_store_blank = 0;
    if (air_pairing_store_is_blank(1, 1)) {
        air_pairing_store_page = 0;
        if (air_pairing_store_is_blank(0, 1)) {
            air_pairing_store_blank = 1;
        }
    }
}

/*
 * The tick: TIMER3 counts microseconds up to AIR_TICK_US and starts again.
 * CAT is always standalone. CC1 has no wire consumer and is used by the flash
 * deadline check. PPI3 counts real periods in TIMER1; wire PPI4/5 stay unused.
 */
void air_timer_init(void)
{
    NVIC->ICER[0] = 1u << TIMER3_IRQn;
    NRF_TIMER3->TASKS_STOP = 1;
    (void)NRF_TIMER3->TASKS_STOP;
    NRF_TIMER3->MODE = TIMER_MODE_MODE_Timer;
    NRF_TIMER3->BITMODE = TIMER_BITMODE_BITMODE_16Bit;
    NRF_TIMER3->PRESCALER = 4; /* 16 MHz / 2^4: one count is a microsecond */
    NRF_TIMER3->TASKS_CLEAR = 1;
    (void)NRF_TIMER3->TASKS_CLEAR;
    NRF_TIMER3->CC[0] = AIR_TICK_US;
    NRF_TIMER3->CC[1] = 2;
    NRF_TIMER3->SHORTS = TIMER_SHORTS_COMPARE0_CLEAR_Msk;
    NRF_TIMER3->INTENSET = TIMER_INTENSET_COMPARE0_Msk;

    NVIC_SetPriority(TIMER3_IRQn, AIR_TICK_IRQ_PRIORITY);
    NVIC->ICPR[0] = 1u << TIMER3_IRQn;
    NVIC->ISER[0] = 1u << TIMER3_IRQn;
    if (cat_runtime_active()) (void)cat_clock_begin();
    NRF_TIMER3->TASKS_START = 1;
    (void)NRF_TIMER3->TASKS_START;
    if (cat_runtime_active()) cat_sync_prepare();
}
