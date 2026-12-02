/*
 * Dongle: what happens on every 1500-microsecond tick.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   TIMER3_IRQHandler           0x285F4
 *   air_tick                    0x29E48
 *   air_tick_timers             0x2B2B0
 *   air_tick_irq_enable         0x2A628
 *   air_tick_irq_mask_for_pipe  0x2A734
 * Names: TIMER3_IRQHandler is the vector's name; the others are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * TIMER3 counts microseconds and is cleared by its own compare event, so the tick
 * is also time zero for the arrival time of the next packet.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_clock.h"
#include "cat_runtime.h"
#include "cat_sync.h"
#include "cat_hop.h"

#define MAIN_LOOP_RUNS_WORTH_REPORTING 10u

#define GFR_LAST_TICK 1u

/*
 * Reports for the PC carry one byte of device time; the dongle adds an upper byte.
 * A packet from the device restarts report_time_phase (not recovered yet); while no
 * packet arrives, the tick advances the upper byte by itself, once per
 * 55225 / 237 = 233.02 ticks = 349.5 ms.  That is 2^24 periods of 48 MHz, so the
 * device byte appears to count units of 2^16 / 48 MHz.
 */
#define REPORT_TIME_PERIOD 55225u
#define REPORT_TIME_STEP 237u

/*
 * The tick interrupt.
 */
void TIMER3_IRQHandler(void)
{
    uint32_t runs;

    if (NRF_TIMER3->EVENTS_COMPARE[0] != 1) {
        return;
    }
    NRF_TIMER3->EVENTS_COMPARE[0] = 0;
    (void)NRF_TIMER3->EVENTS_COMPARE[0];

    runs = nrf_atomic_u32_fetch_store(&air_main_loop_runs, 0);
    if (runs < MAIN_LOOP_RUNS_WORTH_REPORTING && (air_debug_flags & AIR_DEBUG_MAIN_LOOP_RUNS)) {
        nrf_log_frontend_std_1(AIR_LOG_INFO, "main loop runs: %d", runs);
    }

    uint32_t elapsed = cat_clock_elapsed_ticks();
    if (!elapsed) return; /* Its hardware period was consumed by the previous IRQ. */
    if (cat_runtime_active()) cat_hop_tick(elapsed);
    else {
        if (elapsed > 1) {
            /* Repair only the radio schedule. RX can refresh protocol timers
             * during a pause; do not retroactively age fresh data. */
            air_channel_phase = (air_channel_phase + (elapsed - 1u) % AIR_HOP_COUNT) % AIR_HOP_COUNT;
        }
        air_tick();
    }
    air_tick_timers();
    if (cat_runtime_active()) cat_sync_after_tick();
}

/*
 * Next channel.  The radio is stopped and started again on every tick, whatever it
 * was doing: a reception or an acknowledgement that is still on the air is cut.
 */
void air_tick(void)
{
    if (cat_runtime_active()) { cat_hop_tick(1); return; }
    air_channel_phase++;
    if (air_channel_phase == AIR_HOP_COUNT) {
        air_channel_phase = 0;
    }

    if (air_host_running) {
        nrf_esb_halt();
        nrf_esb_set_rf_channel(air_hop_table[air_channel_phase]);
        nrf_esb_start_rx();

        if (air_update_window && (air_debug_flags & AIR_DEBUG_LINK_EVENTS)) {
            nrf_log_frontend_std_0(AIR_LOG_INFO, "!!! air update didn't run");
        }
        air_update_window = 1;
    }
}

void air_tick_timers(void)
{
    uint16_t phase;

    /* A request forwarded to the device is dropped 66 ticks (99 ms) after it was sent. */
    if (gfr_ticks_left != 0) {
        if (gfr_ticks_left == GFR_LAST_TICK) {
            gfr_ticks_left = 0;
            gfr_state = GFR_NONE;
            gfr_report_id = 0;
        } else {
            gfr_ticks_left--;
        }
    }

    phase = (uint16_t)(report_time_phase - REPORT_TIME_STEP);
    if (phase > REPORT_TIME_PERIOD) { /* went below zero */
        report_time_high++;
        phase = (uint16_t)(phase + REPORT_TIME_PERIOD);
    }
    report_time_phase = phase;
}

void air_tick_irq_enable(void)
{
    NVIC_EnableIRQ(TIMER3_IRQn);
}

/* Pipes 0 and 1 are the ones the tick must not interrupt while they are answered. */
void air_tick_irq_mask_for_pipe(uint32_t pipe)
{
    if (pipe < 2) {
        NVIC_DisableIRQ(TIMER3_IRQn);
    }
}
