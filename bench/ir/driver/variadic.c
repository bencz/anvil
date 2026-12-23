#include "bench.h"

int32_t kvsum(int32_t tag, ...);
double kvmix(int32_t tag, ...);

/* Many short variadic calls: integers only (no vector registers passed)
 * and integers mixed with doubles. */
#define CALLS BENCH_PICK(20000000, 20000)

int main(void)
{
    uint32_t hash = 2166136261u;
    double total = 0;
    for (int32_t i = 0; i < CALLS; i++) {
        hash = (hash ^ (uint32_t)kvsum(i, i & 255, (i >> 3) & 255, (i >> 7) & 255)) * 16777619u;
        total += kvmix(i & 7, i & 15, 0.5 * (i & 31), (i >> 5) & 15, 0.25);
    }
    printf("variadic %u %lld\n", hash, (long long)(total * 4));
    return 0;
}
