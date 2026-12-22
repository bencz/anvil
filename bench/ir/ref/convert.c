#include <stdint.h>

void kcvt_i2f(float *y, const int32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (float)x[i];
}

void kcvt_u2f(float *y, const uint32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (float)x[i];
}

void kcvt_f2i(int32_t *y, const float *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (int32_t)x[i];
}

void kcvt_f2d(double *y, const float *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (double)x[i];
}

void kcvt_d2f(float *y, const double *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (float)x[i];
}

void kcvt_i2d(double *y, const int32_t *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (double)x[i];
}

void kcvt_d2i(int32_t *y, const double *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = (int32_t)x[i];
}

void kcvt_abs(float *y, const float *x, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = -__builtin_fabsf(x[i]);
}
