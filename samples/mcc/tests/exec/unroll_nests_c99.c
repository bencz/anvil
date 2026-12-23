#include <stdio.h>

static volatile int sink;

/* A 4x4 transpose in place: a triangular nest, j from i + 1. */
static void transpose(int m[4][4])
{
    for (int i = 0; i < 4; i++)
        for (int j = i + 1; j < 4; j++) {
            int t = m[i][j];
            m[i][j] = m[j][i];
            m[j][i] = t;
        }
}

/* The lower triangle's weighted sum, j up to i inclusive. */
static long lower_sum(const int m[4][4])
{
    long sum = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j <= i; j++)
            sum += (long)m[i][j] * (i + 2 * j + 1);
    return sum;
}

/* A 3x3 product, three constant loops deep. */
static void multiply(const int a[3][3], const int b[3][3], int c[3][3])
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int s = 0;
            for (int k = 0; k < 3; k++)
                s += a[i][k] * b[k][j];
            c[i][j] = s;
        }
}

/* Tested after the body: runs once even where a while loop would not. */
static unsigned do_while(unsigned seed)
{
    unsigned i = 0;
    do {
        sink = (int)seed;
        seed = seed * 33u + i;
        i++;
    } while (i < 5);
    unsigned k = 7;
    do {
        seed ^= k;
        k += 3;
    } while (k < 3);
    return seed + i + k;
}

/* A nest past the growth limit: only the inner loop unrolls. */
static int square(const int m[8][8])
{
    int total = 0;
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++) {
            sink = m[i][j];
            total += sink * (i - j);
        }
    return total;
}

int main(void)
{
    int m[4][4], a[3][3], b[3][3], c[3][3], big[8][8];
    unsigned check = 0;
    for (int round = 0; round < 5; round++) {
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                m[i][j] = round * 31 + i * 7 - j * 3;
        transpose(m);
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                check = check * 31u + (unsigned)m[i][j];
        check += (unsigned)lower_sum(m);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                a[i][j] = round + i - 2 * j;
                b[i][j] = round * j + i;
            }
        multiply(a, b, c);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                check = check * 17u + (unsigned)c[i][j];
        check += do_while((unsigned)round);
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < 8; j++)
                big[i][j] = round * i + j;
        check += (unsigned)square(big);
    }
    printf("transpose[1][2]=%d lower=%ld c[2][1]=%d do_while=%u square=%d\n", m[1][2], lower_sum(m), c[2][1], do_while(9), square(big));
    printf("check=%u\n", check);
    return 0;
}
