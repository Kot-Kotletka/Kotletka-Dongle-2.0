#ifndef CAT_HOP_H
#define CAT_HOP_H
#include <stdint.h>
#include <stdbool.h>
void cat_hop_tick(uint32_t elapsed);
void cat_hop_after_ack(void);
void cat_hop_cancel(void);
uint8_t cat_hop_restart_status(void);
bool cat_hop_rx_deferred(void);
void cat_hop_after_rx_rejected(void);
#endif
