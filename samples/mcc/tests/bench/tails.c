/* A loop over short odd trip counts (1 to 15): its entry and remainder
 * cost, not its vector body. */
#include <stdint.h>
#include <stdio.h>

#define ROWS 4096
static int32_t src[ROWS * 16], dst[ROWS * 16];

static void tails(int32_t *dst, const int32_t *src, int n)
{
    for (int i = 0; i < n; i++)
        dst[i] = src[i] * 3 + 1;
}

int main(void)
{
    for (int i = 0; i < ROWS * 16; i++)
        src[i] = (int32_t)((i * 2654435761u) >> 20);
    long long sum = 0;
    for (int rep = 0; rep < 2500; rep++) {
        for (int row = 0; row < ROWS; row++)
            tails(dst + row * 16, src + row * 16, ((row + rep) & 7) * 2 + 1);
        for (int i = rep & 15; i < ROWS * 16; i += 61)
            sum += dst[i];
    }
    printf("tails %lld\n", sum);
    return 0;
}
