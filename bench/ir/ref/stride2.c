#include <stdint.h>

void kdeinterleave(int32_t *y, const int32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = x[2 * i] - x[2 * i + 1];
}

void kinterleave(int32_t *y, const int32_t *a, const int32_t *b, int32_t n)
{
    for (int32_t i = 0; i < n; i++) {
        y[2 * i] = a[i] + b[i];
        y[2 * i + 1] = a[i] - b[i];
    }
}

void kcmul(float *y, const float *a, const float *b, int32_t n)
{
    for (int32_t i = 0; i < n; i++) {
        float ar = a[2 * i], ai = a[2 * i + 1], br = b[2 * i], bi = b[2 * i + 1];
        y[2 * i] = ar * br - ai * bi;
        y[2 * i + 1] = ar * bi + ai * br;
    }
}
