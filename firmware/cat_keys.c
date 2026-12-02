/* CAT key persistence: unchanged 25-byte records, serialized with WCF2, no
 * NVMC in SWI/RADIO context. A journaled verified-copy handoff protects erase.
 * It does not promise durable storage at the instant the RF ACK is transmitted.
 */
#include "nrf.h"
#include "app.h"
#include "air_host.h"
#include "stock_platform.h"
#include "cat_clock.h"
#include "cat_flash.h"
#include "cat_storage.h"
#include "cat_keys.h"

#define PAGE0 0xd9000u
#define RECORDS (4096u / 25u)
#define MAX_TICKS 6000u
enum { WAIT, APPEND, ERASE_COPY, COPY, RETIRE, CLEAR };
static struct {
    volatile uint32_t generation, completed, error;
    uint8_t pending[25], current[25];
    uint32_t phase, claimed, operation_generation, started;
    uint32_t source, destination, scan, next, address, word, words, writing_copy;
    uint32_t buffer[8];
} keys;

static uint32_t page_address(uint32_t page) { return PAGE0 + page*4096u; }
static bool equal(const void *a, const void *b, uint32_t size)
{
    const uint8_t *x = a, *y = b;
    for (uint32_t i = 0; i < size; ++i) if (x[i] != y[i]) return false;
    return true;
}
static void copy(uint8_t *to, const uint8_t *from, uint32_t size)
{ for (uint32_t i = 0; i < size; ++i) to[i] = from[i]; }
static bool blank_page(uint32_t page)
{
    const volatile uint32_t *p = (const void *)page_address(page);
    for (uint32_t i = 0; i < 1024; ++i) if (p[i] != UINT32_MAX) return false;
    return true;
}
static bool main_context(void)
{ return !__get_IPSR() && !__get_PRIMASK() && !__get_BASEPRI() && !__get_FAULTMASK(); }

bool cat_keys_busy(void) { return keys.claimed || keys.generation != keys.completed; }
uint32_t cat_keys_error(void) { return keys.error; }

const uint8_t *cat_keys_pending(const uint8_t id[8])
{
    if (keys.generation != keys.completed && equal(keys.pending+1, id, 8)) return keys.pending+9;
    return NULL;
}

bool cat_keys_submit(const uint8_t id[8], const uint8_t key[16])
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    if (keys.error || keys.phase == CLEAR ||
        (keys.generation != keys.completed && !equal(keys.pending+1, id, 8))) {
        /* New host/pairing commands are blocked while pending. A different RF
         * identity here is not silently allowed to overwrite an unsaved key. */
        if (!keys.error) keys.error = CAT_KEYS_QUEUE_CONFLICT;
        __set_PRIMASK(mask);
        return false;
    }
    if (keys.generation != keys.completed && equal(keys.pending+9, key, 16)) {
        __set_PRIMASK(mask); return true;
    }
    keys.pending[0] = 0xf0;
    copy(keys.pending+1, id, 8);
    copy(keys.pending+9, key, 16);
    __DMB();
    ++keys.generation;
    __set_PRIMASK(mask);
    return true;
}

static void fail(uint32_t error)
{
    keys.error = error;
    if (cat_flash_status() == CAT_FLASH_BUSY) (void)cat_flash_abort();
    cat_flash_release();
    if (keys.claimed) cat_storage_release_keys(false);
    keys.claimed = 0;
}

static void complete(void)
{
    keys.completed = keys.operation_generation;
    keys.phase = WAIT;
    keys.claimed = 0;
    cat_storage_release_keys(true);
}

static void prepare_record(uint32_t page, uint32_t index, const uint8_t record[25])
{
    uintptr_t address = (uintptr_t)air_pairing_store_record(page, index);
    uint32_t offset = address & 3u;
    for (uint32_t i = 0; i < 8; ++i) keys.buffer[i] = UINT32_MAX;
    copy((uint8_t *)keys.buffer + offset, record, 25);
    keys.address = address;
    keys.words = (offset + 28u) >> 2;
    keys.word = 0;
    /* The marker-bearing first word is written LAST. Neighboring records share
     * at most one word; this still uses at most two programs per physical word.
     * A torn final word is not an atomic commit/CRC and is not claimed as one. */
}

static bool latest_source(uint32_t index)
{
    const uint8_t *record = air_pairing_store_record(keys.source, index);
    return record[0] == 0xf0 && air_pairing_store_latest(record+1) == index &&
        !equal(record+1, keys.current+1, 8);
}

static void start_pending(void)
{
    if (cat_storage_status() == CAT_STORAGE_ERROR) { fail(CAT_KEYS_IO); return; }
    if (!cat_storage_claim_keys()) return;
    keys.claimed = 1;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    copy(keys.current, keys.pending, 25);
    keys.operation_generation = keys.generation;
    __set_PRIMASK(mask);
    keys.started = cat_clock_now();
    if (!cat_clock_active()) { fail(CAT_KEYS_NO_CLOCK); return; }
    keys.source = air_pairing_store_page;
    if (keys.source > 1) { fail(CAT_KEYS_VERIFY); return; }
    uint32_t previous = air_pairing_store_latest(keys.current+1);
    if (previous && equal(air_pairing_store_record(keys.source, previous), keys.current, 25)) {
        complete(); return;
    }
    uint32_t slot = air_pairing_store_first_blank(keys.source);
    if (slot) {
        keys.phase = APPEND;
        prepare_record(keys.source, slot, keys.current);
        return;
    }
    uint32_t survivors = 0;
    for (uint32_t i = 1; i <= RECORDS; ++i) if (latest_source(i)) ++survivors;
    if (survivors >= RECORDS) { fail(CAT_KEYS_FULL); return; }
    keys.destination = keys.source ^ 1u;
    if (!cat_journal_copy_begin(page_address(keys.destination))) { fail(CAT_KEYS_IO); return; }
    ++air_count_store_compact;
    keys.phase = ERASE_COPY;
    keys.scan = keys.next = 1;
}

