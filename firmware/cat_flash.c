/* nRF52840 NVMC worker. One 1-ms partial erase per eligible radio window.
 * Datasheet maxima apply only on HFXO; require it. See errata 242. The
 * journal/storage layer must authorize destructive targets.
 */
#include "nrf.h"
#include "cat_flash.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_clock.h"

extern bool nrf_sdh_is_enabled(void);

#define ERASE_PARTS 85u
#define FLASH_GUARD_US 100u
#define ERASE_MAX_US 1050u
#define WORD_MAX_US 41u
#define READY_POLL_LIMIT 64000u /* A defensive iteration limit, not a time claim. */

/* NVMC-LINK-PACING-001. A 1-ms chunk must start in the first ~350 us of a tick,
 * so it covers that tick's tracker exchange (address near 200 us) and its retry.
 * While ACKs show a linked tracker: leave at least one untouched tick after any
 * cycle which may cut an exchange, start an erase chunk only after a tick seen
 * to end with an ACK, and program words after this tick's ACK, when the tracker
 * has nothing more to send in it. Each wait is bounded; without ACKs for
 * LINK_IDLE_TICKS the original schedule is kept. Ticks are TIMER1 hardware
 * counts; whether this avoids IMU loss is a hypothesis until measured. */
#define LINK_IDLE_TICKS 16u
#define ERASE_WAIT_TICKS 8u
#define WRITE_WAIT_TICKS 4u
enum { PACE_DEFER, PACE_CUTS, PACE_AFTER_ACK };

static struct {
    cat_journal_io_t request;
    uint32_t status, chunks, startup, radio_paused, started, wait_from;
} job;

/* Main-context view of stock ACK counters, sampled against the tick index. */
static struct { uint32_t valid, tick, acks, activity, ack_tick, cut_tick; } link;

static bool page_allowed(uint32_t page)
{
    return cat_journal_target_allowed(page) || page == CAT_JOURNAL_PAGE_A || page == CAT_JOURNAL_PAGE_B;
}

static bool timer_owned(void)
{
    if (NRF_TIMER3->MODE != TIMER_MODE_MODE_Timer ||
        NRF_TIMER3->BITMODE != TIMER_BITMODE_BITMODE_16Bit || NRF_TIMER3->PRESCALER != 4 ||
        NRF_TIMER3->SHORTS != TIMER_SHORTS_COMPARE0_CLEAR_Msk ||
        NRF_TIMER3->CC[0] < 1499 || NRF_TIMER3->CC[0] > 1501 ||
        NRF_TIMER3->INTENSET != TIMER_INTENSET_COMPARE0_Msk) return false;
    uint32_t enabled = NRF_PPI->CHEN;
    /* There are 20 configurable EEP/TEP pairs but 32 FORK endpoints. */
    for (uint32_t channel = 0; channel < 32; ++channel) {
        if (!(enabled & (1u << channel))) continue;
        if (NRF_PPI->FORK[channel].TEP == (uint32_t)&NRF_TIMER3->TASKS_CAPTURE[1] ||
            (channel < 20 &&
             (NRF_PPI->CH[channel].EEP == (uint32_t)&NRF_TIMER3->EVENTS_COMPARE[1] ||
              NRF_PPI->CH[channel].TEP == (uint32_t)&NRF_TIMER3->TASKS_CAPTURE[1]))) return false;
    }
    return true;
}

static uint32_t last_error;
uint32_t cat_flash_status(void) { return job.status; }
uint32_t cat_flash_last_error(void) { return last_error; }

static void fail(uint32_t error)
{
    last_error = error;
    job.status = CAT_FLASH_ERROR;
}

static bool invalid_context(void)
{
    return __get_IPSR() || __get_PRIMASK() || __get_BASEPRI() || __get_FAULTMASK() ||
        (__get_CONTROL() & 1u);
}

static bool boot_quiescent(void)
{
    return NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled && !NRF_USBD->ENABLE &&
        !NRF_TIMER3->INTENSET &&
        !(NVIC->ISER[0] & ((1u << TIMER3_IRQn) | (1u << RADIO_IRQn) | (1u << SWI1_EGU1_IRQn)));
}

static bool accept(const cat_journal_io_t *request, bool startup)
{
    if (job.status != CAT_FLASH_IDLE || invalid_context() || nrf_sdh_is_enabled())
        return false;
    if ((request->kind != CAT_JOURNAL_PROGRAM && request->kind != CAT_JOURNAL_ERASE) ||
        (request->address & 3u) || !page_allowed(request->address & ~4095u) ||
        (request->kind == CAT_JOURNAL_ERASE && (request->address & 4095u))) return false;
    if (startup ? !boot_quiescent() : !timer_owned()) return false;
    uint32_t now = startup ? 0 : cat_clock_now();
    if (!startup && !cat_clock_active()) return false;
    job.request = *request;
    job.chunks = 0;
    job.startup = startup;
    job.radio_paused = 0;
    job.started = now;
    job.wait_from = startup ? 0 : cat_clock_last_tick();
    job.status = CAT_FLASH_BUSY;
    return true;
}

