#include "bench.h"

int32_t kdot8(const int8_t *a, const int8_t *b, int32_t n);

#define N BENCH_PICK(4096, 1000)
static int8_t a[N], b[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (int8_t)((i * 37 + 11) % 256 - 128);
        b[i] = (int8_t)((i * 53 + 7) % 255 - 127);
    }
    int64_t total = 0;
    for (int rep = 0; rep < BENCH_PICK(100000, 40); rep++)
        total += kdot8(a, b, N - (rep & 15));
    printf("dot8 %lld\n", (long long)total);
    return 0;
}
