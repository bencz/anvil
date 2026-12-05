/* 64-bit compares that only a branch reads: on 32-bit targets the branch
 * tests the high words, then the low words.  Every relation, signed and
 * unsigned, over values whose high or low words alone differ, and a loop
 * bounded by a 64-bit compare. */
#include <stdio.h>

typedef long long i64;
typedef unsigned long long u64;

#define COUNT 12
static u64 values[COUNT] = {0, 1, 2, 0xffffffffull, 0x100000000ull, 0x100000001ull, 0x7fffffffffffffffull, 0x8000000000000000ull,
                             0xfffffffeffffffffull, 0xffffffff00000000ull, 0xffffffffffffffffull, 0x00000001fffffffeull};

static int relations(i64 a, i64 b, u64 c, u64 d)
{
    int bits = 0;
    if (a < b) bits |= 1;
    if (a <= b) bits |= 2;
    if (a > b) bits |= 4;
    if (a >= b) bits |= 8;
    if (a == b) bits |= 16;
    if (a != b) bits |= 32;
    if (c < d) bits |= 64;
    if (c <= d) bits |= 128;
    if (c > d) bits |= 256;
    if (c >= d) bits |= 512;
    return bits;
}

static int count_below(i64 start, i64 limit, i64 step)
{
    int n = 0;
    for (i64 j = start; j <= limit; j += step)
        n++;
    return n;
}

int main(void)
{
    u64 sum = 0;
    for (int x = 0; x < COUNT; x++)
        for (int y = 0; y < COUNT; y++)
            sum = sum * 31 + (unsigned)relations((i64)values[x], (i64)values[y], values[x], values[y]);
    printf("relations %llu\n", sum);
    printf("loops %d %d %d\n", count_below(0, 4000, 7), count_below(-0x100000005ll, 0x100000003ll, 0x40000000ll),
           count_below(0xfffffff0ll, 0x100000010ll, 1));
    return 0;
}
