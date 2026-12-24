/* A generic selection is an lvalue when its selected association is one
 * (C11 6.5.1.1p4): subscripted, assigned through and its address taken,
 * a local's, a global's or an array's. */
#include <stdio.h>

int g = 7;
int table[2] = {30, 40};

int main(void)
{
    int x = 1;
    int a[3] = {4, 5, 6};
    _Generic(x, default: a)[2] = 9;
    int *q = &_Generic(x, int: a[0], default: a[1]);
    _Generic(x, long: a[1], int: a[1]) += 10;
    printf("%d %d %d %d\n", _Generic(x, default: a)[1], a[2], *q, a[1]);
    int *p = &_Generic(1, int: g);
    *p += 1;
    int (*row)[2] = &_Generic(x, default: table);
    int *local = &_Generic(x, int: x);
    *local = 3;
    _Generic(x, int: g) *= 2;
    printf("%d %d %d %d\n", g, (*row)[1], x, *_Generic(x, default: &g));
    return 0;
}
