/* Narrow results (byte swaps, bit counts, masked, shifted and truncated
 * bytes) kept across a call and then widened: the register keeping them
 * holds nothing above them, whatever the caller left in it.  The callers
 * keep wide values live across these calls in the registers calls keep. */
#include <stdio.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long long u64;

static void (*volatile touch_ptr)(u64);
static u64 sink;

static void touch(u64 value)
{
    sink = sink * 31 + value;
}

static u64 swapped(u16 x)
{
    u16 s = __builtin_bswap16(x);
    touch_ptr(1);
    return s;
}

static u64 counted(u8 x)
{
    u8 c = (u8)__builtin_popcount(x);
    touch_ptr(2);
    return c;
}

static u64 trailing(u16 x)
{
    u16 t = (u16)__builtin_ctz(x | 0x8000u);
    touch_ptr(3);
    return t;
}

static u64 leading(u8 x)
{
    u8 l = (u8)(__builtin_clz((unsigned)x | 1u) - 24);
    touch_ptr(4);
    return l;
}

static u64 masked(u8 x, u64 y)
{
    u8 m = x & 15;
    touch_ptr(y);
    return m + y;
}

static u64 shifted(u64 x)
{
    u16 h = (u16)((u16)x >> 3);
    touch_ptr(5);
    return h;
}

static u64 narrowed(u64 x)
{
    u8 b = (u8)(x >> 8);
    touch_ptr(6);
    return b;
}

static u64 sum(u8 a, u8 b)
{
    u8 s = (u8)(a + b);
    touch_ptr(7);
    return s;
}

static u64 product(u8 a, u8 b)
{
    u8 p = (u8)(a * b);
    touch_ptr(8);
    return p;
}

static u64 (*volatile swapped_ptr)(u16) = swapped;
static u64 (*volatile counted_ptr)(u8) = counted;
static u64 (*volatile trailing_ptr)(u16) = trailing;
static u64 (*volatile leading_ptr)(u8) = leading;
static u64 (*volatile masked_ptr)(u8, u64) = masked;
static u64 (*volatile shifted_ptr)(u64) = shifted;
static u64 (*volatile narrowed_ptr)(u64) = narrowed;
static u64 (*volatile sum_ptr)(u8, u8) = sum;
static u64 (*volatile product_ptr)(u8, u8) = product;

static u64 run(u64 seed)
{
    u64 a = seed * 0x9e3779b97f4a7c15ull, b = a ^ (a >> 29), c = b * 0xbf58476d1ce4e5b9ull, d = c ^ (c >> 31);
    u64 e = d * 0x94d049bb133111ebull, f = e ^ (e >> 32), total = 0;
    total += swapped_ptr((u16)(a >> 16));
    total += counted_ptr((u8)b) << 8;
    total += trailing_ptr((u16)c) << 16;
    total += leading_ptr((u8)d) << 20;
    total += masked_ptr((u8)e, f & 0xff) << 24;
    total += shifted_ptr(f) << 32;
    total += narrowed_ptr(a ^ c) << 48;
    total += sum_ptr((u8)b, (u8)d) << 40;
    total += product_ptr((u8)c, (u8)e) << 56;
    return total ^ a ^ (b << 1) ^ (c << 2) ^ (d << 3) ^ (e << 4) ^ (f << 5);
}

int main(void)
{
    u64 hash = 0;
    touch_ptr = touch;
    for (u64 i = 0; i < 2000; i++)
        hash = hash * 1099511628211ull ^ run(i * 0x2545f4914f6cdd1dull + 7);
    printf("narrow results %llu %llu\n", hash, sink);
    return 0;
}
