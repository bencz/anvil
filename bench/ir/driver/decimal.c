#include "bench.h"

uint32_t kdecimal(uint8_t *total, const uint8_t *amounts, size_t n, const uint8_t *limit);

enum { AMOUNT_BYTES = 5, DIGITS = 9 };

static uint8_t amounts[BENCH_PICK(1 << 16, 1 << 10)][AMOUNT_BYTES];

/* `value` as a packed(9,2): nine digits, then the sign nibble C or D. */
static void pack(uint8_t *out, int64_t value)
{
    uint64_t magnitude = value < 0 ? (uint64_t)-value : (uint64_t)value;
    uint8_t nibbles[2 * AMOUNT_BYTES];
    nibbles[2 * AMOUNT_BYTES - 1] = value < 0 ? 0xD : 0xC;
    for (int i = DIGITS - 1; i >= 0; i--) {
        nibbles[i] = (uint8_t)(magnitude % 10);
        magnitude /= 10;
    }
    for (int i = 0; i < AMOUNT_BYTES; i++)
        out[i] = (uint8_t)(nibbles[2 * i] << 4 | nibbles[2 * i + 1]);
}

int main(void)
{
    uint32_t seed = 12345;
    /* Amounts from -300000.00 to 699999.99: both signs, and on both sides of the limit, so the compare with it comes out both greater and not greater. */
    for (size_t i = 0; i < sizeof(amounts) / AMOUNT_BYTES; i++) {
        seed = seed * 1103515245u + 12345u;
        pack(amounts[i], (int64_t)(seed % 100000000) - 30000000);
    }
    uint8_t limit[AMOUNT_BYTES];
    pack(limit, 25000000);
    uint8_t total[8] = { 0, 0, 0, 0, 0, 0, 0, 0x0C };
    uint32_t count = 0;
    for (int rep = 0; rep < BENCH_PICK(20, 2); rep++)
        count += kdecimal(total, &amounts[0][0], sizeof(amounts) / AMOUNT_BYTES, limit);
    uint32_t h = 0;
    for (int i = 0; i < 8; i++)
        h = h * 31 + total[i];
    printf("decimal %u %u\n", count, h);
    return 0;
}
