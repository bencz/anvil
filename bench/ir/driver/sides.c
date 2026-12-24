#include "bench.h"

int32_t ksides(const int32_t *a, int32_t *b, const int32_t *w, int32_t n);

enum { COUNT = 1 << 14 };
static int32_t a[COUNT], b[COUNT], w[COUNT];

int main(void)
{
    uint32_t state = 12345u;
    for (int i = 0; i < COUNT; i++) {
        state = state * 1103515245u + 12345u;
        a[i] = (int32_t)(state >> 4) - (1 << 27);
        state = state * 1103515245u + 12345u;
        w[i] = (int32_t)(state >> 8);
    }
    uint32_t total = 0;
    for (int round = 0; round < BENCH_PICK(8000, 4); round++) {
        total += (uint32_t)ksides(a, b, w, COUNT);
        a[round & (COUNT - 1)] ^= (int32_t)total;
    }
    uint32_t check = 0;
    for (int i = 0; i < COUNT; i++)
        check = check * 31u + (uint32_t)b[i];
    printf("sides %u %u\n", total, check);
    return 0;
}
