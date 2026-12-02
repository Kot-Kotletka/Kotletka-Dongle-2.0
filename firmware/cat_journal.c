/* Power-cut-safe erase intent log. Two append-only banks; keep the newest
 * checkpoint intact while recycling the other bank. A torn DONE retains the
 * pending erase, so normal writers must stay blocked until DONE is verified.
 * CRC32 detects corruption, not arbitrary/adversarial replacement of records.
 */
#include "cat_journal.h"

typedef struct { uint32_t word[8]; } journal_record_t;
enum { MAGIC, SEQUENCE, PENDING, TARGET, TARGET_NOT, RESERVED, CRC, COMMIT };
enum { QUIET, WRITE_RECORD, ERASE_BANK, ERASE_TARGET, ERASE_SECOND, RESET_BANKS };

static struct {
    uint32_t status, error, latest, sequence, pending, phase, initialized;
    uint32_t destination, word_index;
    uint32_t operation, hold_copy;
    journal_record_t staged;
    cat_journal_io_t outstanding;
} journal;

static const volatile journal_record_t *record_at(uint32_t address)
{
    return (const volatile journal_record_t *)address;
}

static bool erased(uint32_t address, uint32_t size)
{
    const volatile uint32_t *words = (const void *)address;
    for (uint32_t i = 0; i < size / 4; ++i) {
        if (words[i] != UINT32_MAX) return false;
    }
    return true;
}

bool cat_journal_target_allowed(uint32_t address)
{
    /* Neither the journal itself nor legacy ID/role, application, SoftDevice,
     * bootloader and factory storage can be an inferred recovery erase target. */
    return address == CAT_CONFIG_PAGE_A || address == CAT_CONFIG_PAGE_B ||
           address == 0xd9000u || address == 0xda000u;
}

static bool valid(const volatile journal_record_t *record)
{
    const volatile uint32_t *w = record->word;
    return w[MAGIC] == CAT_JOURNAL_MAGIC && w[COMMIT] == CAT_JOURNAL_COMMIT &&
        w[RESERVED] == 0 && w[TARGET_NOT] == ~w[TARGET] &&
        ((w[PENDING] == 0 && w[TARGET] == 0) ||
         (w[PENDING] == 1 && cat_journal_target_allowed(w[TARGET])) ||
         (w[PENDING] == 2 && w[TARGET] == 0xd9000u)) &&
        w[CRC] == cat_crc32_words(w, CRC);
}

static void fill_record(uint32_t w[8], uint32_t sequence, uint32_t target, uint32_t operation)
{
    w[MAGIC] = CAT_JOURNAL_MAGIC;
    w[SEQUENCE] = sequence;
    w[PENDING] = operation;
    w[TARGET] = target;
    w[TARGET_NOT] = ~target;
    w[RESERVED] = 0;
    w[CRC] = cat_crc32_words(w, CRC);
    w[COMMIT] = CAT_JOURNAL_COMMIT;
}

/* Only bits still missing: an unfinished program or a partly erased unfinished
 * record. Any bit which such a write cannot leave cleared is damage instead. */
static bool only_missing(uint32_t value, uint32_t wanted) { return (value & wanted) == wanted; }

/* The very first record, cut before its commit word was complete. */
static bool first_record_unfinished(void)
{
    static const struct { uint32_t target, operation; } first[] = {
        {CAT_CONFIG_PAGE_A, 1}, {CAT_CONFIG_PAGE_B, 1}, {0xd9000u, 1}, {0xda000u, 1}, {0xd9000u, 2}
    };
    const volatile uint32_t *w = record_at(CAT_JOURNAL_PAGE_A)->word;
    if (w[COMMIT] == CAT_JOURNAL_COMMIT || !only_missing(w[COMMIT], CAT_JOURNAL_COMMIT) ||
        !erased(CAT_JOURNAL_PAGE_A + CAT_JOURNAL_RECORD_BYTES,
                CAT_FLASH_PAGE_BYTES - CAT_JOURNAL_RECORD_BYTES) ||
        !erased(CAT_JOURNAL_PAGE_B, CAT_FLASH_PAGE_BYTES)) return false;
    for (uint32_t i = 0; i < sizeof(first)/sizeof(first[0]); ++i) {
        uint32_t wanted[8], word = 0;
        fill_record(wanted, 1u, first[i].target, first[i].operation);
        while (word < COMMIT && only_missing(w[word], wanted[word])) ++word;
        if (word == COMMIT) return true;
    }
    return false;
}

/* JOURNAL-RESET-001. Without a valid record these pages may still be safe to
 * start again, because the first erase request follows a verified committed
 * record and recycling never touches the newest one. Two such cases: bytes of
 * a former application (no slot carries a journal word), or the unfinished
 * first record. Anything else once was a journal and stays fail-closed. */
