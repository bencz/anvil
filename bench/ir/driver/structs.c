#include "bench.h"

typedef struct {
    int32_t key, count;
    double weight;
    int64_t stamp;
} rec_t;

int64_t kstructs(rec_t *out, const rec_t *in, int32_t n);

/* Records passed back and forth between two arrays, each pass copying every
 * one through a local struct; the sentinel past the end is a zeroed local. */
#define COUNT 1024
#define PASSES BENCH_PICK(40000, 20)
static rec_t first[COUNT + 1], second[COUNT + 1];

int main(void)
{
    for (int i = 0; i < COUNT; i++)
        first[i] = (rec_t){i % 97 - 48, i, i * 0.25, i * 3};
    int64_t sum = 0;
    for (int pass = 0; pass < PASSES; pass++)
        sum += pass & 1 ? kstructs(first, second, COUNT) : kstructs(second, first, COUNT);
    const rec_t *last = PASSES & 1 ? second : first;
    printf("structs %lld %d %d %lld %d\n", (long long)sum, (int)last[7].count, (int)last[COUNT].key, (long long)(last[9].weight * 1000),
           (int)last[COUNT].count);
    return 0;
}
