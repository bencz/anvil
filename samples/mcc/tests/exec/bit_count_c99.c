/* Bit counting and byte order: GCC's builtins and the idioms written out
 * (SWAR population count, the x & (x - 1) loop, loops counting leading and
 * trailing zeros, byte swaps by shifts, big-endian loads and stores), on
 * edge values (0, all ones, single bits) and a pseudo-random stream. */
#include <stdio.h>
#include <string.h>

typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned short u16;

static u32 next_random(u32 *state)
{
    *state = *state * 1103515245u + 12345u;
    return *state;
}

static int clz32(u32 x) { return x ? __builtin_clz(x) : 32; }
static int ctz32(u32 x) { return x ? __builtin_ctz(x) : 32; }
static int clz64(u64 x) { return x ? __builtin_clzll(x) : 64; }
static int ctz64(u64 x) { return x ? __builtin_ctzll(x) : 64; }

static int swar_popcount32(u32 x)
{
    x = x - ((x >> 1) & 0x55555555u);
    x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
    x = (x + (x >> 4)) & 0x0f0f0f0fu;
    return (int)((x * 0x01010101u) >> 24);
}

static int swar_popcount64(u64 x)
{
    x = x - ((x >> 1) & 0x5555555555555555ull);
    x = (x & 0x3333333333333333ull) + ((x >> 2) & 0x3333333333333333ull);
    x = (x + (x >> 4)) & 0x0f0f0f0f0f0f0f0full;
    return (int)((x * 0x0101010101010101ull) >> 56);
}

static int kernighan32(u32 x)
{
    int count = 0;
    while (x) {
        x &= x - 1;
        count++;
    }
    return count;
}

static int kernighan64(u64 x)
{
    int count = 0;
    for (; x != 0; x &= x - 1)
        count++;
    return count;
}

static int leading_loop32(u32 x)
{
    int count = 0;
    while (x) {
        x >>= 1;
        count++;
    }
    return 32 - count;
}

static int trailing_loop32(u32 x)
{
    int count = 0;
    if (x == 0)
        return 32;
    while ((x & 1) == 0) {
        x >>= 1;
        count++;
    }
    return count;
}

static int trailing_loop64(u64 x)
{
    int count = 0;
    while (x != 0 && (x & 1) == 0) {
        x >>= 1;
        count++;
    }
    return x ? count : 64;
}

static u32 swap_shifts32(u32 x)
{
    return (x >> 24) | ((x >> 8) & 0xff00u) | ((x << 8) & 0xff0000u) | (x << 24);
}

static u64 swap_shifts64(u64 x)
{
    return (x >> 56) | ((x >> 40) & 0xff00ull) | ((x >> 24) & 0xff0000ull) | ((x >> 8) & 0xff000000ull) | ((x << 8) & 0xff00000000ull) |
           ((x << 24) & 0xff0000000000ull) | ((x << 40) & 0xff000000000000ull) | (x << 56);
}

static u16 swap_shifts16(u16 x)
{
    return (u16)((x >> 8) | (x << 8));
}

