/* __builtin_expect as branch weights in the IR (mk/tests.mk,
 * test-branch-hints reads the IR dump, which lists the functions last
 * first: each function's branches are weighted as its comment says, true
 * side first; 2000 is ANVIL_BRANCH_HINT_WEIGHT). */

/* 1, 2000 */
int unlikely_if(int x)
{
    if (__builtin_expect(x, 0))
        return 1;
    return 2;
}

/* 1, 2000 twice: the || operand and the condition */
int unlikely_either(int a, int b)
{
    if (__builtin_expect(a, 0) || __builtin_expect(b, 0))
        return 1;
    return 2;
}

/* 2000, 1 twice: the && operand and the condition */
int likely_both(int a, int b)
{
    if (__builtin_expect(a, 1) && __builtin_expect(b, 1))
        return 1;
    return 2;
}

/* 2000, 1: negated, a constant compared, a loop and ?: */
int negated(int x)
{
    if (!__builtin_expect(x, 0))
        return 1;
    return 2;
}

int compared(long x)
{
    if (__builtin_expect(x, 5) == 5)
        return 1;
    return 2;
}

int loop(int n)
{
    int k = 0;
    while (__builtin_expect(k < n, 1))
        k++;
    return k;
}

int chosen(int x)
{
    return __builtin_expect(x > 3, 1) ? 7 : 9;
}

/* The IR switch: default and cases 1, 1, 2000, 1 */
int likely_two(long x)
{
    switch (__builtin_expect(x, 2L)) {
    case 1L:
        return 5;
    case 2L:
        return 7;
    case 3L:
        return 9;
    }
    return 0;
}

/* The compare chain (int labels converted to long): case 1 1, 2000; case
 * 2 2000, 1; the range 3 ... 9, below which 2 lies, 1, 2000 at its low
 * bound and 2000, 1 at its high one. */
int chained(long x)
{
    switch (__builtin_expect(x, 2)) {
    case 1:
        return 5;
    case 2:
        return 7;
    case 3 ... 9:
        return 9;
    }
    return 0;
}

/* An unsigned chain: 4294967295 is (unsigned long)-1 on LP64, so the case
 * labelled -1 is the likely one: 1, 2000 then 2000, 1. */
int wrapped(unsigned long x)
{
    switch (__builtin_expect(x, -1)) {
    case 4:
        return 5;
    case (unsigned long)-1:
        return 7;
    }
    return 0;
}
