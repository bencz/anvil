/* Bit-manipulation idioms one instruction does on some targets: an AND,
 * OR or XOR with a complemented operand and the complement of one, a
 * field inserted into another value under a mask, a zero extension shifted
 * left, masks whose run of ones wraps around, absolute values, and
 * products of two extended 32-bit values (also added to or subtracted from
 * a 64-bit value).  Edge values: masks at bit 0 and at the top bit, shifts
 * by 0 and to the top, INT_MIN and I64_MIN. */
#include <limits.h>
#include <stdio.h>

typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long i64;
#define I64_MAX 0x7fffffffffffffffll
#define I64_MIN (-I64_MAX - 1)

u32 and_not32(u32 a, u32 b) { return a & ~b; }
u64 and_not64(u64 a, u64 b) { return ~b & a; }
u32 or_not32(u32 a, u32 b) { return a | ~b; }
u64 or_not64(u64 a, u64 b) { return ~b | a; }
u32 xor_not32(u32 a, u32 b) { return a ^ ~b; }
u64 xor_not64(u64 a, u64 b) { return ~b ^ a; }
u32 nand32(u32 a, u32 b) { return ~(a & b); }
u64 nor64(u64 a, u64 b) { return ~(a | b); }
u32 eqv32(u32 a, u32 b) { return ~(a ^ b); }
int and_not_signed(int a, int b) { return a & ~b; }

u32 insert_mid32(u32 x, u32 y) { return (x & ~0xff0u) | ((y << 4) & 0xff0u); }
u32 insert_low32(u32 x, u32 y) { return (x & ~0xffu) | (y & 0xffu); }
u32 insert_top32(u32 x, u32 y) { return ((y << 31) & 0x80000000u) | (x & 0x7fffffffu); }
u32 insert_bit0(u32 x, u32 y) { return (x & ~1u) | (y & 1u); }
u32 insert_down32(u32 x, u32 y) { return (x & ~0xfu) | ((y >> 12) & 0xfu); }
u32 insert_high_part(u32 x, u32 y) { return (x & 0xffffu) | (y << 16); }
u32 insert_wrap32(u32 x, u32 y) { return (x & 0x0ffffff0u) | (y & 0xf000000fu); }
u32 insert_self(u32 x) { return (x & ~0xf0u) | ((x << 4) & 0xf0u); }
u64 insert_mid64(u64 x, u64 y) { return (x & ~0xffff00ull) | ((y << 8) & 0xffff00ull); }
u64 insert_low64(u64 x, u64 y) { return (x & ~0xffffffffull) | (y & 0xffffffffull); }
u64 insert_top64(u64 x, u64 y) { return (x & ~(1ull << 63)) | (y << 63); }
u64 insert_word64(u64 x, u32 y) { return (x & ~(0xffffffffull << 16)) | ((u64)y << 16); }
u64 insert_down64(u64 x, u64 y) { return (x & ~0xffull) | ((y >> 40) & 0xffull); }

u64 widen_shift3(u32 x) { return (u64)x << 3; }
u64 widen_shift0(u32 x) { return (u64)x << 0; }
u64 widen_shift31(u32 x) { return (u64)x << 31; }
u64 widen_shift32(u32 x) { return (u64)x << 32; }
u64 widen_mask(u32 x) { return (u64)x & 0xff00ull; }

u32 wrap32(u32 x) { return x & 0xfffff00fu; }
u32 wrap_ends32(u32 x) { return x & 0x80000001u; }
u64 wrap64(u64 x) { return x & 0xff000000000000ffull; }
u64 wrap_ends64(u64 x) { return x & 0x8000000000000001ull; }
u64 middle64(u64 x) { return x & 0x0000ffffffff0000ull; }
u64 wrap_shift64(u64 x) { return (x << 4) & 0xf00000000000000full; }

