#include "bench.h"

uint32_t kbytesum(const uint8_t *a, size_t n);

static uint8_t values[BENCH_PICK(1 << 16, 1 << 12)];

int main(void)
{
    uint32_t x = 12345;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        x = x * 1103515245u + 12345u;
        values[i] = (uint8_t)(x >> 13);
    }
    uint32_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(20000, 8); rep++)
        sum += kbytesum(values + (rep & 3), sizeof(values) / sizeof(values[0]) - 4);
    printf("bytesum %u\n", (unsigned)sum);
    return 0;
}
