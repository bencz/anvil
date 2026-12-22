#include "bench.h"

extern int32_t kfp_count;
extern int64_t kfp_sum;
extern double kfp_acc;
extern float kfp_facc;
double kfpconst(int32_t item);

enum { COUNT = 4096 };
static int32_t values[COUNT];

int main(void)
{
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(4000, 4); rep++) {
        for (int32_t k = 0; k < COUNT; k++)
            values[k] = (k * 37 + rep) % 1001 - 300;
        /* Short binary fractions: exact, and inside int32_t once scaled. */
        for (int32_t k = 0; k < COUNT; k++)
            h = h * 31 + (uint32_t)(int32_t)(kfpconst(values[k]) * 128.0);
    }
    printf("fpconst %u %d %lld %lld %d\n", h, kfp_count, (long long)kfp_sum, (long long)(kfp_acc * 128.0), (int)kfp_facc);
    return 0;
}
