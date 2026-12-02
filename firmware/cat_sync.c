/* Autonomous 0/750-us SOF controller. The 1.3.22 ACQUIRE/SETTLE/TRACK
 * constants and period limits are retained; absolute hardware ticks replace
 * callback-count assumptions. No tracker protocol or TIFS changes.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_clock.h"
#include "cat_config.h"
#include "cat_sync.h"

#define AUTO 3u
#define MASK (1u << 6)
#define FUTURE 1364u
#define MAX_SOF_AGE_TICKS 8u

typedef struct {
    uint32_t requested, effective, flags, fault, action, phase, plan;
    uint32_t frame, capture, frame_delta, period, sof, missed, epochs;
    uint32_t short_count, long_count, nominal_count, maximum, stable, ownership_faults;
    uint32_t anchor, shifts, pending_shift, last_shift, shifted;
    uint32_t reference, last_sample_frame, last_sample_tick, sampled;
    uint32_t last_period_tick, previous_period, suspended, lease, reference_valid;
    int32_t error, bias, fast;
} sync_state_t;
static volatile sync_state_t sync;
static volatile uint32_t version;

static bool route_matches(void)
{
    return NRF_PPI->CH[6].EEP == (uint32_t)&NRF_USBD->EVENTS_SOF &&
        NRF_PPI->CH[6].TEP == (uint32_t)&NRF_TIMER3->TASKS_CAPTURE[4] &&
        NRF_PPI->FORK[6].TEP == (uint32_t)&NRF_TIMER1->TASKS_CAPTURE[1];
}

static void fault(uint32_t code)
{
    if (sync.fault != code) ++sync.ownership_faults;
    sync.fault = code;
    sync.action = 6;
    sync.effective = 0;
    sync.fast = 0;
    sync.pending_shift = 0;
    sync.reference_valid = 0;
    sync.flags = (sync.flags | CAT_SYNC_FALLBACK | CAT_SYNC_WAIT) &
        ~(CAT_SYNC_PPI | CAT_SYNC_LOCKED | CAT_SYNC_CAPTURE | CAT_SYNC_WRAP);
    sync.stable = 0;
}

static void release(void)
{
    if (sync.lease) {
        if (route_matches()) {
            NRF_PPI->CHENCLR = MASK;
            NRF_PPI->CH[6].EEP = 0;
            NRF_PPI->CH[6].TEP = 0;
            NRF_PPI->FORK[6].TEP = 0;
        } else fault(3);
    }
    sync.lease = 0;
    sync.flags &= ~CAT_SYNC_PPI;
}

void cat_sync_reset(void)
{
    volatile uint32_t *words = (volatile void *)&sync;
    for (uint32_t i = 0; i < sizeof(sync)/4; ++i) words[i] = 0;
    version = 0;
    sync.flags = CAT_SYNC_STOCK_FIRST;
    sync.frame = 0xffff;
    sync.last_sample_frame = 0xffff;
    sync.phase = 750;
    sync.period = sync.previous_period = 1500;
    uint32_t options = cat_config.committed.word[CAT_CFG_OPTIONS];
    sync.plan = (options & CAT_HOP_PLAN_MASK) >> 27;
    if (options & CAT_SYNC_AUTO) {
        sync.requested = AUTO;
        sync.phase = (options & CAT_SYNC_PHASE_MASK) >> 16;
        sync.flags |= CAT_SYNC_PERSISTENT | CAT_SYNC_WAIT;
        sync.action = 7;
    }
}

void cat_sync_prepare(void)
{
    if (sync.suspended || sync.requested != AUTO) return;
    (void)cat_clock_now();
    if (!cat_clock_active()) { fault(1); ++version; return; }
    if (sync.lease) {
        if ((NRF_PPI->CHEN & MASK) && route_matches()) return;
        fault(3); ++version; return;
    }
    if ((NRF_PPI->CHEN & MASK) || NRF_PPI->CH[6].EEP || NRF_PPI->CH[6].TEP || NRF_PPI->FORK[6].TEP) {
        fault(1); ++version; return;
    }
    NRF_PPI->CH[6].EEP = (uint32_t)&NRF_USBD->EVENTS_SOF;
    NRF_PPI->CH[6].TEP = (uint32_t)&NRF_TIMER3->TASKS_CAPTURE[4];
    NRF_PPI->FORK[6].TEP = (uint32_t)&NRF_TIMER1->TASKS_CAPTURE[1];
    NRF_PPI->CHENSET = MASK;
    __DMB();
    sync.lease = 1;
    if (!(NRF_PPI->CHEN & MASK) || !route_matches()) { fault(2); release(); ++version; return; }
    sync.flags |= CAT_SYNC_PPI | CAT_SYNC_WAIT;
    sync.flags &= ~CAT_SYNC_FALLBACK;
    sync.fault = 0;
    ++version;
}

static int32_t circular_error(uint32_t capture, int32_t target)
{
    if (capture >= 1500) capture -= 1500;
    int32_t error = (int32_t)capture - target;
    if (error >= 750) error -= 1500;
    if (error < -750) error += 1500;
    return error;
}

static uint32_t reference_target(void) { return (sync.phase + 1000u) % 1500u; }

static int32_t epoch_target(uint32_t sample_tick)
{
    uint32_t elapsed = sample_tick - sync.reference;
    if (elapsed > FUTURE) elapsed = FUTURE;
    int32_t target = (int32_t)reference_target() - (500 - sync.bias) -
        (int32_t)((elapsed * (uint32_t)sync.bias) / FUTURE);
    if (target < 0) target += 1500;
    if (target >= 1500) target -= 1500;
    return target;
}

static void observe(int32_t error)
{
    uint32_t magnitude = error < 0 ? (uint32_t)-error : (uint32_t)error;
    uint32_t step = magnitude > 4 ? 2 : 1;
    sync.error = error;
    if (magnitude > sync.maximum) sync.maximum = magnitude;
    if (sync.flags & CAT_SYNC_LOCKED) {
        step = 1;
        if (magnitude > 16) { sync.stable = 0; sync.flags &= ~CAT_SYNC_LOCKED; }
        else if (magnitude <= 2 && sync.stable != UINT32_MAX) ++sync.stable;
    } else if (magnitude <= 2) {
        if (sync.stable != UINT32_MAX) ++sync.stable;
        if (sync.stable >= 32) { sync.flags |= CAT_SYNC_LOCKED; sync.maximum = magnitude; }
    } else sync.stable = 0;
    if (magnitude <= 1) sync.fast = 0;
    else {
        if (magnitude - 1 < step) step = magnitude - 1;
        sync.fast = error < 0 ? -(int32_t)step : (int32_t)step;
    }
}

static uint32_t phase_at_sample(uint32_t sample_tick)
{
    uint32_t before, after, phase;
    do {
        before = cat_clock_last_tick();
        phase = air_channel_phase;
        after = cat_clock_last_tick();
    } while (before != after);
    int32_t delta = (int32_t)(sample_tick - after) % 7;
    return (uint32_t)((int32_t)phase + delta + 7) % 7;
}

void cat_sync_after_sof(void)
{
    if (sync.suspended || sync.requested != AUTO) return;
    if (!(sync.flags & CAT_SYNC_PPI)) { cat_sync_prepare(); return; }
    if (!(NRF_PPI->CHEN & MASK) || !route_matches()) { fault(3); ++version; return; }
    uint32_t frame = NRF_USBD->FRAMECNTR & 2047u;
    uint32_t capture = NRF_TIMER3->CC[4];
    uint32_t sample_tick = NRF_TIMER1->CC[1];
    uint32_t now = cat_clock_now();
    if (!cat_clock_active()) { fault(3); ++version; return; }
    if (frame != (NRF_USBD->FRAMECNTR & 2047u) || capture != NRF_TIMER3->CC[4] ||
        sample_tick != NRF_TIMER1->CC[1] || now - sample_tick > 1 || capture > 1500) {
        ++sync.missed; ++version; return;
    }
    if (sync.sampled && frame == sync.last_sample_frame && sample_tick == sync.last_sample_tick) return;
    uint32_t delta = sync.sampled ? (frame - sync.last_sample_frame) & 2047u : 1;
    if (delta > 1 && delta < 1024) sync.missed += delta - 1;
    ++sync.sof;
    sync.last_sample_frame = frame;
    sync.last_sample_tick = sample_tick;
    sync.sampled = 1;
    if (frame == 1) {
        uint32_t period = (int32_t)(sample_tick - sync.last_period_tick) < 0 ?
            sync.previous_period : sync.period;
        if (period < 1499 || period > 1501) period = 1500;
        sync.bias = 500 + 1500 - (int32_t)period;
        sync.reference = sample_tick;
        sync.reference_valid = 1;
        sync.effective = AUTO;
        sync.flags = (sync.flags | CAT_SYNC_CAPTURE | CAT_SYNC_WRAP) & ~(CAT_SYNC_WAIT | CAT_SYNC_FALLBACK);
        sync.action = 8;
        observe(circular_error(capture, (int32_t)reference_target()));
        /* A shift after this hardware sample invalidates only the hop latch,
         * not the phase observation. The shift check, projected phase and
         * queued correction must be one publication: TIMER3/ACK completion
         * can apply a previous correction while this USB IRQ is running. */
        uint32_t mask = __get_PRIMASK();
        __disable_irq();
        if (!sync.shifted || (int32_t)(sample_tick - sync.last_shift) > 0) {
            uint32_t previous = sync.anchor;
            uint32_t flags = 0x80u | ((sync.flags & CAT_SYNC_LOCKED) ? 0x40u : 0) | phase_at_sample(sample_tick);
            sync.anchor = ((previous + 256u) & ~255u) | flags;
            sync.shifted = 0; /* Fence only the first post-shift sample, not months of uptime. */
            uint32_t plan = sync.plan;
            if (plan >= 8 && plan <= 14 && (flags & 0x40u) && ((previous ^ flags) & 255u) == 0) {
                uint32_t shift = ((plan & 7u) + 7 - (flags & 7u)) % 7;
                if (shift == 0) sync.shifts = 0;
                else if (sync.shifts < 3) sync.pending_shift = shift;
            }
        }
        __set_PRIMASK(mask);
    } else if (frame > 1 && (frame - 1) % 3 == 0) {
        if (!sync.reference_valid || sample_tick - sync.reference > FUTURE) {
            if (frame > 10) { ++version; return; }
            /* Same phase as frame 1, but never invent a measured hop latch. */
            sync.reference = sample_tick - 2*(frame - 1)/3;
            sync.bias = 500;
            sync.reference_valid = 1;
            sync.effective = AUTO;
            sync.flags = (sync.flags | CAT_SYNC_WRAP) & ~(CAT_SYNC_WAIT | CAT_SYNC_FALLBACK);
            ++sync.missed;
        }
        uint32_t distance = sync.frame == 0xffff ? 3 : (frame - sync.frame) & 2047u;
        if (distance < ((sync.flags & CAT_SYNC_LOCKED) ? 6u : 3u) || distance >= 1024) { ++version; return; }
        observe(circular_error(capture, epoch_target(sample_tick)));
        sync.flags |= CAT_SYNC_CAPTURE;
    } else { ++version; return; }
    sync.frame_delta = sync.frame == 0xffff ? 0 : (frame - sync.frame) & 2047u;
    sync.frame = frame;
    sync.capture = capture;
    ++sync.epochs;
    ++version;
}

