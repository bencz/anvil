#include <stdint.h>

void ktails(int32_t *dst, const int32_t *src, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        dst[i] = src[i] * 3 + 1;
}
