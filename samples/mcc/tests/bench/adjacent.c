/* Two loops in sequence: the first loop's exit leads to the second loop's
 * header, both vectorized.  Unsigned elements: the sums wrap. */
#include <stdio.h>

#define N 4096
static unsigned a[N];
static unsigned b[N];

static void adjacent(unsigned *a, unsigned *b, int n, unsigned k)
{
    for (int i = 0; i < n; i++)
        a[i] += k;
    for (int j = 0; j < n; j++)
        b[j] += a[j] ^ k;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = (unsigned)(i * 37 - 1000);
        b[i] = (unsigned)(i * 11 + 5);
    }
    for (int rep = 0; rep < 100000; rep++)
        adjacent(a, b, N - (rep & 15), (unsigned)(rep & 7) - 3);
    unsigned long long total = 0;
    for (int i = 0; i < N; i++)
        total += (unsigned long long)a[i] * (unsigned)(i & 7) + b[i];
    printf("adjacent %llu\n", total);
    return 0;
}
