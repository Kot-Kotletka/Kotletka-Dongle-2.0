#ifndef CAT_DIAG_H
#define CAT_DIAG_H
#include <stdbool.h>
#include <stdint.h>
void cat_diag_reset(void);
void cat_diag_rx_begin(void);
void cat_diag_rejected_rx(void);
void cat_diag_finish_ack(void);
bool cat_diag_select(uint32_t hop);
uint32_t cat_diag_selected(void);
void cat_diag_report(uint8_t report[64], uint32_t command);
#endif
