#include "bench.h"

uint32_t ksum8(const uint8_t *a, int32_t n);
int32_t ksum16(const int16_t *h, int32_t n);

#define N BENCH_PICK(4096, 1000)
static uint8_t a[N];
static int16_t h[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (uint8_t)((i * 37 + 11) % 256);
        h[i] = (int16_t)((i * 2741 + 7) % 65536 - 32768);
    }
    int64_t total = 0;
    for (int rep = 0; rep < BENCH_PICK(100000, 40); rep++)
        total += (int64_t)ksum8(a, N - (rep & 15)) + ksum16(h, N - (rep & 7));
    printf("sums %lld\n", (long long)total);
    return 0;
}
