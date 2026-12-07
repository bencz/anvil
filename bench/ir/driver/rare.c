#include "bench.h"

int64_t krare(const int32_t *a, size_t n);

static int32_t values[BENCH_PICK(1 << 20, 1 << 14)];
static uint32_t repairs;

/* The rare path: a call the kernel's loop makes for a negative element. */
int32_t krepair(int32_t x)
{
    repairs++;
    return -x / 2;
}

int main(void)
{
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        values[i] = (int32_t)((i * 2654435761u) >> 12 & 0xFFFF) * (i % 997 == 0 ? -1 : 1);
    int64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(200, 8); rep++)
        sum += krare(values, sizeof(values) / sizeof(values[0]));
    printf("rare %lld %u\n", (long long)sum, repairs);
    return 0;
}
