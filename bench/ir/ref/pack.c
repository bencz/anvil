#include <stddef.h>
#include <stdint.h>

uint64_t kpack(const uint32_t *p, size_t n)
{
    uint64_t h = 0;
    for (size_t i = 0; i + 2 <= n; i += 2) {
        uint64_t pair = (uint64_t)p[i + 1] << 32 | p[i];
        uint64_t field = (pair & ~UINT64_C(0xff0)) | (((uint64_t)p[i + 1] << 4) & UINT64_C(0xff0));
        h = h * 31 + (pair ^ (field << 1));
    }
    return h;
}
