#include "bench.h"

uint32_t kclamp(int32_t n);

int main(void)
{
    printf("clamp %u\n", kclamp(BENCH_PICK(200000000, 200000)));
    return 0;
}
