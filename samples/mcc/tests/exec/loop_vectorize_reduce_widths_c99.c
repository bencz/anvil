#include <stdio.h>
#include <stdint.h>

/* Reductions of every operation at every lane width, sums of narrow lanes
 * into wider accumulators, and single-precision lane arithmetic. */

#define N 203

static int8_t s8[N];
static uint8_t u8[N];
static int16_t s16[N];
static uint16_t u16[N];
static int32_t s32[N];
static uint32_t u32[N];
static int64_t s64[N];
static uint64_t u64[N];
static float fa[N], fb[N], fout[N], fdiv[N];
static double fd[N];

static uint8_t or8(int n)
{
    uint8_t r = 0;
    for (int i = 0; i < n; i++)
        r |= u8[i];
    return r;
}

static uint8_t and8(int n)
{
    uint8_t r = 0xff;
    for (int i = 0; i < n; i++)
        r &= (uint8_t)(u8[i] | 0x81);
    return r;
}

static uint8_t xor8(int n)
{
    uint8_t r = 0x5a;
    for (int i = 0; i < n; i++)
        r ^= u8[i];
    return r;
}

static uint8_t add8(int n)
{
    uint8_t r = 3;
    for (int i = 0; i < n; i++)
        r = (uint8_t)(r + u8[i]);
    return r;
}

static int8_t smin8(int n)
{
    int8_t r = 127;
    for (int i = 0; i < n; i++)
        r = s8[i] < r ? s8[i] : r;
    return r;
}

static int8_t smax8(int n)
{
    int8_t r = -128;
    for (int i = 0; i < n; i++)
        r = s8[i] > r ? s8[i] : r;
    return r;
}

static uint8_t umin8(int n)
{
    uint8_t r = 255;
    for (int i = 0; i < n; i++)
        r = u8[i] < r ? u8[i] : r;
    return r;
}

static uint8_t umax8(int n)
{
    uint8_t r = 0;
    for (int i = 0; i < n; i++)
        r = u8[i] > r ? u8[i] : r;
    return r;
}

static int16_t smax16(int n)
{
    int16_t r = -32768;
    for (int i = 0; i < n; i++)
        r = s16[i] > r ? s16[i] : r;
    return r;
}

static uint16_t umin16(int n)
{
    uint16_t r = 0xffff;
    for (int i = 0; i < n; i++)
        r = u16[i] < r ? u16[i] : r;
    return r;
}

static uint16_t or16(int n)
{
    uint16_t r = 0;
    for (int i = 0; i < n; i++)
        r |= (uint16_t)(u16[i] & 0x1281);
    return r;
}

static uint16_t add16(int n)
{
    uint16_t r = 7;
    for (int i = 0; i < n; i++)
        r = (uint16_t)(r + u16[i]);
    return r;
}

static uint32_t add32(int n)
{
    uint32_t r = 5;
    for (int i = 0; i < n; i++)
        r += u32[i];
    return r;
}

static int32_t smax32(int n)
{
    int32_t r = INT32_MIN;
    for (int i = 0; i < n; i++)
        r = s32[i] > r ? s32[i] : r;
    return r;
}

static uint32_t umin32(int n)
{
    uint32_t r = 0xffffffffu;
    for (int i = 0; i < n; i++)
        r = u32[i] < r ? u32[i] : r;
    return r;
}

static uint64_t or64(int n)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++)
        r |= u64[i] & 0x0102040810204080ull;
    return r;
}

static int64_t smin64(int n)
{
    int64_t r = INT64_MAX;
    for (int i = 0; i < n; i++)
        r = s64[i] < r ? s64[i] : r;
    return r;
}

static uint64_t umax64(int n)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++)
        r = u64[i] > r ? u64[i] : r;
    return r;
}

static int16_t smin16(int n)
{
    int16_t r = 32767;
    for (int i = 0; i < n; i++)
        r = s16[i] < r ? s16[i] : r;
    return r;
}

