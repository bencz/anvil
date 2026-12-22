#include <stdint.h>

uint32_t kclamp(int32_t n)
{
    int32_t x = 3, y = -7;
    uint32_t h = 2166136261u;
    for (int32_t i = 0; i < n; i++) {
        int32_t k = (i & 15) - 7, a = x + k, c = y - k;
        x = a < -1000 ? -1000 : a > 1000 ? 1000 : a;
        y = c < -1000 ? -1000 : c > 1000 ? 1000 : c;
        h = (h ^ (uint32_t)(x * 5 + y * 2)) * 16777619u;
    }
    return h ^ (uint32_t)x ^ (uint32_t)y;
}
