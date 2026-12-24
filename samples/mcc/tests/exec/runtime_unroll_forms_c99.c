#include <stddef.h>
#include <stdio.h>

/* Counted loops of every test form runtime unrolling takes, run with trip
 * counts around the copies per test (0 to 19) and across the counters'
 * limits; size_t indexes counting down and read backwards, whose copies
 * address below the first one. */

static unsigned up_lt(const unsigned char *p, int n)
{
    unsigned h = 7;
    for (int i = 0; i < n; i++)
        h = h * 31u + p[i] + (unsigned)i;
    return h;
}

static unsigned up_le(const unsigned char *p, int lo, int hi)
{
    unsigned h = 3;
    for (int i = lo; i <= hi; i++)
        h = (h ^ p[i & 63]) * 17u + (unsigned)i;
    return h;
}

static unsigned down_gt(const unsigned char *p, int n)
{
    unsigned h = 11;
    for (int i = n; i > 0; i--)
        h = h * 5u + p[i] - (unsigned)i;
    return h;
}

static unsigned down_ge(const unsigned char *p, unsigned lo, unsigned hi)
{
    unsigned h = 13;
    for (unsigned i = hi; i >= lo; i--)
        h = (h << 1) ^ p[i & 63] ^ i;
    return h;
}

static unsigned signed_down_ge(const int *p, int lo, int hi)
{
    unsigned s = 0;
    for (int i = hi; i >= lo; i--)
        s = s * 3u + (unsigned)p[i & 63] - (unsigned)i;
    return s;
}

static void copy_down(unsigned char *d, const unsigned char *s, size_t n)
{
    for (size_t i = n; i > 0; i--)
        d[i - 1] = (unsigned char)(s[i - 1] + i);
}

static void copy_reversed(unsigned char *d, const unsigned char *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = s[n - 1 - i];
}

static unsigned long long sum_bytes(const unsigned char *p, size_t n)
{
    unsigned long long s = 0;
    for (size_t i = 0; i < n; i++)
        s = s * 131 + p[i];
    return s;
}

static unsigned long long unsigned_ne(const unsigned *p, unsigned long long from, unsigned long long to)
{
    unsigned long long s = 1;
    for (unsigned long long i = from; i != to; i++)
        s = s * 3 + p[i & 63] + i;
    return s;
}

static long long reversed_operands(const int *p, long long n)
{
    long long s = 0;
    for (long long i = 0; n > i; i++)
        s += (long long)p[i & 63] * (i + 1);
    return s;
}

static unsigned wrapping(unsigned start, unsigned count)
{
    unsigned s = 0;
    unsigned end = start + count;
    for (unsigned i = start; i != end; i++)
        s = s * 7u + i;
    return s;
}

static int extremes(int lo)
{
    int s = 0;
    for (int i = lo; i <= 2147483647 - 1; i++)
        s ^= i;
    return s;
}

int main(void)
{
    unsigned char bytes[64];
    unsigned words[64];
    int ints[64];
    for (int i = 0; i < 64; i++) {
        bytes[i] = (unsigned char)(i * 37 + 11);
        words[i] = (unsigned)i * 2654435761u;
        ints[i] = i * 13 - 400;
    }
    unsigned long long check = 0;
    for (int n = 0; n < 20; n++) {
        check = check * 1000003u + up_lt(bytes, n);
        check = check * 1000003u + up_le(bytes, n - 3, 2 * n - 4);
        check = check * 1000003u + down_gt(bytes, n);
        check = check * 1000003u + down_ge(bytes, (unsigned)n + 1, (unsigned)(2 * n + n % 3));
        check = check * 1000003u + down_ge(bytes, 1, (unsigned)n);
        check = check * 1000003u + signed_down_ge(ints, n - 7, n);
        check = check * 1000003u + signed_down_ge(ints, -2147483647, -2147483647 + n);
        unsigned char copied[64];
        copy_down(copied, bytes, (size_t)n);
        check = check * 1000003u + sum_bytes(copied, (size_t)n);
        copy_reversed(copied, bytes, (size_t)n);
        check = check * 1000003u + sum_bytes(copied, (size_t)n);
        check = check * 1000003u + unsigned_ne(words, (unsigned long long)n, (unsigned long long)(3 * n));
        check = check * 1000003u + (unsigned long long)reversed_operands(ints, n);
        check = check * 1000003u + wrapping(4294967290u, (unsigned)n);
    }
    check = check * 1000003u + (unsigned)extremes(2147483647 - 9);
    printf("up_lt=%u up_le=%u down_gt=%u down_ge=%u ne=%llu rev=%lld wrap=%u ext=%d\n", up_lt(bytes, 63), up_le(bytes, -5, 40), down_gt(bytes, 63),
           down_ge(bytes, 3, 60), unsigned_ne(words, 5, 61), reversed_operands(ints, 64), wrapping(4294967000u, 600), extremes(2147483647 - 5));
    printf("check=%llu\n", check);
    return 0;
}
