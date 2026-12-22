#include <stdint.h>

int32_t kfpmix(double *dst, const int32_t *src, int32_t n)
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
