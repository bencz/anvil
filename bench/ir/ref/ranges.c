#include <stddef.h>
#include <stdint.h>

uint32_t kranges(const int32_t *v, size_t n)
{
    uint32_t h = 0;
    uint64_t wide = 0;
    for (size_t i = 0; i < n; i++) {
        int x = v[i];
        uint32_t sign = 0;
        if (x < 0) {
            x = -x;
            sign = 1;
        }
        while (x >= 10) {
            h = h * 31 + (uint32_t)(x % 10);
            x /= 10;
        }
        h = h * 31 + (uint32_t)x + sign;
        uint32_t u = (uint32_t)v[i];
        wide += ((uint64_t)u << 3) + (uint64_t)(u & 0xffff) / (uint64_t)(((u >> 16) & 0xff) + 1);
    }
    return h ^ (uint32_t)wide ^ (uint32_t)(wide >> 32);
}
