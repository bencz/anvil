#include <stdint.h>

void kmin_s32(int32_t *y, const int32_t *a, const int32_t *b, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = a[i] < b[i] ? a[i] : b[i];
}

void kmax_u8(uint8_t *y, const uint8_t *a, const uint8_t *b, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = a[i] > b[i] ? a[i] : b[i];
}

void kclamp_s16(int16_t *y, const int16_t *x, int16_t lo, int16_t hi, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = x[i] < lo ? lo : x[i] > hi ? hi : x[i];
}

uint32_t kmin_chain(uint32_t x, uint32_t bound, int32_t n)
{
    for (int32_t i = 0; i < n; i++) {
        uint32_t step = x * 5 + 7;
        x = (step < bound ? step : bound) ^ (uint32_t)i;
    }
    return x;
}
