/* Copies through pointers stepped in lockstep (`while (n-- > 0) *d++ =
 * *s++`) over int, short and long long elements, with and without restrict
 * and const, at counts of zero, one, a negative count and longer runs, and
 * an overlapping copy one element up (each element read before the copy
 * overwrites it, so the first spreads). */
#include <stdio.h>

static void copy_ints(int *d, int *s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

static void copy_restricted(int *restrict d, const int *restrict s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

static void copy_shorts(short *d, const short *s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

static void copy_wide(long long *d, const long long *s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

static unsigned long long sum_ints(const int *a, int n)
{
    unsigned long long sum = 0;
    for (int i = 0; i < n; i++)
        sum = sum * 31 + (unsigned)a[i];
    return sum;
}

int main(void)
{
    int a[40], b[40];
    short h[40], g[40];
    long long w[40], v[40];
    for (int i = 0; i < 40; i++) {
        a[i] = i * 7 - 50;
        b[i] = -1;
        h[i] = (short)(i * 1000 - 9000);
        g[i] = 3;
        w[i] = (long long)i * 0x100000001LL;
        v[i] = 0;
    }
    static const long counts[] = { 0, 1, -3, 17, 40 };
    for (int c = 0; c < 5; c++) {
        long n = counts[c];
        copy_ints(b, a, n);
        copy_restricted(b + 1, a + 2, n > 38 ? 38 : n);
        copy_shorts(g, h, n);
        copy_wide(v, w, n);
        printf("n=%ld: %llu %d %d %lld\n", n, sum_ints(b, 40), b[0], g[n > 0 ? n - 1 : 0], v[n > 0 ? n - 1 : 0]);
    }
    copy_ints(a + 1, a, 20);
    printf("overlap: %llu %d %d\n", sum_ints(a, 40), a[1], a[20]);
    return 0;
}
