/* Stock 0x3b654: build the BLE-style nonce, invoke Nordic AEAD/CC310.
 * Nordic's context is 176 bytes in this pinned stock ABI. The production build
 * must verify this against its SDK configuration, rather than silently choosing
 * a different crypto backend or sharing the radio CCM peripheral.
 */
#include "air_host.h"
#include "stock_usb.h"

extern const uint8_t g_nrf_crypto_aes_ccm_128_info[];
uint32_t nrf_crypto_aead_init(void *context, const void *info, const uint8_t *key);
uint32_t nrf_crypto_aead_crypt(void *context, uint32_t operation,
                              const uint8_t *nonce, uint8_t nonce_size,
                              const uint8_t *adata, size_t adata_size,
                              const uint8_t *input, size_t input_size,
                              uint8_t *output, uint8_t *mac, uint8_t mac_size);
uint32_t nrf_crypto_aead_uninit(void *context);
const char *nrf_crypto_error_string_get(uint32_t error);

static void report_crypto_error(uint32_t result)
{
    if (result != 0) {
        const char *message = nrf_crypto_error_string_get(result);
        nrf_log_frontend_std_2(0x000d0005u, "\r\nError = 0x%x\r\n%s\r\n", result,
                               (uint32_t)message);
    }
}

void ccm_soft_encrypt(const air_ccm_config_t *config, air_packet_t *out,
                      const air_packet_t *in)
{
    uint32_t context[44];
    uint8_t nonce[13];
    uint8_t header = in->header;
    uint8_t length = in->length;
    for (uint32_t i = 0; i < 8; ++i) {
        nonce[5 + i] = config->iv[i];
    }
    for (uint32_t i = 0; i < 4; ++i) {
        nonce[i] = config->packet_counter[i];
    }
    nonce[4] = (config->packet_counter[4] & 0x7fu) | (config->direction << 7);
    uint8_t authenticated_header = header & AIR_HEADER_AUTHENTICATED;
    report_crypto_error(nrf_crypto_aead_init(context, g_nrf_crypto_aes_ccm_128_info, config->key));
    report_crypto_error(nrf_crypto_aead_crypt(context, 1, nonce, sizeof(nonce),
                                             &authenticated_header, 1, in->data, length,
                                             out->data, out->data + length, 4));
    report_crypto_error(nrf_crypto_aead_uninit(context));
    out->header = header;
    out->length = length + 4;
    out->unused = 0;
}
