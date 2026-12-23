#include "bench.h"

uint64_t kbytes(const uint8_t *p, size_t n);

static uint8_t buffer[BENCH_PICK(1 << 20, 1 << 12)];

int main(void)
{
    uint32_t seed = 2463534242u;
    for (size_t i = 0; i < sizeof(buffer); i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        buffer[i] = (uint8_t)(seed >> 11);
    }
    uint64_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(200, 4); rep++)
        h += kbytes(buffer + (rep & 3), sizeof(buffer) - 3) ^ (uint64_t)rep;
    printf("bytes %llu\n", (unsigned long long)h);
    return 0;
}
