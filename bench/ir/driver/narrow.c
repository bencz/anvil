#include "bench.h"

void knarrow_32to8(int8_t *y, const int32_t *x, int32_t n);
void knarrow_32to16(int16_t *y, const int32_t *x, int32_t n);
void knarrow_16to8(uint8_t *y, const uint16_t *x, int32_t n);
void knarrow_64to32(int32_t *y, const int64_t *x, int32_t n);

#define N BENCH_PICK(4096, 1000)
static int8_t s8_out[N];
static uint8_t u8_out[N];
static int16_t s16_out[N];
static uint16_t u16[N];
static int32_t s32[N], s32_out[N];
static int64_t s64[N];

static uint64_t mix(uint64_t h, uint64_t value)
{
    return (h ^ value) * 1099511628211u;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        u16[i] = (uint16_t)(i * 40503u + 17);
        s32[i] = (int32_t)((uint32_t)i * 2654435761u);
        s64[i] = (int64_t)((uint64_t)i * 0x9e3779b97f4a7c15u);
    }
    uint64_t h = 14695981039346656037u;
    for (int rep = 0; rep < BENCH_PICK(40000, 4); rep++) {
        int32_t n = N - (rep & 7);
        knarrow_32to8(s8_out, s32, n);
        h = mix(h, (uint8_t)s8_out[rep & 511]);
        knarrow_32to16(s16_out + 1, s32, n - 1);
        h = mix(h, (uint16_t)s16_out[(rep * 3) & 511]);
        knarrow_16to8(u8_out, u16, n);
        h = mix(h, u8_out[(rep * 5) & 511]);
        knarrow_64to32(s32_out, s64, n);
        h = mix(h, (uint32_t)s32_out[(rep * 7) & 511]);
    }
    for (int i = 0; i < N; i++)
        h = mix(mix(mix(mix(h, (uint8_t)s8_out[i]), (uint16_t)s16_out[i]), u8_out[i]), (uint32_t)s32_out[i]);
    printf("narrow %llu\n", (unsigned long long)h);
    return 0;
}
