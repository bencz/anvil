#include <stdint.h>

uint32_t kfactors32(const uint32_t *a, int32_t n)
{
    uint32_t p = 1;
    for (int32_t i = 0; i < n; i++)
        p *= a[i];
    return p;
}

uint16_t kfactors16(const uint16_t *a, int32_t n)
{
    uint16_t p = 1;
    for (int32_t i = 0; i < n; i++)
        p = (uint16_t)((uint32_t)a[i] * p);
    return p;
}
