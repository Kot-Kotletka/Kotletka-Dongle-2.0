/* Existing CAT host ABI, backed by the source-owned runtime and WCF2 store.
 * No DOG/relay activation or old experimental diagnostic pages. CAT GET uses
 * a separate buffer and never consumes an outstanding tracker feature reply.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "stock_platform.h"
#include "stock_usb.h"
#include "cat_config.h"
#include "cat_storage.h"
#include "cat_runtime.h"
#include "cat_keys.h"
#include "cat_flash.h"
#include "cat_clock.h"
#include "cat_power.h"
#include "cat_sync.h"
#include "cat_fem.h"
#include "cat_radio.h"
#include "cat_diag.h"
#include "cat_control.h"
#include "cat_boot_entry.h"
#include <string.h>

/* Size-oriented codegen for USB management only, not RADIO/ACK/timer paths. */
#pragma GCC optimize ("Oz")
/* Configuration reload is serialized in the main context, as are these GETs.
 * Retain one published view for each reply instead of calling the getter for
 * every field. This removes redundant calls; the fields remain volatile.
 */
#define REPORT_CONFIG_SNAPSHOT const volatile cat_config_state_t *report_config = cat_config_current()
#define REPORT_CONFIG (*report_config)

uint32_t nrf_drv_rng_rand(uint8_t *data, uint8_t size);
static struct {
    uint32_t cookie, awaiting_commit, reset_kind, reset_sof, reset_tick;
    uint8_t report[64];
} control;

static void put(uint8_t *out, uint32_t value, uint32_t bytes)
{ for (uint32_t i = 0; i < bytes; ++i) out[i] = value >> (8*i); }
static uint32_t get32(const uint8_t *in)
{ return in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24; }
static void page(uint32_t command, uint32_t magic)
{
    memset(control.report, 0, sizeof control.report);
    control.report[0] = 0xff; control.report[1] = command; control.report[2] = 60;
    put(control.report+3, magic, 4);
}

void cat_control_reset(void)
{
    memset(&control, 0, sizeof control);
}
bool cat_control_pending(void) { return (control.awaiting_commit | control.reset_kind) != 0; }

bool cat_control_owns(uint32_t command)
{
    return (command >= 0xa2 && command <= 0xac) || command == 0xae ||
           (command >= 0xc2 && command <= 0xcd);
}

static bool readable(uint32_t command)
{
    return command == 0xa2 || command == 0xa9 || command == 0xaa ||
           (command >= 0xc2 && command <= 0xc5);
}

static bool writable(void)
{
    return !cat_control_pending() && !nrf_sdh_is_enabled() && !cat_keys_busy() && !cat_keys_error() &&
        cat_storage_status() == CAT_STORAGE_IDLE;
}

static void current(cat_config_record_t *record)
{
    const volatile cat_config_state_t *state = cat_config_current();
    for (uint32_t i = 0; i < 16; ++i) record->word[i] = state->committed.word[i];
}

static bool stage(cat_config_record_t *record, bool reset)
{
    if (!writable() || !cat_storage_stage(record, reset)) return false;
    control.awaiting_commit = reset && cat_storage_status() != CAT_STORAGE_IDLE;
    return true;
}

static void schedule_reset(bool dfu)
{
    control.reset_kind = dfu ? 2 : 1;
    control.reset_sof = cat_runtime_sof_count();
    control.reset_tick = cat_clock_now();
    control.awaiting_commit = 0;
}

