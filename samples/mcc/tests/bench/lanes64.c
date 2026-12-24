/* 64-bit lane multiplies, unsigned compares and arithmetic shifts: one
 * instruction each with AVX-512 (vpmullq, vpcmpuq, vpsraq), scalar code
 * before it. */
#include <stdint.h>
#include <stdio.h>

#define N 1024
static uint64_t a[N], b[N], dst[N];

static void lanes64(uint64_t *out, const uint64_t *x, const uint64_t *y, int n)
{
    for (int i = 0; i < n; i++) {
        uint64_t p = x[i] * y[i], m = x[i] < y[i] ? x[i] : y[i];
        out[i] = p ^ m ^ (uint64_t)((int64_t)p >> 7);
    }
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (uint64_t)i * 0x9e3779b97f4a7c15u;
        b[i] = (uint64_t)(N - i) * 0xc2b2ae3d27d4eb4fu;
    }
    uint64_t sum = 0;
    for (int rep = 0; rep < 200000; rep++) {
        lanes64(dst, a, b, N - (rep & 3));
        sum += dst[rep & (N - 1)];
        a[rep & (N - 1)] ^= sum;
    }
    printf("lanes64 %llu\n", (unsigned long long)sum);
    return 0;
}