static bool start(const cat_journal_io_t *request, bool startup)
{
    bool accepted = accept(request, startup);
    if (!accepted) last_error = CAT_FLASH_REFUSED;
    return accepted;
}

void cat_flash_observe(void)
{
    if (invalid_context() || !cat_clock_active()) return;
    /* Stock counts every prepared ACK here: new packets and repeats. */
    uint32_t tick = cat_clock_last_tick(), acks = m_count_rx_events + m_count_repeats;
    if (cat_clock_last_tick() != tick) return;
    if (!link.valid) {
        link.valid = 1;
        link.activity = tick - LINK_IDLE_TICKS;
        link.ack_tick = link.cut_tick = tick - 2u;
    } else if (acks != link.acks) {
        link.activity = tick;
        /* Both looks fall in one tick, so its exchange ended with an ACK. */
        if (tick == link.tick) link.ack_tick = tick;
    }
    link.tick = tick;
    link.acks = acks;
}

static uint32_t pace(uint32_t tick)
{
    if (job.startup || !air_host_running || !link.valid || tick - link.activity >= LINK_IDLE_TICKS)
        return PACE_CUTS;
    bool program = job.request.kind == CAT_JOURNAL_PROGRAM;
    if (program && link.ack_tick == tick) return PACE_AFTER_ACK;
    if (tick - link.cut_tick < 2u) return PACE_DEFER;
    if (program) return tick - job.wait_from >= WRITE_WAIT_TICKS ? PACE_CUTS : PACE_DEFER;
    return link.ack_tick == tick - 1u || tick - job.wait_from >= ERASE_WAIT_TICKS ? PACE_CUTS : PACE_DEFER;
}

bool cat_flash_start(const cat_journal_io_t *request) { return start(request, false); }
bool cat_flash_start_boot(const cat_journal_io_t *request) { return start(request, true); }

static __attribute__((always_inline)) inline bool window_open(uint32_t needed)
{
    NRF_TIMER3->TASKS_CAPTURE[1] = 1;
    uint32_t now = NRF_TIMER3->CC[1], period = NRF_TIMER3->CC[0];
    return !NRF_TIMER3->EVENTS_COMPARE[0] && (NVIC->ISER[0] & (1u << TIMER3_IRQn)) &&
        period >= 1499 && period <= 1501 && now < period && period - now >= needed;
}

static void resume_radio(void)
{
    if (!job.radio_paused) return;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    /* TIMER3 may already have restarted RX after a delayed completion. Do not
     * restart it twice, and never undo a separately requested radio stop. */
    if (air_host_running && m_nrf_esb_mainstate == NRF_ESB_STATE_IDLE)
        (void)nrf_esb_start_rx();
    job.radio_paused = 0;
    __set_PRIMASK(mask);
}

/* No flash calls, literal pools or data fetches during the busy interval.
 * IRQs are masked only for the bounded radio halt, deadline check and trigger.
 * They are enabled again in RAM, before waiting for NVMC. Flash-resident IRQ
 * work can still stall for the bounded operation; this is not RF-lossless erase.
 * Returns 0 to defer, 1 for success, 2 for latched low-power warning.
 * A runtime cycle runs only in the tick for which pace() decided.
 */