int abs_lt(int x) { return x < 0 ? -x : x; }
int abs_gt(int x) { return x > 0 ? x : -x; }
int abs_ge(int x) { return x >= 0 ? x : -x; }
int abs_le(int x) { return x <= 0 ? -x : x; }
i64 abs64(i64 x) { return x < 0 ? -x : x; }
int abs_shift(int x) { int s = x >> 31; return (int)((u32)(x ^ s) - (u32)s); }
int abs_wrapping(int x) { return x < 0 ? (int)(0u - (u32)x) : x; }
i64 abs_wrapping64(i64 x) { return x < 0 ? (i64)(0ull - (u64)x) : x; }
short abs16(short x) { int v = x; return (short)(v < 0 ? -v : v); }
int abs_sum(const int *a, int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i] < 0 ? -a[i] : a[i]; return s; }
/* Lookalikes that are not the absolute value. */
int negated_abs(int x) { return x < 0 ? x : -x; }
int unsigned_compare(int x) { return (u32)x < 0x80000000u ? -x : x; }
int compare_one(int x) { return x < 1 ? -x : x; }
int other_arm(int x, int y) { return x < 0 ? -y : x; }
void abs_lanes16(short *d, const short *a, int n) { for (int i = 0; i < n; i++) { int v = a[i]; d[i] = (short)(v < 0 ? -v : v); } }
void abs_lanes8(signed char *d, const signed char *a, int n) { for (int i = 0; i < n; i++) { int v = a[i]; d[i] = (signed char)(v < 0 ? -v : v); } }
void abs_lanes32(int *d, const int *a, int n) { for (int i = 0; i < n; i++) d[i] = a[i] >= 0 ? a[i] : -a[i]; }
void abs_lanes64(i64 *d, const i64 *a, int n) { for (int i = 0; i < n; i++) d[i] = a[i] < 0 ? -a[i] : a[i]; }

i64 mul_signed(int a, int b) { return (i64)a * b; }
/* Words computed in the function, not extended by the calling convention. */
i64 mul_wrapped(u32 x, u32 y) { int a = (int)(x + y), b = (int)(x ^ (y << 3)); return (i64)a * b; }
i64 mul_kept(int a, int b) { return ((i64)a * b) ^ (i64)(int)((u32)a + (u32)b); }
u64 mul_unsigned(u32 a, u32 b) { return (u64)a * b; }
i64 mul_add(int a, int b, i64 c) { return c + (i64)a * b; }
i64 mul_sub(int a, int b, i64 c) { return c - (i64)a * b; }
u64 mul_add_unsigned(u32 a, u32 b, u64 c) { return (u64)a * b + c; }
i64 mul_mixed(int a, i64 b) { return (i64)a * b; }
u64 mul_sub_unsigned(u32 a, u32 b, u64 c) { return c - (u64)a * b; }

/* Two folds reaching for one instruction (a shifted operand, a
 * complement, an insert, a load as an operand, an extending load). */
u32 xor_shift_not(u32 a, u32 b) { return ~(a ^ (b << 3)); }
int and_shift_ones(int a, int b) { return a & (int)((u32)b << 3 ^ 0xffffffffu); }
u32 insert_not32(u32 a, u32 b) { return ~((a & ~0xff0u) | ((b << 4) & 0xff0u)); }
u64 insert_not64(u64 a, u64 b) { return ~((a & ~0xffff00ull) | ((b << 8) & 0xffff00ull)); }
i64 mul_load(int a, const i64 *q) { return (i64)a * *q; }
u64 and_not_load(u64 m, const u64 *p) { u64 mask = ~m; return mask & *p; }
u64 nand_load(u64 a, const u64 *p) { return ~(a & *p); }
u64 insert_load(u64 x, const u32 *p) { return (x & 0xffffffff00000000ull) | *p; }
u64 insert_load_shift(u64 x, const u32 *p) { return (x & 0xffff0000ffffffffull) | ((u64)*p << 32 & 0x0000ffff00000000ull); }

static const u64 values[] = {0, 1, 2, 0x7f, 0x80, 0xff, 0xf0f0, 0x8000, 0x12345678, 0x7fffffff, 0x80000000u, 0xfffffffeu, 0xffffffffu,
                             0xdeadbeefcafebabeull, 0x8000000000000000ull, 0x7fffffffffffffffull, 0xffffffffffffffffull, 0x0123456789abcdefull};
#define COUNT (sizeof(values) / sizeof(values[0]))

