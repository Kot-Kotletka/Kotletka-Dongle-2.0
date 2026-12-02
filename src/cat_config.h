#ifndef CAT_CONFIG_H
#define CAT_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define CAT_LEGACY_ROLE_PAGE 0x53000u
#define CAT_CONFIG_PAGE_A 0x54000u
#define CAT_CONFIG_PAGE_B 0x55000u
#define CAT_LEGACY_ID_PAGE 0x56000u
#define CAT_JOURNAL_PAGE_A 0x57000u
#define CAT_JOURNAL_PAGE_B 0x58000u
#define CAT_FLASH_PAGE_BYTES 4096u
#define CAT_CONFIG_MAGIC 0x32464357u /* WCF2 */
#define CAT_CONFIG_WORDS 16u
#define CAT_OPTIONS_TAG 0x013du /* Existing format tag, not DOG capabilities. */
#define CAT_SYNC_AUTO 0x80000000u
#define CAT_SYNC_PHASE_MASK 0x07ff0000u
#define CAT_HOP_PLAN_MASK 0x78000000u
#define CAT_ID_MANAGED 1u
#define CAT_ID_VALID 2u

enum cat_config_word {
    CAT_CFG_MAGIC, CAT_CFG_SEQUENCE, CAT_CFG_VALUE, CAT_CFG_OPTIONS,
    CAT_CFG_RESERVED_TARGET_LOW, CAT_CFG_RESERVED_TARGET_HIGH,
    CAT_CFG_RESERVED_RADIO_ID, CAT_CFG_RESERVED_ROTATION,
    CAT_CFG_RESERVED_CHANNELS0, CAT_CFG_RESERVED_CHANNELS4,
    CAT_CFG_ID_LOW, CAT_CFG_ID_HIGH, CAT_CFG_ID_FLAGS, CAT_CFG_RESERVED,
    CAT_CFG_CRC, CAT_CFG_COMMIT
};

typedef struct { uint32_t word[CAT_CONFIG_WORDS]; } cat_config_record_t;
_Static_assert(sizeof(cat_config_record_t) == 64, "Preserve WCF2 record layout");

enum cat_record_kind { CAT_RECORD_INVALID, CAT_RECORD_CAT, CAT_RECORD_UNSUPPORTED_ROLE };
enum cat_config_error { CAT_CONFIG_OK, CAT_CONFIG_DAMAGED, CAT_CONFIG_UNSUPPORTED_ROLE };

typedef struct {
    cat_config_record_t committed;
    uint32_t active_page;
    uint32_t persistent;
    uint32_t error;
    uint32_t legacy_id;
    uint32_t physical_low;
    uint32_t physical_high;
    uint32_t effective_low;
    uint32_t effective_high;
} cat_config_state_t;
_Static_assert(sizeof(cat_config_state_t) == 96, "Config reader state layout");

/* Read-only published view. Serialized main-context reload switches one aligned
 * pointer; IRQ readers never see a partially updated ID/configuration. Do not
 * retain a view across later reloads from the main loop. */
const volatile cat_config_state_t *cat_config_current(void);
#define cat_config (*cat_config_current())

uint32_t cat_config_crc32(const volatile cat_config_record_t *record);
uint32_t cat_crc32_words(const volatile uint32_t *words, uint32_t count);
bool cat_power_valid(int32_t dbm);
bool cat_options_valid(uint32_t options);
enum cat_record_kind cat_config_record_kind(const volatile cat_config_record_t *record);
const volatile cat_config_record_t *cat_config_latest_record(void);
void cat_config_finalize(volatile cat_config_record_t *record);
/* Serialized main-context reload, read-only flash. No implicit migration write. */
void cat_config_load(void);

#endif
