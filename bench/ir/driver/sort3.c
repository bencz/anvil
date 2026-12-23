#include "bench.h"

uint32_t ksort3(int32_t *a, int32_t n);

static int32_t data[1024 * 3];

int main(void)
{
    uint32_t state = 12345u;
    for (int i = 0; i < 1024 * 3; i++) {
        state = state * 1103515245u + 12345u;
        data[i] = (int32_t)(state >> 1);
    }
    uint32_t h = ksort3(data, BENCH_PICK(60000000, 100000));
    uint32_t check = 0;
    for (int i = 0; i < 1024 * 3; i++)
        check = (check ^ (uint32_t)data[i]) * 16777619u;
    printf("sort3 %u %u\n", h, check);
    return 0;
}
