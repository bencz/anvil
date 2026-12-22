#include "bench.h"

void kdeinterleave(int32_t *y, const int32_t *x, int32_t n);
void kinterleave(int32_t *y, const int32_t *a, const int32_t *b, int32_t n);
void kcmul(float *y, const float *a, const float *b, int32_t n);

/* The complex parts are small multiples of 1/8: every product and sum is
 * exact, fused or not. */
#define N BENCH_PICK(4096, 1000)
static int32_t pairs[2 * N], a[N], b[N], y[N], interleaved[2 * N];
static float fa[2 * N], fb[2 * N], fy[2 * N];

static uint64_t mix(uint64_t h, uint64_t value)
{
    return (h ^ value) * 1099511628211u;
}

int main(void)
{
    for (int i = 0; i < 2 * N; i++) {
        pairs[i] = (int32_t)((uint32_t)i * 2654435761u);
        fa[i] = (float)((i * 7) % 17 - 8) / 8.0f;
        fb[i] = (float)((i * 5) % 13 - 6) / 8.0f;
    }
    for (int i = 0; i < N; i++) {
        a[i] = (int32_t)((uint32_t)i * 40503u);
        b[i] = i * 3 - 5000;
    }
    uint64_t h = 14695981039346656037u;
    for (int rep = 0; rep < BENCH_PICK(40000, 4); rep++) {
        int32_t n = N - (rep & 7);
        kdeinterleave(y, pairs, n);
        h = mix(h, (uint32_t)y[rep & 511]);
        kinterleave(interleaved, a, b, n);
        h = mix(h, (uint32_t)interleaved[(rep * 3) & 1023]);
        kcmul(fy, fa, fb, n);
        h = mix(h, (uint64_t)(int64_t)(fy[(rep * 5) & 1023] * 64.0f));
    }
    for (int i = 0; i < N; i++)
        h = mix(mix(mix(mix(h, (uint32_t)y[i]), (uint32_t)interleaved[2 * i]), (uint32_t)interleaved[2 * i + 1]),
                (uint64_t)(int64_t)(fy[2 * i] * 64.0f + fy[2 * i + 1] * 4096.0f));
    printf("stride2 %llu\n", (unsigned long long)h);
    return 0;
}
