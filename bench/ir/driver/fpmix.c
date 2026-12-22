#include "bench.h"

int32_t kfpmix(double *dst, const int32_t *src, int32_t n);

/* Values from -2048 to 2047, so half the elements are negative. */
#define COUNT BENCH_PICK(4096, 1024)
static int32_t src[COUNT];
static double dst[COUNT];

int main(void)
{
    for (int i = 0; i < COUNT; i++)
        src[i] = (int32_t)((i * 2654435761u) >> 20) - 2048;
    int64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(20000, 16); rep++) {
        sum += kfpmix(dst, src + (rep & 7), COUNT - 8);
        sum += (int64_t)(dst[rep & 1023] * 8.0);
    }
    printf("fpmix %lld\n", (long long)sum);
    return 0;
}
