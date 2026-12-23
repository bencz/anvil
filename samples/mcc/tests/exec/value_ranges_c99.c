/* Value ranges: compares a dominating test decides, divisions of values
 * known non-negative, extensions of them, 64-bit operations on values
 * that fit a word, shifts of extended 64-bit values, switches over a
 * masked selector (every value a case, so no default runs) and loops
 * bounded by their tests, at the edges of each range: the C values on
 * every target. */
#include <limits.h>
#include <stdio.h>

static int print_digits(int n, char *out)
{
    int length = 0;
    char digits[12];
    int count = 0;
    if (n < 0) {
        out[length++] = '-';
        if (n == INT_MIN) {
            n = n / 10;
            digits[count++] = '8';
            n = -n;
        } else {
            n = -n;
        }
    }
    do {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (count)
        out[length++] = digits[--count];
    out[length] = 0;
    return length;
}

static int quarter(int x)
{
    if (x < 0)
        return -1;
    return x / 4 + x % 8 + x / 10 + x % 7;
}

static long long widen(int x)
{
    if (x < 0)
        return 0;
    return (long long)x * 3;
}

static int implied(int x)
{
    int hits = 0;
    if (x > 10) {
        hits += x > 5;
        hits += x >= 11;
        hits += x == 10;
        if (x < 20)
            hits += 2 * (x < 30) + (x > 19);
    }
    if (x >= '0' && x <= '9')
        hits += 100 * (x - '0' < 10) + (x > '9');
    return hits;
}

static unsigned long long narrow_ops(unsigned long long a, unsigned long long b)
{
    if (a > 4000000000u || b == 0 || b > 70000)
        return a;
    return a / b + a % b + (a < b) + (b * 60000 > a);
}

static long long signed_narrow(long long a, long long b)
{
    if (a < -2000000000 || a > 2000000000 || b < 1 || b > 1000)
        return 7;
    return a / b + a % b + a * b;
}

static int classify(unsigned x)
{
    switch (x & 7) {
    case 0: return 11;
    case 1: return 22;
    case 2: return 33;
    case 3: return 44;
    case 4: return 55;
    case 5: return 66;
    case 6: return 77;
    case 7: return 88;
    default: return -1;
    }
}

static int dispatch(unsigned char c, int a)
{
    switch (c >> 5) {
    case 0: return a + 1;
    case 1: return (int)((unsigned)a * 3u);
    case 2: return a - 7;
    case 3: return a ^ 5;
    case 4: return (int)((unsigned)a << 2);
    case 5: return a / 3;
    case 6: return a | 9;
    case 7: return a & 12;
    default: return 0;
    }
}

static unsigned long long shifted(unsigned u, int s)
{
    unsigned long long wide = (unsigned long long)u;
    long long signed_wide = (long long)s;
    unsigned long long masked = wide & 0xffffff;
    return (wide << 3) ^ (wide << 31) ^ (wide >> 7) ^ (wide >> 33) ^ (masked << 40) ^ ((unsigned long long)signed_wide << 5) ^
           (unsigned long long)(signed_wide >> 3) ^ (unsigned long long)(signed_wide >> 40) ^ ((unsigned long long)signed_wide << 33);
}

static unsigned bounded_sum(const int *values, int n)
{
    unsigned total = 0;
    for (int i = 0; i < n && i < 16; i++) {
        int k = i * 2 + 1;
        total += (unsigned)values[i] * (k < 40) + (i >= 0) - (k > 31);
    }
    return total;
}

static int clamp(int v)
{
    int c = v < -100 ? -100 : v > 100 ? 100 : v;
    return c / 2 + (c >= -100) + (c <= 100) * 1000;
}

/* 64-bit operations of 32-bit values: done in the word on 32-bit targets
 * where they fit (INT_MIN / -1 does not), whatever strength reduction
 * makes of their extensions. */
static long long tenth(int n)
{
    if (n < 0)
        return 0;
    return (long long)(n / 10) * 7;
}

static unsigned long long masked_product(unsigned long long a, unsigned long long b)
{
    return (a & 0xffff) * (b & 0xffff);
}

static long long narrow_product(long long a, long long b)
{
    return (long long)(short)a * (signed char)b;
}

static int compare_remainder(long long a, long long b)
{
    long long c = b % 101;
    if (a < INT_MIN || a > INT_MAX || c < -100 || c > 100)
        return 9;
    return (a < c) + 2 * (a <= c);
}

static unsigned long long widened_sum(unsigned x, unsigned y)
{
    unsigned s = (x & 0xffff) + (y & 0xffff);
    return (unsigned long long)s;
}

static int folded_divisor(unsigned long long x)
{
    unsigned long long d = (x & 7) < 8;
    return (int)(((x & 0xffffffffu) / d) & 0xff);
}

static long long signed_quotient(int x, int y)
{
    return (long long)x / (y < 0 ? -1 : 1);
}

/* Negative labels of an unsigned selector are its top values. */
static int unsigned_labels(unsigned u)
{
    switch (u) {
    case -1:
        return 3;
    case 0:
        return 5;
    case 1:
        return 7;
    case -2:
        return 11;
    default:
        return 13;
    }
}

/* The digit sum of |n| (n > INT_MIN), its absolute value a select. */
static int magnitude_digits(int n)
{
    int sum = 0;
    if (n < 0)
        n = -n;
    do {
        sum += n % 10;
        n /= 10;
    } while (n > 0);
    return sum;
}

int main(void)
{
    static const int values[] = { INT_MIN, INT_MIN + 1, -1000, -101, -100, -9, -1, 0, 1, 7, 9, 10, 11, 19, 20, 29, 47, 48, 57, 58, 100, 101,
                                  1000, 65535, INT_MAX - 1, INT_MAX };
    int n = (int)(sizeof(values) / sizeof(values[0]));
    unsigned long long total = 0;
    char text[16];
    for (int i = 0; i < n; i++) {
        int v = values[i];
        total = total * 7 + (unsigned long long)print_digits(v, text);
        if (v != INT_MIN)
            total += (unsigned long long)magnitude_digits(v);
        for (const char *p = text; *p; p++)
            total += (unsigned long long)*p;
        total = total * 3 + (unsigned long long)quarter(v) + (unsigned long long)widen(v) + (unsigned long long)implied(v) +
                (unsigned long long)classify((unsigned)v) + (unsigned long long)clamp(v);
        total += narrow_ops((unsigned long long)(unsigned)v, (unsigned long long)(i * 997 + 1));
        total += (unsigned long long)signed_narrow(v, i - 3);
        total ^= narrow_ops(4000000000u, (unsigned long long)(i + 1)) << 2;
        total += (unsigned long long)dispatch((unsigned char)((unsigned)v * 37u), v) + shifted((unsigned)v, v) % 1000003u;
    }
    for (int i = 0; i < n; i++) {
        int v = values[i];
        long long wide = (long long)v * (i + 1);
        total = total * 5 + (unsigned long long)tenth(v) + masked_product((unsigned long long)wide, (unsigned long long)v) +
                (unsigned long long)narrow_product(wide, v) + (unsigned long long)compare_remainder(wide, v) + (unsigned long long)compare_remainder(v, wide);
        total += widened_sum((unsigned)v, (unsigned)i * 40503u) + (unsigned long long)folded_divisor((unsigned long long)wide) +
                 (unsigned long long)signed_quotient(v, i - 2) + (unsigned long long)unsigned_labels((unsigned)v) +
                 (unsigned long long)unsigned_labels((unsigned)(i - 3));
    }
    total += bounded_sum(values, n) + bounded_sum(values, 3);
    print_digits(INT_MIN, text);
    printf("%llu %s\n", total, text);
    return 0;
}
