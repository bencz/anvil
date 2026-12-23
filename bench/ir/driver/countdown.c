#include "bench.h"

uint32_t kcountdown(const uint8_t *p, int32_t n);

/* Runs of 1 to 64 bytes at every offset of a buffer. */
#define BYTES BENCH_PICK(65536, 1024)
static uint8_t data[BYTES + 64];

int main(void)
{
    for (int i = 0; i < BYTES + 64; i++)
        data[i] = (uint8_t)((i * 2654435761u) >> 13);
    uint32_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(60, 2); rep++) {
        for (int at = 0; at < BYTES; at++)
            sum = sum * 3 + kcountdown(data + at, ((at + rep) & 63) + 1);
    }
    printf("countdown %u\n", sum);
    return 0;
}
