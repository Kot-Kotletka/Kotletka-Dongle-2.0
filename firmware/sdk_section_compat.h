/* GCC 15 must see section anchors as arrays of unknown extent, not four-byte
 * pointer objects. This changes declarations only, never section contents. */
#ifndef STOCK_SDK_SECTION_COMPAT_H
#define STOCK_SDK_SECTION_COMPAT_H
#include "nrf_section.h"
#undef NRF_SECTION_START_ADDR
#undef NRF_SECTION_END_ADDR
/* SDK's generic iterator stores void *, including for const registries. */
#define NRF_SECTION_START_ADDR(name) ((void *)CONCAT_2(__start_, name))
#define NRF_SECTION_END_ADDR(name) ((void *)CONCAT_2(__stop_, name))
#undef NRF_SECTION_DEF
#define NRF_SECTION_DEF(section_name, data_type)             \
    extern data_type CONCAT_2(__start_, section_name)[];     \
    extern data_type CONCAT_2(__stop_, section_name)[]
#endif
