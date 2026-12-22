/* Element-wise minimum written as a conditional expression and clamped
 * to a range, in one loop. */
#include <stdint.h>
#include <stdio.h>

#define N 4096
static int32_t a[N], b[N], out[N];

static void extremes(int n, int32_t low, int32_t high)
{
    for (int i = 0; i < n; i++) {
        int32_t least = a[i] < b[i] ? a[i] : b[i];
        int32_t v = least > low ? least : low;
        out[i] = v < high ? v : high;
    }
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (i * 37 + 11) % 2000 - 1000;
        b[i] = (i * 53 + 7) % 1800 - 900;
    }
    long long total = 0;
    for (int rep = 0; rep < 50000; rep++) {
        extremes(N - (rep & 15), -500 + (rep & 7), 500 - (rep & 3));
        total += out[rep & 1023];
    }
    printf("minmax %lld\n", total);
    return 0;
}
