#include <stdint.h>

void kwiden_s8(int32_t *y, const int8_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = x[i];
}

void kwiden_u16(int32_t *y, const uint16_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = x[i];
}

void kwiden_s32(int64_t *y, const int32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = x[i];
}

void kwiden_u8(uint16_t *y, const uint8_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = x[i];
}
