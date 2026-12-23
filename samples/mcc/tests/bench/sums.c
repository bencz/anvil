/* Narrow elements summed into wider accumulators: bytes into an unsigned
 * 32-bit sum, halfwords into a signed one (C's int arithmetic). */
#include <stdint.h>
#include <stdio.h>

#define N 4096
static uint8_t a[N];
static int16_t h[N];

static uint32_t sum8(const uint8_t *bytes, int n)
{
    uint32_t s = 0;
    for (int i = 0; i < n; i++)
        s += bytes[i];
    return s;
}

static int32_t sum16(const int16_t *halves, int n)
{
    int32_t s = 0;
    for (int i = 0; i < n; i++)
        s += halves[i];
    return s;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (uint8_t)((i * 37 + 11) % 256);
        h[i] = (int16_t)((i * 2741 + 7) % 65536 - 32768);
    }
    long long total = 0;
    for (int rep = 0; rep < 100000; rep++)
        total += (long long)sum8(a, N - (rep & 15)) + sum16(h, N - (rep & 7));
    printf("sums %lld\n", total);
    return 0;
}
