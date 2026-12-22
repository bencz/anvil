#include "bench.h"

void ksaxpy(float *y, const float *x, float a, int32_t n);
float ksdot(const float *x, const float *y, int32_t n);

/* Every value is a multiple of 1/64 well inside float's 24 bits, so each
 * product and sum is exact: fused or separate multiply-adds, in any order,
 * give the same result. */
#define N BENCH_PICK(4096, 1000)
static float x[N], y[N], z[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        x[i] = (float)((i * 7) % 17 - 8) / 4.0f;
        y[i] = (float)((i * 5) % 13 - 6) / 8.0f;
        z[i] = (float)((i * 3) % 11 - 5) / 16.0f;
    }
    double total = 0.0;
    for (int rep = 0; rep < BENCH_PICK(40000, 20); rep++) {
        ksaxpy(y, x, rep & 1 ? 0.75f : -0.5f, N - (rep & 3));
        total += ksdot(x, z, N - (rep & 7));
    }
    double sum = 0.0;
    for (int i = 0; i < N; i++)
        sum += (double)y[i] * (double)(i & 7);
    printf("saxpy %lld %lld\n", (long long)(sum * 64.0), (long long)(total * 64.0));
    return 0;
}
