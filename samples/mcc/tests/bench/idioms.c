/* Loops that clear, blank, copy and shift arrays one element per pass
 * (loop idiom recognition makes them block operations): rows of a grid
 * cleared and copied, a line buffer blanked, and sorted insertions that
 * shift the tail of an array up by one. */
#include <stdio.h>

#define ROWS 64
#define COLUMNS 512
#define SORTED 4096

static int grid[ROWS][COLUMNS], copy[ROWS][COLUMNS];
static char line[COLUMNS * 4];
static int sorted[SORTED];

static void clear_row(int *row, int n)
{
    for (int i = 0; i < n; i++)
        row[i] = 0;
}

static void copy_row(int r, int n)
{
    for (int i = 0; i < n; i++)
        copy[r][i] = grid[r][i];
}

static void blank(char *text, int n)
{
    for (int i = 0; i < n; i++)
        text[i] = ' ';
}

/* Inserts `value` into the `count` sorted values: the larger ones move up by one. */
static int insert(int *values, int count, int value)
{
    int at = 0, end = count;
    while (at < end) {
        int middle = at + (end - at) / 2;
        if (values[middle] < value)
            at = middle + 1;
        else
            end = middle;
    }
    for (int i = count; i > at; i--)
        values[i] = values[i - 1];
    values[at] = value;
    return count + 1;
}

int main(void)
{
    unsigned sum = 0;
    for (int pass = 0; pass < 400; pass++) {
        int width = 1 + (pass * 37) % COLUMNS;
        for (int r = 0; r < ROWS; r++) {
            clear_row(grid[r], width);
            grid[r][width / 2] = pass + r;
            copy_row(r, width);
            sum += copy[r][width / 2];
        }
        blank(line, 1 + (pass * 53) % (COLUMNS * 4));
        line[pass % 64] = 'x';
        sum += line[pass % 64] + line[63];
    }
    for (int round = 0; round < 3; round++) {
        int count = 0;
        unsigned seed = 12345 + round;
        for (int k = 0; k < SORTED - 1; k++) {
            seed = seed * 1103515245 + 12345;
            count = insert(sorted, count, (int)(seed >> 8));
        }
        sum += sorted[0] + sorted[count / 2] + sorted[count - 1];
    }
    printf("idioms %u\n", sum);
    return 0;
}
