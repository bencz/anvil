#include "bench.h"

void kwiden_s8(int32_t *y, const int8_t *x, int32_t n);
void kwiden_u16(int32_t *y, const uint16_t *x, int32_t n);
void kwiden_s32(int64_t *y, const int32_t *x, int32_t n);
void kwiden_u8(uint16_t *y, const uint8_t *x, int32_t n);

#define N BENCH_PICK(4096, 1000)
static int8_t s8[N];
static uint8_t u8[N];
static uint16_t u16[N], u16_out[N];
static int32_t s32[N], s32_out[N];
static int64_t s64_out[N];

static uint64_t mix(uint64_t h, uint64_t value)
{
    return (h ^ value) * 1099511628211u;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        s8[i] = (int8_t)((i * 37 + 11) % 256 - 128);
        u8[i] = (uint8_t)(i * 53 + 7);
        u16[i] = (uint16_t)(i * 40503u + 17);
        s32[i] = (int32_t)((uint32_t)i * 2654435761u);
    }
    uint64_t h = 14695981039346656037u;
    for (int rep = 0; rep < BENCH_PICK(40000, 4); rep++) {
        int32_t n = N - (rep & 7);
        kwiden_s8(s32_out, s8, n);
        h = mix(h, (uint32_t)s32_out[rep & 511]);
        kwiden_u16(s32_out + 1, u16, n - 1);
        h = mix(h, (uint32_t)s32_out[(rep * 3) & 511]);
        kwiden_s32(s64_out, s32, n);
        h = mix(h, (uint64_t)s64_out[(rep * 5) & 511]);
        kwiden_u8(u16_out, u8, n);
        h = mix(h, u16_out[(rep * 7) & 511]);
    }
    for (int i = 0; i < N; i++)
        h = mix(mix(mix(h, (uint32_t)s32_out[i]), (uint64_t)s64_out[i]), u16_out[i]);
    printf("widen %llu\n", (unsigned long long)h);
    return 0;
}