static u32 load_big32(const unsigned char *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static u32 load_swapped32(const u32 *p)
{
    return __builtin_bswap32(*p);
}

static void store_swapped32(u32 *p, u32 value)
{
    *p = __builtin_bswap32(value);
}

static u64 load_swapped64(const u64 *p)
{
    return __builtin_bswap64(*p);
}

static void store_swapped64(u64 *p, u64 value)
{
    *p = __builtin_bswap64(value);
}

/* Swapped through a local array: a frame slot as the access base. */
static u32 frame_swapped32(u32 x)
{
    u32 slot[2];
    slot[1] = __builtin_bswap32(x);
    return __builtin_bswap32(slot[1]) ^ slot[1];
}

static u64 frame_swapped64(u64 x)
{
    u64 slot[2];
    slot[1] = __builtin_bswap64(x);
    return __builtin_bswap64(slot[1]) ^ slot[1];
}

static void check32(u32 x)
{
    printf("%08x: pop %d %d %d clz %d %d ctz %d %d %d swap %08x %08x %04x %04x\n", x, __builtin_popcount(x), swar_popcount32(x), kernighan32(x),
           clz32(x), leading_loop32(x), ctz32(x), trailing_loop32(x), x ? __builtin_ctzl((unsigned long)x) : 32, __builtin_bswap32(x),
           swap_shifts32(x), __builtin_bswap16((u16)x), swap_shifts16((u16)x));
}

static void check64(u64 x)
{
    printf("%016llx: pop %d %d %d %d clz %d ctz %d %d swap %016llx %016llx\n", x, __builtin_popcountll(x), swar_popcount64(x), kernighan64(x),
           __builtin_popcountl((unsigned long)x), clz64(x), ctz64(x), trailing_loop64(x), __builtin_bswap64(x), swap_shifts64(x));
}

int main(void)
{
    static const u32 edges32[] = {0u, 1u, 2u, 3u, 0x80000000u, 0x7fffffffu, 0xffffffffu, 0x00010000u, 0x0000ffffu, 0xffff0000u, 0x12345678u, 0x00800000u};
    static const u64 edges64[] = {0ull, 1ull, 0x8000000000000000ull, 0xffffffffffffffffull, 0x00000000ffffffffull, 0xffffffff00000000ull,
                                  0x0000000100000000ull, 0x0123456789abcdefull, 0x0000000080000000ull, 0x7fffffffffffffffull};
    for (unsigned i = 0; i < sizeof(edges32) / sizeof(edges32[0]); i++)
        check32(edges32[i]);
    for (unsigned i = 0; i < sizeof(edges64) / sizeof(edges64[0]); i++)
        check64(edges64[i]);
    for (int bit = 0; bit < 64; bit++) {
        u64 one = 1ull << bit;
        if (bit < 32)
            check32((u32)one);
        check64(one);
    }

    u32 state = 12345u;
    u32 sum32 = 0;
    u64 sum64 = 0;
    for (int i = 0; i < 1000; i++) {
        u32 x = next_random(&state) >> (i % 32);
        u64 y = ((u64)next_random(&state) << 32 | next_random(&state)) >> (i % 64);
        sum32 = sum32 * 31u + (u32)(__builtin_popcount(x) + swar_popcount32(x) + kernighan32(x) + clz32(x) + ctz32(x) + leading_loop32(x) +
                                    trailing_loop32(x)) + __builtin_bswap32(x) + swap_shifts32(x);
        sum64 = sum64 * 31u + (u64)(__builtin_popcountll(y) + swar_popcount64(y) + kernighan64(y) + clz64(y) + ctz64(y) + trailing_loop64(y)) +
                __builtin_bswap64(y) + swap_shifts64(y);
    }
    printf("sums %08x %016llx\n", sum32, sum64);

    unsigned char bytes[8] = {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0};
    u32 word;
    u64 doubleword;
    memcpy(&word, bytes, 4);
    memcpy(&doubleword, bytes, 8);
    printf("big %08x swapped %08x %016llx\n", load_big32(bytes), load_swapped32(&word), load_swapped64(&doubleword));
    store_swapped32(&word, 0x11223344u);
    store_swapped64(&doubleword, 0x0102030405060708ull);
    memcpy(bytes, &word, 4);
    printf("stored %02x%02x%02x%02x", bytes[0], bytes[1], bytes[2], bytes[3]);
    memcpy(bytes, &doubleword, 8);
    printf(" %02x%02x%02x%02x%02x%02x%02x%02x\n", bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]);

    /* Run-time values swapped through memory, at offsets from a base. */
    u32 words[16];
    u64 doublewords[16];
    for (int i = 0; i < 16; i++) {
        store_swapped32(&words[i], next_random(&state));
        store_swapped64(&doublewords[i], (u64)next_random(&state) << 32 | next_random(&state));
    }
    u32 folded32 = 0;
    u64 folded64 = 0;
    for (int i = 0; i < 16; i++) {
        folded32 = folded32 * 33u + load_swapped32(&words[i]) + words[i];
        folded64 = folded64 * 33u + load_swapped64(&doublewords[i]) + doublewords[i];
    }
    printf("memory %08x %016llx\n", folded32, folded64);
    printf("frame %08x %016llx\n", frame_swapped32(0x12345678u), frame_swapped64(0x0123456789abcdefull));
    return 0;
}
