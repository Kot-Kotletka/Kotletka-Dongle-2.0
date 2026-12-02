/* Size-oriented freestanding strlen for the diagnostic/console application.
 * Same standard byte-string contract, no padded/aligned overreads. Keep the
 * pinned SDK source unchanged. Not used by the RADIO deadline path.
 */
#include <stddef.h>

size_t strlen(const char *text)
{
    const char *end=text;
    while(*end) ++end;
    return (size_t)(end-text);
}
