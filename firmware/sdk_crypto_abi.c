/* Fail compilation if the pinned SDK no longer matches the stock wrapper ABI. */
#include "nrf_crypto_aead.h"
#include <stddef.h>

_Static_assert(sizeof(nrf_crypto_backend_aes_ccm_context_t) == 176, "Stock CCM context size");
_Static_assert(offsetof(nrf_crypto_backend_aes_ccm_context_t, key) == 160, "Stock CCM key offset");
_Static_assert(sizeof(nrf_crypto_aead_info_t) == 16, "Stock AEAD short-enum info ABI");
_Static_assert(NRF_CRYPTO_ENCRYPT == 1, "Stock encryption operation value");
_Static_assert(NRF_CRYPTO_CC310_AES_BACKEND_KEY_SIZE == 16, "Stock selects AES-128");
/* CC_AESCCM_Init declares a maximum-sized uint8_t[32] key parameter, while this
 * backend explicitly passes CRYS_AES_Key128BitSize and a 16-byte key. GCC 15's
 * array-parameter warning is disabled only for that unmodified SDK source. */
