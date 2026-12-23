#include "bench.h"

#include <stddef.h>

int32_t kblocks(uint8_t *dst, const uint8_t *src, size_t n);

/* Sizes of 1 to 32, 33 to 300 and 4096 bytes in turn: small, medium and
 * large; the source repeats a short run so the compare reads far. */
#define LARGE 4096
static uint8_t src[LARGE + 64], dst[LARGE + 64 + 96];

int main(void)
{
    for (int i = 0; i < LARGE + 64; i++)
        src[i] = (uint8_t)(i % 3 == 2 ? 7 : 7 + (i & 1));
    int64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(60000, 60); rep++) {
        size_t sizes[] = {(size_t)(rep & 31) + 1, (size_t)(rep % 268) + 33, LARGE};
        for (int s = 0; s < 3; s++) {
            int32_t order = kblocks(dst, src, sizes[s]);
            sum += (order > 0) - (order < 0) + dst[(rep * 7) % (int)(sizes[s] + 64 + 16)];
        }
    }
    printf("blocks %lld\n", (long long)sum);
    return 0;
}