bool cat_control_set(uint32_t command, const uint8_t *payload, uint32_t size)
{
    if (size > 61) return false;
    if (!size && readable(command)) return true; /* selector SET, never a mutation */
    if (command == 0xaa) {
        if (size != 1 || payload[0] != 0 || !writable()) return false;
        cat_sync_off();
        return true;
    }
    if (command == 0xc2 && size == 5 && payload[0] == 5 && get32(payload+1) == 0x21554644u) {
        if (cat_control_pending() || !cat_runtime_maintenance_ready()) return false;
        schedule_reset(true);
        return true;
    }
    if (command == 0xc2 && size == 2 && payload[0] == 2)
        return !cat_control_pending() && cat_diag_select(payload[1]);
    if (!writable()) return false;
    cat_config_record_t next;
    current(&next);
    if (command == 0xa3 || command == 0xa4) {
        if ((command == 0xa3 && size != 8) || (command == 0xa4 && size != 0)) return false;
        uint32_t flags = command == 0xa3 ? CAT_ID_MANAGED | CAT_ID_VALID : CAT_ID_MANAGED;
        uint32_t low = command == 0xa3 ? get32(payload) : 0;
        uint32_t high = command == 0xa3 ? get32(payload+4) : 0;
        if (cat_config.persistent && !cat_config.error && next.word[CAT_CFG_ID_FLAGS] == flags &&
            next.word[CAT_CFG_ID_LOW] == low && next.word[CAT_CFG_ID_HIGH] == high) return true;
        next.word[CAT_CFG_ID_FLAGS] = flags; next.word[CAT_CFG_ID_LOW] = low; next.word[CAT_CFG_ID_HIGH] = high;
        next.word[CAT_CFG_OPTIONS] &= ~CAT_HOP_PLAN_MASK;
        return stage(&next, true);
    }
    if (command == 0xa9) {
        if (size != 1 || !cat_power_valid((int8_t)payload[0])) return false;
        next.word[CAT_CFG_VALUE] = (next.word[CAT_CFG_VALUE] & ~0xff0000u) | (uint32_t)payload[0] << 16;
        if (!stage(&next, false)) return false;
        return cat_power_apply((int8_t)payload[0]);
    }
    if (command != 0xc2) return false;
    if (size == 3 && payload[0] == 0) {
        if (payload[1] != 0 || payload[2] > 1) return false; /* no DOG */
        if (CAT_FIXED_RFX2401C && payload[2] != 1) return false; /* the amplifier stays on */
        if (cat_config.persistent && !cat_config.error && ((next.word[CAT_CFG_VALUE] >> 8) & 255u) == payload[2]) return true;
        next.word[CAT_CFG_VALUE] = (next.word[CAT_CFG_VALUE] & 0xff0000u) | (uint32_t)payload[2] << 8;
        for (uint32_t i = 4; i <= 9; ++i) next.word[i] = 0;
        next.word[CAT_CFG_OPTIONS] &= ~CAT_HOP_PLAN_MASK;
        return stage(&next, true);
    }
    if (size == 4 && payload[0] == 3) {
        uint32_t wire = payload[2] | (uint32_t)payload[3] << 8;
        uint32_t phase = wire & 2047u, plan = wire >> 11, enabled = payload[1];
        if (enabled > 1 || plan > 15 || (plan && plan < 8) ||
            (enabled ? (phase != 0 && phase != 750) : phase != 0)) return false;
        uint32_t options = CAT_OPTIONS_TAG;
        if (!plan) options |= next.word[CAT_CFG_OPTIONS] & CAT_HOP_PLAN_MASK;
        else if (plan != 15) options |= plan << 27;
        if (enabled) options |= CAT_SYNC_AUTO | phase << 16;
        next.word[CAT_CFG_OPTIONS] = options;
        return stage(&next, true);
    }
    /* Includes CLEAR_RSSI, DOG target, old RF experiments and unknown actions. */
    return false;
}

/* Low 16 bits: the existing code. FLASH-CAUSE-001: bits 16..19 the latest NVMC
 * failure (cat_flash_error), bits 20..23 the journal's (cat_journal_error). A2
 * has one byte for this and keeps showing only the existing low byte. */
static uint32_t status_error(void)
{
    uint32_t cause = cat_flash_last_error() << 16 | cat_journal_error() << 20;
    if (cat_keys_error()) return cause | 0x200u | cat_keys_error();
    if (cat_fem_error()) return 0x300u | cat_fem_error();
    return cat_storage_status() == CAT_STORAGE_ERROR ? cause | 0x100u | cat_storage_error() : 0;
}

static uint32_t flash_state(void)
{
    if (status_error()) return 0x80;
    switch (cat_storage_status()) {
    case CAT_STORAGE_IDLE: return control.reset_kind ? 4 : 0;
    case CAT_STORAGE_WRITING: return 2;
    case CAT_STORAGE_RESET_REQUIRED: return 4;
    default: return 1;
    }
}

