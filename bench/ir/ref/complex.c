#include <stdint.h>

typedef struct { double re, im; } complex_t;
typedef struct { int32_t lo, hi; } pair_t;

complex_t kcstep(complex_t z, complex_t c)
{
    complex_t next = { z.re * z.re - z.im * z.im + c.re, z.re * z.im * 2.0 + c.im };
    return next;
}

pair_t kspan(pair_t p, int32_t v)
{
    pair_t next = { v < p.lo ? v : p.lo, v > p.hi ? v : p.hi };
    return next;
}
