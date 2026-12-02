#ifndef CAT_STORAGE_H
#define CAT_STORAGE_H

#include "cat_config.h"

enum cat_storage_state {
    CAT_STORAGE_IDLE, CAT_STORAGE_RECOVERING, CAT_STORAGE_ERASING,
    CAT_STORAGE_WRITING, CAT_STORAGE_RESET_REQUIRED, CAT_STORAGE_ERROR, CAT_STORAGE_KEYS
};
enum cat_storage_error {
    CAT_STORAGE_OK, CAT_STORAGE_JOURNAL_ERROR, CAT_STORAGE_FLASH_ERROR,
    CAT_STORAGE_VERIFY_FAILED, CAT_STORAGE_NOT_OPEN
};

/* One main-context storage owner. Boot recovery must finish before radio/key
 * readers are enabled. No caller may program pairing/WCF2 pages behind it. */
void cat_storage_open(void);
void cat_storage_service(void);
bool cat_storage_end_boot(void);
uint32_t cat_storage_status(void);
uint32_t cat_storage_error(void);
bool cat_storage_stage(const cat_config_record_t *desired, bool reset_after_write);
/* Same serialized worker, leased to the key transaction coordinator. */
bool cat_storage_claim_keys(void);
void cat_storage_release_keys(bool success);

#endif
