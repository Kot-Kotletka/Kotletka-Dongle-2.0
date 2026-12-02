/* Stock Valve CLI callbacks. Debug/test commands intentionally retain their
 * original behaviour, including faults and flash invalidation. Nothing in this
 * file is invoked by the normal boot path except command registration. */
#define STOCK_SDK_BUILD
#include "nrf_cli.h"
#include "nrf.h"
#include "nrf_nvmc.h"
#include "hardfault_genhf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_runtime.h"
#include "cat_keys.h"
#include "cat_fem.h"
#include "cat_control.h"
#include "cat_boot_entry.h"
#include "cat_rx_handoff.h"
#include <stdlib.h>

/* Cold CLI callbacks only; source behaviour and command registration remain. */
#pragma GCC optimize ("Oz")

extern uint32_t usb_event_counts[10];
extern uint32_t stock_debug_flags_word;
extern uint32_t stock_cli_reset_reason, stock_cli_previous_sof, stock_cli_in_histogram[5];
extern const uint32_t stock_cli_checksum_word;
extern void air_host_shutdown(void), app_enter_active_state(void);
extern void app_enter_suspend_state(uint32_t);
extern void serialization_schedule_start(void), serialization_schedule_stop(void);
extern void nrf_delay_cycles(uint32_t);
extern int32_t stock_temperature_read(void);
extern int SEGGER_RTT_printf(unsigned, const char *, ...);

#define CLI_ARGS const nrf_cli_t *cli, size_t argc, char **argv
#define IGNORE_ARGS do { (void)cli; (void)argc; (void)argv; } while (0)
#define PRINT(color, ...) nrf_cli_fprintf(cli, color, __VA_ARGS__)
static const char *enabled(uint32_t value) { return value ? "ENABLED" : "DISABLED"; }

void stock_cli_air_exit(CLI_ARGS) { IGNORE_ARGS; air_host_shutdown(); PRINT(3, "exiting air_host"); }
void stock_cli_air_resume(CLI_ARGS) { IGNORE_ARGS; app_enter_active_state(); PRINT(3, "entering active state"); }
void stock_cli_air_start(CLI_ARGS) { IGNORE_ARGS; air_host_start(); PRINT(8, "air host started\r\n"); }
void stock_cli_air_stop(CLI_ARGS) { IGNORE_ARGS; air_host_stop(); PRINT(8, "air host stopped\r\n"); }
void stock_cli_air_suspend(CLI_ARGS) { IGNORE_ARGS; app_enter_suspend_state(0); PRINT(3, "entering suspend state\r\n"); }
void stock_cli_db_clear(CLI_ARGS)
{
    IGNORE_ARGS; PRINT(8, "\r\n");
    if (!cat_runtime_keys_writable() || !cat_keys_clear()) PRINT(3, "database clear busy or failed\r\n");
}
void stock_cli_unpairall(CLI_ARGS)
{
    IGNORE_ARGS;
    if (!cat_runtime_keys_writable()) { PRINT(3, "database busy or unavailable\r\n"); return; }
    air_host_stop();
    if (!cat_keys_clear()) { PRINT(3, "database clear failed\r\n"); return; }
    air_host_start(); PRINT(8, "database erased\r\n");
}
void stock_cli_pair(CLI_ARGS)
{
    IGNORE_ARGS;
    if (!cat_runtime_keys_writable()) { PRINT(3, "database busy or unavailable\r\n"); return; }
    air_pairing_schedule(1, 20000); PRINT(8, "pairing triggered\r\n");
}
void stock_cli_sz_start(CLI_ARGS) { IGNORE_ARGS; PRINT(3, "requesting serialization start\r\n"); serialization_schedule_start(); }
void stock_cli_sz_stop(CLI_ARGS) { IGNORE_ARGS; PRINT(3, "stopping serialization\r\n"); serialization_schedule_stop(); }
void stock_cli_cbuf(CLI_ARGS) { IGNORE_ARGS; } /* Stock 0x37b78 is bx lr. */
void stock_cli_nrf1(CLI_ARGS) { IGNORE_ARGS; NRF_RADIO->MODE = 0; PRINT(3, "modulation: Nordic 1 Mbit\r\n"); }
void stock_cli_ble1(CLI_ARGS) { IGNORE_ARGS; NRF_RADIO->MODE = 3; PRINT(3, "modulation: BLE 1 Mbit\r\n"); }
void stock_cli_crci(CLI_ARGS) { IGNORE_ARGS; NRF_POWER->GPREGRET2 = 1; PRINT(3, "crc check disabled\r\n"); }
void stock_cli_getrr(CLI_ARGS) { IGNORE_ARGS; PRINT(3, "Reset reason: 0x%08x", stock_cli_reset_reason); }
void stock_cli_temp(CLI_ARGS) { IGNORE_ARGS; PRINT(3, "die temp: %d C\r\n", stock_temperature_read()); }
void stock_cli_rack(CLI_ARGS)
{ IGNORE_ARGS; m_ack_timing_fix ^= 1; PRINT(3, "Ack timing fix is now %s\r\n", enabled(m_ack_timing_fix)); }
void stock_cli_rwindow(CLI_ARGS)
{ IGNORE_ARGS; m_soft_window_close_fix ^= 1; PRINT(3, "Soft window close fix is now %s\r\n", enabled(m_soft_window_close_fix)); }
void stock_cli_rsteer(CLI_ARGS)
{ IGNORE_ARGS; m_steering_enabled ^= 1; PRINT(3, "Steering bit sending is now %s\r\n", enabled(m_steering_enabled)); }

