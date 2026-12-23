/* Value ranges: decimal digits of an absolute value (a signed division and
 * remainder of a value a dominating test leaves non-negative), and 64-bit
 * arithmetic on values that fit 32 bits. */
#include <stdio.h>

static int values[1 << 16];
static char text[12 << 16];

static int print_num(int n, char *out)
{
    int length = 0;
    if (n < 0) {
        out[length++] = '-';
        n = -n;
    }
    char digits[12];
    int count = 0;
    do {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (count)
        out[length++] = digits[--count];
    return length;
}

static unsigned long long widen(const int *v, unsigned long n)
{
    unsigned long long wide = 0;
    for (unsigned long i = 0; i < n; i++) {
        unsigned u = (unsigned)v[i];
        wide += ((unsigned long long)u << 3) + (unsigned long long)(u & 0xffff) / (unsigned long long)(((u >> 16) & 0xff) + 1);
    }
    return wide;
}

int main(void)
{
    unsigned seed = 2463534242u;
    unsigned long count = sizeof(values) / sizeof(values[0]);
    for (unsigned long i = 0; i < count; i++) {
        seed = seed * 1103515245u + 12345u;
        int value = (int)(seed ^ (seed >> 13)) >> (seed >> 27);
        values[i] = value == -2147483647 - 1 ? 0 : value;
    }
    unsigned h = 0;
    unsigned long long wide = 0;
    for (int rep = 0; rep < 300; rep++) {
        unsigned long at = 0;
        for (unsigned long i = 0; i < count; i++)
            at += (unsigned long)print_num(values[i], text + at);
        for (unsigned long i = 0; i < at; i += 61)
            h = h * 33 + (unsigned char)text[i];
        h += (unsigned)at + (unsigned)rep;
        wide += widen(values, count) + (unsigned long long)rep;
    }
    printf("ranges %u %llu\n", h, wide);
    return 0;
}
