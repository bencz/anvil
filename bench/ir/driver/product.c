#include "bench.h"

uint32_t kproduct(uint32_t n, uint32_t seed);

/* Each run multiplies n odd factors through a recursive return: where the
 * call stays a call, n bounds the depth. */
int main(void)
{
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(20000, 20); rep++)
        h ^= kproduct(BENCH_PICK(4000, 1000) + (uint32_t)(rep & 15), (uint32_t)rep | 1u);
    printf("product %u\n", h);
    return 0;
}
