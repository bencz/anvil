/* Loops the vectorizer widens to 256 bits on AVX2 CPUs: per-lane shifts by
 * a lane's own count, integer accumulations and reductions, and a
 * multiply-add.  The FP values are small integers, so every product and
 * sum is exact: the output is the same with and without
 * -ffp-contract=fast and -fassociative-math, which give the multiply-add
 * and the vector FP sum.  One loop per function: a loop following another
 * in the same function is not vectorized (REVIEW R124). */
#include <stdio.h>

#define N 203

static unsigned a[N], counts[N], left[N], right[N];
static int s[N], arithmetic[N], signed_counts[N];
static short h[N];
static float x[N], y[N];

static void shift_left(int n)
{
    for (int i = 0; i < n; i++)
        left[i] = a[i] << (counts[i] & 31);
}

static void shift_right(int n)
{
    for (int i = 0; i < n; i++)
        right[i] = a[i] >> (counts[i] & 31);
}

static void shift_arithmetic(int n)
{
    for (int i = 0; i < n; i++)
        arithmetic[i] = s[i] >> (signed_counts[i] & 31);
}

static unsigned sum_ints(const int *v, int n)
{
    unsigned total = 0;
    for (int i = 0; i < n; i++)
        total += (unsigned)v[i];
    return total;
}

static unsigned xor_all(const unsigned *v, int n)
{
    unsigned total = 0;
    for (int i = 0; i < n; i++)
        total ^= v[i];
    return total;
}

static int max_ints(const int *v, int n)
{
    int best = v[0];
    for (int i = 1; i < n; i++)
        best = v[i] > best ? v[i] : best;
    return best;
}

static int sum_shorts(const short *v, int n)
{
    int total = 0;
    for (int i = 0; i < n; i++)
        total += v[i];
    return total;
}

static void multiply_add(float *out, const float *in, float k, int n)
{
    for (int i = 0; i < n; i++)
        out[i] = k * in[i] + out[i];
}

static float sum_floats(const float *v, int n)
{
    float total = 0;
    for (int i = 0; i < n; i++)
        total += v[i];
    return total;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a[i] = 0x9e3779b9u * (unsigned)(i + 1);
        counts[i] = (unsigned)(i * 7 + 3);
        signed_counts[i] = i * 5 + 1;
        s[i] = (int)(a[i] ^ 0x5bd1e995u);
        h[i] = (short)(i * 131 - 9000);
        x[i] = (float)(i % 17 - 8);
        y[i] = (float)(i % 5);
    }
    for (int n = 1; n <= N; n += 29) {
        shift_left(n);
        shift_right(n);
        shift_arithmetic(n);
        printf("n=%d shifts %u %u %u\n", n, xor_all(left, n), xor_all(right, n), sum_ints(arithmetic, n));
        printf("n=%d sums %u %u %d %d\n", n, sum_ints(s, n), xor_all(a, n), max_ints(s, n), sum_shorts(h, n));
        multiply_add(y, x, 3.0f, n);
        printf("n=%d fma %.1f %.1f\n", n, (double)sum_floats(y, n), (double)y[n - 1]);
    }
    return 0;
}
