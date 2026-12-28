/* An interpreter's handlers of twelve parameters calling each other in
 * return position, passing on unchanged all but the two they update: the
 * ones on the stack stay in their slots across the sibling calls.  The
 * entry is reached through a pointer so that the handlers' arguments stay
 * unknown. */
#include <stdio.h>

static unsigned odd(unsigned n, unsigned h, unsigned a, unsigned b, unsigned c, unsigned d, unsigned e, unsigned f, unsigned g, unsigned i,
                    unsigned j, unsigned k);

static unsigned even(unsigned n, unsigned h, unsigned a, unsigned b, unsigned c, unsigned d, unsigned e, unsigned f, unsigned g, unsigned i,
                     unsigned j, unsigned k)
{
    if (n == 0)
        return h ^ a;
    return odd(n - 1, h * 3 + a, a, b, c, d, e, f, g, i, j, k);
}

static unsigned odd(unsigned n, unsigned h, unsigned a, unsigned b, unsigned c, unsigned d, unsigned e, unsigned f, unsigned g, unsigned i,
                    unsigned j, unsigned k)
{
    if (n == 0)
        return h ^ b;
    return even(n - 1, (h ^ b) + (h >> 7), a, b, c, d, e, f, g, i, j, k);
}

static unsigned (*volatile start)(unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                                  unsigned) = even;

int main(void)
{
    unsigned h = 0;
    for (int rep = 0; rep < 20000; rep++)
        h ^= start(4000 + (unsigned)(rep & 15), (unsigned)rep, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    printf("forward %u\n", h);
    return 0;
}
