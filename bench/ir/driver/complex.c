#include "bench.h"

typedef struct { double re, im; } complex_t;
typedef struct { int32_t lo, hi; } pair_t;

complex_t kcstep(complex_t z, complex_t c);
pair_t kspan(pair_t p, int32_t v);

/* Escape times over a grid of points (z = z * z + c until |z| > 2), and the
 * range of a pseudo-random sequence folded into a pair. */
#define SIDE BENCH_PICK(400, 24)
#define LIMIT BENCH_PICK(200, 32)
#define VALUES BENCH_PICK(4000000, 20000)

int main(void)
{
    int64_t steps = 0;
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            complex_t c = { -2.0 + 2.5 * x / SIDE, -1.25 + 2.5 * y / SIDE }, z = { 0, 0 };
            int n = 0;
            while (n < LIMIT && z.re * z.re + z.im * z.im <= 4.0) {
                z = kcstep(z, c);
                n++;
            }
            steps += n;
        }
    pair_t span = { INT32_MAX, INT32_MIN };
    uint32_t seed = 12345;
    for (int i = 0; i < VALUES; i++) {
        seed = seed * 1103515245u + 12345u;
        span = kspan(span, (int32_t)(seed >> 8) - (1 << 23));
    }
    printf("complex %lld %d %d\n", (long long)steps, (int)span.lo, (int)span.hi);
    return 0;
}
