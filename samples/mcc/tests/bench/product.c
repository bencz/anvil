/* A product through a recursive return, (2n + 1) * product(n - 1): a loop
 * with an accumulator where the multiply's return becomes a jump, n
 * frames deep where it stays a call.  The entry is reached through a
 * pointer so that n stays unknown. */
#include <stdio.h>

static unsigned product(unsigned n, unsigned seed)
{
    return n == 0 ? seed : (2 * n + 1) * product(n - 1, seed);
}

static unsigned (*volatile start)(unsigned, unsigned) = product;

int main(void)
{
    unsigned h = 0;
    for (int rep = 0; rep < 20000; rep++)
        h ^= start(4000 + (unsigned)(rep & 15), (unsigned)rep | 1u);
    printf("product %u\n", h);
    return 0;
}
