/* WCF2 transaction coordinator. GETs keep seeing cat_config.committed until a
 * complete inactive-page record has passed readback. No implicit boot migration.
 * The journal also resolves an interrupted page erase before configuration load.
 */
#include "cat_storage.h"
#include "cat_flash.h"

static struct {
    cat_config_record_t staged;
    uint32_t state, error, initialized, boot, target, next_word, reset_after_write, key_resume_state;
} store;

static void fail(uint32_t error)
{
    store.error = error;
    store.state = CAT_STORAGE_ERROR;
}

uint32_t cat_storage_status(void) { return store.initialized ? store.state : CAT_STORAGE_ERROR; }
uint32_t cat_storage_error(void) { return store.initialized ? store.error : CAT_STORAGE_NOT_OPEN; }

void cat_storage_open(void)
{
    uint32_t *words = (void *)&store;
    for (uint32_t i = 0; i < sizeof(store)/4; ++i) words[i] = 0;
    store.initialized = 1;
    store.boot = 1;
    cat_journal_open();
    if (cat_journal_status() == CAT_JOURNAL_ERROR) {
        fail(CAT_STORAGE_JOURNAL_ERROR);
    } else if (cat_journal_recover_begin()) {
        store.state = CAT_STORAGE_RECOVERING;
    }
    /* Management may inspect safe config even if recovery fails, but the caller
     * MUST keep radio/key lookup disabled until end_boot succeeds. */
    cat_config_load();
}

bool cat_storage_end_boot(void)
{
    if (!store.initialized || store.state != CAT_STORAGE_IDLE) return false;
    store.boot = 0;
    return true;
}

bool cat_storage_claim_keys(void)
{
    if (!store.initialized || store.boot ||
        (store.state != CAT_STORAGE_IDLE && store.state != CAT_STORAGE_RESET_REQUIRED) ||
        cat_journal_status() != CAT_JOURNAL_IDLE || cat_flash_status() != CAT_FLASH_IDLE) return false;
    store.key_resume_state = store.state;
    store.state = CAT_STORAGE_KEYS;
    return true;
}

void cat_storage_release_keys(bool success)
{
    if (store.state != CAT_STORAGE_KEYS) return;
    if (success) store.state = store.key_resume_state;
    else fail(CAT_STORAGE_FLASH_ERROR);
}

bool cat_storage_stage(const cat_config_record_t *desired, bool reset_after_write)
{
    if (!store.initialized || store.boot || store.state != CAT_STORAGE_IDLE ||
        cat_journal_status() != CAT_JOURNAL_IDLE || cat_flash_status() != CAT_FLASH_IDLE) return false;
    /* The parser supplies a complete desired configuration, never a pointer to
     * transient USB DMA data. Validate even if its CRC is intentionally stale. */
    cat_config_record_t next = *desired;
    next.word[CAT_CFG_MAGIC] = CAT_CONFIG_MAGIC;
    cat_config_finalize(&next);
    if (cat_config_record_kind(&next) != CAT_RECORD_CAT) return false;
    bool same = true;
    for (uint32_t i = CAT_CFG_VALUE; i <= CAT_CFG_RESERVED; ++i)
        if (next.word[i] != cat_config.committed.word[i]) same = false;
    if (same && cat_config.persistent && !cat_config.error) return true;
    if (!(next.word[CAT_CFG_ID_FLAGS] & CAT_ID_MANAGED) && cat_config.legacy_id) {
        next.word[CAT_CFG_ID_LOW] = cat_config.effective_low;
        next.word[CAT_CFG_ID_HIGH] = cat_config.effective_high;
        next.word[CAT_CFG_ID_FLAGS] = CAT_ID_MANAGED | CAT_ID_VALID;
    }
    /* A valid removed-role record still contributes its sequence. Otherwise
     * repairing it could write seq=1 beside seq=100 and remain in recovery. */
    const volatile cat_config_record_t *latest = cat_config_latest_record();
    next.word[CAT_CFG_SEQUENCE] = latest ? latest->word[CAT_CFG_SEQUENCE] + 1u
                                       : cat_config.committed.word[CAT_CFG_SEQUENCE] + 1u;
    cat_config_finalize(&next);
    store.target = latest == (const void *)CAT_CONFIG_PAGE_A ? CAT_CONFIG_PAGE_B : CAT_CONFIG_PAGE_A;
    if (!cat_journal_erase_begin(store.target)) return false;
    store.staged = next;
    store.next_word = 0;
    store.reset_after_write = reset_after_write;
    store.error = CAT_STORAGE_OK;
    store.state = CAT_STORAGE_ERASING;
    return true;
}

static bool start_flash(const cat_journal_io_t *request)
{
    bool accepted = store.boot ? cat_flash_start_boot(request) : cat_flash_start(request);
    if (!accepted) {
        cat_journal_ack(false);
        fail(CAT_STORAGE_FLASH_ERROR);
    }
    return accepted;
}

void cat_storage_service(void)
{
    if (!store.initialized || store.state == CAT_STORAGE_IDLE ||
        store.state == CAT_STORAGE_RESET_REQUIRED || store.state == CAT_STORAGE_ERROR ||
        store.state == CAT_STORAGE_KEYS) return;
    bool journaling = store.state != CAT_STORAGE_WRITING;
    if (cat_flash_status() == CAT_FLASH_BUSY) cat_flash_service();
    uint32_t flash = cat_flash_status();
    if (flash == CAT_FLASH_DONE || flash == CAT_FLASH_ERROR) {
        if (journaling) cat_journal_ack(flash == CAT_FLASH_DONE);
        cat_flash_release();
        if (flash == CAT_FLASH_ERROR) { fail(CAT_STORAGE_FLASH_ERROR); return; }
        if (!journaling) ++store.next_word;
    }
    if (cat_flash_status() == CAT_FLASH_BUSY) return;
    if (journaling) {
        if (cat_journal_status() == CAT_JOURNAL_ERROR) { fail(CAT_STORAGE_JOURNAL_ERROR); return; }
        cat_journal_io_t request;
        cat_journal_next(&request);
        if (request.kind != CAT_JOURNAL_NONE) {
            (void)start_flash(&request);
            return;
        }
        if (cat_journal_status() != CAT_JOURNAL_IDLE) return;
        if (store.state == CAT_STORAGE_RECOVERING) {
            cat_config_load();
            store.state = CAT_STORAGE_IDLE;
            return;
        }
        store.state = CAT_STORAGE_WRITING;
    }
    if (store.next_word == CAT_CONFIG_WORDS) {
        const volatile cat_config_record_t *saved = (const void *)store.target;
        for (uint32_t i = 0; i < CAT_CONFIG_WORDS; ++i) {
            if (saved->word[i] != store.staged.word[i]) { fail(CAT_STORAGE_VERIFY_FAILED); return; }
        }
        if (cat_config_record_kind(saved) != CAT_RECORD_CAT) { fail(CAT_STORAGE_VERIFY_FAILED); return; }
        cat_config_load();
        store.state = store.reset_after_write ? CAT_STORAGE_RESET_REQUIRED : CAT_STORAGE_IDLE;
        return;
    }
    cat_journal_io_t request = {CAT_JOURNAL_PROGRAM, store.target + 4 * store.next_word,
                               store.staged.word[store.next_word]};
    (void)start_flash(&request);
}
