/*
 * Dongle: the two pools the air layer takes its memory from.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   air_message        0x35174
 *   air_block_alloc    0x35184
 *   air_message_alloc  0x351B8
 *   air_message_free   0x35220
 *   air_pools_init     0x35254 (its second half, 0x35290, has no entry of its own)
 *   air_blocks_init    0x35264
 * (air_ack_block_data at 0x35164 is in air_ack.c, air_block_free at 0x351EC in
 * air_rx.c.)
 * All names in this file are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * 16 blocks of 32 bytes hold data: the two answers that wait for every pipe, the
 * messages queued behind them, and the parts of a long message from the device.
 * 20 records of 4 bytes describe the queued messages.  Both pools serve all pipes,
 * and nothing is reserved for anyone.  Free items form a list; a free block keeps
 * the number of the next one in its first byte.
 */
#include "air_host.h"

air_message_t *air_message(uint32_t number)
{
    return &air_messages[number - 1];
}

/* Returns the number of a block, or 0 when none is free. */
uint32_t air_block_alloc(void)
{
    uint8_t nested = 0;
    uint32_t block;

    app_util_critical_region_enter(&nested);
    block = air_block_free_head;
    if (block != 0) {
        air_block_free_head = air_ack_block_data(block)[0];
    }
    app_util_critical_region_exit(nested);
    return block;
}

uint32_t air_message_alloc(void)
{
    uint8_t nested = 0;
    uint32_t number;

    app_util_critical_region_enter(&nested);
    number = air_message_free_head;
    if (number != 0) {
        air_message_free_head = air_message(number)->next;
    }
    app_util_critical_region_exit(nested);
    return number;
}

void air_message_free(uint32_t number)
{
    uint8_t nested = 0;

    app_util_critical_region_enter(&nested);
    air_message(number)->next = air_message_free_head;
    air_message_free_head = (uint8_t)number;
    app_util_critical_region_exit(nested);
}

void air_blocks_init(void)
{
    int32_t block;

    air_block_free_head = 0;
    for (block = 1; block <= AIR_BLOCK_COUNT; block++) {
        air_ack_block_data((uint8_t)block)[0] = air_block_free_head;
        air_block_free_head = (uint8_t)block;
    }
}

/* Once after reset, from main. */
void air_pools_init(void)
{
    int32_t number;

    air_blocks_init();
    air_message_free_head = 0;
    for (number = 1; number <= AIR_MESSAGE_COUNT; number++) {
        air_message((uint8_t)number)->next = air_message_free_head;
        air_message_free_head = (uint8_t)number;
    }
}
