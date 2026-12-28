#include "bench.h"

uint32_t kforward(uint32_t n, uint32_t seed);

/* Each run alternates between the two handlers n times, every step a call
 * in return position: where those calls stay calls, n bounds the depth. */
int main(void)
{
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(20000, 20); rep++)
        h ^= kforward(BENCH_PICK(4000, 1000) + (uint32_t)(rep & 15), (uint32_t)rep);
    printf("forward %u\n", h);
    return 0;
}
