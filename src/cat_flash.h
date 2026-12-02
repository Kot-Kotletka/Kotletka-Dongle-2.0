#ifndef CAT_FLASH_H
#define CAT_FLASH_H

#include "cat_journal.h"

enum cat_flash_state { CAT_FLASH_IDLE, CAT_FLASH_BUSY, CAT_FLASH_DONE, CAT_FLASH_ERROR };
enum cat_flash_error {
    CAT_FLASH_OK, CAT_FLASH_BAD_CONTEXT, CAT_FLASH_BAD_TIMER,
    CAT_FLASH_OWNED_BY_SOFTDEVICE, CAT_FLASH_POWER_WARNING, CAT_FLASH_VERIFY_FAILED,
    CAT_FLASH_TIMEOUT, CAT_FLASH_ABORTED, CAT_FLASH_REFUSED
};

/* Main-context, serialized NVMC worker. TIMER3 must already run at 1 MHz with
 * COMPARE0->CLEAR and a 1499..1501 us period. CC1 is reserved for this worker;
 * competing enabled PPI routes are rejected. Never call in DTM/SoftDevice mode.
 * The storage layer owns write-count/endurance limits (max two writes/word).
 */
bool cat_flash_start(const cat_journal_io_t *request);
/* Recovery before USB/radio/tick initialization. Rejected once any is active. */
bool cat_flash_start_boot(const cat_journal_io_t *request);
void cat_flash_service(void);
/* Main context, every loop pass: sample stock ACK counters per hardware tick so
 * a job can be scheduled around the tracker exchange (NVMC-LINK-PACING-001). */
void cat_flash_observe(void);
uint32_t cat_flash_status(void);
/* Cause of the latest failure since boot; survives cat_flash_release(). */
uint32_t cat_flash_last_error(void);
void cat_flash_release(void);
/* Cancel a logical job ONLY between completed physical cycles. Recovery intent
 * must remain durable; caller must keep data/radio quarantined until recovery. */
bool cat_flash_abort(void);

#endif
