#include <stdint.h>

int32_t ksides(const int32_t *a, int32_t *b, const int32_t *w, int32_t n)
{
    uint32_t s = 0;
    for (int32_t i = 0; i < n; i++) {
        int32_t v = a[i];
        if (v > 0) {
            int32_t x = w[i];
            b[i] = (int32_t)((uint32_t)x + (uint32_t)v);
            s += (uint32_t)x;
        } else {
            int32_t x = w[i];
            b[i] = (int32_t)((uint32_t)x - (uint32_t)v);
            s -= (uint32_t)x;
        }
    }
    return (int32_t)s;
}
