/* Butterflies over t[k + j] and t[k + j + s] (one sum read by two
 * addresses, steps by an invariant s from an outer index), rows reached as
 * (t + j)[s], and 64-bit products of a factor selected between a
 * sign-extended int and a constant, negative values included, reduced
 * modulo a prime: the C values on every target. */
#include <stdio.h>

#define M 1811939329

static void butterflies(int *t, int n, int s, int d, int h)
{
    for (int k = 0; k < n; k += 2 * s) {
        int c = h ? -1 : 1;
        for (int j = 0; j < s; j++) {
            int a = (int)(t[k + j + s] * (h ? c : 1LL) % M);
            t[k + j + s] = (int)((t[k + j] - (long long)a) * (h ? 1LL : c) % M);
            t[k + j] = (int)((t[k + j] + (long long)a) % M);
            c = (int)(c * 1LL * d % M);
        }
    }
}

static unsigned long long rows(const int *t, int n, int s)
{
    unsigned long long sum = 0;
    for (int j = 0; j + s < n; j++) {
        const int *p = t + j;
        sum = sum * 31 + (unsigned)p[s];
    }
    return sum;
}

int main(void)
{
    static int t[256];
    for (int i = 0; i < 256; i++)
        t[i] = (int)((i * 2654435761u) % 1000000007u) - 500000000 + (i & 1 ? -i : i);
    for (int pass = 0; pass < 2; pass++)
        for (int s = 1; s < 256; s *= 2)
            butterflies(t, 256, s, pass ? -839354248 : 136, pass);
    unsigned long long sum = 0;
    for (int i = 0; i < 256; i++)
        sum = sum * 3 + (unsigned)t[i];
    printf("%llu %llu %llu\n", sum, rows(t, 256, 7), rows(t, 256, 128));
    return 0;
}
