/* Small fixed-size matrices: a 4x4 transpose in place (a triangular nest,
 * j from i + 1) and a 3x3 product, each over thousands of matrices. */
#include <stdio.h>

#define MATRICES 4096
static int blocks[MATRICES][4][4];
static double left[MATRICES][3][3], right[3][3], out[MATRICES][3][3];

static void transpose(int m[4][4])
{
    for (int i = 0; i < 4; i++)
        for (int j = i + 1; j < 4; j++) {
            int t = m[i][j];
            m[i][j] = m[j][i];
            m[j][i] = t;
        }
}

static void multiply(double c[3][3], const double a[3][3], const double b[3][3])
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double s = 0.0;
            for (int k = 0; k < 3; k++)
                s += a[i][k] * b[k][j];
            c[i][j] = s;
        }
}

int main(void)
{
    for (int n = 0; n < MATRICES; n++)
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                blocks[n][i][j] = (int)((unsigned)(n * 16 + i * 4 + j) * 2654435761u >> 12);
    for (int n = 0; n < MATRICES; n++)
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                left[n][i][j] = (double)((n + i * 3 + j) % 11) / 8.0;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            right[i][j] = (double)(i * 3 - j) / 4.0;
    long long sum = 0;
    double total = 0.0;
    for (int rep = 0; rep < 2000; rep++) {
        for (int n = 0; n < MATRICES; n++)
            transpose(blocks[n]);
        sum += blocks[rep & (MATRICES - 1)][rep & 3][(rep >> 2) & 3];
    }
    for (int rep = 0; rep < 400; rep++) {
        for (int n = 0; n < MATRICES; n++)
            multiply(out[n], left[n], right);
        total += out[rep & (MATRICES - 1)][rep % 3][(rep / 3) % 3];
    }
    printf("smallmat %lld %.6f\n", sum, total);
    return 0;
}
