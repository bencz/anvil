#include <stdio.h>

/* A qualifier written through typeof qualifies that declaration only: the
 * named type's other objects stay writable (and out of read-only storage). */
typedef int count_t;
typedef double ratio_t;

const typeof(count_t) limit = 4;
static count_t total = 2;
const typeof(ratio_t) scale = 0.5;
ratio_t weight = 1.5;

static int step(void)
{
    static count_t calls = 0;
    const typeof(count_t) bias = 10;
    calls += bias + limit;
    return calls;
}

int main(void)
{
    total += limit;
    weight *= scale;
    int first = step();
    int second = step();
    printf("total %d weight %d calls %d %d\n", total, (int)(weight * 100), first, second);
    return 0;
}
