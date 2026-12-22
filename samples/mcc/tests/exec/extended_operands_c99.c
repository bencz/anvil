/* 64-bit sums and differences of sign- and zero-extended 8-, 16- and
 * 32-bit values (ARM64: extended register operands), and branches on the
 * sign of 32- and 64-bit values (a sign-bit test), at the edges of each
 * width. */
#include <stdio.h>

typedef long long i64;
typedef unsigned long long u64;

#define COUNT 10
static volatile i64 bases[COUNT] = {0, 1, -1, 0x7fffffffffffffffll, -0x7fffffffffffffffll - 1, 0x100000000ll, -0x100000000ll, 255, -256, 0x12345678};
static volatile int words[COUNT] = {0, 1, -1, 0x7fffffff, -0x7fffffff - 1, 65535, -65536, 128, -129, 0x40000000};

/* Wrapping sums: the operand is still sign- or zero-extended, and no
 * signed overflow is undefined. */
static i64 add_int(i64 a, int b) { return (i64)((u64)a + (u64)(i64)b); }
static i64 sub_int(i64 a, int b) { return (i64)((u64)a - (u64)(i64)b); }
static u64 add_unsigned(u64 a, unsigned b) { return a + b; }
static i64 add_short(i64 a, short b) { return (i64)((u64)a + (u64)(i64)b); }
static i64 sub_ushort(i64 a, unsigned short b) { return (i64)((u64)a - (u64)b); }
static i64 add_char(i64 a, signed char b) { return (i64)((u64)(i64)b + (u64)a); }
static i64 sub_uchar(i64 a, unsigned char b) { return (i64)((u64)a - (u64)b); }

static int sign_word(int x)
{
    int bits = 0;
    if (x < 0)
        bits |= 1;
    if (x >= 0)
        bits |= 2;
    return bits;
}

static int sign_long(i64 x)
{
    int bits = 0;
    if (x < 0)
        bits |= 4;
    if (x >= 0)
        bits |= 8;
    return bits;
}

static i64 sum_positive(const volatile int *p, int n)
{
    i64 sum = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] < 0)
            continue;
        sum += p[i];
    }
    return sum;
}

int main(void)
{
    u64 hash = 0;
    for (int x = 0; x < COUNT; x++) {
        for (int y = 0; y < COUNT; y++) {
            i64 a = bases[x];
            int w = words[y];
            hash = hash * 31 + (u64)add_int(a, w);
            hash = hash * 31 + (u64)sub_int(a, w);
            hash = hash * 31 + add_unsigned((u64)a, (unsigned)w);
            hash = hash * 31 + (u64)add_short(a, (short)w);
            hash = hash * 31 + (u64)sub_ushort(a, (unsigned short)w);
            hash = hash * 31 + (u64)add_char(a, (signed char)w);
            hash = hash * 31 + (u64)sub_uchar(a, (unsigned char)w);
        }
        hash = hash * 31 + (u64)(sign_word(words[x]) | sign_long(bases[x]));
    }
    printf("hash %llu\n", hash);
    printf("positive %lld\n", sum_positive(words, COUNT));
    return 0;
}
