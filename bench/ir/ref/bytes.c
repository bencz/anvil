#include <stddef.h>
#include <stdint.h>

uint64_t kbytes(const uint8_t *p, size_t n)
{
    uint64_t h = 0;
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint32_t le = p[i] | p[i + 1] << 8 | p[i + 2] << 16 | (uint32_t)p[i + 3] << 24;
        uint32_t be = (uint32_t)p[i + 4] << 24 | p[i + 5] << 16 | p[i + 6] << 8 | p[i + 7];
        h = h * 31 + (((le >> 4) << 4) ^ be) + (((uint64_t)be << 2) << 3);
    }
    return h;
}
