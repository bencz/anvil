/* A chain of locals each holding the address of the next, longer than the
 * optimizer's iteration limit (csmith seed 3564): mem2reg promoted one link
 * per pass manager iteration, and -O2 and -O3 failed with "Optimization
 * pipeline did not converge after 10 iterations". */
#include <stdio.h>

static int chain(int value)
{
    int s0 = value;
    int *s1 = &s0;
    int **s2 = &s1;
    int ***s3 = &s2;
    int ****s4 = &s3;
    int *****s5 = &s4;
    int ******s6 = &s5;
    int *******s7 = &s6;
    int ********s8 = &s7;
    int *********s9 = &s8;
    int **********s10 = &s9;
    int ***********s11 = &s10;
    int ************s12 = &s11;
    int *************s13 = &s12;
    int **************s14 = &s13;
    return **************s14 + 1;
}

static int sum_through(int count)
{
    int total = 0;
    int *cell = &total;
    int **cells = &cell;
    int ***table = &cells;
    for (int i = 0; i < count; i++)
        ***table += chain(i);
    return total;
}

int main(void)
{
    int result = chain(41);
    int total = sum_through(10);
    printf("%d %d\n", result, total);
    return result == 42 && total == 55 ? 0 : 1;
}
