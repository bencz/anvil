#include <stdint.h>

uint32_t ksort3(int32_t *a, int32_t n)
{
    uint32_t h = 2166136261u;
    for (int32_t i = 0; i < n; i++) {
        int32_t *t = a + (i & 1023) * 3;
        t[1] = (int32_t)((uint32_t)t[1] * 1103515245u + (uint32_t)i);
        if (t[0] > t[1]) { int32_t s = t[0]; t[0] = t[1]; t[1] = s; }
        if (t[1] > t[2]) { int32_t s = t[1]; t[1] = t[2]; t[2] = s; }
        if (t[0] > t[1]) { int32_t s = t[0]; t[0] = t[1]; t[1] = s; }
        h = (h ^ (uint32_t)t[0] ^ (uint32_t)t[2]) * 16777619u;
    }
    return h;
}
