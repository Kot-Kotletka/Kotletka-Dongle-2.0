#ifndef CAT_RX_HANDOFF_H
#define CAT_RX_HANDOFF_H
#include "nrf_esb_valve.h"

/* RADIO -> SWI1 RX queue, see cat_rx_handoff.c. */
#define CAT_RX_HANDOFF_CAPACITY 4u
extern volatile uint32_t cat_rx_handoff_full;
extern volatile uint32_t cat_rx_handoff_discarded;
bool cat_rx_handoff_has_space(void);
uint32_t cat_rx_handoff_pending(void);
uint32_t cat_rx_handoff_push(uint8_t pipe, uint8_t pid);
uint32_t cat_rx_handoff_read(nrf_esb_payload_t *out);
uint8_t cat_rx_handoff_rssi(void);
/* Main or SWI/TIMER priority3 only, never RADIO. Producer is briefly masked;
 * the consumer cannot be preempted by these callers. No slot memset/copy. */
void cat_rx_handoff_reset(void);
#endif
