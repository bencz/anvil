/* Single-precision y = a*x + y and a dot product kept in C's order.  Every
 * value is a multiple of 1/64 well inside float's 24 bits, so fused or
 * separate multiply-adds give the same output. */
#include <stdio.h>

#define N 4096
static float x[N], y[N], z[N];

static void saxpy(float *y, const float *x, float a, int n)
{
    for (int i = 0; i < n; i++)
        y[i] = a * x[i] + y[i];
}

static float sdot(const float *x, const float *y, int n)
{
    float s = 0.0f;
    for (int i = 0; i < n; i++)
        s += x[i] * y[i];
    return s;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        x[i] = (float)((i * 7) % 17 - 8) / 4.0f;
        y[i] = (float)((i * 5) % 13 - 6) / 8.0f;
        z[i] = (float)((i * 3) % 11 - 5) / 16.0f;
    }
    double total = 0.0;
    for (int rep = 0; rep < 40000; rep++) {
        saxpy(y, x, rep & 1 ? 0.75f : -0.5f, N - (rep & 3));
        total += sdot(x, z, N - (rep & 7));
    }
    double sum = 0.0;
    for (int i = 0; i < N; i++)
        sum += (double)y[i] * (double)(i & 7);
    printf("saxpy %lld %lld\n", (long long)(sum * 64.0), (long long)(total * 64.0));
    return 0;
}
