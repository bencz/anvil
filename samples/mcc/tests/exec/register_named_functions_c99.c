/* Functions and objects named like registers of some target (R1, F2, r3):
 * the assembler must read them as symbols, their branches and literal
 * pools included. */
#include <stdio.h>

static long R1(long n)
{
    long total = 0;
    for (long i = 0; i < n; i++)
        total += i % 3 ? i : -i;
    return total;
}

double F2(double x)
{
    return x * 1.5 + 1234567.25;
}

long r3 = 41;

int main(void)
{
    printf("%ld %.2f %ld\n", R1(100), F2(2.0), r3 + 1);
    return 0;
}
