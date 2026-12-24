#include <stdint.h>

void klanes64(uint64_t *dst, const uint64_t *a, const uint64_t *b, int32_t n)
{
    for (int32_t i = 0; i < n; i++) {
        uint64_t p = a[i] * b[i], m = a[i] < b[i] ? a[i] : b[i];
        dst[i] = p ^ m ^ (uint64_t)((int64_t)p >> 7);
    }
}
