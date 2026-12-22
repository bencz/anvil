/* Counts of operands a test proves nonzero, which code generation computes
 * without the zero case: under a branch, in a loop over the set bits (the
 * operand a phi of the guarded first value and the tested next one), in a
 * select, with a known one bit; and next to them counts that do see zero. */
#include <stdio.h>

typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

static int trailing32(u32 x)
{
    if (x != 0)
        return __builtin_ctz(x);
    return 99;
}

static int leading64(u64 x)
{
    if (x == 0)
        return -1;
    return __builtin_clzll(x);
}

static int leading16(u16 x)
{
    if (x)
        return __builtin_clz(x) - 16;
    return 16;
}

static u64 scan(u64 w)
{
    u64 sum = 0;
    for (; w != 0; w &= w - 1)
        sum = sum * 67 + (u64)__builtin_ctzll(w);
    return sum;
}

static u64 scan_high(u32 w)
{
    u64 sum = 0;
    while (w) {
        int top = 31 - __builtin_clz(w);
        sum = sum * 37 + (u64)top;
        w &= ~(1u << top);
    }
    return sum;
}

static int chosen(u64 x)
{
    return x ? __builtin_ctzll(x) : 7;
}

static int chosen_leading(u32 x)
{
    return x != 0 ? __builtin_clz(x) : -5;
}

static int marked(u32 x)
{
    return __builtin_ctz(x | 0x100u) + __builtin_clzll((u64)x | 1);
}

/* Not proven: the test is of another value, or the count is read on both
 * paths. */
static int unproven(u64 x, u64 y)
{
    int count = 0;
    if (y != 0)
        count = __builtin_ctzll(x | y) + (x ? __builtin_ctzll(x) : 64);
    return count;
}

int main(void)
{
    static const u64 edges[] = {
        0, 1, 2, 3, 0x80, 0x8000, 0x80000000ull, 0x100000000ull, 0x8000000000000000ull, 0xffffffffffffffffull,
        0x00000000ffffffffull, 0xffffffff00000000ull, 0x0123456789abcdefull, 0x5555555555555555ull, 0xaaaaaaaaaaaaaaaaull,
    };
    u64 total = 0;
    for (int bit = 0; bit < 64; bit++) {
        u64 x = 1ull << bit;
        total = total * 31 + (u64)(trailing32((u32)x) + 100 * leading64(x) + 10000 * leading16((u16)x));
        total = total * 31 + scan(x) + scan_high((u32)(x >> 3)) + (u64)(chosen(x) + chosen_leading((u32)(x >> 7)));
        total = total * 31 + (u64)(marked((u32)x) + unproven(x, x >> 1));
    }
    for (unsigned i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        u64 x = edges[i];
        printf("%llx: %d %d %d %llu %llu %d %d %d %d\n", x, trailing32((u32)x), leading64(x), leading16((u16)x), scan(x), scan_high((u32)x),
               chosen(x), chosen_leading((u32)x), marked((u32)x), unproven(x, ~x));
    }
    printf("total %llu\n", total);
    return 0;
}
