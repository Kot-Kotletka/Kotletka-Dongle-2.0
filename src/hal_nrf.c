/*
 * Dongle: the interface of the nRF24L01 driver on top of nrf_esb.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   hal_nrf_clear_irq_flags_get_status  0x3C59C
 *   radio_pipe_disable                  0x3C5A8
 *   hal_nrf_flush_rx                    0x3C5B6
 *   hal_nrf_flush_tx                    0x3C5B8
 *   radio_pipe_enable                   0x3C5BA
 *   hal_nrf_read_rx_payload             0x3C5C4
 *   hal_nrf_read_rx_payload_width       0x3C5D4
 *   hal_nrf_set_address                 0x3C5E0
 *   hal_nrf_set_prefix                  0x3C5E8
 *   nrf_esb_pipes_disable               0x42134 (reached only from radio_pipe_disable)
 * (radio_send_ack_payload at 0x3C63C, the last function of the group, is in
 * air_ack.c.)
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).
 *
 * Names.  The firmware's log prints "hal_nrf_set_prefix", a function that
 * Nordic's driver for the nRF24L01 (hal_nrf.c) does not have; so Valve wrote this
 * file as a replacement of that driver with the same prefix.  The other hal_nrf
 * names are those of Nordic's driver that fit both what the function does and its
 * place in the image, which keeps functions in alphabetical order: probable, not
 * confirmed.  By the same reasoning radio_pipe_disable, radio_pipe_enable and
 * radio_send_ack_payload, named in this folder earlier, would be
 * hal_nrf_close_pipe, hal_nrf_open_pipe and hal_nrf_write_ack_payload; their names
 * are left as they were.  The two nrf_esb names are invented.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"

#define HAL_NRF_ALL_PIPES 0xFFu

/* The packet nrf_esb_event_handler has taken from nrf_esb (air_rx.c). */
extern nrf_esb_payload_t hal_nrf_rx_payload;

/* On the nRF24L01 this reads and clears the STATUS register; here the flags stay. */
uint8_t hal_nrf_clear_irq_flags_get_status(void)
{
    return hal_nrf_status;
}

uint8_t hal_nrf_read_rx_payload_width(void)
{
    return hal_nrf_rx_payload.length;
}

void hal_nrf_read_rx_payload(uint32_t length, uint8_t *destination)
{
    __aeabi_memcpy(destination, hal_nrf_rx_payload.data, length);
}

void hal_nrf_flush_rx(void)
{
}

void hal_nrf_flush_tx(void)
{
}

/* `pipe`: 0 to 7, or HAL_NRF_ALL_PIPES. */
uint32_t radio_pipe_disable(uint32_t pipe)
{
    if (pipe != HAL_NRF_ALL_PIPES) {
        pipe = (uint8_t)(1u << pipe);
    }
    return nrf_esb_pipes_disable(pipe);
}

uint32_t radio_pipe_enable(uint32_t pipe)
{
    m_esb_addr.rx_pipes_enabled |= (uint8_t)(1u << pipe);
    return NRF_SUCCESS;
}

/*
 * Valve: the SDK has nrf_esb_enable_pipes, which replaces the whole set and works
 * only while the radio is idle.  These two change the set at any time; the radio
 * reads it when it is next started, that is on the next tick.
 */
uint32_t nrf_esb_pipes_disable(uint32_t mask)
{
    m_esb_addr.rx_pipes_enabled &= (uint8_t)~mask;
    return NRF_SUCCESS;
}

/* `p_addr`: five bytes for pipe 0 or 1. */
uint32_t hal_nrf_set_address(uint32_t pipe, const uint8_t *p_addr)
{
    return nrf_esb_set_pipe_address((uint8_t)pipe, p_addr);
}

/* The first address byte of one of the pipes 2 to 7, which share the rest with pipe 1. */
void hal_nrf_set_prefix(uint32_t pipe, uint32_t prefix)
{
    uint8_t byte = (uint8_t)prefix;

    if (pipe >= 2) {
        nrf_esb_set_pipe_address(pipe, &byte);
    } else {
        nrf_log_frontend_std_0(AIR_LOG_INFO, "!!! hal_nrf_set_prefix bad pipe\n");
    }
}