static void manager_report(void)
{
    REPORT_CONFIG_SNAPSHOT;
    uint8_t *out = control.report;
    page(0xa2, 0x31434d57u); out[2] = 55; out[7] = 6; out[8] = 1;
    /* Manager6.1: committed hop, distinct from the effective C5/AA plan. */
    out[57] = (REPORT_CONFIG.committed.word[CAT_CFG_OPTIONS] & CAT_HOP_PLAN_MASK) >> 27;
    out[9] = 0xdeu | (((REPORT_CONFIG.committed.word[CAT_CFG_ID_FLAGS] & CAT_ID_VALID) || REPORT_CONFIG.legacy_id) ? 1 : 0);
    put(out+11, REPORT_CONFIG.physical_low, 4); put(out+15, REPORT_CONFIG.physical_high, 4);
    put(out+19, REPORT_CONFIG.effective_low, 4); put(out+23, REPORT_CONFIG.effective_high, 4);
    uint64_t derived = wm_stock_ficr_to_watchman_id(REPORT_CONFIG.effective_low, (REPORT_CONFIG.effective_high & 65535u) | 0xc000u);
    put(out+27, (uint32_t)derived, 4); put(out+31, (uint32_t)(derived >> 32), 4);
    for (uint32_t i = 0; i < 5; ++i) out[35+i] = derived >> ((4-i)*8);
    out[40] = m_tx_power_default; out[41] = 22; out[42] = 24;
    for (uint32_t i = 0; i < 7; ++i) out[43+i] = air_hop_table[i];
    for (uint32_t i = 0; i < 5; ++i) out[50+i] = air_host_address[i];
    out[55] = flash_state(); out[56] = status_error();
}

static void unified_report(void)
{
    REPORT_CONFIG_SNAPSHOT;
    uint8_t *out = control.report;
    page(0xc2, 0x31554d57u);
    if (!control.cookie) {
        uint32_t random = 0;
        /* Unlike the stock partial-fill helper, this accepts all four bytes or
         * none. Zero means unavailable; retry a later GET without waiting. */
        if (nrf_drv_rng_rand((uint8_t *)&random, sizeof(random)) == 0) control.cookie = random;
    }
    put(out+7, 0x00010310u, 4);
    uint32_t options = REPORT_CONFIG.committed.word[CAT_CFG_OPTIONS];
    out[12] = CAT_FIXED_RFX2401C ? 1u : REPORT_CONFIG.committed.word[CAT_CFG_VALUE] >> 8;
    out[13] = m_tx_power_default; out[14] = flash_state(); put(out+15, status_error(), 4);
    put(out+19, control.cookie, 4); put(out+23, cat_runtime_sof_count(), 4);
    out[27] = 16; out[28] = cat_diag_selected(); out[29] = 1;
    out[32] = out[33] = out[34] = 1; /* no injector, no DOG CDC */
    put(out+35, NRF_USBD->FRAMECNTR & 2047u, 2); put(out+37, NRF_TIMER3->CC[5], 2);
    out[39] = air_channel_phase; out[40] = !!(options & CAT_SYNC_AUTO);
    put(out+42, (options & CAT_SYNC_PHASE_MASK) >> 16, 2);
    put(out+44, REPORT_CONFIG.committed.word[CAT_CFG_SEQUENCE], 4);
    out[48] = 2u | (REPORT_CONFIG.persistent ? 1u : 0u) | ((REPORT_CONFIG.error || status_error()) ? 16u : 0u);
    out[58] = REPORT_CONFIG.active_page == CAT_CONFIG_PAGE_A ? 1 : REPORT_CONFIG.active_page == CAT_CONFIG_PAGE_B ? 2 : 0;
    put(out+59, 0x1209, 2); put(out+61, 0x000a, 2); /* inert ABI bytes only */
}

static uint8_t byte(const uint8_t *where) { return *(const volatile uint8_t *)where; }
static void air_snapshot(uint8_t out[40])
{
    static const uint8_t * const fields[] = {&air_schedule_pairing, &air_schedule_pairing_enable,
        &air_timeout_round, &air_update_window, &air_pairing_enabled, &air_connecting_enabled,
        &air_connect_req_seen, &air_host_wakeup_pending, &air_cancel_pairing, &air_host_expected_pipe,
        &air_host_num_connected, &air_host_set_all_flags, &air_host_running, &air_host_initialized,
        &air_host_factory_reset_pending, &air_channel_phase};
    for (uint32_t i = 0; i < 16; ++i) out[i] = byte(fields[i]);
    put(out+16, *(volatile uint16_t *)&air_pairing_timeout, 2);
    for (uint32_t i = 0; i < 3; ++i) {
        out[18+3*i] = byte(&air_pipe_crypto[i].state);
        put(out+19+3*i, *(volatile uint16_t *)&air_pipe_crypto[i].timeout, 2);
        out[27+i] = byte(&serialization_state[i]);
    }
    out[30] = 0; /* The old fourth byte was adjacent padding, not protocol state. */
    out[31] = byte(&m_esb_initialized); out[32] = byte(&m_nrf_esb_mainstate);
    out[33] = byte(&m_ack_timing_fix); out[34] = byte(&m_soft_window_close_fix);
    put(out+35, (uint32_t)on_radio_disabled, 4); out[39] = 0;
}

