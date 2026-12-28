#include <stddef.h>
#include <stdint.h>

const uint8_t *kfind(const uint8_t *p, size_t n, uint32_t key)
{
    for (; n != 0; n--, p++)
        if (*p == key)
            return p;
    return 0;
}
