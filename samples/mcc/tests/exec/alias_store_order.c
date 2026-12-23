/* Allocated memory takes the effective type of its last store (C11 6.5p6):
 * an int store and a float store to one malloc'd word keep their order
 * whatever their types, and so do a read and a later store of another type.
 * Row pointers that step through two distinct arrays never overlap. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void int_then_float(int *p, float *q, int n)
{
    int i = 0;
    do {
        *p = i;
        *q = 1.0f;
    } while (++i < n);
}

static void float_then_int(float *q, int *p, int n)
{
    int i = 0;
    do {
        *q = 2.5f;
        *p = i;
    } while (++i < n);
}

static int read_then_store(int *p, float *q, int n)
{
    int sum = 0;
    for (int i = 0; i < n; i++) {
        sum += *p;
        *q = (float)i;
    }
    return sum;
}

static double first[8][8], second[8][8];

static void add_rows(int rows, int columns)
{
    for (int r = 0; r < rows; r++) {
        double *out = first[r];
        const double *in = second[r];
        for (int c = 0; c < columns; c++)
            out[c] += in[c] * 0.5;
    }
}

int main(void)
{
    void *word = malloc(sizeof(double));
    if (!word)
        return 1;
    float real;
    int whole;

    int_then_float(word, word, 5);
    memcpy(&real, word, sizeof(real));
    printf("float last: %g\n", real);

    float_then_int(word, word, 5);
    memcpy(&whole, word, sizeof(whole));
    printf("int last: %d\n", whole);

    whole = 7;
    memcpy(word, &whole, sizeof(whole));
    printf("read then store: %d\n", read_then_store(word, word, 1));
    free(word);

    for (int r = 0; r < 8; r++)
        for (int c = 0; c < 8; c++) {
            first[r][c] = r + c;
            second[r][c] = r * c;
        }
    add_rows(8, 8);
    double sum = 0;
    for (int r = 0; r < 8; r++)
        for (int c = 0; c < 8; c++)
            sum += first[r][c] * (r + 1);
    printf("rows: %g\n", sum);
    return 0;
}
