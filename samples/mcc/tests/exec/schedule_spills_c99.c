/* Allocated code an in-order core's scheduler reorders: more values live
 * than registers (spills and reloads), divisions and remainders beside
 * them (registers the printer takes for itself), 64-bit sums carried
 * across 32-bit halves, compares read by a select and a branch, and
 * floating-point values live across the same code. */
#include <stdio.h>

static unsigned mix(const unsigned *in, unsigned n, unsigned divisor)
{
    unsigned a = in[0], b = in[1], c = in[2], d = in[3], e = in[4], f = in[5], g = in[6], h = in[7];
    unsigned i = in[8], j = in[9], k = in[10], l = in[11], m = in[12], o = in[13], p = in[14], q = in[15];
    for (unsigned s = 0; s < n; s++) {
        unsigned t = a * 3 + b / divisor + c % (divisor + 1);
        a = b ^ t;
        b = c + (d >> 3);
        c = d - e * 5;
        d = e + f / (s + 1);
        e = f ^ (g << 2);
        f = g + h % 7;
        g = h - i;
        h = i * 9 + j;
        i = j ^ k;
        j = k + l / 3;
        k = l - m;
        l = m + o * 11;
        m = o ^ p;
        o = p + q % 5;
        p = q * 7 + t;
        q = t > a ? t - a : a - t;
    }
    return a + b + c + d + e + f + g + h + i + j + k + l + m + o + p + q;
}

static long long carried(const long long *in, int n, long long bias)
{
    long long s0 = 0, s1 = 1, s2 = 2, s3 = 3, s4 = 4, s5 = 5;
    for (int i = 0; i < n; i++) {
        long long v = in[i] + bias;
        s0 += v;
        s1 += v * 3;
        s2 -= v >> 2;
        s3 += s0 < s1 ? s2 : s1;
        s4 ^= v + s3;
        s5 += s4 / (i + 1);
    }
    return s0 + s1 + s2 + s3 + s4 + s5;
}

static int flags(const int *in, int n, int *count)
{
    int total = 0, seen = 0;
    for (int i = 0; i < n; i++) {
        int x = in[i], y = in[n - 1 - i];
        int below = x < y;
        total += below ? x * 2 : y / 3 + 1;
        if (x < y)
            seen++;
        total ^= x % 13 + y % 11;
    }
    *count = seen;
    return total;
}

static double blend(const double *in, int n, double scale)
{
    double a = in[0], b = in[1], c = in[2], d = in[3], e = in[4], f = in[5], g = in[6], h = in[7], k = in[8];
    for (int i = 0; i < n; i++) {
        double t = a * scale + b / (c + 9.0) - d;
        a = b + e * 0.5;
        b = c - f;
        c = d * 1.25 + g;
        d = e - h * 0.75;
        e = f + k;
        f = g * 0.5 + t;
        g = h - t * 0.25;
        h = k + a;
        k = t > a ? t - a : a - t;
    }
    return a + b + c + d + e + f + g + h + k;
}

int main(void)
{
    unsigned in[16];
    for (unsigned i = 0; i < 16; i++)
        in[i] = i * 2654435761u + 12345u;
    printf("%u %u\n", mix(in, 40, 7), mix(in, 3, 1000));
    long long wide[12];
    for (int i = 0; i < 12; i++)
        wide[i] = (long long)(i * 7919 - 30000) * 100003LL;
    printf("%lld %lld\n", carried(wide, 12, 5), carried(wide, 5, -4000000000LL));
    int values[10] = {5, -3, 12, 7, -20, 33, 0, 9, -1, 4}, count = 0;
    int total = flags(values, 10, &count);
    printf("%d %d\n", total, count);
    double reals[9] = {1.5, -2.0, 3.25, 0.5, 8.0, -1.75, 2.5, 6.0, -0.5};
    printf("%.6f %.6f\n", blend(reals, 20, 0.5), blend(reals, 3, -1.5));
    return 0;
}