void stock_cli_rmode(CLI_ARGS)
{
    if (argc == 1 || nrf_cli_help_requested(cli)) { nrf_cli_help_print(cli, NULL, 0); }
    else if (argc > 2) { PRINT(2, "%s: bad parameters count.\r\n", argv[0]); }
    else if (argc == 2) { PRINT(2, "Uknown argument: %s.\r\n", argv[1]); }
}
void stock_cli_dprint(CLI_ARGS)
{
    if (argc == 1 || nrf_cli_help_requested(cli)) { nrf_cli_help_print(cli, NULL, 0); return; }
    if (argc > 2) { PRINT(2, "%s: bad parameter count\r\n", argv[0]); return; }
    stock_debug_flags_word = (uint32_t)atoi(argv[1]);
    PRINT(8, "\r\n");
}
void stock_cli_rtarget(CLI_ARGS)
{
    if (argc == 1 || nrf_cli_help_requested(cli)) { nrf_cli_help_print(cli, NULL, 0); return; }
    if (argc > 2) { PRINT(2, "%s: bad parameter count\r\n", argv[0]); return; }
    uint32_t value = (uint32_t)atoi(argv[1]);
    if (value > 1500) { PRINT(2, "%s: %d too big\r\n", argv[0], value); return; }
    m_steering_target = value;
    PRINT(3, "Steering target is now %d\r\n", value);
    PRINT(8, "\r\n");
}
void stock_cli_rprint(CLI_ARGS)
{
    IGNORE_ARGS;
    if (nrf_cli_help_requested(cli)) { nrf_cli_help_print(cli, NULL, 0); return; }
    PRINT(3, "Ack timing fix is %s\r\n", enabled(m_ack_timing_fix));
    PRINT(3, "Soft window close fix is %s\r\n", enabled(m_soft_window_close_fix));
    PRINT(3, "Steering bit sending is %s\r\n", enabled(m_steering_enabled));
    PRINT(3, "Steering target is %d\r\n", m_steering_target);
    const char *mode = NULL;
    switch (NRF_RADIO->MODE) {
    case 0: mode = "Nordic 1 Mbit"; break;
    case 1: mode = "Nordic 2 Mbit"; break;
    case 3: mode = "BLE 1 Mbit"; break;
    case 4: mode = "BLE 2 Mbit"; break;
    }
    if (mode) { PRINT(3, "modulation: %s\r\n", mode); }
    else { PRINT(3, "Data rate unknown or deprecated: %lu\n\r", NRF_RADIO->MODE); }
    const char *power = NULL;
    switch (NRF_RADIO->TXPOWER) {
    case 8: power = "8dBm"; break; case 7: power = "7dBm"; break;
    case 6: power = "6dBm"; break; case 5: power = "5dBm"; break;
    case 4: power = "4dBm"; break; case 3: power = "3dBm"; break;
    case 2: power = "2dBm"; break; case 0: power = "0dBm"; break;
    case 252: power = "-4dBm"; break; case 248: power = "-8dBm"; break;
    case 244: power = "-12dBm"; break; case 240: power = "-16dBm"; break;
    case 236: power = "-20dBm"; break; case 216: power = "-40dBm"; break;
    }
    if (power) { PRINT(3, "TX power: %s\r\n", power); }
    else { PRINT(3, "TX power unknown: %d", NRF_RADIO->TXPOWER); }
}

