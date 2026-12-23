/* A compare's 0 or 1 returned and stored as an unsigned char, and its
 * negation as a signed char: the optimizer folds the int conversion and the
 * truncation into one extension of the boolean to a byte, which every target
 * lowers. */
#include <stdio.h>

static unsigned char greater(int a, int b) { return a > b; }
static signed char minus_less(int a, int b) { return (signed char)-(a < b); }
static unsigned char unsigned_greater(unsigned a, unsigned b) { return a > b / (b | 1); }

int main(void)
{
    static const int values[] = { -7, -1, 0, 1, 5, 2147483647, -2147483647 - 1 };
    int n = sizeof(values) / sizeof(values[0]);
    unsigned char bytes[7 * 7];
    long total = 0;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            bytes[i * n + j] = greater(values[i], values[j]);
            total = total * 3 + greater(values[i], values[j]) + minus_less(values[i], values[j]) +
                    unsigned_greater((unsigned)values[i], (unsigned)values[j]);
        }
    int ones = 0;
    for (int k = 0; k < n * n; k++)
        ones += bytes[k];
    printf("%ld %d\n", total, ones);
    return 0;
}
