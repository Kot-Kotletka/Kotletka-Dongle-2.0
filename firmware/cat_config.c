/* Source-based CAT configuration reader. WCF2 bytes/addresses match v1.3.22.
 * This module does not write flash, send USB commands or activate a radio role.
 */
#include "nrf.h"
#include "cat_config.h"

#define LEGACY_ROLE_MAGIC 0x31465257u /* WRF1 */
#define LEGACY_ID_MAGIC 0x36474657u   /* WFG6 */
#define LEGACY_ID_OPTIONS 0x9fu
#define POWER_LEVEL_MASK 0x1fd11111u

static cat_config_state_t config_slots[2];
static const cat_config_state_t *volatile published_config;

const volatile cat_config_state_t *cat_config_current(void)
{
    const cat_config_state_t *view = published_config;
    return view ? view : &config_slots[0];
}

bool cat_power_valid(int32_t dbm)
{
    uint32_t index = (uint32_t)dbm + 20u;
    return dbm == -40 || (index <= 28 && ((POWER_LEVEL_MASK >> index) & 1u));
}

bool cat_options_valid(uint32_t options)
{
    uint32_t phase = (options & CAT_SYNC_PHASE_MASK) >> 16;
    uint32_t plan = (options & CAT_HOP_PLAN_MASK) >> 27;
    if ((options & 0xffffu) != CAT_OPTIONS_TAG ||
        (plan != 0 && (plan < 8 || plan == 15))) {
        return false;
    }
    return options & CAT_SYNC_AUTO ? (phase == 0 || phase == 750) : phase == 0;
}

uint32_t cat_crc32_words(const volatile uint32_t *words, uint32_t count)
{
    uint32_t crc = UINT32_MAX;
    for (uint32_t word = 0; word < count; ++word) {
        uint32_t value = words[word];
        for (uint32_t byte = 0; byte < 4; ++byte) {
            crc ^= value & 255u;
            value >>= 8;
            for (uint32_t bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
            }
        }
    }
    return ~crc;
}

uint32_t cat_config_crc32(const volatile cat_config_record_t *record)
{
    return cat_crc32_words(record->word, CAT_CFG_CRC);
}

void cat_config_finalize(volatile cat_config_record_t *record)
{
    uint32_t crc = cat_config_crc32(record);
    record->word[CAT_CFG_CRC] = crc;
    record->word[CAT_CFG_COMMIT] = ~crc;
}

enum cat_record_kind cat_config_record_kind(const volatile cat_config_record_t *record)
{
    const volatile uint32_t *word = record->word;
    if (word[CAT_CFG_MAGIC] != CAT_CONFIG_MAGIC ||
        word[CAT_CFG_CRC] != cat_config_crc32(record) ||
        word[CAT_CFG_COMMIT] != ~word[CAT_CFG_CRC]) {
        return CAT_RECORD_INVALID;
    }
    uint32_t value = word[CAT_CFG_VALUE];
    uint32_t flags = word[CAT_CFG_ID_FLAGS];
    if ((value & 0xfe000000u) || ((value >> 8) & 255u) > 1 ||
        !cat_power_valid((int8_t)(value >> 16)) ||
        !cat_options_valid(word[CAT_CFG_OPTIONS]) || (flags & ~3u) ||
        ((flags & CAT_ID_VALID) && !(flags & CAT_ID_MANAGED)) ||
        (!(flags & CAT_ID_VALID) && (word[CAT_CFG_ID_LOW] | word[CAT_CFG_ID_HIGH])) ||
        word[CAT_CFG_RESERVED] != 0) {
        return CAT_RECORD_INVALID;
    }
    /* An intact newer unsupported role must not resurrect an older CAT ID.
     * No DOG target is decoded, applied or exposed as an active setting. */
    if ((value & 255u) != 0) {
        return CAT_RECORD_UNSUPPORTED_ROLE;
    }
    if (value & 0x01000000u) {
        return CAT_RECORD_INVALID;
    }
    for (uint32_t i = CAT_CFG_RESERVED_TARGET_LOW; i <= CAT_CFG_RESERVED_CHANNELS4; ++i) {
        if (word[i] != 0) {
            return CAT_RECORD_INVALID;
        }
    }
    return CAT_RECORD_CAT;
}

static bool words_erased(const volatile uint32_t *words, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        if (words[i] != UINT32_MAX) {
            return false;
        }
    }
    return true;
}

/* WCF2-FIRST-WRITE-001: the first WCF2 record of this dongle was cut before its
 * commit word was complete, so no WCF2 setting has ever been in force and the
 * legacy pages are still the current ones. The first write always goes to page
 * A with B blank; every later one leaves a complete record in the other page.
 * A complete but damaged record is still reported and never replaced. */
static bool first_record_unfinished(void)
{
    const volatile cat_config_record_t *a = (const void *)CAT_CONFIG_PAGE_A;
    uint32_t crc = a->word[CAT_CFG_CRC], commit = a->word[CAT_CFG_COMMIT];
    if ((a->word[CAT_CFG_MAGIC] & CAT_CONFIG_MAGIC) != CAT_CONFIG_MAGIC ||
        !words_erased((const void *)(CAT_CONFIG_PAGE_A + sizeof(*a)),
                      (CAT_FLASH_PAGE_BYTES - sizeof(*a))/4) ||
        !words_erased((const void *)CAT_CONFIG_PAGE_B, CAT_FLASH_PAGE_BYTES/4)) return false;
    return commit == UINT32_MAX ||
        (commit != ~crc && (commit & ~crc) == ~crc && crc == cat_config_crc32(a));
}

