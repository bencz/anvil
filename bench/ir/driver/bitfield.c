#include "bench.h"

uint64_t kbitfield(const int32_t *a, size_t n, uint32_t *packed);

static int32_t values[BENCH_PICK(1 << 18, 1 << 12)];
static uint32_t words[sizeof(values) / sizeof(values[0])];

int main(void)
{
    size_t count = sizeof(values) / sizeof(values[0]);
    uint32_t seed = 2463534242u;
    for (size_t i = 0; i < count; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        /* |x| < 2^30: the absolute value never overflows. */
        values[i] = (int32_t)(seed >> 1) - (int32_t)(1u << 30);
        words[i] = seed * 2654435761u;
    }
    uint64_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(200, 4); rep++)
        h += kbitfield(values, count, words) ^ (uint64_t)rep;
    uint32_t sum = 0;
    for (size_t i = 0; i < count; i += 61)
        sum = sum * 33 + words[i];
    printf("bitfield %llu %u\n", (unsigned long long)h, sum);
    return 0;
}
