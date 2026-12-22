#include "bench.h"

int32_t kdot16(const int16_t *a, const int16_t *b, int32_t n);

#define N BENCH_PICK(4096, 1000)
static int16_t a[N], b[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (int16_t)((i * 1237 + 11) % 4096 - 2048);
        b[i] = (int16_t)((i * 53 + 7) % 255 - 127);
    }
    int64_t total = 0;
    for (int rep = 0; rep < BENCH_PICK(100000, 40); rep++)
        total += kdot16(a, b, N - (rep & 15));
    printf("dot16 %lld\n", (long long)total);
    return 0;
}