static bool apply_period(uint32_t period, uint32_t tick)
{
    /* This runs in TIMER3 IRQ only. NVMC's main-context CC1 check masks IRQs,
     * so the shared software capture cannot tear its final deadline check. */
    NRF_TIMER3->TASKS_CAPTURE[1] = 1;
    uint32_t now = NRF_TIMER3->CC[1];
    uint32_t old = NRF_TIMER3->CC[0];
    uint32_t earliest = period < old ? period : old;
    if (now >= earliest || earliest - now < 100) {
        sync.flags &= ~CAT_SYNC_LOCKED;
        sync.stable = 0;
        sync.action = 9;
        return false;
    }
    sync.previous_period = old;
    sync.last_period_tick = tick;
    NRF_TIMER3->CC[0] = period;
    sync.period = period;
    return true;
}

void cat_sync_after_tick(void)
{
    uint32_t tick = cat_clock_last_tick();
    if (sync.requested != AUTO || sync.suspended) {
        if (NRF_TIMER3->CC[0] != 1500) { (void)apply_period(1500, tick); ++version; }
        return;
    }
    bool clock_ok = cat_clock_active();
    bool ppi_ok = (sync.flags & CAT_SYNC_PPI) != 0;
    uint32_t age = UINT32_MAX;
    if (clock_ok && ppi_ok && sync.sampled) {
        uint32_t edge = NRF_TIMER1->CC[1];
        age = tick - edge;
        if (age > INT32_MAX) {
            /* PPI may have latched a SOF in the next HW period before this
             * TIMER3 IRQ finished. Verify against a fresh, owned counter; an
             * impossible future or genuinely stale edge must still fail closed.
             * Don't steer twice: the newer compare has its own pending IRQ. */
            uint32_t live_tick = cat_clock_now();
            clock_ok = cat_clock_active();
            if (clock_ok && live_tick - edge <= MAX_SOF_AGE_TICKS) return;
        }
    }
    if (!ppi_ok || !clock_ok) {
        if (!clock_ok) fault(3);
        sync.effective = 0;
        sync.fast = 0;
        if (NRF_TIMER3->CC[0] != 1500) (void)apply_period(1500, tick);
        ++version;
        return;
    }
    if (age > MAX_SOF_AGE_TICKS) {
        sync.effective = 0;
        sync.fast = 0;
        sync.reference_valid = 0;
        sync.pending_shift = 0;
        sync.shifts = 0;
        sync.shifted = 0;
        sync.stable = 0;
        sync.flags = (sync.flags | CAT_SYNC_FALLBACK | CAT_SYNC_WAIT) & ~(CAT_SYNC_LOCKED | CAT_SYNC_WRAP);
        sync.action = 9;
        (void)apply_period(1500, tick);
        ++version;
        return;
    }
    uint32_t elapsed = tick - sync.reference;
    int32_t baseline = 0;
    if (sync.reference_valid && elapsed >= 1 && elapsed <= FUTURE) {
        baseline = (int32_t)((elapsed * (uint32_t)sync.bias)/FUTURE -
                            ((elapsed - 1) * (uint32_t)sync.bias)/FUTURE);
    } else sync.flags &= ~CAT_SYNC_WRAP;
    int32_t fast = sync.fast;
    int32_t step = baseline;
    if (sync.effective == AUTO && sync.reference_valid && elapsed <= FUTURE) {
        if (fast < 0 && step >= 0) { --step; ++fast; }
        else if (fast > 0 && step <= 0) { ++step; --fast; }
    }
    uint32_t period = (uint32_t)(1500 + step);
    if (apply_period(period, tick)) {
        sync.fast = fast;
        if (step < 0) ++sync.short_count;
        else if (step > 0) ++sync.long_count;
        else ++sync.nominal_count;
    }
    ++version;
}

