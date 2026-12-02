#ifndef CAT_FEM_H
#define CAT_FEM_H
#include <stdbool.h>
#include <stdint.h>
/* Build variant for boards that always carry an RFX2401C on P0.22/P0.24
 * (HOLYIOT-21017): the amplifier is driven whatever board profile is stored,
 * C2 reports RFX2401C and refuses the BARE profile. 0 = profile from WCF2. */
#ifndef CAT_FIXED_RFX2401C
#define CAT_FIXED_RFX2401C 0
#endif
void cat_fem_reset(void);
bool cat_fem_prepare_rx(void);
void cat_fem_receive(void);
void cat_fem_suspend(void);
void cat_fem_shutdown(void);
void cat_fem_resume(void);
uint32_t cat_fem_error(void);
void (*cat_fem_rx_callback(void))(void);
#endif
