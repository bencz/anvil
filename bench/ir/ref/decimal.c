#include <stddef.h>
#include <stdint.h>

/* runtime/anvil_decimal.c: an operand's descriptor is its precision, scale << 8 and 1 << 24 for a signed one. */
int32_t __anvil_decimal_add(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_compare(const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);

#define SUM (15u | 2u << 8 | 1u << 24)
#define AMOUNT (9u | 2u << 8 | 1u << 24)

uint32_t kdecimal(uint8_t *total, const uint8_t *amounts, size_t n, const uint8_t *limit)
{
    uint32_t count = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *item = amounts + 5 * i;
        count += __anvil_decimal_add(total, SUM, total, SUM, item, AMOUNT) != 0;
        count += __anvil_decimal_compare(item, AMOUNT, limit, AMOUNT) > 0;
    }
    return count;
}
