#include "bench.h"

uint32_t kranges(const int32_t *v, size_t n);

static int32_t values[BENCH_PICK(1 << 16, 1 << 10)];

int main(void)
{
    uint32_t seed = 2463534242u;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        seed = seed * 1103515245u + 12345u;
        int32_t value = (int32_t)(seed ^ (seed >> 13)) >> (seed >> 27);
        values[i] = value == INT32_MIN ? 0 : value;
    }
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(400, 4); rep++)
        h = h * 3 + kranges(values, sizeof(values) / sizeof(values[0])) + (uint32_t)rep;
    printf("ranges %u\n", h);
    return 0;
}
