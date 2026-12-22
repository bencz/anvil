#include <stdint.h>

void ksaxpy(float *y, const float *x, float a, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        y[i] = a * x[i] + y[i];
}

float ksdot(const float *x, const float *y, int32_t n)
{
    float s = 0.0f;
    for (int32_t i = 0; i < n; i++)
        s += x[i] * y[i];
    return s;
}
