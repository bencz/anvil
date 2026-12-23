/* A difference tested against zero after fifteen pointers are loaded and
 * one more is loaded past the subtraction: where that pointer is spilled at
 * once, the store of its register may set the condition flags (m68k's move
 * does), so the test must not read the subtraction's flags. */
#include <stdio.h>

int sum_or_scale(int x, int y, int **p, int **q)
{
    int *a = p[0], *b = p[1], *c = p[2], *d = p[3], *e = p[4], *f = p[5], *g = p[6], *h = p[7];
    int *i = p[8], *j = p[9], *k = p[10], *l = p[11], *m = p[12], *n = p[13], *o = p[14];
    int t = x - y;
    int *z = q[3];
    if (t == 0)
        return *a + *b + *c + *d + *e + *f + *g + *h + *i + *j + *k + *l + *m + *n + *o;
    int s = t * 7 + *o + *n + *m + *l + *k + *j + *i + *h + *g + *f + *e + *d + *c + *b + *a;
    return s + z[0] + z[1] * 3;
}

int main(void)
{
    static int cells[16][2];
    static int *rows[16];
    for (int r = 0; r < 16; r++) {
        cells[r][0] = r * 5 + 1;
        cells[r][1] = r - 9;
        rows[r] = cells[r];
    }
    int (*volatile call)(int, int, int **, int **) = sum_or_scale;
    printf("same %d\n", call(12, 12, rows, rows));
    printf("apart %d\n", call(12, 4, rows, rows));
    printf("below %d\n", call(-3, 4, rows, rows));
    return 0;
}
