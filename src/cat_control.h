#ifndef CAT_CONTROL_H
#define CAT_CONTROL_H
#include <stdbool.h>
#include <stdint.h>
void cat_control_reset(void);
bool cat_control_pending(void);
bool cat_control_owns(uint32_t command);
bool cat_control_set(uint32_t command, const uint8_t *payload, uint32_t size);
bool cat_control_get(uint32_t command, const uint8_t **data, uint8_t *size);
void cat_control_service(void);
#endif
