/* A field shifted down, masked and shifted back up by the same or another
 * count, of unsigned and signed values at 16, 32 and 64 bits (one mask, or
 * a shift and a mask), also with the signed field shifted up as unsigned;
 * 32-bit values zero-extended and shifted into the high word or right; a
 * 32-bit result extended, shifted and combined with a 64-bit value. */
#include <stdio.h>

typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

u32 nibble_back(u32 x) { return ((x >> 4) & 15) << 4; }
u32 nibble_down(u32 x) { return ((x >> 8) & 15) << 4; }
u32 nibble_up(u32 x) { return ((x >> 2) & 0x3f) << 9; }
int signed_back(int x) { return ((x >> 5) & 0x7ff) << 5; }
int signed_down(int x) { return ((x >> 12) & 0xfffff) << 3; }
int signed_up(int x) { return ((x >> 3) & 0x1ff) << 20; }
int cast_back(int x) { return (int)((u32)((x >> 5) & 0x7ff) << 5); }
int cast_down(int x) { return (int)((u32)((x >> 12) & 0xfffff) << 3); }
int cast_up(int x) { return (int)((u32)((x >> 3) & 0x1ff) << 23); }
u64 wide_down(u64 x) { return ((x >> 40) & 0xffff) << 8; }
u64 wide_up(u64 x) { return ((x >> 1) & 0xfff0f) << 33; }
long long wide_signed(long long x) { return ((x >> 50) & 0x3fff) << 2; }
long long wide_cast(long long x) { return (long long)((u64)((x >> 9) & 0xffffff) << 30); }
u32 half_back(u16 x) { return (u32)(((x >> 4) & 0xf0) << 4); }

u64 widened(u32 x, unsigned k) { return (u64)x << k; }
u64 widened5(u32 x) { return (u64)x << 5; }
u64 widened31(u32 x) { return (u64)x << 31; }
u64 narrowed3(u32 x) { return (u64)x >> 3; }
u64 combined(u32 a, u32 b, u64 c) { return c ^ ((u64)(a | b) << 3); }

static volatile u64 values[] = {0, 1, 0x80, 0xfff0, 0x80000000u, 0x7fffffffu, 0xdeadbeefu, 0xffffffffu,
                                0x8000000000000000ull, 0x123456789abcdef0ull, 0xffffffffffffffffull, 0x00ff00ff00ff00ffull};

int main(void)
{
    u64 sum = 0;
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        u64 v = values[i];
        u32 w = (u32)v;
        int s = (int)w;
        printf("%u: %x %x %x %x %x %x\n", i, nibble_back(w), nibble_down(w), nibble_up(w), (u32)signed_back(s), (u32)signed_down(s), (u32)signed_up(s));
        printf("%u: %x %x %x\n", i, (u32)cast_back(s), (u32)cast_down(s), (u32)cast_up(s));
        printf("%u: %llx %llx %llx %llx %x\n", i, wide_down(v), wide_up(v), (u64)wide_signed((long long)v), (u64)wide_cast((long long)v), half_back((u16)v));
        printf("%u: %llx %llx %llx %llx %llx\n", i, widened5(w), widened31(w), narrowed3(w), combined(w, (u32)(v >> 32), v), combined((u32)(v >> 7), w, ~v));
        for (unsigned k = 0; k < 32; k++)
            sum = sum * 31 + widened(w, k);
    }
    printf("sum %llx\n", sum);
    return 0;
}
