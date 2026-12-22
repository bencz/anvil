#include "bench.h"

void kcvt_i2f(float *y, const int32_t *x, int32_t n);
void kcvt_u2f(float *y, const uint32_t *x, int32_t n);
void kcvt_f2i(int32_t *y, const float *x, int32_t n);
void kcvt_f2d(double *y, const float *x, int32_t n);
void kcvt_d2f(float *y, const double *x, int32_t n);
void kcvt_i2d(double *y, const int32_t *x, int32_t n);
void kcvt_d2i(int32_t *y, const double *x, int32_t n);
void kcvt_abs(float *y, const float *x, int32_t n);

/* Every value converts exactly or within the destination's range, so the
 * results do not depend on out-of-range behavior; the checksums read each
 * result's bits. */
#define N BENCH_PICK(4096, 1000)
static int32_t ints[N], int_out[N];
static uint32_t uints[N];
static float floats[N], float_out[N];
static double doubles[N], double_out[N];

static uint64_t mix(uint64_t h, uint64_t value)
{
    return (h ^ value) * 1099511628211u;
}

static uint64_t sum_ints(uint64_t h, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        h = mix(h, (uint32_t)int_out[i]);
    return h;
}

static uint64_t sum_floats(uint64_t h, int32_t n)
{
    for (int32_t i = 0; i < n; i++) {
        union { float f; uint32_t u; } bits = { float_out[i] };
        h = mix(h, bits.u);
    }
    return h;
}

static uint64_t sum_doubles(uint64_t h, int32_t n)
{
    for (int32_t i = 0; i < n; i++) {
        union { double d; uint64_t u; } bits = { double_out[i] };
        h = mix(h, bits.u);
    }
    return h;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        ints[i] = (i * 7919) % 200003 - 100001;
        uints[i] = (uint32_t)i * 2654435761u;
        floats[i] = (float)((i * 37) % 1001 - 500) / 8.0f;
        doubles[i] = (double)((i * 53) % 3001 - 1500) / 16.0;
    }
    uint64_t h = 14695981039346656037u;
    for (int rep = 0; rep < BENCH_PICK(20000, 4); rep++) {
        int32_t n = N - (rep & 7);
        int last = rep == BENCH_PICK(20000, 4) - 1;
        kcvt_i2f(float_out, ints, n);
        h = last ? sum_floats(h, n) : h;
        kcvt_u2f(float_out, uints, n);
        h = last ? sum_floats(h, n) : h;
        kcvt_f2i(int_out, floats, n);
        h = last ? sum_ints(h, n) : mix(h, (uint32_t)int_out[rep & 511]);
        kcvt_f2d(double_out, floats, n);
        h = last ? sum_doubles(h, n) : h;
        kcvt_d2f(float_out, doubles, n);
        h = last ? sum_floats(h, n) : h;
        kcvt_i2d(double_out, ints, n);
        h = last ? sum_doubles(h, n) : h;
        kcvt_d2i(int_out, doubles, n);
        h = last ? sum_ints(h, n) : h;
        kcvt_abs(float_out, floats, n);
        h = last ? sum_floats(h, n) : h;
    }
    printf("convert %llu\n", (unsigned long long)h);
    return 0;
}
