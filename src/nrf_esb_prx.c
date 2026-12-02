/*
 * Dongle: receiving a tracker packet and answering it.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   RADIO_IRQHandler          0x2002F3E4 (runs from RAM; load copy at 0x50218)
 *   on_radio_disabled_rx      0x3BDC8
 *   on_radio_disabled_rx_ack  0x3BF34
 *   clear_events_restart_rx   0x366B4
 *   nrf_esb_start_rx          0x42348
 *   nrf_esb_halt              0x420D8
 *   nrf_esb_set_rf_channel    0x42328
 *   rx_fifo_push_rfbuf        0x46C24
 *   nrf_esb_read_rx_payload   0x42220
 *   nrf_esb_write_payload     0x423E8
 *   SWI1_EGU1_IRQHandler      0x28330
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * This is nrf_esb.c of nRF5 SDK 15.2 with Valve's changes.  A comment that starts
 * with "Valve:" marks code the SDK does not have.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_sync.h"
#include "cat_hop.h"
#include "cat_runtime.h"
#include "cat_fem.h"
#include "cat_radio.h"
#include "cat_diag.h"
#include "cat_rx_window.h"
#include "cat_rx_handoff.h"
#include "cat_power.h"

#define ESB_EVT_IRQ SWI1_EGU1_IRQn

/* RADIO-STOP-001: an iteration bound, deliberately independent of a timer or
 * interrupt that might itself be masked. This is not a calibrated duration. */
#define RADIO_DISABLE_POLL_LIMIT 1024u

static void wait_for_radio_disabled(void)
{
    for (uint32_t left = RADIO_DISABLE_POLL_LIMIT; left != 0; --left) {
        if (NRF_RADIO->EVENTS_DISABLED != 0) {
            return;
        }
    }
    /* Do not return a fictitious IDLE state or re-enable RX on broken hardware.
     * A system reset preserves flash configuration and pairing records. */
    __enable_irq();
    NVIC_SystemReset();
}

/*
 * The radio interrupt.
 *
 * Valve: the ADDRESS branch.  It runs when the address of an incoming packet has
 * just been received, long before the packet ends, and chooses the power of the
 * acknowledgement: a packet that is on time (not later than the steering target
 * plus 6 microseconds) is answered at m_tx_power_on_time, a later one at the power
 * left by the previous exchange, m_tx_power_default.
 */
/* The stock vector points into the startup-copied RAM section, not flash.
 * Keep ADDRESS handling available during NVMC operations, as in the original. */
__attribute__((section(".ramfunc.radio_irq"))) void RADIO_IRQHandler(void)
{
    if (NRF_RADIO->EVENTS_ADDRESS && (NRF_RADIO->INTENSET & RADIO_INTENSET_ADDRESS_Msk)) {
        NRF_RADIO->INTENCLR = RADIO_INTENCLR_ADDRESS_Msk;
        (void)NRF_RADIO->INTENCLR;
        NRF_RADIO->EVENTS_ADDRESS = 0;
        (void)NRF_RADIO->EVENTS_ADDRESS;
        if (ARRIVAL_US <= m_steering_target + ON_TIME_MARGIN_US) {
            cat_power_radio_write(m_tx_power_on_time);
        }
        cat_rx_window_address();
        return;
    }
    if (NRF_RADIO->EVENTS_DISABLED && (NRF_RADIO->INTENSET & RADIO_INTENSET_DISABLED_Msk)) {
        NRF_RADIO->EVENTS_DISABLED = 0;
        if (on_radio_disabled) {
            on_radio_disabled();
        }
    }
}

/* Drop what was received and listen again on the same channel. */
void clear_events_restart_rx(void)
{
    cat_fem_receive();
    NRF_RADIO->SHORTS = m_radio_shorts_common;
    NRF_RADIO->PACKETPTR = (uint32_t)m_rx_payload_buffer;
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_DISABLE = 1;

    wait_for_radio_disabled();

    cat_power_radio_write(m_tx_power_default); /* Valve cache, CAT channel ceiling */
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->SHORTS = m_radio_shorts_common | RADIO_SHORTS_DISABLED_TXEN_Msk;

    /* Valve: arm the ADDRESS interrupt for the next packet. */
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->EVENTS_END = 0;
    NRF_RADIO->EVENTS_ADDRESS = 0;
    NRF_RADIO->INTENSET = RADIO_INTENSET_ADDRESS_Msk;

    NRF_RADIO->TASKS_RXEN = 1;
}

