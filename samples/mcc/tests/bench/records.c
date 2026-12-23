/* Small structs passed and returned by value through calls nothing inlines
 * (volatile function pointers): a complex z * z + c iteration over a grid
 * of points and a { min, max } pair folded over a pseudo-random sequence. */
#include <stdio.h>

typedef struct { double re, im; } complex_t;
typedef struct { int lo, hi; } pair_t;

complex_t cstep(complex_t z, complex_t c)
{
    complex_t next = { z.re * z.re - z.im * z.im + c.re, z.re * z.im * 2.0 + c.im };
    return next;
}

pair_t span(pair_t p, int v)
{
    pair_t next = { v < p.lo ? v : p.lo, v > p.hi ? v : p.hi };
    return next;
}

static complex_t (*volatile step_fn)(complex_t, complex_t) = cstep;
static pair_t (*volatile span_fn)(pair_t, int) = span;

int main(void)
{
    long long steps = 0;
    for (int y = 0; y < 600; y++)
        for (int x = 0; x < 600; x++) {
            complex_t c = { -2.0 + 2.5 * x / 600, -1.25 + 2.5 * y / 600 }, z = { 0, 0 };
            int n = 0;
            while (n < 200 && z.re * z.re + z.im * z.im <= 4.0) {
                z = step_fn(z, c);
                n++;
            }
            steps += n;
        }
    pair_t range = { 2147483647, -2147483647 - 1 };
    unsigned seed = 12345;
    for (int i = 0; i < 20000000; i++) {
        seed = seed * 1103515245u + 12345u;
        range = span_fn(range, (int)(seed >> 8) - (1 << 23));
    }
    printf("records %lld %d %d\n", steps, range.lo, range.hi);
    return 0;
}
