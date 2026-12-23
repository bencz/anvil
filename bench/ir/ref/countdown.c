#include <stdint.h>

uint32_t kcountdown(const uint8_t *p, int32_t n)
{
    uint32_t h = 5381;
    for (int32_t i = n - 1; i >= 0; i--)
        h = (h * 33) ^ (p[i] + (uint32_t)i);
    return h;
}
