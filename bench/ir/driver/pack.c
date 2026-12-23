#include "bench.h"

uint64_t kpack(const uint32_t *p, size_t n);

static uint32_t words[BENCH_PICK(1 << 18, 1 << 10)];

int main(void)
{
    uint32_t seed = 2463534242u;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        words[i] = seed;
    }
    uint64_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(400, 4); rep++)
        h += kpack(words + (rep & 1), sizeof(words) / sizeof(words[0]) - 1) ^ (uint64_t)rep;
    printf("pack %llu\n", (unsigned long long)h);
    return 0;
}
