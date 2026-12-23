/* Records by value the caller leaves in memory, called through volatile
 * function pointers nothing inlines: the area of a four-double box (the
 * x86-64 memory class, the stack on i386) and the sum of eight integers
 * clipped to a { lo, hi } window passed after them (on the stack wherever
 * the argument registers run out).  The callees only read the records. */
#include <stdio.h>

typedef struct { double x0, y0, x1, y1; } box_t;
typedef struct { long long lo, hi; } span_t;

double box_area(box_t b, double scale)
{
    return (b.x1 - b.x0) * (b.y1 - b.y0) * scale;
}

long long clip(long long a, long long b, long long c, long long d, long long e, long long f, long long g, long long h, span_t s)
{
    long long sum = a + b + c + d + e + f + g + h;
    long long raised = sum < s.lo ? s.lo : sum;
    return raised > s.hi ? s.hi : raised;
}

static double (*volatile area_fn)(box_t, double) = box_area;
static long long (*volatile clip_fn)(long long, long long, long long, long long, long long, long long, long long, long long, span_t) = clip;

int main(void)
{
    double total = 0;
    long long clipped = 0;
    unsigned seed = 12345;
    for (int i = 0; i < 40000000; i++) {
        seed = seed * 1103515245u + 12345u;
        int step = (int)(seed >> 16) - (1 << 15);
        box_t box = { i & 255, (i >> 8) & 255, (i & 255) + 3 + (seed & 7), ((i >> 8) & 255) + 2 + ((seed >> 3) & 7) };
        total += area_fn(box, 0.5);
        span_t window = { step - 4096, step + 4096 };
        clipped += clip_fn(i, step, i >> 1, -step, seed & 1023, i & 15, step >> 2, 7, window);
    }
    printf("byval %.1f %lld\n", total, clipped);
    return 0;
}
