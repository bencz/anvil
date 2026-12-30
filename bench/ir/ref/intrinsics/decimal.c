/* The decimal kernel as a C programmer writes it with the compiler's BCD intrinsics (POWER8 and later, altivec.h),
 * under the run-time routine's contract: the sum keeps its 15 low digits, a nonzero high part is reported, a zero
 * result is positive.  Every operand is loaded in each iteration, as the plain reference's routine calls load them.
 * Elsewhere the plain reference. */
#if defined(__POWER8_VECTOR__) && defined(__powerpc64__)
#include <altivec.h>
#include <stddef.h>
#include <stdint.h>

typedef vector unsigned char bcd_t;

enum { AMOUNT_BYTES = 5, SIGN_PLUS = 0xC, NIBBLE_BITS = 4 };

/* A packed field's bytes as a big-endian integer (an amount's 5, the total's 8), and back. */
static inline uint64_t big_endian(uint64_t bits)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    bits = __builtin_bswap64(bits);
#endif
    return bits;
}

static inline uint64_t amount_bits(const uint8_t *p)
{
    uint32_t high;
    __builtin_memcpy(&high, p, 4);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    high = __builtin_bswap32(high);
#endif
    return (uint64_t)high << 8 | p[4];
}

static inline uint64_t total_bits(const uint8_t *p)
{
    uint64_t bits;
    __builtin_memcpy(&bits, p, 8);
    return big_endian(bits);
}

static inline void store_total(uint8_t *p, uint64_t bits)
{
    bits = big_endian(bits);
    __builtin_memcpy(p, &bits, 8);
}

/* The integer as a BCD register: 31 digits and the sign, its low doubleword the field. */
static inline bcd_t to_bcd(uint64_t low)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    vector unsigned long long v = {low, 0};
#else
    vector unsigned long long v = {0, low};
#endif
    return (bcd_t)v;
}

static inline uint64_t doubleword(bcd_t value, int high)
{
    vector unsigned long long v = (vector unsigned long long)value;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return v[high];
#else
    return v[!high];
#endif
}

uint32_t kdecimal(uint8_t *total, const uint8_t *amounts, size_t n, const uint8_t *limit)
{
    uint32_t count = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *item = amounts + AMOUNT_BYTES * i;
        bcd_t sum = __bcdadd(to_bcd(total_bits(total)), to_bcd(amount_bits(item)), 0);
        uint64_t low = doubleword(sum, 0);
        count += doubleword(sum, 1) != 0;
        if (low >> NIBBLE_BITS == 0)
            low = SIGN_PLUS;
        store_total(total, low);
        /* The store may have changed the amount: it is read again, as the routine reads it. */
        count += __bcdcmpgt(to_bcd(amount_bits(item)), to_bcd(amount_bits(limit))) != 0;
    }
    return count;
}
#else
#include "../decimal.c"
#endif