void stock_cli_air_dump(CLI_ARGS)
{
    IGNORE_ARGS;
#define VALUE(name) PRINT(8, #name ": %d\r\n", name)
    VALUE(air_host_expected_pipe); VALUE(air_host_num_connected); VALUE(air_host_set_all_flags);
    VALUE(air_channel_phase); VALUE(air_update_window); VALUE(air_pairing_enabled);
    VALUE(air_connecting_enabled); VALUE(air_connect_req_seen); VALUE(air_host_wakeup_pending);
    VALUE(air_cancel_pairing); VALUE(air_schedule_pairing); VALUE(air_schedule_pairing_enable);
    VALUE(air_pairing_timeout); VALUE(air_host_running); VALUE(air_host_factory_reset_pending);
    VALUE(m_count_rx_events); VALUE(m_count_rx_reads);
    VALUE(cat_rx_handoff_full); VALUE(cat_rx_handoff_discarded);
    PRINT(8, "rx_queue_pending: %u\r\n", cat_rx_handoff_pending());
#undef VALUE
    for (unsigned pipe = 0; pipe < 3; ++pipe) {
        air_pipe_crypto_t *c = &air_pipe_crypto[pipe];
        air_pipe_device_t *d = &air_pipe_device[pipe];
        PRINT(8, "pipe: %d\r\n", pipe);
        PRINT(8, " state: %d timeout: %d\r\n", c->state, c->timeout);
        PRINT(8, " deviceid: ");
        for (unsigned i = 0; i < 8; ++i) { PRINT(8, "%02x ", d->device_id[i]); }
        PRINT(8, "\r\n");
        PRINT(8, " key: ");
        for (unsigned i = 0; i < 16; ++i) { PRINT(8, "%02x ", c->key[i]); }
        PRINT(8, "\r\n");
        if (pipe < 2) { continue; }
        PRINT(8, " iv: ");
        for (unsigned i = 0; i < 8; ++i) { PRINT(8, "%02x ", c->iv[i]); }
        PRINT(8, "\r\n");
        PRINT(8, " pktctr to host: ");
        for (unsigned i = 0; i < 5; ++i) { PRINT(8, "%02x ", c->pktctr_to_host[i]); }
        PRINT(8, "\r\n");
        PRINT(8, " pktctr to device: ");
        for (unsigned i = 0; i < 5; ++i) { PRINT(8, "%02x ", c->pktctr_to_device[i]); }
        PRINT(8, "\r\n");
        PRINT(8, " air ack payload state: %02x\r\n", air_ack_payload_state[pipe]);
        PRINT(8, " build_timestamp: %u\r\n", __REV(d->build_timestamp));
        PRINT(8, " protocol_version: %d\r\n", d->protocol_version);
        PRINT(8, " pend rdata 1: %d 2: %d\r\n", d->pending[0], d->pending[1]);
        for (unsigned i = 0; i < 2; ++i) {
            PRINT(8, " air_ack_payloads %d block: %d size: %d\r\n", i,
                  air_ack_payloads[pipe][i].block, air_ack_payloads[pipe][i].size);
        }
    }
}
void stock_cli_db_dump(CLI_ARGS)
{
    IGNORE_ARGS;
    uint8_t slot = NRF_FICR->CODEPAGESIZE / 25;
    if (air_pairing_store_blank) { PRINT(8, "+++ AIR DB IS EMPTY\r\n"); return; }
    PRINT(8, "+++ AIR DB DUMP\r\n");
    /* Stock decrements before the first read and never prints slot zero. */
    while (--slot) {
        const uint8_t *record = air_pairing_store_record(air_pairing_store_page, slot);
        if (record[0] == 255) { continue; }
        PRINT(8, "%3d : ", slot);
        for (unsigned i = 0; i < 8; ++i) { PRINT(8, "%02X ", record[1 + i]); }
        PRINT(8, "= ");
        for (unsigned i = 0; i < 16; ++i) { PRINT(8, "%02X ", record[9 + i]); }
        PRINT(8, "\r\n");
    }
}
void stock_cli_mib(CLI_ARGS)
{
    IGNORE_ARGS;
    uint32_t elapsed = usb_event_counts[0] - stock_cli_previous_sof;
    stock_cli_previous_sof = usb_event_counts[0];
    PRINT(8, "msec: %d reports 0:%d 1:%d 2:%d", elapsed,
          air_count_report_passes - air_count_report_one - air_count_report_two,
          air_count_report_one, air_count_report_two);
    air_count_report_passes = air_count_report_one = air_count_report_two = 0;
    uint32_t total = 0;
    for (unsigned i = 0; i < 4; ++i) { total += air_count_report_fill[i]; }
    if (total) {
        PRINT(8, "prq tot: %d q/sec: %d inuse 0:%d%% 1:%d%% 2:%d%% 3:%d%%", total, total * 1000 / elapsed,
              air_count_report_fill[0] * 100 / total, air_count_report_fill[1] * 100 / total,
              air_count_report_fill[2] * 100 / total, air_count_report_fill[3] * 100 / total);
    }
    for (unsigned i = 0; i < 4; ++i) { air_count_report_fill[i] = 0; }
    total = 0;
    for (unsigned i = 0; i < 5; ++i) { total += stock_cli_in_histogram[i]; }
    if (total) {
        PRINT(8, "IN count: %d q/sec: %d ack delay 0:%d%% 1:%d%% 2:%d%% 3+:%d%%", total, total * 1000 / elapsed,
              stock_cli_in_histogram[0] * 100 / total, stock_cli_in_histogram[1] * 100 / total,
              stock_cli_in_histogram[2] * 100 / total, stock_cli_in_histogram[3] * 100 / total);
    }
    for (unsigned i = 0; i < 5; ++i) { stock_cli_in_histogram[i] = 0; }
}

