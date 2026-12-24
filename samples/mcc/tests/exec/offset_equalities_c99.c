/* x + c == k and x - c != k as compares of x alone, the constants
 * modulo the width: unsigned sums that wrap (UINT_MAX - 2 + 5 == 2),
 * narrow types whose sums are converted back to their width, 64-bit
 * values, and sums read by something besides the compare. */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>

static volatile unsigned words[] = {0u, 1u, 7u, UINT_MAX - 2u, UINT_MAX, 0x80000000u, 12u};
static volatile uint8_t bytes[] = {0, 66, 65, 200, 255, 10};
static volatile uint16_t halves[] = {0, 65535, 65530, 6, 100};
static volatile uint64_t wides[] = {0, UINT64_MAX - 9, UINT64_MAX, 10, 0x8000000000000000u};

static int word_wraps(unsigned x) { return x + 5u == 2u; }
static int word_minus(unsigned x) { return x - 9u != 3u; }
static int byte_wraps(uint8_t x) { return (uint8_t)(x + 200u) == 10u; }
static int half_wraps(uint16_t x) { return (uint16_t)(x - 10u) == 65532u; }
static int wide_wraps(uint64_t x) { return x + 10u == 0u; }
static unsigned shared(unsigned x) { unsigned s = x + 5u; return (s == 2u) * 1000u + s; }

int main(void)
{
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        printf("word %u: %d %d %u\n", words[i], word_wraps(words[i]), word_minus(words[i]), shared(words[i]));
    for (unsigned i = 0; i < sizeof(bytes) / sizeof(bytes[0]); i++)
        printf("byte %u: %d\n", (unsigned)bytes[i], byte_wraps(bytes[i]));
    for (unsigned i = 0; i < sizeof(halves) / sizeof(halves[0]); i++)
        printf("half %u: %d\n", (unsigned)halves[i], half_wraps(halves[i]));
    for (unsigned i = 0; i < sizeof(wides) / sizeof(wides[0]); i++)
        printf("wide %llu: %d\n", (unsigned long long)wides[i], wide_wraps(wides[i]));
    return 0;
}
