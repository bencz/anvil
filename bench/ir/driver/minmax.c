#include "bench.h"

void kmin_s32(int32_t *y, const int32_t *a, const int32_t *b, int32_t n);
void kmax_u8(uint8_t *y, const uint8_t *a, const uint8_t *b, int32_t n);
void kclamp_s16(int16_t *y, const int16_t *x, int16_t lo, int16_t hi, int32_t n);
uint32_t kmin_chain(uint32_t x, uint32_t bound, int32_t n);

#define N BENCH_PICK(4096, 1000)
static int32_t a32[N], b32[N], y32[N];
static uint8_t a8[N], b8[N], y8[N];
static int16_t x16[N], y16[N];

static uint64_t mix(uint64_t h, uint64_t value)
{
    return (h ^ value) * 1099511628211u;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        a32[i] = (int32_t)((uint32_t)i * 2654435761u);
        b32[i] = (int32_t)((uint32_t)i * 40503u) - 70000;
        a8[i] = (uint8_t)(i * 37 + 11);
        b8[i] = (uint8_t)(i * 53 + 7);
        x16[i] = (int16_t)(i * 40503u + 17);
    }
    uint64_t h = 14695981039346656037u;
    for (int rep = 0; rep < BENCH_PICK(40000, 4); rep++) {
        int32_t n = N - (rep & 7);
        kmin_s32(y32, a32, b32, n);
        h = mix(h, (uint32_t)y32[rep & 511]);
        kmax_u8(y8, a8, b8, n);
        h = mix(h, y8[(rep * 3) & 511]);
        kclamp_s16(y16, x16, (int16_t)(-1000 - (rep & 63)), (int16_t)(2000 + (rep & 31)), n);
        h = mix(h, (uint16_t)y16[(rep * 5) & 511]);
        h = mix(h, kmin_chain((uint32_t)rep, 1u << 30, 200));
    }
    for (int i = 0; i < N; i++)
        h = mix(mix(mix(h, (uint32_t)y32[i]), y8[i]), (uint16_t)y16[i]);
    printf("minmax %llu\n", (unsigned long long)h);
    return 0;
}