static bool never_committed(void)
{
    for (uint32_t offset = 0; offset < CAT_FLASH_PAGE_BYTES; offset += CAT_JOURNAL_RECORD_BYTES) {
        const volatile uint32_t *a = record_at(CAT_JOURNAL_PAGE_A + offset)->word;
        const volatile uint32_t *b = record_at(CAT_JOURNAL_PAGE_B + offset)->word;
        if (a[MAGIC] == CAT_JOURNAL_MAGIC || a[COMMIT] == CAT_JOURNAL_COMMIT ||
            b[MAGIC] == CAT_JOURNAL_MAGIC || b[COMMIT] == CAT_JOURNAL_COMMIT)
            return first_record_unfinished();
    }
    return true;
}

static void fail(uint32_t reason)
{
    journal.error = reason;
    journal.status = CAT_JOURNAL_ERROR;
    journal.outstanding.kind = CAT_JOURNAL_NONE;
}

void cat_journal_open(void)
{
    uint32_t *state = (void *)&journal;
    for (uint32_t i = 0; i < sizeof(journal)/4; ++i) state[i] = 0;
    journal.initialized = 1;
    for (uint32_t bank = CAT_JOURNAL_PAGE_A; bank <= CAT_JOURNAL_PAGE_B;
         bank += CAT_FLASH_PAGE_BYTES) {
        for (uint32_t offset = 0; offset < CAT_FLASH_PAGE_BYTES;
             offset += CAT_JOURNAL_RECORD_BYTES) {
            uint32_t address = bank + offset;
            const volatile journal_record_t *record = record_at(address);
            if (!valid(record)) continue;
            uint32_t sequence = record->word[SEQUENCE];
            if (journal.latest) {
                uint32_t difference = sequence - journal.sequence;
                if (difference == 0x80000000u ||
                    (difference == 0 && (record->word[TARGET] != journal.pending ||
                                         record->word[PENDING] != journal.operation))) {
                    fail(CAT_JOURNAL_AMBIGUOUS);
                    return;
                }
                if ((int32_t)difference <= 0) continue;
            }
            journal.latest = address;
            journal.sequence = sequence;
            journal.pending = record->word[TARGET];
            journal.operation = record->word[PENDING];
        }
    }
    if (!journal.latest &&
        (!erased(CAT_JOURNAL_PAGE_A, CAT_FLASH_PAGE_BYTES) ||
         !erased(CAT_JOURNAL_PAGE_B, CAT_FLASH_PAGE_BYTES))) {
        /* No validated target: do not guess which old keys should be erased. */
        if (never_committed()) journal.status = CAT_JOURNAL_RESET_REQUIRED;
        else fail(CAT_JOURNAL_NO_VALID_RECORD);
    } else {
        journal.status = journal.pending ? CAT_JOURNAL_RECOVERY_REQUIRED : CAT_JOURNAL_IDLE;
    }
}

uint32_t cat_journal_status(void) { return journal.initialized ? journal.status : CAT_JOURNAL_ERROR; }
uint32_t cat_journal_error(void) { return journal.initialized ? journal.error : CAT_JOURNAL_NOT_OPEN; }
uint32_t cat_journal_pending_target(void) { return journal.pending; }

static void stage_record(uint32_t target, uint32_t operation)
{
    fill_record(journal.staged.word, journal.sequence + 1u, target, operation);
    uint32_t bank = journal.latest ? journal.latest & ~4095u : CAT_JOURNAL_PAGE_A;
    /* Never reuse a partly programmed slot, including a torn tail. */
    uint32_t next = bank;
    for (uint32_t offset = 0; offset < CAT_FLASH_PAGE_BYTES;
         offset += CAT_JOURNAL_RECORD_BYTES) {
        if (!erased(bank + offset, CAT_JOURNAL_RECORD_BYTES))
            next = bank + offset + CAT_JOURNAL_RECORD_BYTES;
    }
    journal.word_index = 0;
    journal.status = CAT_JOURNAL_BUSY;
    if (next < bank + CAT_FLASH_PAGE_BYTES) {
        journal.destination = next;
        journal.phase = WRITE_RECORD;
    } else {
        journal.destination = bank == CAT_JOURNAL_PAGE_A ? CAT_JOURNAL_PAGE_B : CAT_JOURNAL_PAGE_A;
        journal.phase = erased(journal.destination, CAT_FLASH_PAGE_BYTES) ? WRITE_RECORD : ERASE_BANK;
    }
}

bool cat_journal_erase_begin(uint32_t target)
{
    if (!journal.initialized || journal.status != CAT_JOURNAL_IDLE ||
        !cat_journal_target_allowed(target)) return false;
    journal.hold_copy = 0;
    stage_record(target, 1);
    return true;
}

