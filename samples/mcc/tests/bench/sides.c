/* Both sides of a branch load one element and store one: the load and the
 * store leave the sides, and what is left is a select. */
#include <stdint.h>
#include <stdio.h>

enum { COUNT = 1 << 14 };
static int32_t a[COUNT], b[COUNT], w[COUNT];

static int32_t sides(const int32_t *x, int32_t *out, const int32_t *weights, int32_t n)
{
    uint32_t s = 0;
    for (int32_t i = 0; i < n; i++) {
        int32_t v = x[i];
        if (v > 0) {
            int32_t k = weights[i];
            out[i] = (int32_t)((uint32_t)k + (uint32_t)v);
            s += (uint32_t)k;
        } else {
            int32_t k = weights[i];
            out[i] = (int32_t)((uint32_t)k - (uint32_t)v);
            s -= (uint32_t)k;
        }
    }
    return (int32_t)s;
}

int main(void)
{
    uint32_t state = 12345u;
    for (int i = 0; i < COUNT; i++) {
        state = state * 1103515245u + 12345u;
        a[i] = (int32_t)(state >> 4) - (1 << 27);
        state = state * 1103515245u + 12345u;
        w[i] = (int32_t)(state >> 8);
    }
    uint32_t total = 0;
    for (int round = 0; round < 8000; round++) {
        total += (uint32_t)sides(a, b, w, COUNT);
        a[round & (COUNT - 1)] ^= (int32_t)total;
    }
    uint32_t check = 0;
    for (int i = 0; i < COUNT; i++)
        check = check * 31u + (uint32_t)b[i];
    printf("sides %u %u\n", total, check);
    return 0;
}
