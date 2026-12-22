/* Floating-point thresholds over a double array, repeated: NaNs skipped,
 * the values above a bound counted and every value clamped into a range
 * and summed in order (a compare as a branch, a 0/1 value and selects). */
#include <stdio.h>

#define N 4096
static double data[N];

static long threshold(const double *a, int n, double lo, double hi, double *out)
{
    long above = 0;
    double sum = 0.0;
    for (int i = 0; i < n; i++) {
        double x = a[i];
        if (x != x)
            continue;
        above += x > hi;
        sum += x > hi ? hi : x < lo ? lo : x;
    }
    *out = sum;
    return above;
}

int main(void)
{
    volatile double zero = 0.0;
    unsigned seed = 12345;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        data[i] = i % 61 == 7 ? zero / zero : (double)((int)(seed >> 16) % 4000 - 2000) / 1000.0;
    }
    long total = 0;
    double sums = 0.0;
    for (int rep = 0; rep < 20000; rep++) {
        double sum;
        total += threshold(data, N, -1.0 - rep % 3, 1.25 + rep % 5, &sum);
        sums += sum;
    }
    printf("threshold %ld %.6f\n", total, sums);
    return 0;
}
