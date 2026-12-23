/* The program tests/run_gdb.py debugs built at -O1: it stops at the line
 * marked BREAK, where a local whose address escapes is still in memory and
 * the globals are in theirs. */
#include <stdio.h>

struct pair {
    int a;
    int b;
};

int counter = 5;
struct pair limits = {1, 2};

static void fill(struct pair *into)
{
    into->a = counter;
    into->b = counter * 2;
}

/* Called through a volatile pointer: not inlined, so `kept` escapes. */
void (*volatile filler)(struct pair *) = fill;

int main(void)
{
    struct pair kept;
    filler(&kept);
    printf("%d\n", kept.a + kept.b + limits.a); /* BREAK */
    return kept.a + kept.b == 15 ? 0 : 1;
}
