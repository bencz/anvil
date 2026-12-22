/* Test: functions and globals named like registers of some target (w0, x1,
 * q0, sp, lr, d31, vg, fpcr on ARM64; r3, f15, r1 on PowerPC and SystemZ; eax on x86)
 * are called, read and written as symbols, directly, through pointers and
 * from a data table. */
#include <stdio.h>

int w0(int a) { return a + 1; }
int x1(int a) { return a * 2; }
int r3(int a) { return a - 3; }
int f15(int a) { return a ^ 15; }
int eax(int a) { return a + 100; }
static int r1(int a) { return a * 7; }
int vg(int a) { return a + 40; }
int fpcr(int a) { return a - 40; }

int sp = 7;
long q0 = 9;
double d31 = 2.5;
static short lr = 4;
int (*table[])(int) = { w0, x1, r3, f15, eax, r1 };
int *addresses[] = { &sp, 0 };

int main(void)
{
    int v = 5;
    printf("%d %d %d %d %d %d %d %d\n", w0(v), x1(v), r3(v), f15(v), eax(v), r1(v), vg(v), fpcr(v));
    sp += 1;
    q0 *= 3;
    d31 *= 2;
    lr -= 1;
    int total = 0;
    for (int i = 0; i < 6; i++)
        total += table[i](i + v);
    printf("%d %ld %g %d %d\n", sp, q0, d31, lr, total);
    long *wide = &q0;
    *addresses[0] += 10;
    *wide += 1;
    printf("%d %ld %d\n", sp, q0, addresses[0] == &sp);
    return 0;
}