/*
 * A packet has been received and the radio is already ramping up to transmit the
 * acknowledgement (shortcut DISABLED -> TXEN).  Everything here must finish before
 * the ramp-up ends.
 */
void on_radio_disabled_rx(void)
{
    bool send_rx_event = true;
    bool repeated = false;
    uint32_t arrival_us = ARRIVAL_US; /* Valve */
    uint8_t pipe = (uint8_t)cat_radio_logical_pipe(NRF_RADIO->RXMATCH);
    uint8_t *ack = cat_radio_ack_buffer(pipe);
    if (!ack) {
        clear_events_restart_rx(); cat_diag_rejected_rx();
        cat_rx_window_reject(); cat_hop_after_rx_rejected(); return;
    }
    pipe_info_t *p_pipe_info = &m_rx_pipe_info[pipe];

    m_count_rx++;

    if (NRF_RADIO->CRCSTATUS == 0) {
        clear_events_restart_rx();
        m_count_crc_bad++;
        cat_diag_rejected_rx();
        cat_rx_window_reject();
        cat_hop_after_rx_rejected();
        return;
    }

    /* CAT RX-LENGTH-001: LENGTH is not a software buffer bound. Reject an
     * overlength frame before duplicate history, ACK construction or copying.
     * MAXLEN remains 32; valid packets follow the original path unchanged. */
    if (m_rx_payload_buffer[0] > NRF_ESB_MAX_PAYLOAD_LENGTH) {
        clear_events_restart_rx();
        cat_diag_rejected_rx();
        cat_rx_window_reject();
        cat_hop_after_rx_rejected();
        return;
    }

    /*
     * Valve: a packet that comes too early is not acknowledged at all, although it
     * was received correctly.  After one refusal the limit is 5 microseconds
     * stricter until two packets in a row pass it.
     */
    if (arrival_us < (m_early_guard_widened ? EARLY_GUARD_WIDENED_US : EARLY_GUARD_US)) {
        m_early_guard_widened = 1;
        m_on_time_streak = 0;
        clear_events_restart_rx();
        cat_diag_rejected_rx();
        cat_rx_window_reject();
        cat_hop_after_rx_rejected();
        return;
    }
    repeated=NRF_RADIO->RXCRC==p_pipe_info->crc &&
        p_pipe_info->pid==(m_rx_payload_buffer[1]>>1);
    if (!repeated && !cat_rx_handoff_has_space()) {
        /* Do not ACK a packet for which no storage was reserved. Leave PID/CRC
         * history unchanged: a later retry must still be admitted as new.
         * Already accepted duplicates need no new slot and still get an ACK. */
        ++cat_rx_handoff_full; /* Exceptional path only, no extra per-RX increment. */
        clear_events_restart_rx();
        cat_diag_rejected_rx();
        cat_rx_window_reject();
        cat_hop_after_rx_rejected();
        return;
    }
    /* The same CRC and packet ID again: the tracker did not get our acknowledgement. */
    if (repeated) {
        send_rx_event = false;
        m_count_repeats++; /* Valve */
    }
    p_pipe_info->pid = m_rx_payload_buffer[1] >> 1;
    p_pipe_info->crc = (uint16_t)NRF_RADIO->RXCRC;

    /* After the acknowledgement the radio returns to reception by itself. */
    NRF_RADIO->SHORTS = m_radio_shorts_common | RADIO_SHORTS_DISABLED_RXEN_Msk;

    if (!repeated) {
        /* Valve: the answer is built here, in the interrupt, not taken from a queue.
         * For a repeated packet the previous answer is sent again as it is. */
        ack[1] = m_rx_payload_buffer[1] & 0xFEu;
        air_build_ack(m_rx_payload_buffer[2], pipe);
    }

    /* Valve: the steering bit, the lowest bit of the second header byte.  1 tells
     * the tracker that its packet came before the target and it should move later. */
    if (m_steering_enabled) {
        if (arrival_us < m_steering_target) {
            ack[1] |= 1u;
        } else {
            ack[1] &= 0xFEu;
        }
    }

    /* Valve: keep the tick away while the acknowledgement is on the air, because
     * the tick stops the radio.  By default this is done only for pipes 0 and 1;
     * the console switch "Soft window close fix" extends it to every pipe. */
    if (!cat_hop_rx_deferred()) {
        if (m_soft_window_close_fix) {
            NVIC_DisableIRQ(TIMER3_IRQn);
        } else {
            air_tick_irq_mask_for_pipe(pipe);
        }
    }

    m_nrf_esb_mainstate = NRF_ESB_STATE_PRX_SEND_ACK;
    NRF_RADIO->TXADDRESS = pipe;
    NRF_RADIO->PACKETPTR = (uint32_t)ack;
    on_radio_disabled = on_radio_disabled_rx_ack;

    if (++m_on_time_streak > 1) {
        m_early_guard_widened = 0;
    }

    if (send_rx_event) {
        rx_fifo_push_rfbuf(pipe, p_pipe_info->pid);
        NVIC_SetPendingIRQ(ESB_EVT_IRQ);
    }
}

