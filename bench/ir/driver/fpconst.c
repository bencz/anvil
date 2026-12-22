#include "bench.h"

extern int32_t kfp_count;
double kfpconst(const int32_t *v, int32_t n);

enum { COUNT = 4096 };
static int32_t values[COUNT];

int main(void)
{
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(4000, 4); rep++) {
        for (int32_t k = 0; k < COUNT; k++)
            values[k] = (k * 37 + rep) % 1001 - 300;
        /* A short binary fraction: exact, and inside int32_t once scaled. */
        h = h * 31 + (uint32_t)(int32_t)(kfpconst(values, COUNT) * 128.0);
    }
    printf("fpconst %u %d\n", h, kfp_count);
    return 0;
}
