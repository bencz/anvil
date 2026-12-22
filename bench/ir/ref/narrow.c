#include <stdint.h>

void knarrow_32to8(int8_t *y, const int32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (int8_t)x[i];
}

void knarrow_32to16(int16_t *y, const int32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (int16_t)x[i];
}

void knarrow_16to8(uint8_t *y, const uint16_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (uint8_t)x[i];
}

void knarrow_64to32(int32_t *y, const int64_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (int32_t)x[i];
}
