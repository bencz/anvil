/* Constants the targets add or build in their wider forms: adds of a
 * shifted 12-bit field (ARM64), of a multiple of 2^16 (PowerPC addis), of
 * 32 bits (SystemZ AFI/AGFI), -2^31 tested against zero, carry chains of a
 * constant; extensions read by a shift (ubfiz, sbfiz, rldic, RISBG);
 * neighbouring elements sharing one address; 32-bit constants above 2^31
 * read as words and as doublewords (PowerPC). */
#include <stdio.h>

static volatile long long inputs[] = {0, 1, -1, 0x7fffffffLL, -0x80000000LL, 0x123456789LL, -0x5000LL, 20480};
static volatile int count = 8;

static long long adds(long long x)
{
    return (x + 0x5000) ^ (x - 0x5000) ^ (x + 0x30000) ^ (x - 0x7fff0000LL) ^ (x + 100000);
}

static unsigned words(unsigned x)
{
    return (x + 0xfff000u) ^ (x - 0x30000u) ^ (x + 0x80000000u) ^ (x * 16777619u + 0x811c9dc5u);
}

static int minimum(int x)
{
    int s = (int)((unsigned)x + 0x80000000u);
    if (s == 0)
        return 5;
    return s;
}

/* lo + hi * 2^64 += k: the carry of the low add. */
static unsigned long long carried(unsigned long long lo, unsigned long long hi, unsigned long long k, unsigned long long *out)
{
    unsigned long long low = lo + k;
    *out = low;
    return hi + (low < k);
}

/* The same carry read as the sum below its operand, with a constant an
 * add-immediate form takes past 16 bits. */
static unsigned long long carried_past(unsigned long long lo, unsigned long long hi, unsigned long long *out)
{
    unsigned long long low = lo + 0x30000;
    *out = low;
    return hi + (low < lo);
}

static unsigned long long carried_high(unsigned long long lo, unsigned long long hi, unsigned long long *out)
{
    unsigned long long low = lo + 0x7fff0000;
    *out = low;
    return hi + (low < lo);
}

static unsigned long long borrowed(unsigned long long lo, unsigned long long hi, unsigned long long k)
{
    unsigned long long below = lo < k;
    return hi - below;
}

static unsigned long long shifted(unsigned w, int s)
{
    return ((unsigned long long)w << 3) + ((unsigned long long)(long long)s << 5) + ((unsigned long long)(unsigned short)w << 7);
}

static long long neighbours(const int *a, long i)
{
    return a[i] + a[i + 1] * 3LL + a[i + 2] * 5LL + a[i - 1] * 7LL + a[i + 1000] * 11LL;
}

static unsigned long long doubleword(unsigned long long x)
{
    return x + 0x80000000u + (x & 0xffffffffu) + 0xffff8000u;
}

int main(void)
{
    static int table[1200];
    for (int i = 0; i < 1200; i++)
        table[i] = i * 37 - 500;
    unsigned long long sum = 0;
    for (int i = 0; i < count; i++) {
        long long x = inputs[i];
        unsigned long long low = 0;
        sum = sum * 31 + (unsigned long long)adds(x);
        sum = sum * 31 + words((unsigned)x);
        sum = sum * 31 + (unsigned)minimum((int)x);
        sum = sum * 31 + carried((unsigned long long)x, 7, 0x12345, &low) + low;
        sum = sum * 31 + carried((unsigned long long)x, 9, 100, &low) + low;
        sum = sum * 31 + carried_past((unsigned long long)x, 13, &low) + low;
        sum = sum * 31 + carried_high((unsigned long long)x, 17, &low) + low;
        sum = sum * 31 + borrowed((unsigned long long)x, 11, 0x12345) + ((unsigned long long)x - 0x12345);
        sum = sum * 31 + shifted((unsigned)x, (int)x);
        sum = sum * 31 + (unsigned long long)neighbours(table, 1 + (i & 7) * 20);
        sum = sum * 31 + doubleword((unsigned long long)x);
    }
    printf("%llu\n", sum);
    return 0;
}
