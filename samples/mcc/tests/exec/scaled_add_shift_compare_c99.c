#include <stdio.h>

/* Shapes instruction selection folds: a + (b << k) and a + b * 2^k (one
 * address computation on some targets), shifts by a variable count at
 * every width (some CPUs shift without a count register, never below 32
 * bits), and loads compared only with a constant (a memory operand), each
 * checked against the plain arithmetic for many values. */
typedef unsigned long long u64;
typedef long long i64;

static unsigned scaled1(unsigned a, unsigned b) { return a + (b << 1); }
static unsigned scaled3(unsigned a, unsigned b) { return a + (b << 3); }
static unsigned scaled_mul(unsigned a, unsigned b) { return a + b * 4; }
static u64 scaled_wide(u64 a, u64 b) { return a + (b << 2); }
static u64 scaled_constant(u64 b) { return 0x12345678ull + (b << 3); }
static u64 scaled_far(u64 b) { return 0x123456789abull + (b << 3); }
static unsigned scaled_reused(unsigned a, unsigned b) { unsigned s = b << 2; return (a + s) ^ s; }

static unsigned shl32(unsigned a, unsigned n) { return a << (n & 31); }
static unsigned shr32(unsigned a, unsigned n) { return a >> (n & 31); }
static int sar32(int a, unsigned n) { return a >> (n & 31); }
static u64 shl64(u64 a, unsigned n) { return a << (n & 63); }
static u64 shr64(u64 a, unsigned n) { return a >> (n & 63); }
static i64 sar64(i64 a, unsigned n) { return a >> (n & 63); }
static unsigned short shl16(unsigned short a, unsigned n) { return (unsigned short)(a << (n & 15)); }
static signed char sar8(signed char a, unsigned n) { return (signed char)(a >> (n & 7)); }

static int above5(const int *p) { return *p > 5 ? 3 : 9; }
static int ubove5(const unsigned *p) { return *p > 5u ? 3 : 9; }
static int byte_above(const unsigned char *p) { return *p > 200 ? 1 : 2; }
static int wide_below(const i64 *p) { return *p < -7 ? 4 : 5; }
static int zero_test(const u64 *p) { return *p == 0 ? 6 : 7; }

static int small_g;
static unsigned usmall_g;
static unsigned char byte_g;
static i64 wsmall_g;
static u64 zero_g;

int main(void)
{
    unsigned x = 2463534242u;
    u64 sum = 0;
    for (int i = 0; i < 200; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        unsigned a = x, b = x * 2654435761u, n = x >> 7;
        u64 wa = ((u64)a << 32) | b, wb = ((u64)b << 29) ^ a;
        int sa = (int)a;
        i64 swa = (i64)wa;
        sum = sum * 31 + scaled1(a, b) + scaled3(a, b) + scaled_mul(a, b) + scaled_wide(wa, wb) + scaled_constant(wb) + scaled_far(wb) + scaled_reused(a, b);
        sum = sum * 31 + shl32(a, n) + shr32(a, n) + (unsigned)sar32(sa, n) + shl64(wa, n) + shr64(wa, n) + (u64)sar64(swa, n) + shl16((unsigned short)a, n) +
              (u64)(unsigned char)sar8((signed char)a, n);
        small_g = (int)(a % 13) - 3;
        usmall_g = a % 11;
        byte_g = (unsigned char)a;
        wsmall_g = (i64)(a % 17) - 10;
        zero_g = a & 1;
        sum = sum * 31 + (u64)(above5(&small_g) + ubove5(&usmall_g) + byte_above(&byte_g) + wide_below(&wsmall_g) + zero_test(&zero_g));
        if (i % 40 == 0)
            printf("%d %llu\n", i, sum);
    }
    printf("%llu\n", sum);
    return 0;
}
