/* Function declarators after the first of a declaration (C11 6.7p1): a
 * typedef of a function type naming two functions, objects and functions
 * in one declaration at file and block scope, static and extern ones. */
#include <stdio.h>
typedef int F(int);
F twice, thrice;
int n = 2, f2(int), a(int), b(int);
static int sq(int), cube(int);
int main(void)
{
    int local = 1, add(int, int);
    extern int m, scaled(int);
    printf("%d %d %d %d %d %d %d %d\n", twice(n), thrice(3), f2(4), a(1), b(2), sq(5), add(local, 6), scaled(m) + cube(2));
    return 0;
}
int twice(int x) { return 2 * x; }
int thrice(int x) { return 3 * x; }
int f2(int x) { return x + 100; }
int a(int x) { return x - 1; }
int b(int x) { return x * x * x; }
static int sq(int x) { return x * x; }
static int cube(int x) { return x * x * x; }
int add(int x, int y) { return x + y; }
int m = 7;
int scaled(int x) { return 10 * x; }
