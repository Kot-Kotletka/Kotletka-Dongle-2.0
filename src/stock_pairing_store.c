/* Stock 0x29238..0x29506. Two-page, append-only key store, 25-byte records.
 * Reading is the stock's. KEY-WRITER-001: the only writer is the journaled
 * main-context one in cat_keys.c; the stock's direct erase, record write and
 * compaction, which a power cut could leave half done, are not kept.
 */
#include "nrf.h"
#include "air_host.h"
#include "stock_platform.h"
#include "cat_runtime.h"
#include "cat_keys.h"

#define RECORD_SIZE 25u

uint32_t air_pairing_store_first_blank(uint32_t second_page)
{
    for (uint8_t index = 1; index <= NRF_FICR->CODEPAGESIZE / RECORD_SIZE; ++index) {
        if (air_pairing_store_is_blank(second_page, index)) {
            return index;
        }
    }
    return 0;
}

uint32_t air_pairing_store_latest(const uint8_t *device_id)
{
    uint8_t index = NRF_FICR->CODEPAGESIZE / RECORD_SIZE;
    do {
        const uint8_t *record = air_pairing_store_record(air_pairing_store_page, index);
        if (record[0] == 0xf0 && memcmp(record + 1, device_id, 8) == 0) {
            return index;
        }
    } while (--index != 0);
    return 0;
}

const uint8_t *air_pairing_store_find(const uint8_t *device_id)
{
    if (!cat_runtime_radio_allowed()) return NULL;
    const uint8_t *pending = cat_keys_pending(device_id);
    if (pending) return pending;
    /* Only main changes the active page; SWI readers preempt it, never the
     * reverse. Publication precedes retirement and the marker word is last.
     * Do not mask RADIO for a scan through up to 163 immutable records. */
    uint32_t latest = air_pairing_store_latest(device_id);
    return latest ? air_pairing_store_record(air_pairing_store_page, latest) + 9 : NULL;
}

void air_pairing_store_write(const uint8_t *device_id, const uint8_t *key)
{
    /* An already accepted RF key must not be silently dropped just because a
     * config save is in progress. External new commands are gated separately.
     * The CAT main-context writer serializes that persistence with WCF2. */
    if (!cat_runtime_radio_allowed()) return;
    if (cat_keys_submit(device_id, key)) ++air_count_store_write;
}
