/*
 * Dongle: decryption of a received packet by the CCM peripheral.
 *
 * Source: temp_app_stamped.bin (stock Valve dongle firmware)
 *   ccm_init                   0x3C4B8
 *   ccm_decrypt                0x3C3E8
 *   air_ccm_decrypt_rx_packet  0x3EF48
 *   air_ccm_set                0x3EF8C
 *   air_ccm_config_fill        0x3EF98
 * All names in this file are invented.
 * Readiness: compiles; checked by emulation against the original
 * (Watchman Stock Firmware, tests/test_stock.py).  The emulator has no CCM peripheral: the test checks the
 * order of register accesses and what the code does with the two outcomes, not
 * the cipher.
 *
 * Packets are encrypted as in Bluetooth LE: AES-CCM with a 4-byte MIC, a 39-bit
 * packet counter, a direction bit and an 8-byte IV.
 */
#include "nrf.h"
#include "air_host.h"
#include "nrf_esb_valve.h"

#define AIR_DEBUG_MIC_FAILED 0x10u
#define CCM_MAX_LENGTH 31u /* data and MIC */

/*
 * MODE register. Data rate: 2 Mbit/s. The low field is 2; the pinned SDK 15.2 header
 * names only 0 (encryption) and 1 (decryption) for nRF52840 and gives the field
 * one bit.  What the value 2 selects is not established here.
 */
#define CCM_MODE_VALVE ((CCM_MODE_DATARATE_2Mbit << CCM_MODE_DATARATE_Pos) | 2u)

/* Work area of the CCM peripheral. */
extern uint8_t ccm_scratch[];

void ccm_init(void)
{
    NVIC_DisableIRQ(CCM_AAR_IRQn);
    NRF_CCM->SHORTS = 0;
    NRF_CCM->INTENCLR = 0xFFFFFFFF;
    (void)NRF_CCM->INTENCLR;
    NRF_CCM->TASKS_STOP = 1;
    NVIC_ClearPendingIRQ(CCM_AAR_IRQn);
    NRF_CCM->EVENTS_ERROR = 0;
    NVIC_EnableIRQ(CCM_AAR_IRQn); /* no source is enabled in the peripheral: it never fires */
    NRF_CCM->SHORTS = CCM_SHORTS_ENDKSGEN_CRYPT_Msk;
    NRF_CCM->SCRATCHPTR = (uint32_t)ccm_scratch;
}

/*
 * Decrypt `in` into `out` and check the MIC.  Returns 1 when the MIC is right.
 *
 * The caller waits here, in the event interrupt, until the peripheral is done.
 * The header is masked for the run: of its bits the MIC covers only
 * AIR_HEADER_AUTHENTICATED.
 */
uint32_t ccm_decrypt(const air_ccm_config_t *config, uint8_t *out, uint8_t *in)
{
    uint8_t header;

    air_count_ccm++;
    NRF_CCM->ENABLE = CCM_ENABLE_ENABLE_Disabled;
    NRF_CCM->ENABLE = CCM_ENABLE_ENABLE_Enabled;

    if (in[1] > CCM_MAX_LENGTH) {
        out[1] = 0;
        return 0;
    }

    header = in[0];
    in[0] = header & AIR_HEADER_AUTHENTICATED;
    NRF_CCM->CNFPTR = (uint32_t)config;
    NRF_CCM->INPTR = (uint32_t)in;
    NRF_CCM->OUTPTR = (uint32_t)out;
    NRF_CCM->MODE = CCM_MODE_VALVE;
    NRF_CCM->EVENTS_ENDCRYPT = 0;
    NRF_CCM->EVENTS_ERROR = 0;
    NRF_CCM->TASKS_KSGEN = 1;
    while (NRF_CCM->EVENTS_ENDCRYPT == 0 && NRF_CCM->EVENTS_ERROR == 0) {
    }
    out[0] = header;
    in[0] = header;

    if (!(NRF_CCM->MICSTATUS & CCM_MICSTATUS_MICSTATUS_Msk) &&
        (air_debug_flags & AIR_DEBUG_MIC_FAILED)) {
        nrf_log_frontend_std_0(AIR_LOG_INFO, "MIC FAILED (CSUM OK)");
    }
    if (NRF_CCM->EVENTS_ERROR == 0 && (NRF_CCM->MICSTATUS & CCM_MICSTATUS_MICSTATUS_Msk)) {
        return 1;
    }
    return 0;
}

/* Decrypt air_rx_packet in place, with the key set by air_ccm_set. */
uint32_t air_ccm_decrypt_rx_packet(void)
{
    uint8_t encrypted[36];

    __aeabi_memcpy(encrypted, &air_rx_packet, sizeof(air_rx_packet));
    return ccm_decrypt(&air_ccm_config, (uint8_t *)&air_rx_packet, encrypted);
}

void air_ccm_set(const uint8_t *key, const uint8_t *iv, const uint8_t *counter)
{
    air_ccm_config_fill(key, iv, counter, &air_ccm_config);
}

/* `counter`: five bytes as in air_pipe_crypto_t, bit 7 of the last one is the direction. */
void air_ccm_config_fill(const uint8_t *key, const uint8_t *iv, const uint8_t *counter,
                         air_ccm_config_t *config)
{
    uint32_t index;

    __aeabi_memcpy(config->key, key, sizeof(config->key));
    for (index = 0; index < sizeof(config->iv); index++) {
        config->iv[index] = iv[index];
    }
    for (index = 0; index < sizeof(config->packet_counter); index++) {
        config->packet_counter[index] = counter[index];
    }
    config->direction = counter[4] >> 7;
}