static uint16_t umax16(int n)
{
    uint16_t r = 0;
    for (int i = 0; i < n; i++)
        r = u16[i] > r ? u16[i] : r;
    return r;
}

static uint16_t xor16(int n)
{
    uint16_t r = 0;
    for (int i = 0; i < n; i++)
        r ^= u16[i];
    return r;
}

static uint16_t and16(int n)
{
    uint16_t r = 0xffff;
    for (int i = 0; i < n; i++)
        r &= (uint16_t)(u16[i] | 0x8001);
    return r;
}

static uint32_t or32(int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++)
        r |= u32[i] & 0x10204081u;
    return r;
}

static uint32_t and32(int n)
{
    uint32_t r = 0xffffffffu;
    for (int i = 0; i < n; i++)
        r &= u32[i] | 0x80000001u;
    return r;
}

static uint32_t xor32(int n)
{
    uint32_t r = 0x13579bdfu;
    for (int i = 0; i < n; i++)
        r ^= u32[i];
    return r;
}

static int32_t smin32(int n)
{
    int32_t r = 0x7fffffff;
    for (int i = 0; i < n; i++)
        r = s32[i] < r ? s32[i] : r;
    return r;
}

static uint32_t umax32(int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++)
        r = u32[i] > r ? u32[i] : r;
    return r;
}

static int64_t add64(int n)
{
    int64_t r = 11;
    for (int i = 0; i < n; i++)
        r += s64[i];
    return r;
}

static uint64_t xor64(int n)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++)
        r ^= u64[i];
    return r;
}

static uint64_t and64(int n)
{
    uint64_t r = ~(uint64_t)0;
    for (int i = 0; i < n; i++)
        r &= u64[i] | 0x8000000000000001ull;
    return r;
}

static int64_t smax64(int n)
{
    int64_t r = INT64_MIN;
    for (int i = 0; i < n; i++)
        r = s64[i] > r ? s64[i] : r;
    return r;
}

static uint64_t umin64(int n)
{
    uint64_t r = ~(uint64_t)0;
    for (int i = 0; i < n; i++)
        r = u64[i] < r ? u64[i] : r;
    return r;
}

static uint32_t sum_u8(int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++)
        r += u8[i];
    return r;
}

static uint32_t sum_u16(int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++)
        r += u16[i];
    return r;
}

static int32_t sum_s16(int n)
{
    int32_t r = 0;
    for (int i = 0; i < n; i++)
        r += s16[i];
    return r;
}

static int16_t sum_s8(int n)
{
    int16_t r = 0;
    for (int i = 0; i < n; i++)
        r = (int16_t)(r + s8[i]);
    return r;
}

static uint16_t sum_u8_16(int n)
{
    uint16_t r = 0;
    for (int i = 0; i < n; i++)
        r = (uint16_t)(r + u8[i]);
    return r;
}

static uint64_t sum_u32(int n)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++)
        r += u32[i];
    return r;
}

static int64_t sum_s32(int n)
{
    int64_t r = 0;
    for (int i = 0; i < n; i++)
        r += s32[i];
    return r;
}

static uint64_t sum_u16_64(int n)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++)
        r += u16[i];
    return r;
}

static int32_t sum_s8_32(int n)
{
    int32_t r = 0;
    for (int i = 0; i < n; i++)
        r += s8[i];
    return r;
}

static int64_t sum_s16_64(int n)
{
    int64_t r = 0;
    for (int i = 0; i < n; i++)
        r += s16[i];
    return r;
}

static uint64_t sum_u8_64(int n)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++)
        r += u8[i];
    return r;
}

/* Sums of eighths and thirty-seconds below 2^15: exact in any order, the same
 * when reassociated into lanes (-fassociative-math). */
static float float_sum(int n)
{
    float r = 0.5f;
    for (int i = 0; i < n; i++)
        r += fa[i];
    return r;
}

static double double_sum(int n)
{
    double r = -0.25;
    for (int i = 0; i < n; i++)
        r += fd[i];
    return r;
}

