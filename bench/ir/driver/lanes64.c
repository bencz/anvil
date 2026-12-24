#include "bench.h"

void klanes64(uint64_t *dst, const uint64_t *a, const uint64_t *b, int32_t n);

/* One array pass per repetition, its count varying by up to three. */
#define N BENCH_PICK(1024, 128)
static uint64_t a[N], b[N], dst[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (uint64_t)i * 0x9e3779b97f4a7c15u;
        b[i] = (uint64_t)(N - i) * 0xc2b2ae3d27d4eb4fu;
    }
    uint64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(200000, 8); rep++) {
        klanes64(dst, a, b, N - (rep & 3));
        sum += dst[rep & (N - 1)];
        a[rep & (N - 1)] ^= sum;
    }
    printf("lanes64 %llu\n", (unsigned long long)sum);
    return 0;
}