/* The acknowledgement has been sent; the radio is ramping up to receive again. */
void on_radio_disabled_rx_ack(void)
{
    cat_diag_finish_ack(); /* TX has ended; do not extend ACK preparation. */
    air_tick_irq_enable();                   /* Valve */
    cat_power_radio_write(m_tx_power_default); /* Valve cache, CAT channel ceiling */
    NRF_RADIO->SHORTS = m_radio_shorts_common | RADIO_SHORTS_DISABLED_TXEN_Msk;
    NRF_RADIO->PACKETPTR = (uint32_t)m_rx_payload_buffer;
    on_radio_disabled = on_radio_disabled_rx;
    m_nrf_esb_mainstate = NRF_ESB_STATE_PRX;
    cat_rx_window_begin();
    if (cat_runtime_active()) cat_hop_after_ack();
}

uint32_t nrf_esb_start_rx(void)
{
    if (!cat_fem_prepare_rx()) return NRF_ERROR_BUSY;
    NRF_RADIO->INTENCLR = 0xFFFFFFFF;
    NRF_RADIO->EVENTS_DISABLED = 0;
    on_radio_disabled = cat_fem_rx_callback();
    NRF_RADIO->EVENTS_DISABLED = 0;

    NRF_RADIO->SHORTS = m_radio_shorts_common | RADIO_SHORTS_DISABLED_TXEN_Msk;
    NRF_RADIO->INTENSET = RADIO_INTENSET_DISABLED_Msk;
    NRF_RADIO->EVENTS_ADDRESS = 0;                    /* Valve */
    NRF_RADIO->INTENSET = RADIO_INTENSET_ADDRESS_Msk; /* Valve */
    m_nrf_esb_mainstate = NRF_ESB_STATE_PRX;

    cat_sync_apply_hop_before_rx();
    cat_diag_rx_begin();
    NRF_RADIO->RXADDRESSES = cat_radio_rx_mask(m_esb_addr.rx_pipes_enabled);
    NRF_RADIO->FREQUENCY = m_esb_addr.rf_channel;
    NRF_RADIO->PACKETPTR = (uint32_t)m_rx_payload_buffer;

    cat_rx_window_begin();

    NVIC_ClearPendingIRQ(RADIO_IRQn);
    NVIC_EnableIRQ(RADIO_IRQn);

    /* Valve: with the fix the acknowledgement starts 136 microseconds after the
     * packet ends; without it the gap is the transmitter ramp-up time. */
    NRF_RADIO->TIFS = m_ack_timing_fix ? ACK_TIMING_FIX_TIFS_US : 0;

    /* Valve: fast ramp-up for this start of reception only. */
    NRF_RADIO->MODECNF0 = RADIO_MODECNF0_RU_Fast;
    NRF_RADIO->TASKS_RXEN = 1;
    (void)NRF_RADIO->TASKS_RXEN;
    NRF_RADIO->MODECNF0 = RADIO_MODECNF0_RU_Default;

    cat_power_radio_write(m_tx_power_default); /* Valve cache, CAT channel ceiling */
    return NRF_SUCCESS;
}

/* Valve: stop the radio whatever it is doing, an acknowledgement in progress
 * included.  The SDK's nrf_esb_stop_rx() refuses outside the receive states. */
