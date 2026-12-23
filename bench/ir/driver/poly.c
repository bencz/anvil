#include "bench.h"

double kpoly(const double *c, size_t n, double x);

static double terms[BENCH_PICK(1 << 12, 1 << 10)];

int main(void)
{
    for (size_t i = 0; i < sizeof(terms) / sizeof(terms[0]); i++)
        terms[i] = (double)((i * 2654435761u) >> 20 & 255) - 128.0;
    /* x is a power of two: each product is exact, so a fused multiply-add
     * rounds as the separate add does and every compiler agrees. */
    double total = 0;
    for (int rep = 0; rep < BENCH_PICK(100000, 8); rep++)
        total += kpoly(terms + (rep & 7), sizeof(terms) / sizeof(terms[0]) - 8, rep & 1 ? 0.5 : -0.25);
    printf("poly %lld\n", (long long)(total * 1048576.0));
    return 0;
}
