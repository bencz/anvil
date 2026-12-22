/* A comparison added to a value that another fold already reads as an
 * operand: a widened 32-bit value, a shifted value, a product. */
#include <stdio.h>

typedef unsigned long long u64;
typedef long long i64;
typedef unsigned u32;

static u64 carry_out(u64 a, u64 b, u64 x)
{
    u64 s = a + b;
    return (u64)(u32)x + (s < b);
}

static u64 below_widened(u64 a, u64 b, u64 x)
{
    return (u64)(u32)x + (a < b);
}

static i64 below_sign_widened(i64 a, i64 b, i64 x)
{
    return (i64)(int)x + (a < b);
}

static u64 below_shifted(u64 a, u64 b, u64 x)
{
    return (x << 3) + (a < b);
}

static u64 below_scaled(u64 a, u64 b, u64 x, u64 y)
{
    return x * y + (a < b);
}

int main(void)
{
    static const u64 values[] = {0, 1, 2, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL, 0x100000000ULL, 0x123456789abcdef0ULL,
                                 0x8000000000000000ULL, 0xfffffffffffffffeULL, 0xffffffffffffffffULL};
    const int n = (int)(sizeof(values) / sizeof(values[0]));
    u64 hash = 0;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++)
            for (int k = 0; k < n; k++) {
                u64 a = values[i], b = values[j], x = values[k];
                hash = hash * 31 + carry_out(a, b, x);
                hash = hash * 31 + below_widened(a, b, x);
                hash = hash * 31 + (u64)below_sign_widened((i64)a, (i64)b, (i64)x);
                hash = hash * 31 + below_shifted(a, b, x);
                hash = hash * 31 + below_scaled(a, b, x, values[(i + k) % n]);
            }
    printf("%llu %llu %lld %llu %llu\n", carry_out(~0ULL, 2, 0x1ffffffffULL), below_widened(1, 2, 0x100000005ULL),
           below_sign_widened(-3, -2, 0xfffffffeLL), below_shifted(5, 6, 7), below_scaled(1, 0, 3, 4));
    printf("%llu\n", hash);
    return 0;
}
