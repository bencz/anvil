#include "bench.h"

typedef struct { double x0, y0, x1, y1; } box_t;
typedef struct { int64_t lo, hi; } span_t;

double kboxarea(box_t b, double scale);
int64_t kclip(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h, span_t s);

/* Areas of boxes sliding over a grid, and sums of eight values clipped to
 * a window that moves with them. */
#define CALLS BENCH_PICK(20000000, 20000)

int main(void)
{
    double total = 0;
    int64_t clipped = 0;
    uint32_t seed = 12345;
    for (int i = 0; i < CALLS; i++) {
        seed = seed * 1103515245u + 12345u;
        int32_t step = (int32_t)(seed >> 16) - (1 << 15);
        box_t box = { i & 255, (i >> 8) & 255, (i & 255) + 3 + (seed & 7), ((i >> 8) & 255) + 2 + ((seed >> 3) & 7) };
        total += kboxarea(box, 0.5);
        span_t window = { step - 4096, step + 4096 };
        clipped += kclip(i, step, i >> 1, -step, seed & 1023, i & 15, step >> 2, 7, window);
    }
    printf("byval %lld %lld\n", (long long)total, (long long)clipped);
    return 0;
}
