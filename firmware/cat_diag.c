/* C5 per-hop link counters. Count all nonempty CRC-good
 * logical-pipe-2 ACK-requested uplinks (length 1..32), not only selected
 * REPORT sizes. This is before CCM and includes repeats/early rejections;
 * it is neither authenticated REPORT delivery nor RF packet error rate.
 * CRC-bad scope and all radio/queue/ACK behavior remain unchanged.
 */
/* One new counter increment per receive event. RSSI is sampled on each hop's
 * 16th valid uplink; totals/sample counts are derived only by cold GET handlers.
 * Successful receptions are counted after ACK completion (or its explicit
 * abort), not in the packet->ACK preparation window. Rejected RX has no ACK.
 *
 * C3-RSSI-RX-SAMPLE-001: SHORTS keeps ADDRESS_RSSISTART during the ACK, and the
 * PS raises ADDRESS for a sent address too, while it defines an RSSI sample
 * only in RX. After an ACK, RSSISAMPLE may therefore describe the ACK's own
 * transmission. Use the RX value which stock code already copied before the
 * ACK address (rx_fifo_push_rfbuf). A repeat has no such copy, so a due sample
 * waits for the next new packet of the same hop.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_radio.h"
#include "cat_sync.h"
#include "cat_hop.h"
#include "cat_diag.h"
#include "cat_rx_handoff.h"

typedef struct {
    uint32_t valid[7], crc_bad[7], invalid_packet, invalid_phase;
    uint8_t latest[7];
} diag_snapshot_t;
static volatile diag_snapshot_t counters;
static uint32_t ready, selected, receive_hop, due, seen_rx_events;

void cat_diag_reset(void)
{
    volatile uint32_t *words = (volatile void *)&counters;
    for (uint32_t i = 0; i < sizeof(counters)/4; ++i) words[i] = 0;
    selected = 0; receive_hop = 7; due = 0; seen_rx_events = m_count_rx_events; ready = 1;
}

void cat_diag_rx_begin(void) { if (ready) receive_hop = air_channel_phase; }
bool cat_diag_select(uint32_t hop) { if (hop >= 7) return false; selected = hop; return true; }
uint32_t cat_diag_selected(void) { return selected; }

static void record_rx(uint32_t acked)
{
    if (!ready) return;
    /* A newly published RX payload increments m_count_rx_events;
     * a repeated packet leaves both unchanged. Track every ACK, not only due
     * ones, so an older copy is never taken for a later repeat. */
    uint32_t fresh = 1;
    if (acked) {
        uint32_t events = m_count_rx_events;
        fresh = events != seen_rx_events;
        seen_rx_events = events;
    }
    uint32_t hop = receive_hop;
    if (hop >= 7) { ++counters.invalid_phase; return; }
    if (!NRF_RADIO->CRCSTATUS) { ++counters.crc_bad[hop]; return; }
    uint32_t length = m_rx_payload_buffer[0], s1 = m_rx_payload_buffer[1];
    if ((length == 0 || length > 32) ||
        !(s1 & 1u) || s1 > 7 || cat_radio_logical_pipe(NRF_RADIO->RXMATCH) != 2) {
        ++counters.invalid_packet; return;
    }
    uint32_t count = ++counters.valid[hop], bit = 1u << hop;
    if (!(count & 15u)) due |= bit;
    if (!(due & bit) || !fresh) return;
    due &= ~bit;
    counters.latest[hop] = acked ? cat_rx_handoff_rssi() : (uint8_t)NRF_RADIO->RSSISAMPLE;
}

/* No TX followed a rejected packet: RSSISAMPLE still holds its RX sample. */
void cat_diag_rejected_rx(void) { record_rx(0); }
void cat_diag_finish_ack(void)
{
    if (m_nrf_esb_mainstate == NRF_ESB_STATE_PRX_SEND_ACK) record_rx(1);
}

static uint32_t event_stamp(void)
{
    uint32_t sum = 0;
    const volatile uint32_t *words = (const volatile void *)&counters;
    for (uint32_t i = 0; i < 16; ++i) sum += words[i];
    return sum;
}

static void put(uint8_t *out, uint32_t value, uint32_t bytes)
{ for (uint32_t i = 0; i < bytes; ++i) out[i] = value >> (8*i); }

void cat_diag_report(uint8_t out[64], uint32_t command)
{
    diag_snapshot_t view;
    uint32_t stamp;
    /* One increment also supplies an implicit generation. A main reader cannot
     * preempt the IRQ writer, so a changed sum retries a torn snapshot without
     * disabling RADIO or adding another ISR counter. 2^32 events cannot occur
     * during this bounded memory copy. Hardware RX timing remains unmeasured. */
    do {
        stamp = event_stamp();
        uint32_t *to = (void *)&view;
        const volatile uint32_t *from = (const volatile void *)&counters;
        for (uint32_t i = 0; i < sizeof(view)/4; ++i) to[i] = from[i];
        __DMB();
    } while (stamp != event_stamp());
    for (uint32_t i = 0; i < 64; ++i) out[i] = 0;
    out[0] = 0xff; out[1] = command; out[2] = 60;
    if (command == 0xc5) {
        put(out+3, 0x31434857u, 4); out[7] = 1; out[8] = 1; out[9] = 7; out[10] = 24;
        for (uint32_t i = 0; i < 7; ++i) {
            put(out+11+6*i, view.valid[i], 3);
            put(out+14+6*i, view.crc_bad[i], 3);
        }
        out[53] = cat_sync_plan_status();
        out[63] = cat_hop_restart_status();
        return;
    }
    uint32_t hop = selected < 7 ? selected : 0;
    uint32_t samples = (view.valid[hop] >> 4) & 0x7fffffu;
    uint32_t total = 0, total_samples = 0, invalid = view.invalid_packet;
    put(out+3, 0x31525357u, 4); out[7] = 1; out[8] = 3;
    out[9] = hop; out[10] = air_hop_table[hop];
    put(out+11, samples*16u, 4); put(out+15, samples, 4); put(out+19, samples*view.latest[hop], 4);
    for (uint32_t i = 23; i <= 26; ++i) out[i] = view.latest[hop];
    for (uint32_t i = 0; i < 7; ++i) {
        total += view.valid[i]; invalid += view.crc_bad[i];
        uint32_t count = (view.valid[i] >> 4) & 0x7fffffu;
        total_samples += count;
        out[43+i] = view.latest[i]; out[50+i] = count;
    }
    put(out+27, total, 4); put(out+31, total_samples, 4);
    put(out+35, invalid, 4); put(out+39, view.invalid_phase, 4);
    put(out+57, total, 4); out[61] = 1; out[62] = 1;
}
