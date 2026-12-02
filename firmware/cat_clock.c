#include "nrf.h"
#include "cat_clock.h"

extern bool nrf_sdh_is_enabled(void);
#define CHANNEL 3u
#define CHANNEL_MASK (1u << CHANNEL)
/* nRF52840 SVD/PS: TIMER PRESCALER resets to 4, MODE/BITMODE/SHORTS/INTEN to 0. */
#define PRESCALER_RESET 4u

static volatile struct { uint32_t owned, active, fault, last, first, empty; } clock_state;

static bool timer_task(uint32_t address)
{
    return address >= (uint32_t)&NRF_TIMER1->TASKS_START &&
        address <= (uint32_t)&NRF_TIMER1->TASKS_CAPTURE[3];
}

static bool foreign_route(bool allow_ours)
{
    uint32_t enabled = NRF_PPI->CHEN;
    while (enabled) {
        uint32_t channel = (uint32_t)__builtin_ctz(enabled);
        enabled &= enabled - 1;
        uint32_t fork = NRF_PPI->FORK[channel].TEP;
        uint32_t eep = channel < 20 ? NRF_PPI->CH[channel].EEP : 0;
        uint32_t tep = channel < 20 ? NRF_PPI->CH[channel].TEP : 0;
        if (allow_ours && channel == CHANNEL &&
            eep == (uint32_t)&NRF_TIMER3->EVENTS_COMPARE[0] &&
            tep == (uint32_t)&NRF_TIMER1->TASKS_COUNT && fork == 0) continue;
        /* Reserved paired timestamp capture, never a second COUNT producer. */
        if (allow_ours && channel == 6 &&
            eep == (uint32_t)&NRF_USBD->EVENTS_SOF &&
            tep == (uint32_t)&NRF_TIMER3->TASKS_CAPTURE[4] &&
            fork == (uint32_t)&NRF_TIMER1->TASKS_CAPTURE[1]) continue;
        if (timer_task(tep) || timer_task(fork) ||
            (eep >= (uint32_t)&NRF_TIMER1->EVENTS_COMPARE[0] &&
             eep <= (uint32_t)&NRF_TIMER1->EVENTS_COMPARE[3])) return true;
    }
    return false;
}

static bool matches(void)
{
    return NRF_TIMER1->MODE == TIMER_MODE_MODE_Counter &&
        NRF_TIMER1->BITMODE == TIMER_BITMODE_BITMODE_32Bit && NRF_TIMER1->PRESCALER == 0 && NRF_TIMER1->SHORTS == 0 &&
        NRF_TIMER1->INTENSET == 0 && !(NVIC->ISER[0] & (1u << TIMER1_IRQn)) &&
        (NRF_PPI->CHEN & CHANNEL_MASK) &&
        NRF_PPI->CH[CHANNEL].EEP == (uint32_t)&NRF_TIMER3->EVENTS_COMPARE[0] &&
        NRF_PPI->CH[CHANNEL].TEP == (uint32_t)&NRF_TIMER1->TASKS_COUNT &&
        NRF_PPI->FORK[CHANNEL].TEP == 0 && !foreign_route(true);
}

bool cat_clock_active(void) { return clock_state.active != 0; }
uint32_t cat_clock_last_tick(void) { return clock_state.last; }

