/* Loops the vectorizer widens with AVX-512 forms on xmm and ymm registers:
 * 64-bit lane multiplies, arithmetic shifts, unsigned compares and
 * maximum reductions, every integer compare predicate, and a loop whose
 * twenty loop-invariant coefficients and their products keep more vectors
 * live than sixteen registers hold, so with AVX-512 its compares, selects
 * and bitwise operations name xmm16 to xmm31 (their EVEX forms).  Without
 * AVX-512 the same loops run in the AVX2 or SSE forms, or scalar.  One loop
 * per function: a loop following another in the same function is not
 * vectorized (REVIEW R124). */
#include <stdio.h>

#define N 203

static int a[N], b[N], o[N], cmp_out[N];
static unsigned u32a[N], u32b[N];
static unsigned long long u[N], v[N], w[N];
static long long s[N];

static void many(int k0, int k1, int k2, int k3, int k4, int k5, int k6, int k7, int k8, int k9, int k10, int k11, int k12, int k13, int k14,
                 int k15, int k16, int k17, int k18, int k19, int n)
{
    for (int i = 0; i < n; i++) {
        int x = a[i], y = b[i];
        int t = ((x + k0) * (y + k1)) ^ ((x + k2) * (y + k3)) ^ ((x + k4) * (y + k5)) ^ ((x + k6) * (y + k7)) ^ ((x + k8) * (y + k9));
        int r = ((x - k10) * (y - k11)) + ((x - k12) * (y - k13)) + ((x - k14) * (y - k15)) + ((x - k16) * (y - k17)) + ((x ^ k18) * (y ^ k19));
        o[i] = (t != r) ? t : r + 1;
    }
}

static void min_unsigned64(int n)
{
    for (int i = 0; i < n; i++)
        w[i] = u[i] < v[i] ? u[i] : v[i];
}

static void above_unsigned64(int n)
{
    for (int i = 0; i < n; i++)
        w[i] = u[i] >= v[i] ? u[i] - v[i] : v[i] - u[i];
}

static void shift_signed64(int n)
{
    for (int i = 0; i < n; i++)
        s[i] = s[i] >> 3;
}

static void shift_signed64_by_lane(int n)
{
    for (int i = 0; i < n; i++)
        s[i] = s[i] >> (u[i] & 63);
}

static void multiply64(int n)
{
    for (int i = 0; i < n; i++)
        u[i] = u[i] * v[i] + 1;
}

static long long max_signed64(int n)
{
    long long best = s[0];
    for (int i = 0; i < n; i++)
        best = s[i] > best ? s[i] : best;
    return best;
}

static unsigned long long min_unsigned64_reduce(int n)
{
    unsigned long long best = v[0];
    for (int i = 0; i < n; i++)
        best = v[i] < best ? v[i] : best;
    return best;
}

static void compare_predicates(int n)
{
    for (int i = 0; i < n; i++)
        cmp_out[i] = (a[i] != b[i]) + 2 * (a[i] <= b[i]) + 4 * (a[i] >= b[i]) + 8 * (u32a[i] > u32b[i]) + 16 * (u32a[i] <= u32b[i]);
}

static unsigned long long hash(int n)
{
    unsigned long long h = 0;
    for (int i = 0; i < n; i++)
        h = h * 31 + (unsigned)o[i] + w[i] + (unsigned long long)s[i] + u[i] + (unsigned)cmp_out[i];
    return h;
}

int main(void)
{
    for (int n = 1; n <= N; n += 29) {
        for (int i = 0; i < N; i++) {
            a[i] = i * 7 - 300;
            b[i] = 1000 - i * 13;
            u32a[i] = 0x9e3779b9u * (unsigned)(i + 1);
            u32b[i] = 0x85ebca6bu * (unsigned)(N - i);
            u[i] = (unsigned long long)i * 0x9e3779b97f4a7c15ull;
            v[i] = (unsigned long long)(N - i) * 0xc2b2ae3d27d4eb4full;
            s[i] = (long long)(u[i] ^ v[i]);
        }
        many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, n);
        min_unsigned64(n);
        unsigned long long first = hash(n);
        above_unsigned64(n);
        shift_signed64(n);
        long long best = max_signed64(n);
        shift_signed64_by_lane(n);
        multiply64(n);
        unsigned long long least = min_unsigned64_reduce(n);
        compare_predicates(n);
        printf("n=%d %llx %llx %lld %llx\n", n, first, hash(n), best, least);
    }
    return 0;
}