bool cat_journal_clear_keys_begin(void)
{
    if (!journal.initialized || journal.status != CAT_JOURNAL_IDLE) return false;
    journal.hold_copy = 0;
    stage_record(0xd9000u, 2);
    return true;
}

bool cat_journal_copy_begin(uint32_t destination)
{
    if ((destination != 0xd9000u && destination != 0xda000u) ||
        !cat_journal_erase_begin(destination)) return false;
    journal.hold_copy = 1;
    return true;
}

bool cat_journal_copy_commit(void)
{
    if (!journal.initialized || journal.status != CAT_JOURNAL_COPY_READY) return false;
    uint32_t source = journal.pending == 0xd9000u ? 0xda000u : 0xd9000u;
    journal.hold_copy = 0;
    stage_record(source, 1);
    return true;
}

bool cat_journal_recover_begin(void)
{
    if (!journal.initialized) return false;
    if (journal.status == CAT_JOURNAL_RESET_REQUIRED) {
        journal.status = CAT_JOURNAL_BUSY;
        journal.phase = RESET_BANKS;
        journal.destination = erased(CAT_JOURNAL_PAGE_A, CAT_FLASH_PAGE_BYTES) ?
            CAT_JOURNAL_PAGE_B : CAT_JOURNAL_PAGE_A;
        return true;
    }
    if (journal.status != CAT_JOURNAL_RECOVERY_REQUIRED) return false;
    journal.status = CAT_JOURNAL_BUSY;
    journal.phase = ERASE_TARGET;
    return true;
}

void cat_journal_next(cat_journal_io_t *request)
{
    if (journal.outstanding.kind == CAT_JOURNAL_NONE && journal.status == CAT_JOURNAL_BUSY) {
        if (journal.phase == WRITE_RECORD) {
            /* All-ones words need no programming; commit is non-erased and last. */
            while (journal.word_index < 8 && journal.staged.word[journal.word_index] == UINT32_MAX)
                ++journal.word_index;
            journal.outstanding.kind = CAT_JOURNAL_PROGRAM;
            journal.outstanding.address = journal.destination + 4 * journal.word_index;
            journal.outstanding.value = journal.staged.word[journal.word_index];
        } else {
            journal.outstanding.kind = CAT_JOURNAL_ERASE;
            journal.outstanding.address = journal.phase == ERASE_BANK || journal.phase == RESET_BANKS ?
                journal.destination :
                journal.phase == ERASE_SECOND ? 0xda000u : journal.pending;
            journal.outstanding.value = 0;
        }
    }
    *request = journal.outstanding;
}

void cat_journal_ack(bool success)
{
    if (journal.status != CAT_JOURNAL_BUSY || journal.outstanding.kind == CAT_JOURNAL_NONE) return;
    cat_journal_io_t done = journal.outstanding;
    journal.outstanding.kind = CAT_JOURNAL_NONE;
    if (!success) {
        fail(CAT_JOURNAL_IO_FAILED);
        return;
    }
    if (done.kind == CAT_JOURNAL_ERASE) {
        if (!erased(done.address, CAT_FLASH_PAGE_BYTES)) {
            fail(CAT_JOURNAL_VERIFY_FAILED);
        } else if (journal.phase == RESET_BANKS) {
            if (journal.destination == CAT_JOURNAL_PAGE_A &&
                !erased(CAT_JOURNAL_PAGE_B, CAT_FLASH_PAGE_BYTES)) {
                journal.destination = CAT_JOURNAL_PAGE_B;
            } else {
                journal.status = CAT_JOURNAL_IDLE;
                journal.phase = QUIET;
            }
        } else if (journal.phase == ERASE_BANK) {
            journal.phase = WRITE_RECORD;
        } else if (journal.operation == 2 && journal.phase == ERASE_TARGET) {
            journal.phase = ERASE_SECOND;
        } else if (journal.hold_copy) journal.status = CAT_JOURNAL_COPY_READY;
        else stage_record(0, 0);
        return;
    }
    if (*(const volatile uint32_t *)done.address != done.value) {
        fail(CAT_JOURNAL_VERIFY_FAILED);
        return;
    }
    if (++journal.word_index != 8) return;
    const volatile journal_record_t *saved = record_at(journal.destination);
    if (!valid(saved)) {
        fail(CAT_JOURNAL_VERIFY_FAILED);
        return;
    }
    for (uint32_t i = 0; i < 8; ++i) {
        if (saved->word[i] != journal.staged.word[i]) {
            fail(CAT_JOURNAL_VERIFY_FAILED);
            return;
        }
    }
    journal.latest = journal.destination;
    journal.sequence = saved->word[SEQUENCE];
    journal.pending = saved->word[TARGET];
    journal.operation = saved->word[PENDING];
    journal.phase = journal.pending ? ERASE_TARGET : QUIET;
    journal.status = journal.pending ? CAT_JOURNAL_BUSY : CAT_JOURNAL_IDLE;
}
