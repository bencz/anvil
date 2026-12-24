/* sizeof of types that hold a VLA only behind a pointer: none is a VLA
 * (C11 6.7.6.2p4), so each has a constant size, while an array whose
 * element is a VLA is one (negative/c99_sizeof_vla_element.c). */
#include <stdio.h>

static int rows(int n, int (*grid)[n])
{
    int (*pointers[3])[n];
    int (**indirect)[n] = pointers;
    pointers[0] = grid;
    return (int)(sizeof pointers + sizeof indirect + sizeof grid + sizeof(int (*[2])[n])) + (*indirect)[0][n - 1];
}

int main(int argc, char **argv)
{
    (void)argv;
    int n = argc + 3;
    int grid[2][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
    int fixed[2][3];
    printf("%d %d\n", rows(n, grid), (int)(sizeof fixed + sizeof fixed[1] + sizeof(int[4][2])));
    return 0;
}