void stock_cli_bootloader(CLI_ARGS)
{
    IGNORE_ARGS;
    if (!cat_runtime_maintenance_ready() || cat_control_pending()) { PRINT(3, "database busy\r\n"); return; }
    cat_fem_shutdown();
    NRF_POWER->GPREGRET = CAT_DFU_MARKER; (void)NRF_POWER->GPREGRET; NVIC_SystemReset();
}
void stock_cli_reset(CLI_ARGS)
{
    IGNORE_ARGS;
    if (!cat_runtime_maintenance_ready() || cat_control_pending()) { PRINT(3, "database busy\r\n"); return; }
    for (unsigned i = 0; i < 100; ++i) { nrf_delay_cycles(64000); }
    cat_fem_shutdown(); NVIC_SystemReset();
}
void stock_cli_invalidate(CLI_ARGS)
{
    IGNORE_ARGS;
    if (((uintptr_t)&stock_cli_checksum_word & 3u) == 0) {
        nrf_nvmc_write_word((uint32_t)&stock_cli_checksum_word, 0x7fffffffu);
        PRINT(3, "text invalidated");
    }
}
void stock_cli_fault_assert(CLI_ARGS)
{ IGNORE_ARGS; assert_nrf_callback(0xbd, (const uint8_t *)"CLI\\cli_cmds.c"); }
void stock_cli_fault_ifp(CLI_ARGS)
{ IGNORE_ARGS; PRINT(8, "\r\n"); hardfault_genhf_invalid_fp(); }
void stock_cli_fault_hfui(CLI_ARGS)
{ IGNORE_ARGS; PRINT(8, "\r\n"); hardfault_genhf_undefined_instr(); }
void stock_cli_fault_hfla(CLI_ARGS)
{ IGNORE_ARGS; PRINT(8, "\r\n"); hardfault_genhf_ldm_align(); }
static __attribute__((noinline)) void overflow_stack(void)
{
    volatile uint8_t overflow[0x8000];
    for (unsigned i = 0; i < sizeof(overflow); ++i) { overflow[i] = i; }
}
void stock_cli_stack_overflow(CLI_ARGS)
{
    IGNORE_ARGS;
    if (nrf_cli_help_requested(cli)) { nrf_cli_help_print(cli, NULL, 0); return; }
    overflow_stack();
}
void stock_cli_wdt_test(CLI_ARGS)
{
    IGNORE_ARGS;
    SEGGER_RTT_printf(0, "WDT test starting, timeout is %d seconds\r\n", 5);
    for (uint32_t count = 0;; ++count) {
        SEGGER_RTT_printf(0, "%d ", count);
        for (unsigned i = 0; i < 1000; ++i) { nrf_delay_cycles(64000); }
    }
}
