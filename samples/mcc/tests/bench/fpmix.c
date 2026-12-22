/* Moves between integer and FP registers (both conversions), FP constants,
 * FP selects (one against zero) and a remainder, per element. */
#include <stdint.h>
#include <stdio.h>

#define COUNT 4096
static int32_t src[COUNT];
static double dst[COUNT];

static int32_t fpmix(double *dst, const int32_t *src, int32_t n)
{
    int32_t total = 0;
    for (int32_t i = 0; i < n; i++) {
        double x = (double)src[i] * 0.1;
        double y = x > 2.5 ? x : 2.5;
        dst[i] = x >= 0.0 ? y : 0.25;
        total += (int32_t)y + src[i] % 7;
    }
    return total;
}

int main(void)
{
    for (int i = 0; i < COUNT; i++)
        src[i] = (int32_t)((i * 2654435761u) >> 20) - 2048;
    long long sum = 0;
    for (int rep = 0; rep < 20000; rep++) {
        sum += fpmix(dst, src + (rep & 7), COUNT - 8);
        sum += (long long)(dst[rep & 1023] * 8.0);
    }
    printf("fpmix %lld\n", sum);
    return 0;
}
