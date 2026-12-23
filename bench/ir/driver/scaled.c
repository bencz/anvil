#include "bench.h"

struct S {
    int32_t n;
    float scale;
};

void kscaled(struct S *s, float *f);

/* Every product is an integer below 2^24 times a multiple of 1/4, exact
 * in float whatever the order. */
#define N BENCH_PICK(4096, 1000)
static float f[N];

int main(void)
{
    double total = 0.0;
    for (int rep = 0; rep < BENCH_PICK(60000, 40); rep++) {
        struct S s = { N - (rep & 7), (float)((rep & 3) + 1) / 4.0f };
        kscaled(&s, f);
        total += f[N - 8 - (rep & 7)];
    }
    double sum = 0.0;
    for (int i = 0; i < N; i++)
        sum += f[i];
    printf("scaled %lld %lld\n", (long long)total, (long long)sum);
    return 0;
}
