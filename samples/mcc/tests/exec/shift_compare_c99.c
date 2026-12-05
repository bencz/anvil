/* Orders of a shifted value against a constant: logical and arithmetic
 * shifts, 32 and 64 bits, every order, constants at the ends of the
 * shift's range and beyond, values around each boundary. */
#include <stdio.h>

typedef long long i64;
typedef unsigned long long u64;

#define COUNT 16
static unsigned u32_values[COUNT] = {0, 1, 15, 16, 159, 160, 161, 255, 256, 6291455, 6291456, 0x7fffffffu, 0x80000000u, 0xfffffff0u, 0xfffffffeu, 0xffffffffu};
static int i32_values[COUNT] = {0, 1, -1, 15, -16, -17, 159, 160, -160, -161, 6291455, 6291456, 0x7fffffff, -0x7fffffff - 1, 100000, -100000};
static u64 u64_values[COUNT] = {0, 1, 159, 160, 0xffffffffull, 0x100000000ull, 0x1ffffffffull, 0x200000000ull, 0x7fffffffffffffffull,
                                0x8000000000000000ull, 0xfffffffffffffff0ull, 0xffffffffffffffffull, 12345, 0x123456789ull, 0x3fffffffull, 0x40000000ull};
static i64 i64_values[COUNT] = {0, 1, -1, -16, -17, 159, 160, -0x80000000ll, 0x7fffffffll, 0x100000000ll, -0x100000000ll, 0x7fffffffffffffffll,
                                -0x7fffffffffffffffll - 1, 0x40000000ll, -0x40000001ll, 999};

static unsigned bits;

static void note(int truth)
{
    bits = bits * 2 + (unsigned)truth;
}

static unsigned unsigned_words(unsigned x)
{
    bits = 0;
    note((x >> 4) > 9);
    note((x >> 4) >= 10);
    note((x >> 4) < 10);
    note((x >> 4) <= 9);
    note((x >> 20) > 5);
    note((x >> 31) < 1);
    note((x >> 28) > 14);
    note((x >> 28) >= 15);
    note((x >> 1) <= 0x7ffffffeu);
    note((x >> 16) < 0xffffu);
    return bits;
}

static unsigned signed_words(int x)
{
    bits = 0;
    note((x >> 3) < -2);
    note((x >> 3) <= -3);
    note((x >> 3) > -3);
    note((x >> 3) >= -2);
    note((x >> 4) > 9);
    note((x >> 20) > 5);
    note((x >> 30) < -1);
    note((x >> 30) > 0);
    note((int)((unsigned)x >> 4) > 9);
    note((int)((unsigned)x >> 1) >= 0x3fffffff);
    note((x / 16) > 9);
    return bits;
}

static unsigned unsigned_doublewords(u64 x)
{
    bits = 0;
    note((x >> 4) > 9);
    note((x >> 32) < 1);
    note((x >> 32) >= 2);
    note((x >> 60) > 14);
    note((x >> 63) <= 0);
    note((x >> 30) > 0);
    return bits;
}

static unsigned signed_doublewords(i64 x)
{
    bits = 0;
    note((x >> 3) < -2);
    note((x >> 32) > 0);
    note((x >> 32) <= -1);
    note((x >> 62) < -1);
    note((x >> 4) >= 10);
    note((i64)((u64)x >> 1) > 0x3fffffffffffffffll - 1);
    return bits;
}

int main(void)
{
    unsigned h = 0;
    for (int i = 0; i < COUNT; i++) {
        unsigned a = unsigned_words(u32_values[i]), b = signed_words(i32_values[i]);
        unsigned c = unsigned_doublewords(u64_values[i]), d = signed_doublewords(i64_values[i]);
        printf("%d: %x %x %x %x\n", i, a, b, c, d);
        h = h * 31 + (a ^ b ^ c ^ d);
    }
    printf("total %u\n", h);
    return 0;
}
