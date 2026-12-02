/* COMPACT-COLD-LIBC-001: bounded-stack implementations of two C interfaces.
 * The retained image pulled in1460B qsort and734B strcmp; qsort is used by CLI
 * initialization, not the RF path. No command or protocol is removed.
 * These definitions replace archive extraction, not the pinned archive itself.
 */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

int strcmp(const char *left, const char *right)
{
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    while (*a && *a == *b) { ++a; ++b; }
    return (int)*a - (int)*b;
}

static void swap_bytes(unsigned char *a, unsigned char *b, size_t width)
{
    while (width--) {
        unsigned char value = *a;
        *a++ = *b;
        *b++ = value;
    }
}

static void sift(unsigned char *base, size_t root, size_t count, size_t width,
                 int (*compare)(const void *, const void *))
{
    /* root<count/2 keeps2*root+1 in range without integer overflow. */
    while (root < count / 2) {
        size_t child = root * 2 + 1;
        if (child + 1 < count &&
            compare(base + child * width, base + (child + 1) * width) < 0) ++child;
        if (compare(base + root * width, base + child * width) >= 0) return;
        swap_bytes(base + root * width, base + child * width, width);
        root = child;
    }
}

void qsort(void *array, size_t count, size_t width,
           int (*compare)(const void *, const void *))
{
    if (count < 2 || !width) return;
    unsigned char *base = array;
    for (size_t root = count / 2; root; ) sift(base, --root, count, width, compare);
    for (size_t end = count; end > 1; ) {
        --end;
        swap_bytes(base, base + end * width, width);
        sift(base, 0, end, width, compare);
    }
}
