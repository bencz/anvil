#include <stdint.h>

static uint32_t odd(uint32_t n, uint32_t h, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t i,
                    uint32_t j, uint32_t k);

static uint32_t even(uint32_t n, uint32_t h, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t i,
                     uint32_t j, uint32_t k)
{
    if (n == 0)
        return h ^ a;
    return odd(n - 1, h * 3 + a, a, b, c, d, e, f, g, i, j, k);
}

static uint32_t odd(uint32_t n, uint32_t h, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t i,
                    uint32_t j, uint32_t k)
{
    if (n == 0)
        return h ^ b;
    return even(n - 1, (h ^ b) + (h >> 7), a, b, c, d, e, f, g, i, j, k);
}

uint32_t kforward(uint32_t n, uint32_t seed)
{
    return even(n, seed, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
}
