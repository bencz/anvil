#include "bench.h"

int64_t kthreshold(const double *a, size_t n, double lo, double hi, double *out);

static double values[BENCH_PICK(1 << 16, 1 << 12)];

int main(void)
{
    union { double d; uint64_t u; } nan = { .u = UINT64_C(0x7ff8000000000000) }, total = { .d = 0.0 };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        values[i] = i % 61 == 7 ? nan.d : (double)((int32_t)((i * 2654435761u) >> 8 & 0xFFFF) - 32768) / 8192.0;
    int64_t above = 0;
    for (int rep = 0; rep < BENCH_PICK(2000, 4); rep++) {
        double sum = 0.0;
        above += kthreshold(values, sizeof(values) / sizeof(values[0]), -1.0 - rep % 3, 1.25 + rep % 5, &sum);
        total.d += sum;
    }
    printf("threshold %lld %llx\n", (long long)above, (unsigned long long)total.u);
    return 0;
}
