/* From csmith seed 1504 (tests/fuzz_csmith.py): a remainder of an unsigned
 * value narrowed to a signed char is exact, and strength reduction compared
 * the wide unsigned remainder instead with a signed order, which the IR
 * verifier rejected at -O2 ("comparison ... has operand/result type
 * mismatch"). */
#include <stdio.h>

static signed char shift_left(signed char left, unsigned right)
{
    return left < 0 || right >= 32 || left > (127 >> right) ? left : (signed char)(left << right);
}

static unsigned remainder_of(unsigned x, unsigned y)
{
    return y == 0 ? x : x % y;
}

int main(void)
{
    static volatile unsigned xs[] = { 0u, 1u, 7u, 99u, 131u, 4000000001u, 4294967295u };
    static volatile unsigned shifts[] = { 0u, 1u, 6u, 7u, 31u, 32u, 40u };
    unsigned sum = 0;
    for (unsigned i = 0; i < sizeof(xs) / sizeof(xs[0]); i++)
        for (unsigned j = 0; j < sizeof(shifts) / sizeof(shifts[0]); j++)
            sum = sum * 33u + (unsigned)shift_left((signed char)remainder_of(xs[i], 2u), shifts[j]);
    printf("%u\n", sum);
    return 0;
}
