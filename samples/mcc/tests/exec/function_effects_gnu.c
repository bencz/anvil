/* GNU pure, const and malloc functions: calls of a const function on the
 * same arguments, of a pure one with memory unchanged between them, and a
 * pure one after a store it reads, each give what the source says. */
#include <stdio.h>
#include <stdlib.h>

int cells[4] = {3, 5, 7, 11};

__attribute__((const)) static int square(int x)
{
    return x * x;
}

__attribute__((pure)) static int cell(int at)
{
    return cells[at & 3];
}

__attribute__((__pure__)) int counted_cell(int at)
{
    return cells[at & 3] + 1;
}

__attribute__((__const__)) int twice(int x);

int twice(int x)
{
    return 2 * x;
}

__attribute__((malloc)) static int *fresh(int n)
{
    int *block = malloc((size_t)n * sizeof(*block));
    for (int i = 0; i < n; i++)
        block[i] = i * 3;
    return block;
}

int main(void)
{
    int a = square(7) + square(7);
    int b = cell(1);
    cells[1] = 42;
    int c = cell(1) + counted_cell(1);
    int d = 0;
    for (int i = 0; i < 4; i++) {
        d += counted_cell(i) + twice(i);
        cells[i] += 1;
    }
    int *block = fresh(5);
    int e = block[4] + block[1];
    free(block);
    printf("%d %d %d %d %d\n", a, b, c, d, e);
    return 0;
}
