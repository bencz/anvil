/* Wrapping products of 32-bit and 16-bit elements. */
#include <stdint.h>
#include <stdio.h>

#define N 4096
static uint32_t a[N];
static uint16_t h[N];

static uint32_t factors32(const uint32_t *v, int n)
{
    uint32_t p = 1;
    for (int i = 0; i < n; i++)
        p *= v[i];
    return p;
}

static uint16_t factors16(const uint16_t *v, int n)
{
    uint16_t p = 1;
    for (int i = 0; i < n; i++)
        p = (uint16_t)((uint32_t)v[i] * p);
    return p;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (uint32_t)(i * 2654435761u) | 1u;
        h[i] = (uint16_t)((i * 40503u) | 1u);
    }
    unsigned long long total = 0;
    for (int rep = 0; rep < 100000; rep++)
        total += factors32(a, N - (rep & 15)) + factors16(h, N - (rep & 7));
    printf("factors %llu\n", total);
    return 0;
}
