/* The stock image retains this module's log metadata even though only its
 * bitmap initializer survives linking. No allocation API is fabricated. */
#define NRF_LOG_MODULE_NAME mem_mngr
#define NRF_LOG_LEVEL 2
#include "nrf_log.h"
NRF_LOG_MODULE_REGISTER();
