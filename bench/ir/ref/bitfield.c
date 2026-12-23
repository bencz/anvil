#include <stddef.h>
#include <stdint.h>

uint64_t kbitfield(const int32_t *a, size_t n, uint32_t *packed)
{
    uint64_t h = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t x = a[i];
        uint32_t w = packed[i];
        w = (w & ~0x3ff0u) | (((uint32_t)x << 4) & 0x3ff0u);
        w = (w & ~(uint32_t)x) | ((uint32_t)i & 0xf000000fu);
        packed[i] = w;
        int32_t m = x < 0 ? -x : x;
        h += (uint64_t)((int64_t)m * x) ^ ((uint64_t)w << 3);
    }
    return h;
}
