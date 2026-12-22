/* Dot product of 16-bit integers into a 32-bit sum (C's int arithmetic). */
#include <stdint.h>
#include <stdio.h>

#define N 4096
static int16_t a[N], b[N];

static int32_t dot16(const int16_t *a, const int16_t *b, int n)
{
    int32_t s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (int16_t)((i * 1237 + 11) % 4096 - 2048);
        b[i] = (int16_t)((i * 53 + 7) % 255 - 127);
    }
    long long total = 0;
    for (int rep = 0; rep < 100000; rep++)
        total += dot16(a, b, N - (rep & 15));
    printf("dot16 %lld\n", total);
    return 0;
}
