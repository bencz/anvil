/* Demanded bits: masks and ORs of bits nothing reads, constants reduced
 * to the bits their result keeps, fields shifted back into place, sign
 * extensions read in their low bits, and operations under a truncation
 * computed narrower (64-bit ones in a word on 32-bit targets), on edge
 * values: the C values on every target. */
#include <stdio.h>

static unsigned field(unsigned x)
{
    return ((x >> 4) & 15) << 4;
}

static int signed_field(int x)
{
    return ((x >> 3) & 0x1f) << 3;
}

static unsigned scaled(unsigned x)
{
    return (x & 0x7ffff) * 0x12345678u & 0xfffff;
}

static unsigned char low_sum(unsigned long long a, unsigned long long b)
{
    return (unsigned char)((a & 0xffff) + (b | 0x100) * 3);
}

static int byte_of(int x)
{
    return (x | 0xff00) & 0xff;
}

static unsigned short narrow_mul(unsigned char a, unsigned char b, unsigned c)
{
    return (unsigned short)((unsigned)a * b + c + 0x12345u);
}

static unsigned wide_trunc(unsigned long long a, unsigned b)
{
    return (unsigned)(a * b + (unsigned long long)b - (a << 7));
}

static long long low_byte_sum(int x, long long y)
{
    return (long long)(((unsigned long long)x + (unsigned long long)y) & 0xff);
}

static unsigned mixed(unsigned long long a, unsigned b)
{
    unsigned long long t = (a ^ 0xffff0000ffff0000ull) + ((unsigned long long)b << 3);
    return (unsigned)(t | 0xff00000000ull) ^ (unsigned)(t >> 40);
}

/* Two operands fixing the same bit keep it fixed. */
static unsigned both_masked(unsigned a, unsigned b)
{
    return (a & ~1u) & (b & ~1u);
}

static unsigned both_raised(unsigned a, unsigned b)
{
    return (a | 1u) | (b | 1u);
}

static unsigned masks_apart(unsigned a, unsigned b)
{
    return (a & 0xfffefffeu) & (b & 0xfffdfffeu);
}

static unsigned chained_masks(unsigned y, unsigned p)
{
    unsigned u = y & ~1u;
    unsigned w = u & p;
    unsigned v = w & 0xfe;
    return v << 24;
}

/* An index masked to 32 bits and read in 16 as well. */
static unsigned indexed(const unsigned *table, unsigned long long x)
{
    unsigned long long w = x & 0xffffffffu;
    return table[(unsigned)w & 7] + (unsigned short)w;
}

/* C promotes the shorts: the product and the join compute in int. */
static short factorial(short n)
{
    return n <= 1 ? 1 : n * factorial(n - 1);
}

static unsigned sum_low(unsigned n)
{
    unsigned long long s = 0;
    for (unsigned i = 0; i < n; i++)
        s += (unsigned long long)i * 3;
    return (unsigned)s;
}

static unsigned constant_forms(unsigned x)
{
    unsigned t = x & 7;
    return ((x ^ 0x12345u) & 0xfff) + ((x - 0x12345u) & 0xfff) + ((x | 0x10f0u) & 0xff) + (t & 1) + ((t >> 2) & 3);
}

/* Each byte set to 255 through (u8)(b | 0x1ff), its old value never read,
 * then the bytes summed. */
static unsigned saturate_bytes(unsigned char *bytes, int n)
{
    unsigned sum = 0;
    for (int i = 0; i < n; i++)
        bytes[i] = (unsigned char)(bytes[i] | 0x1ff);
    for (int i = 0; i < n; i++)
        sum += bytes[i];
    return sum;
}

/* ((u & ~8) | 1 | 8) & ~8: bit 3 cleared again after it was set. */
static unsigned reset_bit(unsigned u)
{
    return (((u & ~8u) | 1u) | 8u) & ~8u;
}

int main(void)
{
    static const unsigned long long values[] = { 0, 1, 2, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x10000, 0x7ffff, 0x80000,
                                                 0x7fffffff, 0x80000000u, 0xffffffffu, 0x100000000ull, 0x123456789abcdefull,
                                                 0x7fffffffffffffffull, 0x8000000000000000ull, 0xffffffffffffffffull };
    unsigned long long total = 0;
    int n = (int)(sizeof(values) / sizeof(values[0]));
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            unsigned long long a = values[i], b = values[j];
            total = total * 31 + field((unsigned)a) + (unsigned)signed_field((int)a) + scaled((unsigned)b) + low_sum(a, b);
            total = total * 31 + (unsigned)byte_of((int)b) + narrow_mul((unsigned char)a, (unsigned char)b, (unsigned)(a >> 7));
            total = total * 31 + wide_trunc(a, (unsigned)b) + (unsigned long long)low_byte_sum((int)a, (long long)b) + mixed(a, (unsigned)b);
        }
    }
    static const unsigned table[8] = { 3, 1, 4, 1, 5, 9, 2, 6 };
    for (int i = 0; i < n; i++) {
        unsigned long long a = values[i];
        unsigned b = (unsigned)(a >> 3) ^ 0x5a5a5a5au;
        total = total * 31 + both_masked((unsigned)a, b) + both_raised((unsigned)a, b) + masks_apart((unsigned)a, b) + chained_masks((unsigned)a, b);
        total = total * 31 + indexed(table, a) + (unsigned)factorial((short)(i % 9)) + sum_low((unsigned)i * 1000u) + constant_forms((unsigned)a);
    }
    unsigned char bytes[6] = { 0, 1, 2, 3, 4, 5 };
    total = total * 31 + saturate_bytes(bytes, 5) + bytes[5];
    for (int i = 0; i < n; i++)
        total = total * 31 + reset_bit((unsigned)values[i]) + reset_bit((unsigned)i * 0x9e3779b9u);
    printf("%llu\n", total);
    return 0;
}
