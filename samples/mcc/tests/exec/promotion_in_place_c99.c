/* A counter a loop updates under a condition beside reads that may overlap
 * it: kept in a register with its stores in place, every read of its
 * memory, through another pointer or a call, sees the value stored last. */
#include <stdio.h>

int cells[8] = {1, 9, 3, 8, 5, 12, 7, 2};
int hits;

static int peek(const int *at)
{
    return *at;
}

static int count_into(const int *data, int n, int *seen)
{
    int sum = 0;
    for (int i = 0; i < n; i++) {
        int v = data[i];
        if (v & 1)
            hits++;
        sum += v + hits;
        *seen += peek(&hits);
    }
    return sum;
}

static int count_cells(void)
{
    int sum = 0;
    for (int i = 0; i < 8; i++) {
        if (cells[i] & 8)
            cells[3]++;
        sum += cells[i];
    }
    return sum;
}

int main(void)
{
    int seen = 0;
    int first = count_into(cells, 8, &seen);
    /* data aliases the counter itself: each read of data[0] is hits. */
    int second = count_into(&hits, 1, &seen);
    int third = count_cells();
    printf("%d %d %d %d %d %d\n", first, second, third, seen, hits, cells[3]);
    return 0;
}
