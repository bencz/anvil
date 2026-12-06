/* Variable-length array bounds that are expressions: arithmetic of locals
 * and parameters, a parameter's bound reading the parameters before it, a
 * block-scope typedef (its bound evaluated at the typedef, not at each
 * object), a bound with a side effect (evaluated once, at the
 * declaration), and narrow and unsigned bound types. */
#include <stdio.h>

static int sum_row(int n, int row[n + 1])
{
    int total = 0;
    for (int i = 0; i <= n; i++)
        total += row[i];
    return total;
}

static long trace(int n, long m[n][n + 1])
{
    long total = 0;
    for (int i = 0; i < n; i++)
        total += m[i][i] + m[i][n];
    return total;
}

int main(void)
{
    int n = 4, rows = 3;
    int values[n * 2 + 1];
    for (int i = 0; i < n * 2 + 1; i++)
        values[i] = i * i;
    printf("values %d %d\n", sum_row(n * 2, values), values[n * 2]);

    long grid[rows][rows + 1];
    for (int i = 0; i < rows; i++)
        for (int j = 0; j <= rows; j++)
            grid[i][j] = i * 10 + j;
    printf("trace %ld\n", trace(rows, grid));

    typedef int pair_t[n - 2];
    pair_t pair;
    pair[0] = 0;
    pair[1] = 7;
    printf("pair %d %d\n", pair[0], pair[1]);

    /* A typedef's bound is evaluated at the typedef, once: changing n or a
     * side effect afterwards leaves its objects' size as it was. */
    int width = 3, evaluations = 0;
    typedef short row_t[width + evaluations++];
    width = 50;
    row_t table[2], other;
    row_t *step = &other;
    other[2] = 9;
    table[1][2] = 7;
    printf("typedef %d %d %d %d %d\n", (int)((char *)(step + 1) - (char *)step), (int)((char *)&table[1] - (char *)&table[0]), evaluations, other[2],
           table[1][2]);

    /* A qualified object of a VLA typedef and every name of a typedef list
     * keep the size of the typedef. */
    int count = 3;
    typedef int first_t[count], second_t[count + 1];
    count = 40;
    volatile first_t fixed;
    second_t more;
    fixed[0] = 1;
    volatile first_t *fixed_step = &fixed;
    second_t *more_step = &more;
    printf("lists %d %d\n", (int)((char *)(fixed_step + 1) - (char *)fixed_step), (int)((char *)(more_step + 1) - (char *)more_step));

    int k = 3;
    int once[k++ + 1];
    for (int i = 0; i < 4; i++)
        once[i] = i + k;
    printf("once %d %d\n", k, once[3]);

    unsigned char small = 5;
    unsigned long wide = 2;
    short bytes[small + wide];
    for (int i = 0; i < 7; i++)
        bytes[i] = (short)(i - 3);
    printf("bytes %d %d\n", bytes[0], bytes[6]);
    return 0;
}