bool cat_clock_begin(void)
{
    if (nrf_sdh_is_enabled() || __get_IPSR()) return false;
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    if (clock_state.owned) {
        bool valid = matches();
        clock_state.active = valid;
        if (!valid) clock_state.fault = 2;
        __set_PRIMASK(mask);
        return valid;
    }
    if (NRF_TIMER3->MODE != TIMER_MODE_MODE_Timer ||
        NRF_TIMER3->BITMODE != TIMER_BITMODE_BITMODE_16Bit || NRF_TIMER3->PRESCALER != 4 ||
        NRF_TIMER3->SHORTS != TIMER_SHORTS_COMPARE0_CLEAR_Msk ||
        NRF_TIMER3->CC[0] < 1499 || NRF_TIMER3->CC[0] > 1501 ||
        (NRF_PPI->CHEN & CHANNEL_MASK) || NRF_PPI->CH[CHANNEL].EEP ||
        NRF_PPI->CH[CHANNEL].TEP || NRF_PPI->FORK[CHANNEL].TEP ||
        NRF_TIMER1->MODE || NRF_TIMER1->BITMODE || NRF_TIMER1->PRESCALER != PRESCALER_RESET || NRF_TIMER1->SHORTS ||
        NRF_TIMER1->INTENSET || (NVIC->ISER[0] & (1u << TIMER1_IRQn)) || foreign_route(false)) {
        clock_state.fault = 1;
        __set_PRIMASK(mask);
        return false;
    }
    NRF_TIMER1->TASKS_STOP = 1;
    NRF_TIMER1->MODE = TIMER_MODE_MODE_Counter;
    NRF_TIMER1->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
    NRF_TIMER1->PRESCALER = 0;
    NRF_TIMER1->SHORTS = 0;
    NRF_TIMER1->TASKS_CLEAR = 1;
    NRF_TIMER1->TASKS_START = 1;
    NRF_PPI->CH[CHANNEL].EEP = (uint32_t)&NRF_TIMER3->EVENTS_COMPARE[0];
    NRF_PPI->CH[CHANNEL].TEP = (uint32_t)&NRF_TIMER1->TASKS_COUNT;
    NRF_PPI->FORK[CHANNEL].TEP = 0;
    NRF_PPI->CHENSET = CHANNEL_MASK;
    __DMB();
    clock_state.owned = 1;
    clock_state.active = matches();
    clock_state.fault = clock_state.active ? 0 : 2;
    clock_state.last = 0;
    clock_state.first = 1;
    clock_state.empty = 0;
    __set_PRIMASK(mask);
    return clock_state.active != 0;
}

void cat_clock_end(void)
{
    if (nrf_sdh_is_enabled()) {
        clock_state.active = 0;
        clock_state.owned = 0;
        clock_state.fault = 4;
        return;
    }
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    clock_state.active = 0;
    if (clock_state.owned) {
        if (matches()) {
            NRF_PPI->CHENCLR = CHANNEL_MASK;
            NRF_PPI->CH[CHANNEL].EEP = 0;
            NRF_PPI->CH[CHANNEL].TEP = 0;
            NRF_PPI->FORK[CHANNEL].TEP = 0;
            NRF_TIMER1->TASKS_STOP = 1;
            NRF_TIMER1->TASKS_CLEAR = 1;
            NRF_TIMER1->MODE = TIMER_MODE_MODE_Timer;
            NRF_TIMER1->BITMODE = TIMER_BITMODE_BITMODE_16Bit;
            NRF_TIMER1->PRESCALER = PRESCALER_RESET;
        } else {
            clock_state.fault = 2; /* Do not overwrite somebody else's route. */
        }
    }
    clock_state.owned = 0;
    __set_PRIMASK(mask);
}

uint32_t cat_clock_now(void)
{
    if (!clock_state.active) return 0;
    if (nrf_sdh_is_enabled()) {
        clock_state.active = 0;
        clock_state.fault = 4;
        return 0;
    }
    if (!matches()) {
        clock_state.active = 0;
        clock_state.fault = 2;
        return 0;
    }
    NRF_TIMER1->TASKS_CAPTURE[0] = 1;
    return NRF_TIMER1->CC[0];
}

uint32_t cat_clock_elapsed_ticks(void)
{
    if (!clock_state.active) return 1;
    uint32_t now = cat_clock_now();
    if (!clock_state.active) return 1;
    uint32_t elapsed = now - clock_state.last;
    clock_state.last = now;
    if (elapsed) {
        clock_state.empty = 0;
        clock_state.first = 0;
        return elapsed;
    }
    bool first = clock_state.first != 0;
    clock_state.first = 0;
    /* An already-pending compare at initial attach was not counted by PPI yet.
     * Keep the original one-tick behavior for that first callback only. */
    if (first) return 1;
    /* A newer compare can arrive after the IRQ cleared EVENTS_COMPARE0 but
     * before it captured COUNT. Its period was already consumed, yet its IRQ
     * remains pending. One zero-delta callback is therefore a no-op, not a
     * stopped clock and not another hop. Repeated empty callbacks fail closed. */
    if (++clock_state.empty < 2) return 0;
    clock_state.active = 0;
    clock_state.fault = 3;
    return 1;
}
