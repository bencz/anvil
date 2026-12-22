#include <stdint.h>

int32_t kdot16(const int16_t *a, const int16_t *b, int32_t n)
{
    int32_t s = 0;
    for (int32_t i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}
