#include <stddef.h>
#include <stdint.h>

/* A bitset scan: each word's population, leading zeros and byte-swapped
 * value, then each of its set bits by trailing zeros. */
uint64_t kbits(const uint64_t *words, size_t n)
{
    uint64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        uint64_t w = words[i];
        sum += (uint64_t)__builtin_popcountll(w) << 8;
        sum += (uint64_t)(w ? __builtin_clzll(w) : 64) << 16;
        sum ^= __builtin_bswap64(w);
        for (; w; w &= w - 1)
            sum += (uint64_t)__builtin_ctzll(w);
    }
    return sum;
}
