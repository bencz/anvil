#include <stddef.h>
#include <stdint.h>

/* Bit counts at every width, narrow and signed byte swaps, byte-reversed
 * loads and stores, and bit-counting loops, mixed into one hash.  The
 * counts of zero are its width, as the kernel's IR defines them. */
static uint64_t mix(uint64_t h, uint64_t x)
{
    return (h ^ x) * UINT64_C(0x100000001b3);
}

static uint64_t population(uint64_t x)
{
    return (uint64_t)__builtin_popcountll(x);
}

static uint64_t leading(uint64_t x, unsigned bits)
{
    return x ? (uint64_t)(__builtin_clzll(x) - (64 - bits)) : bits;
}

static uint64_t trailing(uint64_t x, unsigned bits)
{
    return x ? (uint64_t)__builtin_ctzll(x) : bits;
}

uint64_t kedges(const uint64_t *values, uint64_t *out, size_t n)
{
    uint64_t h = 0;
    for (size_t i = 0; i < n; i++) {
        uint64_t v = values[i];
        static const unsigned widths[] = { 8, 16, 32, 64 };
        for (size_t w = 0; w < 4; w++) {
            unsigned bits = widths[w];
            uint64_t t = bits == 64 ? v : v & ((UINT64_C(1) << bits) - 1);
            h = mix(h, population(t));
            h = mix(h, leading(t, bits));
            h = mix(h, trailing(t, bits));
        }
        uint32_t v32 = (uint32_t)v;
        h = mix(h, __builtin_bswap16((uint16_t)v));
        h = mix(h, __builtin_bswap32(v32));
        h = mix(h, __builtin_bswap64(v));
        h = mix(h, (uint64_t)(int64_t)(int32_t)__builtin_bswap32(v32));
        h = mix(h, (uint64_t)(int64_t)(int16_t)__builtin_bswap16((uint16_t)v));

        uint32_t word;
        int32_t signed_word;
        uint64_t doubleword;
        __builtin_memcpy(&word, (const char *)values + 8 * i, 4);
        __builtin_memcpy(&doubleword, (const char *)values + 8 * i, 8);
        __builtin_memcpy(&signed_word, (const char *)values + 8 * i + 4, 4);
        h = mix(h, __builtin_bswap32(word));
        h = mix(h, __builtin_bswap64(doubleword));
        h = mix(h, (uint64_t)(int64_t)(int32_t)__builtin_bswap32((uint32_t)signed_word));
        out[i] = __builtin_bswap64(v);
        uint32_t swapped = __builtin_bswap32(v32);
        __builtin_memcpy((char *)(out + n) + 4 * i, &swapped, 4);

        uint64_t trips = 0;
        for (uint32_t c = v32; c; c &= c - 1)
            trips++;
        h = mix(h, trips);
        trips = 0;
        for (uint64_t c = v; c; c &= c - 1)
            trips++;
        h = mix(h, trips);
        trips = 0;
        for (uint32_t c = v32; c; c >>= 1)
            trips++;
        h = mix(h, trips);
        trips = 0;
        for (uint64_t c = v; c; c >>= 1)
            trips++;
        h = mix(h, trips);
        trips = 0;
        for (uint64_t c = v; c; c <<= 1)
            trips++;
        h = mix(h, trips);
    }
    return h;
}
