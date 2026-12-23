#include <stdint.h>

uint32_t ksum8(const uint8_t *a, int32_t n)
{
    uint32_t s = 0;
    for (int32_t i = 0; i < n; i++)
        s += a[i];
    return s;
}

int32_t ksum16(const int16_t *h, int32_t n)
{
    int32_t s = 0;
    for (int32_t i = 0; i < n; i++)
        s += h[i];
    return s;
}
