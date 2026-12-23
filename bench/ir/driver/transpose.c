#include "bench.h"

void ktranspose(int32_t *m, int32_t count);

/* Blocks of 4x4 matrices transposed in place, over and over. */
#define MATRICES BENCH_PICK(4096, 64)
static int32_t m[MATRICES * 16];

int main(void)
{
    for (int i = 0; i < MATRICES * 16; i++)
        m[i] = (int32_t)((i * 2654435761u) >> 12);
    int64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(5001, 9); rep++) {
        ktranspose(m + (rep & 3) * 16, MATRICES - 4);
        sum += m[(rep * 7) & (MATRICES * 16 - 1)] * (rep & 15);
    }
    printf("transpose %lld\n", (long long)sum);
    return 0;
}
