#include "bench.h"

double kfpselect(const double *v, const double *w, int32_t n);

/* Multiples of 1/8 of either sign, zeros of both signs among them: every
 * sum is exact in any order. */
#define N BENCH_PICK(4096, 1000)
static double v[N], w[N];

int main(void)
{
    for (int i = 0; i < N; i++) {
        v[i] = (double)((i * 7) % 19 - 9) / 8.0;
        w[i] = (double)((i * 5) % 13 - 6) / 8.0;
        if (i % 29 == 0)
            v[i] = -0.0;
    }
    double total = 0.0;
    for (int rep = 0; rep < BENCH_PICK(20000, 10); rep++)
        total += kfpselect(v, w, N - (rep & 7));
    printf("fpselect %lld\n", (long long)(total * 64.0));
    return 0;
}
