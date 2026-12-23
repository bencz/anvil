#include "bench.h"

int32_t ktables(const int32_t *data, int32_t n);
extern int32_t ktables_status;
extern int32_t ktables_hits;

static int32_t data[1 << 16];

int main(void)
{
    uint32_t state = 12345u;
    for (int i = 0; i < (1 << 16); i++) {
        state = state * 1103515245u + 12345u;
        data[i] = (int32_t)(state >> 8);
    }
    int32_t total = 0;
    for (int round = 0; round < BENCH_PICK(2000, 4); round++)
        total += ktables(data, 1 << 16);
    printf("tables %d %d %d\n", total, ktables_status, ktables_hits);
    return 0;
}
