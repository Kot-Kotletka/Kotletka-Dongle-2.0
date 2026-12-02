/* Version log at 0x465d4. The external stamps belong to installed settings and
 * SoftDevice, not to this application image. */
#include "air_host.h"

static void version_pair(const char *text, uint32_t version)
{ nrf_log_frontend_std_2(AIR_LOG_INFO, text, version, version); }

void print_versions(void)
{
    version_pair(">>> settings APP version  %d (0x%X)", *(const volatile uint32_t *)0xff008);
    version_pair(">>> vtab     APP version  %d (0x%X)", *(const volatile uint32_t *)0x261e4);
    version_pair(">>> settings BL version   %d (0x%X)", *(const volatile uint32_t *)0xff00c);
    version_pair(">>> linked   BL version   %d (0x%X)", 0x5c63ae9e);
    uint32_t running = *(const volatile uint8_t *)0x3000 > 20 ?
                         *(const volatile uint32_t *)0x3014 : 0;
    nrf_log_frontend_std_1(AIR_LOG_INFO, ">>> running SD version    %d", running);
    nrf_log_frontend_std_1(AIR_LOG_INFO, ">>> linked  SD version    %d", 0x5b9169);
    nrf_log_frontend_std_2(AIR_LOG_INFO, ">>> min/max SD version    %d/%d", 0x5b8d80, 0);
}
