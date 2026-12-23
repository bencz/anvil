#include "bench.h"

uint32_t kfactors32(const uint32_t *a, int32_t n);
uint16_t kfactors16(const uint16_t *a, int32_t n);

#define N BENCH_PICK(4096, 1000)
static uint32_t a[N];
static uint16_t h[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (uint32_t)(i * 2654435761u) | 1u;
        h[i] = (uint16_t)((i * 40503u) | 1u);
    }
    uint64_t total = 0;
    for (int rep = 0; rep < BENCH_PICK(100000, 40); rep++)
        total += kfactors32(a, N - (rep & 15)) + kfactors16(h, N - (rep & 7));
    printf("factors %llu\n", (unsigned long long)total);
    return 0;
}
