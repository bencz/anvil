#include <stdint.h>

typedef struct { double x0, y0, x1, y1; } box_t;
typedef struct { int64_t lo, hi; } span_t;

double kboxarea(box_t b, double scale)
{
    return (b.x1 - b.x0) * (b.y1 - b.y0) * scale;
}

int64_t kclip(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h, span_t s)
{
    int64_t sum = a + b + c + d + e + f + g + h;
    int64_t raised = sum < s.lo ? s.lo : sum;
    return raised > s.hi ? s.hi : raised;
}
