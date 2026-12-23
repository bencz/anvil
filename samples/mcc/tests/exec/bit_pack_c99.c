/* Two 32-bit words packed into 64 bits, the low word zero-extended or
 * masked and either operand first; fields inserted under masks; 64-bit
 * logic with a constant word (an OR or AND with zero or all ones per word
 * on word-pair targets); a 32-bit value extended and shifted past its
 * width; and trailing counts of every one bit position and of zero. */
#include <stdio.h>

typedef unsigned int u32;
typedef unsigned long long u64;

u64 pack(u32 lo, u32 hi) { return (u64)hi << 32 | lo; }
u64 pack_low_first(u32 lo, u32 hi) { return lo | (u64)hi << 32; }
u64 pack_masked(u64 lo, u64 hi) { return hi << 32 | (lo & 0xffffffffu); }
u64 pack_signed(int lo, int hi) { return (u64)(long long)hi << 32 | (u32)lo; }
u64 replace_high(u64 a, u32 hi) { return (a & 0xffffffffu) | (u64)hi << 32; }
u64 field64(u64 a, u64 b) { return (a & ~0xff0ull) | ((b << 4) & 0xff0ull); }
u32 field32(u32 a, u32 b) { return (a & ~0xff00u) | ((b << 8) & 0xff00u); }
u32 low_half(u32 a, u32 b) { return (a & 0xffff0000u) | (b & 0xffffu); }
u64 or_high_ones(u64 a) { return a | 0xffffffff00000000ull; }
u64 and_low_word(u64 a) { return a & 0xffffffffull; }
u64 xor_high(u64 a) { return a ^ 0x1234567800000000ull; }
u64 add_high(u64 a, u64 b) { return a + (b << 32); }
u64 widened_shift(u32 a) { return (u64)a << 40; }
u64 signed_shift(int a) { return (u64)(long long)a << 33; }

u32 tz32(u32 x) { return x ? (u32)__builtin_ctz(x) : 32; }
u64 tz64(u64 x) { return x ? (u64)__builtin_ctzll(x) : 64; }
u32 tz32_odd(u32 x) { return (u32)__builtin_ctz(x | 0x80000000u); }

static volatile u32 words[] = {0, 1, 0x80000000u, 0xdeadbeefu, 0x12345678u, 0xffffffffu};

int main(void)
{
    u64 sum = 0;
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        for (unsigned j = 0; j < sizeof(words) / sizeof(words[0]); j++) {
            u32 a = words[i], b = words[j];
            u64 wide = (u64)a << 32 | b;
            printf("%u %u: %llx %llx %llx %llx %llx\n", i, j, pack(a, b), pack_low_first(a, b), pack_masked(wide, wide >> 7), pack_signed((int)a, (int)b),
                   replace_high(wide, a));
            printf("  %llx %x %x %llx %llx %llx %llx\n", field64(wide, ~wide), field32(a, b), low_half(a, b), or_high_ones(wide), and_low_word(wide), xor_high(wide),
                   add_high(wide, b));
            sum += widened_shift(a) ^ signed_shift((int)b);
        }
    }
    printf("shifts %llx\n", sum);
    u64 counts = 0;
    for (unsigned k = 0; k < 64; k++) {
        u64 bit = 1ull << k;
        counts = counts * 31 + tz64(bit) + tz64(bit | bit << 1) + tz64(~0ull << k);
        if (k < 32)
            counts = counts * 31 + tz32((u32)bit) + tz32((u32)(0xffffffffu << k)) + tz32_odd((u32)bit);
    }
    printf("counts %llx %u %llu %u\n", counts, tz32(0), tz64(0), tz32_odd(0));
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        printf("tz %u %llu\n", tz32(words[i]), tz64((u64)words[i] << 17));
    return 0;
}