static void pairing_report(void)
{
    uint8_t first[40], second[40], sync[64];
    bool equal;
    do {
        air_snapshot(first); __DMB(); air_snapshot(second);
        equal = memcmp(first, second, sizeof first) == 0;
    } while (!equal);
    cat_sync_report(sync);
    uint8_t *out = control.report;
    page(0xc4, 0x31445057u); out[7] = 1;
    out[9] = 1u | (first[0] ? 2u : 0u) | (first[1] ? 4u : 0u) |
        (first[27] ? 8u : 0u) | (first[28] ? 16u : 0u) | (first[29] ? 32u : 0u) |
        (sync[9] == 3 ? 64u : 0u) | ((sync[13] & CAT_SYNC_LOCKED) ? 128u : 0u);
    /* The five old ranges are exactly one contiguous39-byte copy. */
    memcpy(out+10, first, 39);
    if (!nrf_sdh_is_enabled()) {
        out[49] = NRF_RADIO->STATE; out[50] = NRF_RADIO->FREQUENCY; out[51] = NRF_RADIO->MODE;
        /* Logical pipes, as with stock slots, also while ADDR0 receives pipe 2. */
        out[52] = cat_radio_logical_mask(NRF_RADIO->RXADDRESSES); out[53] = NRF_RADIO->CRCSTATUS;
        out[54] = cat_radio_logical_pipe(NRF_RADIO->RXMATCH); out[55] = NRF_RADIO->RSSISAMPLE;
        const volatile uint32_t *events = &NRF_RADIO->EVENTS_READY;
        for (uint32_t i = 0; i < 5; ++i) if (events[i]) out[56] |= 1u << i;
        if (NRF_RADIO->EVENTS_CRCOK) out[56] |= 32;
        if (NRF_RADIO->EVENTS_CRCERROR) out[56] |= 64;
    }
    out[57] = sync[9]; out[58] = sync[10]; out[59] = sync[13]; out[60] = sync[14] & 15u;
    uint32_t period = sync[24] | (uint32_t)sync[25] << 8;
    out[61] = period >= 1400 && period <= 1654 ? period - 1400 : 255;
    int32_t error = (int16_t)(sync[22] | (uint32_t)sync[23] << 8);
    out[62] = error < -128 ? (uint8_t)-128 : error > 127 ? 127 : (uint8_t)error;
}

bool cat_control_get(uint32_t command, const uint8_t **data, uint8_t *size)
{
    if (command == 0xa2) manager_report();
    else if (command == 0xc2) unified_report();
    else if (command == 0xc4) pairing_report();
    else if (command == 0xaa) cat_sync_report(control.report);
    else if (command == 0xc3 || command == 0xc5) cat_diag_report(control.report, command);
    else if (command == 0xa9) {
        page(0xa9, 0x57504d57u);
        control.report[7] = m_tx_power_default;
        control.report[8] = nrf_sdh_is_enabled() ? 255 : NRF_RADIO->TXPOWER;
        control.report[9] = 8; control.report[10] = 7;
        /* No MOVS patch exists in the source build: offsets 11..13 remain zero.
         * New source-CAT development series, same 0x00010310 host ABI. */
        /* 1.4.27: journal and first WCF2 write recovery; [18] is the capability mask. */
        control.report[15] = 1; control.report[16] = 4; control.report[17] = 27; control.report[18] = 3;
    }
    else return false;
    *data = control.report; *size = 64;
    return true;
}

void cat_control_service(void)
{
    if (cat_storage_status() == CAT_STORAGE_ERROR || cat_keys_error()) {
        control.awaiting_commit = 0;
        if (control.reset_kind == 1) control.reset_kind = 0;
    }
    if (control.awaiting_commit && cat_storage_status() == CAT_STORAGE_RESET_REQUIRED && cat_runtime_maintenance_ready())
        schedule_reset(false);
    if (!control.reset_kind || !cat_runtime_maintenance_ready()) return;
    uint32_t sof = cat_runtime_sof_count();
    bool due = sof - control.reset_sof >= 128u;
    if (!due && !nrf_sdh_is_enabled() && cat_clock_active())
        due = cat_clock_now() - control.reset_tick >= 86u;
    if (!due) return;
    if (nrf_sdh_is_enabled()) { serialization_schedule_stop(); return; }
    if (air_host_running) air_host_stop();
    cat_sync_suspend(); cat_radio_release(); cat_fem_shutdown(); cat_clock_end();
    __disable_irq();
    NRF_USBD->USBPULLUP = 0;
    if (control.reset_kind == 2) NRF_POWER->GPREGRET = CAT_DFU_MARKER;
    __DSB(); __ISB();
    NVIC_SystemReset();
}
