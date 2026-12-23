#include "bench.h"

int64_t kidioms(int32_t *a, uint8_t *text, int32_t n);

/* Arrays cleared, blanked and shifted both ways, at lengths from 1 to
 * COUNT. */
#define COUNT 2048
#define PASSES BENCH_PICK(40000, 20)
static int32_t words[COUNT];
static uint8_t text[COUNT];

int main(void)
{
    int64_t sum = 0;
    for (int pass = 0; pass < PASSES; pass++)
        sum += kidioms(words, text, pass % 8 == 0 ? COUNT : 1 + pass % 300);
    printf("idioms %lld %d %d\n", (long long)sum, (int)words[3], (int)text[COUNT - 1]);
    return 0;
}
