/* Bootloader entry convention, not a radio board selection or WCF2 setting. */
#ifndef CAT_BOOT_ENTRY_H
#define CAT_BOOT_ENTRY_H
#include <stdint.h>
#include "nrf.h"

#ifndef CAT_NICENANO_UF2
#define CAT_NICENANO_UF2 0
#endif
#if CAT_NICENANO_UF2 == 1
#define CAT_DFU_MARKER 0x57u
#elif CAT_NICENANO_UF2 == 0
#define CAT_DFU_MARKER 0xb1u
#else
#error Invalid CAT_NICENANO_UF2
#endif

static inline void cat_mark_stock_dfu_entry(void)
{
#if CAT_NICENANO_UF2
    NRF_POWER->GPREGRET = CAT_DFU_MARKER;
#else
    /* This stock USB path merges bits; management and CLI replace the byte. */
    NRF_POWER->GPREGRET = (uint8_t)NRF_POWER->GPREGRET | CAT_DFU_MARKER;
#endif
}
#endif