void cat_sync_apply_hop_before_rx(void)
{
    uint32_t shift = sync.pending_shift;
    if (!shift || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) return;
    sync.pending_shift = 0;
    if (shift >= 7 || sync.requested != AUTO || sync.suspended || sync.effective != AUTO ||
        !(sync.flags & CAT_SYNC_LOCKED) || !(sync.flags & CAT_SYNC_PPI) ||
        !(NRF_PPI->CHEN & MASK) || !route_matches() || !cat_clock_active()) return;
    air_channel_phase = (air_channel_phase + shift) % 7;
    m_esb_addr.rf_channel = air_hop_table[air_channel_phase];
    sync.last_shift = cat_clock_now();
    sync.shifted = 1;
    ++sync.shifts;
    ++version;
}

void cat_sync_off(void)
{
    sync.requested = 0;
    sync.effective = 0;
    sync.fast = 0;
    sync.pending_shift = 0;
    sync.reference_valid = 0;
    sync.shifts = 0;
    sync.shifted = 0;
    sync.flags &= CAT_SYNC_STOCK_FIRST | CAT_SYNC_PPI;
    release();
    sync.action = 1;
    ++version;
}

void cat_sync_suspend(void)
{
    sync.suspended = 1;
    sync.effective = 0;
    sync.fast = 0;
    sync.pending_shift = 0;
    sync.reference_valid = 0;
    sync.stable = 0;
    sync.flags = (sync.flags | CAT_SYNC_WAIT | CAT_SYNC_FALLBACK) & ~(CAT_SYNC_LOCKED | CAT_SYNC_WRAP);
    release();
    ++version;
}