static void float_products(int n)
{
    for (int i = 0; i < n; i++)
        fout[i] = fa[i] * fb[i] - fa[i];
}

static void float_quotients(int n)
{
    for (int i = 0; i < n; i++)
        fdiv[i] = fa[i] / fb[i] + 0.25f * fa[i];
}

static void float_larger(int n)
{
    for (int i = 0; i < n; i++)
        fout[i] = fa[i] >= fb[i] ? fa[i] : fb[i];
}

static void float_below(int n)
{
    for (int i = 0; i < n; i++)
        fdiv[i] = fa[i] < fb[i] ? 1.5f : -2.0f;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        uint32_t h = (uint32_t)i * 2654435761u;
        s8[i] = (int8_t)(h >> 13);
        u8[i] = (uint8_t)(h >> 7);
        s16[i] = (int16_t)(h >> 9);
        u16[i] = (uint16_t)(h >> 11);
        s32[i] = (int32_t)(h ^ (h << 5));
        u32[i] = h ^ (h >> 3);
        s64[i] = (int64_t)((((uint64_t)h << 29) ^ (uint64_t)(h * 977u)) & ((UINT64_C(1) << 50) - 1)) - (INT64_C(1) << 49);
        u64[i] = ((uint64_t)h << 31) | (h >> 1);
        fa[i] = (float)((int)(h % 2001u) - 1000) / 8.0f;
        fb[i] = (float)((int)((h >> 11) % 1601u) - 800) / 16.0f + 0.03125f;
        fd[i] = (double)fb[i];
    }
    int counts[] = {N, 17, 8, 3, 0};
    for (int c = 0; c < 5; c++) {
        int n = counts[c];
        printf("n=%d\n", n);
        printf("8: %u %u %u %u %d %d %u\n", (unsigned)or8(n), (unsigned)and8(n), (unsigned)xor8(n), (unsigned)add8(n), smin8(n), smax8(n),
               (unsigned)umin8(n));
        printf("16: %d %u %u %u\n", smin16(n), (unsigned)umax16(n), (unsigned)xor16(n), (unsigned)and16(n));
        printf("32: %u %d %u %u %u\n", or32(n), smin32(n), umax32(n), and32(n), xor32(n));
        printf("64: %lld %llu %llu %lld %llu\n", (long long)add64(n), (unsigned long long)xor64(n), (unsigned long long)and64(n), (long long)smax64(n),
               (unsigned long long)umin64(n));
        printf("sums: %u %u %d %d %u %llu %lld %llu\n", sum_u8(n), sum_u16(n), sum_s16(n), sum_s8(n), (unsigned)sum_u8_16(n), (unsigned long long)sum_u32(n),
               (long long)sum_s32(n), (unsigned long long)sum_u16_64(n));
        printf("wide sums: %d %lld %llu\n", sum_s8_32(n), (long long)sum_s16_64(n), (unsigned long long)sum_u8_64(n));
        printf("more: %u %d %u %u %u %u %d %u %llu %lld %llu\n", (unsigned)umax8(n), smax16(n), (unsigned)umin16(n), (unsigned)or16(n),
               (unsigned)add16(n), add32(n), smax32(n), umin32(n),
               (unsigned long long)or64(n), (long long)smin64(n), (unsigned long long)umax64(n));
        printf("float sums: %.5f %.5f\n", (double)float_sum(n), double_sum(n));
    }
    float_products(N);
    float_quotients(N);
    double total = 0.0, quotients = 0.0;
    for (int i = 0; i < N; i++) {
        total += fout[i];
        quotients += fdiv[i];
    }
    printf("float lanes: %.6f %.6f %.6f %.9g\n", total, quotients, (double)fout[5], (double)fdiv[N - 1]);
    float_larger(N);
    float_below(N);
    total = quotients = 0.0;
    for (int i = 0; i < N; i++) {
        total += fout[i];
        quotients += fdiv[i];
    }
    printf("float select: %.6f %.6f %.6f\n", total, quotients, (double)fout[100]);
    return 0;
}
