/* Freestanding libc primitives required by source-built SDK modules. */
#include <stddef.h>
#include <stdint.h>

void *memcpy(void *dest, const void *source, size_t size)
{
    uint8_t *out = dest;
    const uint8_t *in = source;
    for (size_t i = 0; i < size; ++i) {
        out[i] = in[i];
    }
    return dest;
}

void *memset(void *dest, int value, size_t size)
{
    uint8_t *out = dest;
    for (size_t i = 0; i < size; ++i) {
        out[i] = value;
    }
    return dest;
}

void *memmove(void *dest, const void *source, size_t size)
{
    uint8_t *out = dest;
    const uint8_t *in = source;
    if ((uintptr_t)out > (uintptr_t)in && (uintptr_t)out - (uintptr_t)in < size) {
        while (size) { --size; out[size] = in[size]; }
    } else {
        for (size_t i = 0; i < size; ++i) { out[i] = in[i]; }
    }
    return dest;
}
