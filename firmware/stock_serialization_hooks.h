#ifndef STOCK_SERIALIZATION_HOOKS_H
#define STOCK_SERIALIZATION_HOOKS_H
#include <stdint.h>
#include <stdbool.h>
uint32_t serialization_is_running(void);
void serialization_schedule_stop(void);
#endif
