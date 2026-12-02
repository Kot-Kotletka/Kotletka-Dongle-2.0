/*
 * Dongle: setting up nrf_esb.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   nrf_esb_init                      0x42154
 *   nrf_esb_disable                   0x42068
 *   nrf_esb_set_pipe_address          0x42268
 *   reset_fifos                       0x46AE0
 *   update_radio_parameters           0x48F08
 *   update_radio_bitrate              0x48EF4
 *   update_radio_tx_power             0x48F84
 *   update_rf_payload_format_esb_dpl  0x48F98
 *   bytewise_bit_swap                 0x461A8
 * Names: nrf_esb_set_pipe_address is invented; the others are the SDK's.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * This is nrf_esb.c of nRF5 SDK 15.2 with Valve's changes.  A comment that starts
 * with "Valve:" marks code the SDK does not have.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"
#include "cat_power.h"
#include "cat_radio.h"
#include "cat_rx_handoff.h"

#define ESB_EVT_IRQ SWI1_EGU1_IRQn
#define ESB_IRQ_PRIORITY_MSK 0x07u
#define RETRANSMIT_DELAY_MIN 135u

/* Valve: the time of every received address, for air_host: see ARRIVAL_US. */
#define ARRIVAL_PPI_CHANNEL 2
#define ARRIVAL_TIMER_CAPTURE 5

static bool update_radio_protocol(void)
{
    switch (m_config_local.protocol) {
    case NRF_ESB_PROTOCOL_ESB_DPL:
        update_rf_payload_format = update_rf_payload_format_esb_dpl;
        break;
    default: /* Valve: the fixed-length format of the SDK is gone */
        return false;
    }
    return true;
}

static bool update_radio_crc(void)
{
    switch (m_config_local.crc) {
    case NRF_ESB_CRC_16BIT:
        NRF_RADIO->CRCINIT = 0xFFFFu;
        NRF_RADIO->CRCPOLY = 0x11021u;
        break;
    case NRF_ESB_CRC_8BIT:
        NRF_RADIO->CRCINIT = 0xFFu;
        NRF_RADIO->CRCPOLY = 0x107u;
        break;
    case NRF_ESB_CRC_OFF:
        break;
    default:
        return false;
    }
    NRF_RADIO->CRCCNF = m_config_local.crc;
    return true;
}

void update_radio_tx_power(void)
{
    m_config_local.tx_output_power = cat_power_initial_value(m_config_local.tx_output_power);
    cat_power_radio_write(m_config_local.tx_output_power);
}

/* Valve: the SDK also derives timing constants from the bit rate here. */
static bool update_radio_bitrate(void)
{
    NRF_RADIO->MODE = m_config_local.bitrate;
    return true;
}

/*
 * 6-bit length, 3-bit S1 (PID and no-acknowledgement flag); at most 32 bytes of
 * data, big-endian address.
 */
void update_rf_payload_format_esb_dpl(uint32_t payload_length)
{
    (void)payload_length;
    NRF_RADIO->PCNF0 = (0u << RADIO_PCNF0_S0LEN_Pos) | (6u << RADIO_PCNF0_LFLEN_Pos) |
                       (3u << RADIO_PCNF0_S1LEN_Pos);
    NRF_RADIO->PCNF1 = (RADIO_PCNF1_WHITEEN_Disabled << RADIO_PCNF1_WHITEEN_Pos) |
                       (RADIO_PCNF1_ENDIAN_Big << RADIO_PCNF1_ENDIAN_Pos) |
                       ((uint32_t)(m_esb_addr.addr_length - 1u) << RADIO_PCNF1_BALEN_Pos) |
                       (0u << RADIO_PCNF1_STATLEN_Pos) |
                       (NRF_ESB_MAX_PAYLOAD_LENGTH << RADIO_PCNF1_MAXLEN_Pos);
}

bool update_radio_parameters(void)
{
    bool params_valid = true;

    update_radio_tx_power();
    params_valid &= update_radio_bitrate();
    params_valid &= update_radio_protocol();
    params_valid &= update_radio_crc();
    update_rf_payload_format(m_config_local.payload_length);
    params_valid &= (m_config_local.retransmit_delay >= RETRANSMIT_DELAY_MIN);
    return params_valid;
}

void reset_fifos(void)
{
    cat_rx_handoff_reset();
}

static void reset_rx_history(void)
{
    /* DUP-HISTORY-001: a fresh entry must not match CRC=0/PID=0. Even the
     * unmasked byte expression S1>>1 cannot produce UINT8_MAX. */
    for (uint32_t pipe = 0; pipe < NRF_ESB_PIPE_COUNT; ++pipe) {
        m_rx_pipe_info[pipe].crc = 0;
        m_rx_pipe_info[pipe].pid = UINT8_MAX;
    }
}

uint32_t nrf_esb_disable(void)
{
    m_nrf_esb_mainstate = NRF_ESB_STATE_IDLE;
    m_esb_initialized = false;
    reset_fifos();
    reset_rx_history();
    m_pids[0] = 0;
    m_pids[1] = 0;

    NVIC_DisableIRQ(ESB_EVT_IRQ);
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
    return NRF_SUCCESS;
}

