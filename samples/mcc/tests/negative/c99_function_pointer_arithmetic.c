/* An additive operator, an increment or a decrement takes no function and
 * no pointer to one (C11 6.5.6p2, 6.5.2.4p1): a function designator plus
 * an integer, a pointer to a function incremented, decremented, updated
 * and subtracted from, through a typedef too (min-errors: 6, max-errors: 6). */
int f(void);
int (*p)(void);
typedef int (*function)(void);
function q;

void steps(void)
{
    p++;
    --q;
    p += 1;
    q = q - 2;
}

void sums(void)
{
    int (*r)(void) = f + 1;
    r = 1 + p;
}

int fine(int *x, int (*table[2])(void))
{
    return *(x + 1) + (table + 1 != 0);
}
