/* Sums into wider accumulators (int into long long, unsigned char into
 * unsigned, short into int) and a Horner polynomial (a * x + c chains, one
 * fused multiply-add each where the CPU has FMA and contraction is
 * allowed: -ffp-contract=fast with an FMA model), repeated. */
#include <stdio.h>

#define N 4096
static int words[N];
static unsigned char bytes[N];
static short halves[N];
static double points[N];

static long long sum_words(const int *a, int n)
{
    long long s = 0;
    for (int i = 0; i < n; i++)
        s += a[i];
    return s;
}

static unsigned sum_bytes(const unsigned char *a, int n)
{
    unsigned s = 0;
    for (int i = 0; i < n; i++)
        s += a[i];
    return s;
}

static int sum_halves(const short *a, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i];
    return s;
}

static double horner(const double *x, int n, double scale)
{
    double s = 0.0;
    for (int i = 0; i < n; i++) {
        double t = x[i] * scale;
        s += ((0.25 * t + 0.5) * t - 0.125) * t + 1.0;
    }
    return s;
}

int main(void)
{
    unsigned seed = 12345;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        words[i] = (int)(seed ^ (seed << 11));
        bytes[i] = (unsigned char)(seed >> 13);
        halves[i] = (short)(seed >> 7);
        points[i] = (double)(int)(seed >> 20) / 4096.0 - 0.125;
    }
    long long total = 0;
    double curve = 0.0;
    for (int rep = 0; rep < 20000; rep++) {
        int n = N - (rep & 3);
        total += sum_words(words, n) + sum_bytes(bytes, n) + sum_halves(halves, n);
        curve += horner(points, n, 1.0 + (rep & 7) / 64.0);
    }
    printf("widesum %lld %.3e\n", total, curve);
    return 0;
}
