#include "bench.h"

void ktails(int32_t *dst, const int32_t *src, int32_t n);

/* Rows of 16 elements, each converted over an odd count of 1 to 15. */
#define ROWS BENCH_PICK(4096, 256)
static int32_t src[ROWS * 16], dst[ROWS * 16];

int main(void)
{
    for (int i = 0; i < ROWS * 16; i++)
        src[i] = (i * 2654435761u) >> 20;
    int64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(2500, 4); rep++) {
        for (int row = 0; row < ROWS; row++)
            ktails(dst + row * 16, src + row * 16, ((row + rep) & 7) * 2 + 1);
        for (int i = rep & 15; i < ROWS * 16; i += 61)
            sum += dst[i];
    }
    printf("tails %lld\n", (long long)sum);
    return 0;
}