uint32_t nrf_esb_init(nrf_esb_config_t const *p_config)
{
    uint32_t err_code;

    if (p_config == NULL) {
        return NRF_ERROR_NULL;
    }
    if (m_esb_initialized) {
        err_code = nrf_esb_disable();
        if (err_code != NRF_SUCCESS) {
            return err_code;
        }
    }

    m_event_handler = p_config->event_handler;
    __aeabi_memcpy(&m_config_local, p_config, sizeof(nrf_esb_config_t));
    reset_rx_history();
    m_pids[0] = 0;
    m_pids[1] = 0;

    if (!update_radio_parameters()) {
        return NRF_ERROR_INVALID_PARAM;
    }

    /* The addresses nrf_esb starts with; air_host_init replaces them. */
    cat_radio_address_changed();
    NRF_RADIO->BASE0 = 0xE7E7E7E7;
    NRF_RADIO->BASE1 = 0x43434343;
    NRF_RADIO->PREFIX0 = 0x23C343E7;
    NRF_RADIO->PREFIX1 = 0x13E363A3;

    reset_fifos();

    NVIC_SetPriority(RADIO_IRQn, m_config_local.radio_irq_priority & ESB_IRQ_PRIORITY_MSK);
    NVIC_SetPriority(ESB_EVT_IRQ, m_config_local.event_irq_priority & ESB_IRQ_PRIORITY_MSK);
    NVIC_EnableIRQ(ESB_EVT_IRQ);

    m_nrf_esb_mainstate = NRF_ESB_STATE_IDLE;

    /* Valve: instead of the SDK's timer and PPI setup for retransmissions. */
    NRF_PPI->CH[ARRIVAL_PPI_CHANNEL].EEP = (uint32_t)&NRF_RADIO->EVENTS_ADDRESS;
    NRF_PPI->CH[ARRIVAL_PPI_CHANNEL].TEP = (uint32_t)&NRF_TIMER3->TASKS_CAPTURE[ARRIVAL_TIMER_CAPTURE];
    NRF_PPI->CHENSET = 1u << ARRIVAL_PPI_CHANNEL;

    m_esb_initialized = true;
    return NRF_SUCCESS;
}

/* The SDK's bytewise_bit_swap: the bits of every byte in reverse order. */
uint32_t bytewise_bit_swap(uint32_t inp)
{
    inp = (inp & 0xF0F0F0F0u) >> 4 | (inp & 0x0F0F0F0Fu) << 4;
    inp = (inp & 0xCCCCCCCCu) >> 2 | (inp & 0x33333333u) << 2;
    inp = (inp & 0xAAAAAAAAu) >> 1 | (inp & 0x55555555u) << 1;
    return inp;
}

/*
 * Valve: one function instead of the SDK's nrf_esb_set_base_address_0,
 * nrf_esb_set_base_address_1 and nrf_esb_set_prefixes.  Pipe 0 or 1: `p_addr` is
 * five bytes, the first one is the prefix.  Pipes 2 to 7: one byte, the prefix.
 *
 * The addresses are kept in m_pipe_addresses and all four address registers of
 * the radio are written again from it on every call.
 *
 * Unlike the SDK's functions, this one does not ask the radio to be idle.
 */
uint32_t nrf_esb_set_pipe_address(uint32_t pipe, const uint8_t *p_addr)
{
    esb_pipe_addresses_t *addresses = &m_pipe_addresses;
    uint32_t index;

    switch (pipe) {
    case 0:
        for (index = 0; index < sizeof(addresses->pipe0); index++) {
            addresses->pipe0[index] = p_addr[index];
        }
        break;
    case 1:
        for (index = 0; index < sizeof(addresses->pipe1); index++) {
            addresses->pipe1[index] = p_addr[index];
        }
        break;
    case 2:
    case 3:
    case 4:
    case 5:
    case 6:
    case 7:
        addresses->prefix[pipe - 2] = p_addr[0];
        break;
    default:
        return 1;
    }

    cat_radio_address_changed();
    NRF_RADIO->PREFIX0 = bytewise_bit_swap((uint32_t)addresses->pipe0[0] |
                                           (uint32_t)addresses->pipe1[0] << 8 |
                                           (uint32_t)addresses->prefix[0] << 16 |
                                           (uint32_t)addresses->prefix[1] << 24);
    NRF_RADIO->PREFIX1 = bytewise_bit_swap((uint32_t)addresses->prefix[2] |
                                           (uint32_t)addresses->prefix[3] << 8 |
                                           (uint32_t)addresses->prefix[4] << 16 |
                                           (uint32_t)addresses->prefix[5] << 24);
    NRF_RADIO->BASE0 = bytewise_bit_swap((uint32_t)addresses->pipe0[1] << 24 |
                                         (uint32_t)addresses->pipe0[2] << 16 |
                                         (uint32_t)addresses->pipe0[3] << 8 |
                                         (uint32_t)addresses->pipe0[4]);
    NRF_RADIO->BASE1 = bytewise_bit_swap((uint32_t)addresses->pipe1[1] << 24 |
                                         (uint32_t)addresses->pipe1[2] << 16 |
                                         (uint32_t)addresses->pipe1[3] << 8 |
                                         (uint32_t)addresses->pipe1[4]);
    return NRF_SUCCESS;
}
