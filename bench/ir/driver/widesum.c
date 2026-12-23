#include "bench.h"

int64_t kwidesum(const int32_t *a, size_t n);

static int32_t values[BENCH_PICK(1 << 16, 1 << 12)];

int main(void)
{
    uint32_t x = 12345;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        x = x * 1103515245u + 12345u;
        values[i] = (int32_t)(x ^ (x << 11));
    }
    int64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(20000, 8); rep++)
        sum += kwidesum(values + (rep & 3), sizeof(values) / sizeof(values[0]) - 4);
    printf("widesum %lld\n", (long long)sum);
    return 0;
}
