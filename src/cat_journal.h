#ifndef CAT_JOURNAL_H
#define CAT_JOURNAL_H

#include "cat_config.h"

/* Private recovery metadata, not a new HID diagnostic or a pairing format. */
#define CAT_JOURNAL_MAGIC 0x314a4357u /* WCJ1 */
#define CAT_JOURNAL_COMMIT 0x434d4954u
#define CAT_JOURNAL_RECORD_BYTES 32u

enum cat_journal_io_kind { CAT_JOURNAL_NONE, CAT_JOURNAL_PROGRAM, CAT_JOURNAL_ERASE };
enum cat_journal_status {
    CAT_JOURNAL_IDLE, CAT_JOURNAL_RECOVERY_REQUIRED, CAT_JOURNAL_BUSY, CAT_JOURNAL_ERROR,
    CAT_JOURNAL_COPY_READY,
    CAT_JOURNAL_RESET_REQUIRED /* Only its own two pages: no operation was ever committed. */
};
enum cat_journal_error {
    CAT_JOURNAL_OK, CAT_JOURNAL_NO_VALID_RECORD, CAT_JOURNAL_AMBIGUOUS,
    CAT_JOURNAL_IO_FAILED, CAT_JOURNAL_VERIFY_FAILED, CAT_JOURNAL_NOT_OPEN
};
typedef struct { uint32_t kind, address, value; } cat_journal_io_t;

/* All calls belong to one serialized flash worker, never RADIO ISR. These
 * functions issue requests; they do not access NVMC or mask interrupts.
 * ERASE denotes one complete logical page operation. The lower driver must
 * split it into scheduled partial erases and acknowledge only after completion.
 * No other writer may access these pages while this worker is busy/recovering.
 */
void cat_journal_open(void);
uint32_t cat_journal_status(void);
uint32_t cat_journal_error(void);
uint32_t cat_journal_pending_target(void);
bool cat_journal_target_allowed(uint32_t address);
bool cat_journal_erase_begin(uint32_t target);
/* One durable intent covers BOTH key pages, even if power fails between them. */
bool cat_journal_clear_keys_begin(void);
/* Erase destination but keep its intent live while the caller copies/verifies
 * keys. Only commit after a complete verified copy: the new intent then erases
 * the old source. On reboot an uncommitted destination is discarded instead. */
bool cat_journal_copy_begin(uint32_t destination);
bool cat_journal_copy_commit(void);
bool cat_journal_recover_begin(void);
/* A returned request remains unchanged until ack. Never execute it twice. */
void cat_journal_next(cat_journal_io_t *request);
void cat_journal_ack(bool success);

#endif