__attribute__((section(".ramfunc.cat_flash_cycle"), noinline))
static uint32_t cat_flash_cycle(uint32_t kind, uint32_t address, uint32_t value, uint32_t startup,
                                uint32_t tick)
{
    uint32_t needed = (kind == CAT_JOURNAL_ERASE ? ERASE_MAX_US : WORD_MAX_US) + FLASH_GUARD_US;
    __disable_irq();
    if (!startup && (cat_clock_last_tick() != tick || !window_open(needed) ||
        (air_host_running && (m_nrf_esb_mainstate == NRF_ESB_STATE_PRX_SEND_ACK ||
                              NRF_RADIO->STATE >= RADIO_STATE_STATE_TxRu)))) {
        __enable_irq();
        return 0;
    }
    if (!NRF_NVMC->READY ||
        NRF_NVMC->CONFIG != NVMC_CONFIG_WEN_Ren ||
        NRF_CLOCK->HFCLKSTAT != (CLOCK_HFCLKSTAT_STATE_Msk | CLOCK_HFCLKSTAT_SRC_Xtal)) {
        __enable_irq();
        return 0;
    }
    if (NRF_POWER->EVENTS_POFWARN) { __enable_irq(); return 2; }
    if (!startup && air_host_running) {
        /* END/DISABLED->TXEN is a hardware short. Leaving RX active while its
         * flash-resident ACK callback is stalled could transmit a stale buffer.
         * Halt before NVMC, while code flash is readable; do not truncate an ACK
         * which the software state already marks in flight. */
        (void)nrf_esb_halt();
        job.radio_paused = 1;
        if (!window_open(needed)) { __enable_irq(); return 0; }
    }
    uint32_t pofcon = NRF_POWER->POFCON;
    NRF_POWER->POFCON = pofcon & ~POWER_POFCON_POF_Msk;
    if (NRF_POWER->EVENTS_POFWARN) {
        NRF_POWER->POFCON = pofcon;
        __enable_irq();
        return 2;
    }
    NRF_NVMC->CONFIG = kind == CAT_JOURNAL_ERASE ? NVMC_CONFIG_WEN_Een : NVMC_CONFIG_WEN_Wen;
    __DSB();
    __ISB();
    if (kind == CAT_JOURNAL_ERASE) {
        NRF_NVMC->ERASEPAGEPARTIALCFG = 1;
        NRF_NVMC->ERASEPAGEPARTIAL = address;
    } else {
        *(volatile uint32_t *)address = value;
    }
    /* Do not DSB the busy flash write before restoring interrupts. */
    __enable_irq();
    uint32_t polls = READY_POLL_LIMIT;
    while (!NRF_NVMC->READY) {
        if (--polls == 0) { NVIC_SystemReset(); }
    }
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
    __DSB();
    __ISB();
    NRF_POWER->POFCON = pofcon;
    return 1;
}

void cat_flash_service(void)
{
    if (job.status != CAT_FLASH_BUSY) return;
    if (invalid_context()) { fail(CAT_FLASH_BAD_CONTEXT); return; }
    if (nrf_sdh_is_enabled()) { fail(CAT_FLASH_OWNED_BY_SOFTDEVICE); return; }
    if (job.startup ? !boot_quiescent() : !timer_owned()) { fail(CAT_FLASH_BAD_TIMER); return; }
    if (!job.startup) {
        uint32_t now = cat_clock_now();
        if (!cat_clock_active()) { fail(CAT_FLASH_BAD_TIMER); return; }
        if (now - job.started > 6000u) { fail(CAT_FLASH_TIMEOUT); return; }
    }
    uint32_t expected = 0;
    if (job.request.kind == CAT_JOURNAL_PROGRAM) {
        uint32_t old = *(const volatile uint32_t *)job.request.address;
        expected = old & job.request.value;
        if (expected == old) { job.status = CAT_FLASH_DONE; return; }
    }
    cat_flash_observe();
    uint32_t tick = job.startup ? 0 : cat_clock_last_tick(), mode = pace(tick);
    if (mode == PACE_DEFER) return;
    uint32_t result = cat_flash_cycle(job.request.kind, job.request.address, job.request.value,
                                      job.startup, tick);
    /* A deferred cycle may still have halted RX after its deadline recheck. */
    if (!job.startup && mode == PACE_CUTS && (result || job.radio_paused)) link.cut_tick = tick;
    resume_radio();
    if (result == 0) return;
    if (result == 2) { fail(CAT_FLASH_POWER_WARNING); return; }
    if (job.request.kind == CAT_JOURNAL_PROGRAM) {
        if (*(const volatile uint32_t *)job.request.address != expected)
            fail(CAT_FLASH_VERIFY_FAILED);
        else job.status = CAT_FLASH_DONE;
        return;
    }
    job.wait_from = tick;
    if (++job.chunks == ERASE_PARTS) {
        const volatile uint32_t *page = (const void *)job.request.address;
        for (uint32_t i = 0; i < CAT_FLASH_PAGE_BYTES/4; ++i) {
            if (page[i] != UINT32_MAX) { fail(CAT_FLASH_VERIFY_FAILED); return; }
        }
        job.status = CAT_FLASH_DONE;
    }
}

void cat_flash_release(void)
{
    if (job.status == CAT_FLASH_DONE || job.status == CAT_FLASH_ERROR) {
        job.status = CAT_FLASH_IDLE;
    }
}

bool cat_flash_abort(void)
{
    if (invalid_context() || nrf_sdh_is_enabled() || !NRF_NVMC->READY ||
        NRF_NVMC->CONFIG != NVMC_CONFIG_WEN_Ren) return false;
    if (job.status == CAT_FLASH_BUSY) fail(CAT_FLASH_ABORTED);
    resume_radio();
    return true;
}
