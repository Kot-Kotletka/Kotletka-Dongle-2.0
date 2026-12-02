#ifndef CAT_SYNC_H
#define CAT_SYNC_H
#include <stdbool.h>
#include <stdint.h>

enum {
    CAT_SYNC_PPI = 1, CAT_SYNC_LOCKED = 4, CAT_SYNC_CAPTURE = 8,
    CAT_SYNC_FALLBACK = 16, CAT_SYNC_STOCK_FIRST = 32,
    CAT_SYNC_PERSISTENT = 256, CAT_SYNC_WAIT = 512, CAT_SYNC_WRAP = 1024
};

void cat_sync_reset(void);
void cat_sync_prepare(void);
void cat_sync_after_sof(void);
void cat_sync_after_tick(void);
void cat_sync_off(void);
void cat_sync_suspend(void);
void cat_sync_resume(void);
void cat_sync_apply_hop_before_rx(void);
void cat_sync_report(uint8_t report[64]);
uint32_t cat_sync_plan_status(void);

#endif
