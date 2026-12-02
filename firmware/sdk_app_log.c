/* The SDK frontend registers the stock 'app' module. Application code carries
 * the original ordinal for the differential harness; relocate it at this ABI. */
#include "nrf_log.h"
#include "nrf_log_internal.h"

static uint32_t app_severity(uint32_t original)
{
    return (original & 0xffffu) | (NRF_LOG_MODULE_ID << 16);
}

void stock_app_log_0(uint32_t s, const char *t)
{ nrf_log_frontend_std_0(app_severity(s), t); }
void stock_app_log_1(uint32_t s, const char *t, uint32_t a)
{ nrf_log_frontend_std_1(app_severity(s), t, a); }
void stock_app_log_2(uint32_t s, const char *t, uint32_t a, uint32_t b)
{ nrf_log_frontend_std_2(app_severity(s), t, a, b); }
void stock_app_log_5(uint32_t s, const char *t, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{ nrf_log_frontend_std_5(app_severity(s), t, a, b, c, d, e); }
