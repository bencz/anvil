/* Breaks C's effective-type rules: an int read after a float store to the
 * same word.  Under -fno-strict-aliasing the read sees the float's bits
 * (0.0f is all zero), so the program prints 0. */
#include <stdio.h>

static int int_after_float(int *p, float *q)
{
    *p = 1;
    *q = 0.0f;
    return *p;
}

int main(void)
{
    int word = 5;
    int *volatile whole = &word;
    float *volatile real = (float *)&word;
    printf("%d\n", int_after_float(whole, real));
    return 0;
}