int main(void)
{
    u64 sum = 0;
    for (unsigned i = 0; i < COUNT; i++) {
        for (unsigned j = 0; j < COUNT; j += 3) {
            u64 a = values[i], b = values[(i + j) % COUNT];
            u32 x = (u32)a, y = (u32)b;
            printf("%x %llx %x %llx %x %llx %x %llx %x %d\n", and_not32(x, y), and_not64(a, b), or_not32(x, y), or_not64(a, b), xor_not32(x, y),
                   xor_not64(a, b), nand32(x, y), nor64(a, b), eqv32(x, y), and_not_signed((int)x, (int)y));
            printf("%x %x %x %x %x %x %x %llx %llx %llx %llx %llx\n", insert_mid32(x, y), insert_low32(x, y), insert_top32(x, y), insert_bit0(x, y),
                   insert_down32(x, y), insert_high_part(x, y), insert_wrap32(x, y), insert_mid64(a, b), insert_low64(a, b), insert_top64(a, b),
                   insert_word64(a, y), insert_down64(a, b));
            /* Addends of 32 bits: no 64-bit overflow. */
            printf("%lld %lld %llu %lld %llx\n", mul_signed((int)x, (int)y), mul_add((int)x, (int)y, (int)y), mul_unsigned(x, y),
                   mul_sub((int)x, (int)y, (int)x), mul_add_unsigned(x, y, a));
            sum += insert_mid32(x, y) + insert_mid64(a, b) + (u64)mul_mixed((int)x, (int)y) + and_not64(b, a) + (u64)mul_wrapped(x, y) + (u64)mul_kept((int)x, (int)y);
        }
        u64 a = values[i];
        u32 x = (u32)a;
        printf("%x %llx %llx %llx %llx %llx\n", insert_self(x), widen_shift3(x), widen_shift0(x), widen_shift31(x), widen_shift32(x), widen_mask(x));
        printf("%x %x %llx %llx %llx %llx\n", wrap32(x), wrap_ends32(x), wrap64(a), wrap_ends64(a), middle64(a), wrap_shift64(a));
        /* The minimum negates by wrapping only in the unsigned forms. */
        int v = (int)x == INT_MIN ? 0 : (int)x;
        i64 w = (i64)a == I64_MIN ? 0 : (i64)a;
        printf("%d %d %d %d %lld %d %d %d %lld\n", abs_lt(v), abs_gt(v), abs_ge(v), abs_le(v), abs64(w), abs_shift((int)x), (int)abs16((short)x),
               abs_wrapping((int)x), abs_wrapping64((i64)a));
        printf("%d %d %d %d\n", negated_abs(v), unsigned_compare(v), compare_one(v), other_arm(v, (int)(x >> 3)));
        for (unsigned j = 0; j < COUNT; j += 5) {
            u64 b = values[(i + j) % COUNT];
            u32 y = (u32)b;
            i64 wide = (i64)(b >> 33) - (i64)(b & 0x7fffffff);
            printf("%x %d %x %llx %lld %llx %llx %llx %llx %llx\n", xor_shift_not(x, y), and_shift_ones((int)x, (int)y), insert_not32(x, y),
                   insert_not64(a, b), mul_load((int)(x >> 1), &wide), and_not_load(a, &b), nand_load(a, &b), insert_load(a, &y),
                   insert_load_shift(a, &y), mul_sub_unsigned(x, y, b));
        }
    }
    static short half[67], half_abs[67];
    static signed char byte[131], byte_abs[131];
    static int word[37], word_abs[37];
    static i64 wide[29], wide_abs[29];
    for (int i = 0; i < 131; i++) {
        byte[i] = (signed char)(i * 37 - 60);
        if (i < 67)
            half[i] = (short)(i * 977 - 30000);
        if (i < 37)
            word[i] = i * 123457 - 2000000;
        if (i < 29)
            wide[i] = (i64)i * 987654321987ll - 13000000000000ll;
    }
    byte[7] = -128;
    half[9] = -32768;
    abs_lanes8(byte_abs, byte, 131);
    abs_lanes16(half_abs, half, 67);
    abs_lanes32(word_abs, word, 37);
    abs_lanes64(wide_abs, wide, 29);
    unsigned long long lanes = 0;
    for (int i = 0; i < 131; i++)
        lanes = lanes * 31 + (unsigned char)byte_abs[i] + (i < 67 ? (unsigned short)half_abs[i] * 7u : 0) + (i < 37 ? (u32)word_abs[i] : 0) + (i < 29 ? (u64)wide_abs[i] : 0);
    printf("%llu %d %d\n", lanes, byte_abs[7], half_abs[9]);
    int edges[] = {-1000000000, -1, 0, 1, 1000000000, -12345};
    printf("%d %d %d %d %d\n", abs_wrapping(INT_MIN), abs_shift(INT_MIN), abs_lt(INT_MIN + 1), abs_le(INT_MAX), abs_sum(edges, 6));
    printf("%lld %lld %lld\n", abs_wrapping64(I64_MIN), abs64(I64_MIN + 1), abs64(-1));
    printf("%lld %lld %lld\n", mul_signed(INT_MIN, INT_MIN), mul_signed(INT_MIN, INT_MAX), mul_add(INT_MIN, -1, I64_MAX - 0x80000000ll));
    printf("%lld %lld %lld\n", mul_wrapped(0x7fffffffu, 1u), mul_wrapped(0xffffffffu, 0x10000000u), mul_wrapped(0x80000000u, 0u));
    printf("%llu %llu\n", mul_unsigned(0xffffffffu, 0xffffffffu), mul_add_unsigned(0xffffffffu, 0xffffffffu, 0xffffffffffffffffull));
    printf("%llu\n", sum);
    return 0;
}
