#include "bench.h"

uint64_t kedges(const uint64_t *values, uint64_t *out, size_t n);

enum { SINGLE_BITS = 64, EDGES = 22, VALUES = SINGLE_BITS + EDGES };

static uint64_t values[VALUES];
static uint64_t out[2 * VALUES];

/* Every single bit, then values at the edges of each width: zero, all
 * ones, the sign bits and the values just below them, alternating and
 * byte-distinct patterns. */
static const uint64_t edges[EDGES] = {
    0, UINT64_MAX, 0x7f, 0xff, 0x7fff, 0xffff, 0x7fffffff, 0xffffffff, 0x80000000, 0x8000, 0x80, 0x7fffffffffffffff,
    0x8000000000000001, 0x00000000ffffffff, 0xffffffff00000000, 0x5555555555555555, 0xaaaaaaaaaaaaaaaa, 0x0123456789abcdef,
    0xfedcba9876543210, 0x00ff00ff00ff00ff, 0x8080808080808080, 0x0000000100000000,
};

int main(void)
{
    for (size_t bit = 0; bit < SINGLE_BITS; bit++)
        values[bit] = UINT64_C(1) << bit;
    for (size_t e = 0; e < EDGES; e++)
        values[SINGLE_BITS + e] = edges[e];
    uint64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(200000, 20); rep++) {
        sum += kedges(values, out, VALUES);
        for (size_t i = 0; i < 2 * VALUES; i++)
            sum = (sum ^ out[i]) * UINT64_C(0x100000001b3);
    }
    printf("edges %llu\n", (unsigned long long)sum);
    return 0;
}