static void defaults(cat_config_state_t *state, uint32_t board, uint32_t sequence, uint32_t options)
{
    cat_config_record_t *record = &state->committed;
    for (uint32_t i = 0; i < CAT_CONFIG_WORDS; ++i) {
        record->word[i] = 0;
    }
    record->word[CAT_CFG_MAGIC] = CAT_CONFIG_MAGIC;
    record->word[CAT_CFG_SEQUENCE] = sequence;
    record->word[CAT_CFG_VALUE] = (board << 8) | (8u << 16);
    record->word[CAT_CFG_OPTIONS] = options;
    cat_config_finalize(record);
}

static bool legacy_role_valid(const volatile uint32_t *word)
{
    return word[0] == LEGACY_ROLE_MAGIC && word[1] == ~word[0] &&
        word[3] == ~word[2] && word[5] == ~word[4] && word[7] == ~word[6] &&
        (word[2] & 255u) <= 1 && ((word[2] >> 8) & 255u) <= 1 &&
        cat_options_valid(word[4]);
}

static bool legacy_id_valid(const volatile uint32_t *word)
{
    return word[0] == LEGACY_ID_MAGIC && word[1] == ~word[0] &&
        word[4] == ~word[2] && word[5] == ~word[3] &&
        word[6] == LEGACY_ID_OPTIONS && word[7] == ~LEGACY_ID_OPTIONS;
}

const volatile cat_config_record_t *cat_config_latest_record(void)
{
    const volatile cat_config_record_t *a = (const void *)CAT_CONFIG_PAGE_A;
    const volatile cat_config_record_t *b = (const void *)CAT_CONFIG_PAGE_B;
    enum cat_record_kind kind_a = cat_config_record_kind(a);
    enum cat_record_kind kind_b = cat_config_record_kind(b);
    if (kind_a && kind_b)
        return (int32_t)(b->word[CAT_CFG_SEQUENCE] - a->word[CAT_CFG_SEQUENCE]) > 0 ? b : a;
    return kind_a ? a : kind_b ? b : 0;
}

void cat_config_load(void)
{
    cat_config_state_t *next = cat_config_current() == &config_slots[0] ? &config_slots[1] : &config_slots[0];
    const volatile cat_config_record_t *selected = cat_config_latest_record();
    enum cat_record_kind selected_kind = selected ? cat_config_record_kind(selected) : CAT_RECORD_INVALID;
    uint32_t *next_words = (void *)next;
    for (uint32_t i = 0; i < sizeof(*next)/4; ++i) {
        next_words[i] = 0;
    }
    next->physical_low = NRF_FICR->DEVICEADDR[0];
    next->physical_high = NRF_FICR->DEVICEADDR[1];
    if (selected_kind == CAT_RECORD_CAT) {
        for (uint32_t i = 0; i < CAT_CONFIG_WORDS; ++i) {
            next->committed.word[i] = selected->word[i];
        }
        next->active_page = (uint32_t)selected;
        next->persistent = 1;
    } else {
        uint32_t board = 0, sequence = 0, options = CAT_OPTIONS_TAG;
        const volatile uint32_t *legacy = (const void *)CAT_LEGACY_ROLE_PAGE;
        if (selected_kind == CAT_RECORD_UNSUPPORTED_ROLE) {
            next->error = CAT_CONFIG_UNSUPPORTED_ROLE;
        } else if ((!words_erased((const void *)CAT_CONFIG_PAGE_A, CAT_FLASH_PAGE_BYTES/4) ||
                    !words_erased((const void *)CAT_CONFIG_PAGE_B, CAT_FLASH_PAGE_BYTES/4)) &&
                   !first_record_unfinished()) {
            next->error = CAT_CONFIG_DAMAGED;
        } else if (legacy_role_valid(legacy)) {
            if (legacy[2] & 255u) {
                next->error = CAT_CONFIG_UNSUPPORTED_ROLE;
            } else {
                board = (legacy[2] >> 8) & 255u;
                options = legacy[4];
                sequence = legacy[6];
            }
        } else if (!words_erased(legacy, 8)) {
            next->error = CAT_CONFIG_DAMAGED;
        }
        defaults(next, board, sequence, options);
        if (next->error) {
            /* Physical-ID tombstone also blocks a stale legacy WFG6 override. */
            next->committed.word[CAT_CFG_ID_FLAGS] = CAT_ID_MANAGED;
            cat_config_finalize(&next->committed);
        }
    }
    next->effective_low = next->physical_low;
    next->effective_high = next->physical_high;
    uint32_t flags = next->committed.word[CAT_CFG_ID_FLAGS];
    if (flags & CAT_ID_VALID) {
        next->effective_low = next->committed.word[CAT_CFG_ID_LOW];
        next->effective_high = next->committed.word[CAT_CFG_ID_HIGH];
    } else if (!(flags & CAT_ID_MANAGED)) {
        const volatile uint32_t *legacy = (const void *)CAT_LEGACY_ID_PAGE;
        if (legacy_id_valid(legacy)) {
            next->effective_low = legacy[2];
            next->effective_high = legacy[3];
            next->legacy_id = 1;
        }
    }
    /* The previous snapshot is immutable while the inactive one is prepared.
     * Publish with one naturally aligned pointer store, without masking RADIO
     * or copying a whole configuration inside a critical section. */
    __DMB();
    published_config = next;
}
