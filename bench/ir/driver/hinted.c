#include "bench.h"

int64_t khinted(const int32_t *a, size_t n, int32_t limit, int64_t *over);

static int32_t values[BENCH_PICK(1 << 20, 1 << 14)];

int main(void)
{
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        values[i] = (int32_t)((i * 2654435761u) >> 12 & 0xFFFF) + (i % 997 == 0 ? 0x20000 : 0);
    int64_t sum = 0, over = 0;
    for (int rep = 0; rep < BENCH_PICK(200, 8); rep++)
        sum += khinted(values, sizeof(values) / sizeof(values[0]), 0x10000, &over);
    printf("hinted %lld %lld\n", (long long)sum, (long long)over);
    return 0;
}