void cat_sync_resume(void)
{
    sync.sampled = 0;
    sync.last_sample_frame = 0xffff;
    sync.frame = 0xffff;
    sync.capture = 0;
    sync.error = 0;
    sync.stable = 0;
    sync.shifted = 0;
    sync.shifts = 0;
    sync.last_period_tick = cat_clock_now();
    sync.period = sync.previous_period = NRF_TIMER3->CC[0];
    sync.flags &= ~(CAT_SYNC_CAPTURE | CAT_SYNC_LOCKED | CAT_SYNC_WRAP);
    __DMB();
    sync.suspended = 0; /* USB IRQ sees only the fully reset observation state. */
    cat_sync_prepare();
    ++version;
}

static void u16(uint8_t *out, uint32_t value) { out[0] = value; out[1] = value >> 8; }
static void u32(uint8_t *out, uint32_t value)
{ for (uint32_t i = 0; i < 4; ++i) out[i] = value >> (8*i); }

__attribute__((optimize("Oz")))
void cat_sync_report(uint8_t out[64])
{
    /* Main/USB readers cannot preempt a writer at RADIO/TIMER3 priority. A
     * generation retry avoids masking IRQs while copying a status snapshot. */
    sync_state_t snapshot;
    uint32_t before;
    do {
        before = version;
        uint32_t *to = (void *)&snapshot;
        const volatile uint32_t *from = (const volatile void *)&sync;
        for (uint32_t i = 0; i < sizeof(snapshot)/4; ++i) to[i] = from[i];
        __DMB();
    } while (before != version);
    for (uint32_t i = 0; i < 64; ++i) out[i] = 0;
    out[0] = 0xff; out[1] = 0xaa; out[2] = 61; /* AA uses byte 63, unlike padded pages. */
    u32(out+3, 0x32534d57); out[7] = 1; out[8] = 9;
    out[9] = snapshot.requested; out[10] = snapshot.effective;
    u16(out+11, snapshot.phase); out[13] = snapshot.flags;
    out[14] = (snapshot.action & 15) | ((snapshot.flags >> 4) & 0x70);
    out[15] = snapshot.fault;
    u16(out+16, snapshot.requested == AUTO ? 1 : 0xffff);
    u16(out+18, snapshot.frame); u16(out+20, snapshot.capture);
    u16(out+22, (uint32_t)snapshot.error); u16(out+24, snapshot.period); u16(out+26, snapshot.frame_delta);
    u32(out+28, snapshot.sof); u32(out+32, snapshot.missed); u32(out+36, snapshot.epochs);
    u32(out+40, snapshot.short_count); u32(out+44, snapshot.long_count); u32(out+48, snapshot.nominal_count);
    u16(out+52, snapshot.maximum); u16(out+54, snapshot.anchor);
    u32(out+56, snapshot.stable); u32(out+60, snapshot.ownership_faults);
}

uint32_t cat_sync_plan_status(void)
{
    return sync.plan | ((sync.shifts & 15u) << 4);
}