static bool verify_copy(void)
{
    uint32_t destination = 1;
    for (uint32_t index = 1; index <= RECORDS; ++index) {
        if (!latest_source(index)) continue;
        if (!equal(air_pairing_store_record(keys.source, index),
                   air_pairing_store_record(keys.destination, destination++), 25)) return false;
    }
    return destination == keys.next &&
        equal(air_pairing_store_record(keys.destination, destination), keys.current, 25);
}

static bool begin_flash(const cat_journal_io_t *request)
{
    if (!cat_flash_start(request)) { fail(CAT_KEYS_IO); return false; }
    if (request->kind == CAT_JOURNAL_ERASE && request->address >= PAGE0)
        ++air_count_store_erase;
    return true;
}

void cat_keys_service(void)
{
    if (!main_context()) { fail(CAT_KEYS_CONTEXT); return; }
    if (keys.error) { if (keys.claimed) fail(keys.error); return; }
    if (!keys.claimed) {
        if (keys.generation != keys.completed) start_pending();
        return;
    }
    uint32_t now = cat_clock_now();
    if (!cat_clock_active()) { fail(CAT_KEYS_NO_CLOCK); return; }
    if (now - keys.started > MAX_TICKS) { fail(CAT_KEYS_TIMEOUT); return; }
    bool journaling = keys.phase == ERASE_COPY || keys.phase == RETIRE || keys.phase == CLEAR;
    if (cat_flash_status() == CAT_FLASH_BUSY) cat_flash_service();
    uint32_t status = cat_flash_status();
    if (status == CAT_FLASH_DONE || status == CAT_FLASH_ERROR) {
        if (journaling) cat_journal_ack(status == CAT_FLASH_DONE);
        cat_flash_release();
        if (status == CAT_FLASH_ERROR) { fail(CAT_KEYS_IO); return; }
        if (!journaling) ++keys.word;
    }
    if (cat_flash_status() == CAT_FLASH_BUSY) return;
    if (journaling) {
        if (cat_journal_status() == CAT_JOURNAL_ERROR) { fail(CAT_KEYS_IO); return; }
        if (keys.phase == RETIRE && cat_journal_pending_target() == page_address(keys.source)) {
            /* This publication is BEFORE any request to erase source. */
            air_pairing_store_page = keys.destination;
            air_pairing_store_blank = 0;
        }
        cat_journal_io_t request;
        cat_journal_next(&request);
        if (request.kind) { (void)begin_flash(&request); return; }
        if (keys.phase == ERASE_COPY && cat_journal_status() == CAT_JOURNAL_COPY_READY) {
            keys.phase = COPY;
            keys.words = keys.word = 0;
            keys.writing_copy = 1;
        } else if (cat_journal_status() == CAT_JOURNAL_IDLE) {
            if (keys.phase == CLEAR) { air_pairing_store_page = 0; air_pairing_store_blank = 1; }
            complete(); return;
        } else return;
    }
    if (keys.word == keys.words) {
        if (keys.words) {
            const uint8_t *expected = (const uint8_t *)keys.buffer + (keys.address & 3u);
            if (!equal((const void *)keys.address, expected, 25)) { fail(CAT_KEYS_VERIFY); return; }
            if (keys.phase == APPEND) { air_pairing_store_blank = 0; complete(); return; }
            if (!keys.writing_copy) {
                if (!verify_copy()) { fail(CAT_KEYS_VERIFY); return; }
                if (!cat_journal_copy_commit()) { fail(CAT_KEYS_IO); return; }
                keys.phase = RETIRE;
                return;
            }
            ++keys.next;
        }
        while (keys.scan <= RECORDS && !latest_source(keys.scan)) ++keys.scan;
        keys.writing_copy = keys.scan <= RECORDS;
        const uint8_t *record = keys.writing_copy ? air_pairing_store_record(keys.source, keys.scan++) : keys.current;
        prepare_record(keys.destination, keys.next, record);
    }
    uint32_t word = keys.word + 1 == keys.words ? 0 : keys.word + 1;
    cat_journal_io_t request = {CAT_JOURNAL_PROGRAM, (keys.address & ~3u) + 4*word, keys.buffer[word]};
    (void)begin_flash(&request);
}

bool cat_keys_flush(void)
{
    if (!main_context()) return false;
    for (uint32_t attempts = 0; cat_keys_busy() && !keys.error; ++attempts) {
        if (attempts == 2000000u) { fail(CAT_KEYS_TIMEOUT); break; }
        watchdog_feed(0);
        cat_storage_service();
        cat_keys_service();
    }
    return !keys.error && !cat_keys_busy();
}

bool cat_keys_clear(void)
{
    if (!main_context() || keys.error || cat_keys_busy() || !cat_storage_claim_keys()) return false;
    keys.claimed = 1;
    keys.operation_generation = keys.generation;
    if (blank_page(0) && blank_page(1)) {
        air_pairing_store_page = 0; air_pairing_store_blank = 1; complete(); return true;
    }
    keys.started = cat_clock_now();
    if (!cat_clock_active()) { fail(CAT_KEYS_NO_CLOCK); return false; }
    bool running = air_host_running;
    if (running) air_host_stop();
    if (!cat_journal_clear_keys_begin()) { fail(CAT_KEYS_IO); return false; }
    keys.phase = CLEAR;
    bool done = cat_keys_flush();
    if (running && done) air_host_start();
    return done;
}
