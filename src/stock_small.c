/* Small stock entry points; empty bodies below are genuinely empty in stock. */
#include "air_host.h"
#include "app.h"
#include "stock_platform.h"

void air_requests_reset(void) /* 0x2b29c */
{
    gfr_reply_state = 0xff;
    gfr_state = 0xff;
    gfr_report_id = 0;
}

uint32_t dtm_requested(void) /* 0x3acc0, RAM retained across the DTM reset */
{
    uint32_t first = dtm_retained_marker[0];
    uint32_t second = dtm_retained_marker[1];
    return first == 0xfaceb00bu && second == 0xfeedbabeu;
}

void app_suspended_idle(void) { }   /* 0x3a3ba: bx lr */
void serialization_preinit(void) { } /* 0x3bfb0: bx lr */

/* Only initialization of the SDK memory-manager bitmap is present in the
 * stock link. No allocator calls reference it (separate from the air pools). */
extern uint32_t stock_mem_available;
extern uint8_t stock_mem_initialized;
uint32_t nrf_mem_init(void) /* 0x434cc -> bit_set @ 0x35144 */
{
    for (uint32_t bit = 0; bit < 28; ++bit) {
        stock_mem_available |= 1u << bit;
    }
    stock_mem_initialized = 1;
    return 0;
}
