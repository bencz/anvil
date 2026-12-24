/* Runtime bounds behind any mix of derivations are evaluated at the
 * declaration, once (C11 6.7.6.2p5): an array of pointers to a VLA, a
 * typedef of one and a pointer to a function returning a pointer to one
 * keep the bound of their declaration when it changes. */
#include <stdio.h>

static int grid[3][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}};

static int (*first_row(void))[4]
{
    return grid;
}

int main(void)
{
    int n = 3;
    int flat[6] = {1, 2, 3, 4, 5, 6};
    int (*a[2])[n];
    a[0] = (int (*)[n])flat;
    a[1] = a[0] + 1;
    n = 2;
    printf("%d %d %d\n", a[0][1][0], a[1][0][2], (int)(a[1] - a[0]));

    int rows[2][3] = {{1, 2, 3}, {4, 5, 6}};
    typedef int (*row_t[2])[n + 1];
    row_t b = {&rows[1], &rows[0]};
    n = 7;
    printf("%d %d %d\n", (*b[1])[2], b[0][0][1], (int)(b[0] - b[1]));

    n = 4;
    int (*(*fp)(void))[n] = first_row;
    n = 1;
    int (*r)[4] = fp() + 2;
    printf("%d %d %d\n", fp()[1][3], (*r)[1], (int)((char *)(fp() + 1) - (char *)fp()));
    return 0;
}
