/* Dot product of signed bytes into a 32-bit sum (C's int arithmetic). */
#include <stdint.h>
#include <stdio.h>

#define N 4096
static int8_t a[N], b[N];

static int32_t dot8(const int8_t *a, const int8_t *b, int n)
{
    int32_t s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (int8_t)((i * 37 + 11) % 256 - 128);
        b[i] = (int8_t)((i * 53 + 7) % 255 - 127);
    }
    long long total = 0;
    for (int rep = 0; rep < 100000; rep++)
        total += dot8(a, b, N - (rep & 15));
    printf("dot8 %lld\n", total);
    return 0;
}
