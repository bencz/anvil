#include "bench.h"

void kadjacent(int32_t *a, uint32_t *b, int32_t n, int32_t k);

#define N BENCH_PICK(4096, 1000)
static int32_t a[N];
static uint32_t b[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = i * 37 - 1000;
        b[i] = (uint32_t)(i * 11 + 5);
    }
    for (int rep = 0; rep < BENCH_PICK(100000, 40); rep++)
        kadjacent(a, b, N - (rep & 15), (rep & 7) - 3);
    int64_t total = 0;
    for (int i = 0; i < N; i++)
        total += (int64_t)a[i] * (i & 7) + b[i];
    printf("adjacent %lld\n", (long long)total);
    return 0;
}
