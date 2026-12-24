/* Functions on a cycle of calls where a member has exactly one call: odd()
 * is called only from even(), and c3() only from c2() on the cycle c1 ->
 * c2 -> c3 -> c1, so the optimizer may inline each at its one call (the
 * copy holds the cycle's only call back), leaving even() and c1() calling
 * themselves.  The results must not change, deep enough that a call per
 * step would still fit on the stack. */
#include <stdio.h>

static volatile unsigned input = 10001;
static volatile unsigned depth = 3000;

static int odd(unsigned n);

static int even(unsigned n)
{
    return n == 0 ? 1 : odd(n - 1);
}

static int odd(unsigned n)
{
    return n == 0 ? 0 : even(n - 1);
}

static unsigned c1(unsigned n, unsigned h);
static unsigned c3(unsigned n, unsigned h);

static unsigned c2(unsigned n, unsigned h)
{
    return n == 0 ? h ^ 2u : c3(n - 1, h * 7u + n);
}

static unsigned c3(unsigned n, unsigned h)
{
    return n == 0 ? h ^ 3u : c1(n - 1, (h ^ n) * 3u);
}

static unsigned c1(unsigned n, unsigned h)
{
    return n == 0 ? h ^ 1u : c2(n - 1, h + 5u);
}

int main(void)
{
    unsigned n = input;
    printf("even(%u) = %d, even(%u) = %d\n", n, even(n), n + 1, even(n + 1));
    for (unsigned d = depth; d < depth + 4; d++)
        printf("c1(%u) = %u, c2(%u) = %u\n", d, c1(d, 17u), d, c2(d, 17u));
    return 0;
}
