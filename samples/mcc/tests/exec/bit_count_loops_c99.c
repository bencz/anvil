/* Bit counts and byte swaps over arrays: loops the vectorizer may turn into
 * lane-wise counts and swaps where the target has them, with edge values
 * (zero, all ones, single bits) in every lane width. */
#include <stdio.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#define N 67

static u8 b8[N];
static u16 b16[N], s16[N];
static u32 b32[N], c32[N], s32[N];
static u64 b64[N], c64[N], s64[N];

static u32 next_random(u32 *state)
{
    *state = *state * 1103515245u + 12345u;
    return *state;
}

static void fill(void)
{
    u32 state = 2024u;
    for (int i = 0; i < N; i++) {
        u32 r = next_random(&state);
        u64 wide = (u64)next_random(&state) << 32 | next_random(&state);
        int k = i % 8;
        b8[i] = k == 0 ? 0 : k == 1 ? 0xff : k == 2 ? (u8)(1u << (i % 8)) : (u8)r;
        b16[i] = k == 0 ? 0 : k == 1 ? 0xffff : k == 2 ? (u16)(1u << (i % 16)) : (u16)r;
        b32[i] = k == 0 ? 0 : k == 1 ? 0xffffffffu : k == 2 ? 1u << (i % 32) : r >> (i % 32);
        b64[i] = k == 0 ? 0 : k == 1 ? ~0ull : k == 2 ? 1ull << (i % 64) : wide >> (i % 64);
    }
}

static int popcount8_sum(void)
{
    int sum = 0;
    for (int i = 0; i < N; i++)
        sum += __builtin_popcount(b8[i]);
    return sum;
}

/* One loop per function: each its own vectorization candidate. */
static void popcounts32(void)
{
    for (int i = 0; i < N; i++)
        c32[i] = (u32)__builtin_popcount(b32[i]);
}

static void leading32(void)
{
    for (int i = 0; i < N; i++)
        c32[i] += (u32)(b32[i] ? __builtin_clz(b32[i]) : 32) << 8;
}

static void trailing32(void)
{
    for (int i = 0; i < N; i++)
        c32[i] += (u32)(b32[i] ? __builtin_ctz(b32[i]) : 32) << 16;
}

static void popcounts64(void)
{
    for (int i = 0; i < N; i++)
        c64[i] = (u64)__builtin_popcountll(b64[i]);
}

static void leading64(void)
{
    for (int i = 0; i < N; i++)
        c64[i] += (u64)(b64[i] ? __builtin_clzll(b64[i]) : 64) << 8;
}

static void trailing64(void)
{
    for (int i = 0; i < N; i++)
        c64[i] += (u64)(b64[i] ? __builtin_ctzll(b64[i]) : 64) << 16;
}

static void swaps16(void)
{
    for (int i = 0; i < N; i++)
        s16[i] = __builtin_bswap16(b16[i]);
}

static void swaps32(void)
{
    for (int i = 0; i < N; i++)
        s32[i] = __builtin_bswap32(b32[i]);
}

static void swaps64(void)
{
    for (int i = 0; i < N; i++)
        s64[i] = __builtin_bswap64(b64[i]);
}

int main(void)
{
    fill();
    printf("popcount8 %d\n", popcount8_sum());
    popcounts32();
    leading32();
    trailing32();
    popcounts64();
    leading64();
    trailing64();
    swaps16();
    swaps32();
    swaps64();
    u64 hash = 0;
    for (int i = 0; i < N; i++)
        hash = hash * 1000003u ^ c32[i] ^ (c64[i] << 24) ^ s16[i] ^ ((u64)s32[i] << 16) ^ s64[i];
    printf("hash %016llx\n", hash);
    for (int i = 0; i < 8; i++)
        printf("%08x %016llx %04x %08x %016llx\n", c32[i], c64[i], s16[i], s32[i], s64[i]);
    return 0;
}