uint32_t nrf_esb_halt(void)
{
    NVIC_DisableIRQ(RADIO_IRQn);
    cat_diag_finish_ack(); /* Count an already received packet even if TX is cut. */

    NRF_RADIO->SHORTS = 0;
    NRF_RADIO->INTENCLR = 0xFFFFFFFF;
    (void)NRF_RADIO->INTENCLR;
    on_radio_disabled = 0;
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_DISABLE = 1;

    wait_for_radio_disabled();

    cat_fem_receive();
    m_nrf_esb_mainstate = NRF_ESB_STATE_IDLE;
    NRF_RADIO->EVENTS_ADDRESS = 0;
    NVIC_ClearPendingIRQ(RADIO_IRQn);
    NVIC_EnableIRQ(TIMER3_IRQn);
    NVIC_EnableIRQ(RADIO_IRQn);
    return NRF_SUCCESS;
}

static inline __attribute__((always_inline)) uint32_t select_rf_channel(uint32_t channel)
{
    if (m_nrf_esb_mainstate != NRF_ESB_STATE_IDLE) {
        return NRF_ERROR_BUSY;
    }
    if (channel > NRF_ESB_MAX_RF_CHANNEL) {
        return NRF_ERROR_INVALID_PARAM;
    }
    m_esb_addr.rf_channel = (uint8_t)channel;
    return NRF_SUCCESS;
}

uint32_t nrf_esb_set_rf_channel(uint32_t channel)
{
    return select_rf_channel(channel);
}

static volatile uint8_t restart_status;
uint8_t cat_hop_restart_status(void) { return restart_status; }

void nrf_esb_open_current_hop(void)
{
    if (select_rf_channel(air_hop_table[air_channel_phase]) != NRF_SUCCESS) {
        restart_status |= 1u;
        return;
    }
    if (nrf_esb_start_rx() != NRF_SUCCESS) restart_status |= 2u;
}

/*
 * Keep the received packet for the layer above.
 *
 * Valve had one place, overwritten by the next packet. CAT RX-HANDOFF-001: four
 * owned slots (cat_rx_handoff.c); on_radio_disabled_rx reserves one before the
 * packet is acknowledged, so nothing that was queued is ever replaced.
 *
 * CAT RX-LENGTH-001 restores the bound missing from Valve's copy. An invalid item
 * uses the existing air_radio_event width-rejection path (length 33, device pipe).
 */
uint32_t rx_fifo_push_rfbuf(uint8_t pipe, uint8_t pid)
{
    return cat_rx_handoff_push(pipe,pid);
}

/* Valve: no interrupt lock around the copy, unlike the SDK. */
uint32_t nrf_esb_read_rx_payload(nrf_esb_payload_t *p_payload)
{
    return cat_rx_handoff_read(p_payload);
}

/*
 * Valve: what is left of the SDK function is "put this into the acknowledgement
 * that is being prepared".  It is called from the radio interrupt, between the
 * end of a packet and the start of the acknowledgement.  The pipe of the payload
 * is not used: the acknowledgement goes to the pipe the packet came from.
 */
uint32_t nrf_esb_write_payload(nrf_esb_payload_t const *p_payload)
{
    uint8_t *ack = cat_radio_ack_buffer(p_payload->pipe);
    if (!ack) return NRF_ERROR_INVALID_LENGTH;
    if (p_payload->length > NRF_ESB_MAX_PAYLOAD_LENGTH) {
        ack[0] = 0;
        return NRF_ERROR_INVALID_LENGTH;
    }
    ack[0] = p_payload->length;
    __aeabi_memcpy(&ack[2], p_payload->data, p_payload->length);
    m_count_ack_payloads++;
    return NRF_SUCCESS;
}

/*
 * Runs after the radio interrupt, at a lower priority: tells the layer above that
 * a packet has been received.  The SDK's "sent" and "failed" events are gone.
 */
void SWI1_EGU1_IRQHandler(void)
{
    /* A pended interrupt can coalesce. Queue ownership is the truth.
     * One packet per invocation bounds work; another pending slot re-pends SWI.
     * RADIO stays enabled throughout the copy. Diagnostic folding is LAST. */
    if (m_esb_initialized && m_event_handler && cat_rx_handoff_pending()) {
        const nrf_esb_evt_t event={.evt_id=NRF_ESB_EVENT_RX_RECEIVED};
        m_event_handler(&event);
        if (cat_rx_handoff_pending()) NVIC_SetPendingIRQ(ESB_EVT_IRQ);
    }
}
