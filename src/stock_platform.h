/* Stock Valve application interfaces recovered from the pinned 2019 image. */
#ifndef STOCK_PLATFORM_H
#define STOCK_PLATFORM_H

#include <stdint.h>

typedef struct {
    uint8_t p1_03_grounded;
    uint8_t p0_24_grounded;
    uint8_t p1_04_grounded;
    uint8_t revision;
    uint8_t initialized;
} stock_board_straps_t;

extern stock_board_straps_t board_straps;
extern const uint16_t watchman_id_table[560];
extern volatile uint32_t dtm_retained_marker[2];
extern uint32_t air_count_store_compact;
extern uint32_t air_count_store_erase;
extern uint32_t air_count_store_write;

void board_straps_init(void);
uint64_t wm_stock_ficr_to_watchman_id(uint32_t low, uint32_t high);
uint32_t wm_stock_sync_board_enabled(void);

/* Nordic SDK leaf functions. They remain separate for differential testing. */
void nrf_gpio_cfg_input(uint32_t pin, uint32_t pull);
uint32_t nrf_gpio_pin_read(uint32_t pin);
void nrf_delay_cycles(uint32_t cycles);

uint32_t air_pairing_store_first_blank(uint32_t second_page);
uint32_t air_pairing_store_latest(const uint8_t *device_id);

#endif
