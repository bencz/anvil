#include <stddef.h>
#include <stdint.h>

uint32_t kbytesum(const uint8_t *a, size_t n)
{
    uint16_t up = 0, down = 0;
    for (size_t i = 0; i < n; i++)
        up = (uint16_t)(up + a[i]);
    for (size_t i = 0; i < n; i++)
        down = (uint16_t)(down + (int8_t)a[i]);
    return (uint32_t)up << 16 | down;
}
