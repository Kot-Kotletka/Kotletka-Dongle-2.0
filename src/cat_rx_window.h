#ifndef CAT_RX_WINDOW_H
#define CAT_RX_WINDOW_H
#include <stdbool.h>

void cat_rx_window_reset(void);
void cat_rx_window_begin(void);
void cat_rx_window_address(void);
bool cat_rx_window_active(void);
void cat_rx_window_reject(void);
#endif
