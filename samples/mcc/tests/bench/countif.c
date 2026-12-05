/* Conditional counts over an int array, repeated: if (a[i] > t) c++ and
 * c += a[i] == v, the shape of histogram and filter loops. */
#include <stdio.h>

#define N 4096
static int data[N];

static int count_above(const int *a, int n, int t)
{
    int c = 0;
    for (int i = 0; i < n; i++)
        if (a[i] > t)
            c++;
    return c;
}

static int count_equal(const int *a, int n, int v)
{
    int c = 0;
    for (int i = 0; i < n; i++)
        c += a[i] == v;
    return c;
}

int main(void)
{
    unsigned seed = 12345;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        data[i] = (int)(seed >> 16) % 1000 - 500;
    }
    long total = 0;
    for (int rep = 0; rep < 40000; rep++)
        total += count_above(data, N, rep % 700 - 350) + count_equal(data, N, rep % 1000 - 500);
    printf("countif %ld\n", total);
    return 0;
}
