#ifndef CAT_KEYS_H
#define CAT_KEYS_H
#include <stdbool.h>
#include <stdint.h>

enum { CAT_KEYS_OK, CAT_KEYS_CONTEXT, CAT_KEYS_QUEUE_CONFLICT, CAT_KEYS_FULL,
       CAT_KEYS_IO, CAT_KEYS_VERIFY, CAT_KEYS_TIMEOUT, CAT_KEYS_NO_CLOCK };
/* The single connected tracker may replace its pending key. Its RAM crypto/ACK
 * transition is immediate and unchanged; flash persistence is main-context. */
bool cat_keys_submit(const uint8_t id[8], const uint8_t key[16]);
const uint8_t *cat_keys_pending(const uint8_t id[8]);
bool cat_keys_busy(void);
uint32_t cat_keys_error(void);
void cat_keys_service(void);
/* Cooperative main-context barrier, IRQs stay enabled. No recursive USB pump. */
bool cat_keys_flush(void);
bool cat_keys_clear(void);
#endif
