/* A pointer stepped back by an unsigned count of each width, through a
 * variable-length array's rows too, and the differences of such pointers:
 * the count's value, never its negation in the unsigned type. */
#include <stdio.h>

static int back_u32(const int *end, unsigned n)
{
    return *(end - n);
}

static int back_u8(const int *end, unsigned char n)
{
    return end[-(int)n] + *(end - n);
}

static long back_u64(const int *end, unsigned long n)
{
    return *(end - n);
}

static int back_rows(int width, int (*end)[width], unsigned n)
{
    int (*row)[width] = end - n;
    return row[0][width - 1] + (int)(end - row);
}

static long distance(const short *from, const short *to)
{
    return to - from;
}

int main(void)
{
    int data[16];
    for (int i = 0; i < 16; i++)
        data[i] = i * i;
    const int *end = data + 15;
    int sum = back_u32(end, 2u) + back_u32(end, 15u) + back_u8(end, (unsigned char)3) + (int)back_u64(end, 7ul);
    int grid[4][3];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++)
            grid[r][c] = r * 10 + c;
    int rows = back_rows(3, grid + 3, 2u);
    short line[9];
    long d = distance(line + 8 - 5u, line + 8) + distance(line + 8, line + 1);
    printf("%d %d %ld\n", sum, rows, d);
    return 0;
}
