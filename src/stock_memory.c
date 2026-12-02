/* Small ARM-library routines with the stock application's actual semantics. */
#include <stdint.h>
#include "air_host.h"

typedef uint32_t alias_word_t __attribute__((may_alias));

void __aeabi_memcpy(void *destination, const void *source, size_t size)
{
    uint8_t *dest = destination;
    const uint8_t *src = source;
    /* Stock's routine is memmove-safe despite its __aeabi_memcpy symbol. */
    if ((uintptr_t)dest - (uintptr_t)src < size) {
        while (size != 0) {
            --size;
            dest[size] = src[size];
        }
    } else {
        /* Keep the stock aligned-word fast path; radio ISR copies are small but
         * frequent. may_alias makes access to byte buffers well-defined in GCC. */
        if ((((uintptr_t)dest | (uintptr_t)src) & 3u) == 0) {
            while (size >= 4) {
                *(alias_word_t *)dest = *(const alias_word_t *)src;
                dest += 4;
                src += 4;
                size -= 4;
            }
        }
        while (size != 0) {
            *dest++ = *src++;
            --size;
        }
    }
}

void __aeabi_memclr4(void *destination, uint32_t size)
{
    uint8_t *dest = destination;
    for (uint32_t i = 0; i < size; ++i) {
        dest[i] = 0;
    }
}

int memcmp(const void *left, const void *right, size_t size)
{
    const uint8_t *a = left;
    const uint8_t *b = right;
    for (size_t i = 0; i < size; ++i) {
        int delta = (int)a[i] - (int)b[i];
        if (delta != 0) {
            return delta;
        }
    }
    return 0;
}
