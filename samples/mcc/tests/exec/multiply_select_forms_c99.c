/* Multiplies by 2^k - 1 (a shift and a subtract where the CPU prefers it)
 * at 32 and 64 bits, signed and unsigned, wrapping; 64-bit constants whose
 * high word is zero or a sign (one cross term on 32-bit targets); adds and
 * subtracts of a select of two constants; two stores through one scaled
 * address (out[2 * i], out[2 * i + 1]); a string hash h * 31 + c. */
#include <stdio.h>

typedef long long i64;
typedef unsigned long long u64;

#define COUNT 10
static unsigned u32_values[COUNT] = {0, 1, 2, 3, 1000, 65535, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu};
/* Signed values whose products stay in range (signed overflow is undefined). */
static int i32_values[COUNT] = {0, 1, -1, 7, -7, 123456, -123456, 0xffffff, -0xffffff, -2};
static u64 u64_values[COUNT] = {0, 1, 2, 0xffffffffull, 0x100000000ull, 0x123456789abcdefull, 0x7fffffffffffffffull, 0x8000000000000000ull,
                                0xfffffffffffffffeull, 0xffffffffffffffffull};
static i64 i64_values[COUNT] = {0, 1, -1, 31, -31, 0x7fffffffll, -0x80000000ll, 0x12345678ll, -0x12345678ll, 0x40000000ll};

static unsigned char data[64];
static unsigned char text[128];

static u64 mix(u64 h, u64 v)
{
    return (h ^ v) * 0x100000001b3ull;
}

static u64 multiplies(void)
{
    u64 h = 0xcbf29ce484222325ull;
    for (int i = 0; i < COUNT; i++) {
        unsigned u = u32_values[i];
        int s = i32_values[i];
        u64 w = u64_values[i];
        i64 v = i64_values[i];
        h = mix(h, u * 7u);
        h = mix(h, u * 15u);
        h = mix(h, u * 31u);
        h = mix(h, u * 255u);
        h = mix(h, u * 0x7fffffffu);
        h = mix(h, (unsigned)(s * 63));
        h = mix(h, (unsigned)(s * 127));
        h = mix(h, (unsigned)(s * -31));
        h = mix(h, w * 31u);
        h = mix(h, w * 63u);
        h = mix(h, w * 1023u);
        h = mix(h, w * 0xffffffffull);
        h = mix(h, w * 0x7fffffffffffffffull);
        h = mix(h, (u64)(v * 15));
        h = mix(h, (u64)(v * -5));
        h = mix(h, (u64)(v * 0x7fffffffll));
        h = mix(h, (u64)(v * -0x80000000ll));
    }
    return h;
}

static u64 selects(void)
{
    u64 h = 0;
    for (int i = 0; i < COUNT; i++) {
        unsigned u = u32_values[i] & 31;
        int s = i32_values[i] % 50;
        u64 w = u64_values[i] >> 60;
        h = mix(h, u + (u > 9 ? 87u : 48u));
        h = mix(h, (unsigned)(s - (s < 0 ? 7 : -3)));
        h = mix(h, (unsigned)((s > 3 ? 100 : 200) + s));
        h = mix(h, w + (w >= 8 ? 0x100000000ull : 5u));
        h = mix(h, (unsigned char)(u + (u & 1 ? 'a' - 10 : '0')));
    }
    return h;
}

static unsigned encode(unsigned long n)
{
    unsigned h = 0;
    for (unsigned long i = 0; i < n; i++) {
        int b = data[i];
        int hi = b / 16, lo = b % 16;
        text[2 * i] = (unsigned char)(hi + (hi > 9 ? 'a' - 10 : '0'));
        text[2 * i + 1] = (unsigned char)(lo + (lo > 9 ? 'a' - 10 : '0'));
        h = h * 31 + (unsigned)(hi ^ (b >> 2));
    }
    return h;
}

int main(void)
{
    unsigned seed = 7;
    for (int i = 0; i < 64; i++) {
        seed = seed * 1103515245u + 12345u;
        data[i] = (unsigned char)(seed >> 16);
    }
    printf("multiplies %llu\n", multiplies());
    printf("selects %llu\n", selects());
    unsigned h = encode(sizeof(data));
    u64 digits = 0;
    for (unsigned i = 0; i < sizeof(text); i++)
        digits = mix(digits, text[i]);
    printf("encode %u %llu %c%c%c%c\n", h, digits, text[0], text[1], text[126], text[127]);
    return 0;
}
