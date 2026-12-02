#ifndef CAT_RUNTIME_H
#define CAT_RUNTIME_H
#include <stdbool.h>
#include <stdint.h>

/* Factory DTM branches before these normal-application hooks. */
void cat_runtime_boot(void);
void cat_runtime_service(void);
bool cat_runtime_active(void);
void cat_runtime_usb_sof(void);
uint32_t cat_runtime_sof_count(void);
bool cat_runtime_radio_allowed(void);
bool cat_runtime_keys_writable(void);
bool cat_runtime_maintenance_ready(void);

#endif
