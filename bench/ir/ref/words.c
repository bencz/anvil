#include <stddef.h>
#include <stdint.h>

uint32_t kwords(const uint8_t *s, size_t n)
{
    uint32_t h = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = s[i];
        uint32_t k;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            k = 1;
        else if (c >= '0' && c <= '9')
            k = 2;
        else
            k = 3;
        h = h * 31 + k + (((c >> 4) & 15) << 4) + (((c & 0x7ffff) * 0x12345678u) & 0xfffff);
    }
    return h;
}
