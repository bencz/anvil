#include <stdio.h>

/* Sums of narrow elements into wider accumulators: the vector loop
 * accumulates the lanes into wider ones (psadbw, pmaddwd, pmovsxdq, uadalp,
 * vsum4ubs, vupkhsw...) and must give the scalar loop's result for every
 * length, words and dwords into 64-bit sums included. */
typedef unsigned char u8;
typedef signed char i8;
typedef unsigned short u16;
typedef short i16;
typedef unsigned u32;
typedef int i32;

static u8 a8[1003];
static i8 s8[1003];
static u16 a16[1003];
static i16 s16[1003];
static u32 a32[1003];
static i32 s32[1003];

static int sum_u8(const u8 *p, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static int sum_i8(const i8 *p, int n)
{
    int s = 3;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static unsigned sum_u16(const u16 *p, int n)
{
    unsigned s = 7;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static int sum_i16(const i16 *p, int n)
{
    int s = -5;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

/* Halfword sums wrap modulo 2^16 (C adds in int and truncates). */
static unsigned short sum_u8_short(const u8 *p, int n)
{
    unsigned short s = 11;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static short sum_i8_short(const i8 *p, int n)
{
    short s = -13;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static long long sum_u8_long(const u8 *p, int n)
{
    long long s = 1;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static long long sum_i16_long(const i16 *p, int n)
{
    long long s = -1;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static long long sum_i8_long(const i8 *p, int n)
{
    long long s = 2;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static unsigned long long sum_u16_long(const u16 *p, int n)
{
    unsigned long long s = 9;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static long long sum_i32_long(const i32 *p, int n)
{
    long long s = -3;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

static unsigned long long sum_u32_long(const u32 *p, int n)
{
    unsigned long long s = 4;
    for (int i = 0; i < n; i++)
        s += p[i];
    return s;
}

int main(void)
{
    unsigned x = 12345;
    for (int i = 0; i < 1003; i++) {
        x = x * 1103515245u + 12345u;
        a8[i] = (u8)(x >> 16);
        s8[i] = (i8)(x >> 8);
        a16[i] = (u16)(x >> 3);
        s16[i] = (i16)(x >> 5);
        a32[i] = x ^ (x << 7);
        s32[i] = (i32)(x * 2654435761u);
    }
    for (int n = 0; n < 1003; n += 61)
        printf("%d %d %d %u %d %lld %lld %lld %llu %lld %llu\n", n, sum_u8(a8, n), sum_i8(s8, n), sum_u16(a16, n), sum_i16(s16, n),
               sum_u8_long(a8, n), sum_i16_long(s16, n), sum_i8_long(s8, n), sum_u16_long(a16, n), sum_i32_long(s32, n), sum_u32_long(a32, n));
    for (int n = 0; n < 1003; n += 61)
        printf("%d %u %d\n", n, (unsigned)sum_u8_short(a8, n), (int)sum_i8_short(s8, n));
    /* Every byte at its maximum: the lanes' sums must not saturate. */
    for (int i = 0; i < 1003; i++) {
        a8[i] = 255;
        s8[i] = -128;
        a16[i] = 65535;
        s16[i] = -32768;
        a32[i] = 0xffffffffu;
        s32[i] = -2147483647 - 1;
    }
    printf("%d %d %u %d %lld %lld %lld %llu %lld %llu\n", sum_u8(a8, 1003), sum_i8(s8, 1003), sum_u16(a16, 1003), sum_i16(s16, 1003),
           sum_u8_long(a8, 1003), sum_i16_long(s16, 1003), sum_i8_long(s8, 1003), sum_u16_long(a16, 1003), sum_i32_long(s32, 1003),
           sum_u32_long(a32, 1003));
    printf("%u %d\n", (unsigned)sum_u8_short(a8, 1003), (int)sum_i8_short(s8, 1003));
    return 0;
}
