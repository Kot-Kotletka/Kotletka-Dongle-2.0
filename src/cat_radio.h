#ifndef CAT_RADIO_H
#define CAT_RADIO_H
#include <stdint.h>
void cat_radio_reset(void);
uint32_t cat_radio_rx_mask(uint32_t logical_mask);
uint32_t cat_radio_logical_pipe(uint32_t physical_pipe);
uint32_t cat_radio_logical_mask(uint32_t physical_mask);
void cat_radio_address_changed(void);
void cat_radio_release(void);
uint8_t *cat_radio_ack_buffer(uint32_t logical_pipe);
#endif
