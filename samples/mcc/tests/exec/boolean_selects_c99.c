/* Selects between constants and a value plus or minus one: a condition's
 * sign mask (c ? -1 : 0, of int and of long long), its 0/1 value, a count
 * of the conditions that hold and the sign of a value: the C values on
 * every target. */
#include <stdio.h>

static int mask(int x) { return x < 0 ? -1 : 0; }
static long long mask64(long long x, long long y) { return x < y ? -1 : 0; }
static int bit(int a, int b) { return a <= b ? 1 : 0; }
static int sign(int x) { return x > 0 ? 1 : x < 0 ? -1 : 0; }
static int bump(int x, int y) { return x == y ? x - 1 : x; }

static int count_positive(const int *a, int n)
{
    int count = 0;
    for (int i = 0; i < n; i++)
        if (a[i] > 0)
            count++;
    return count;
}

int main(void)
{
    static const int values[] = { -7, -1, 0, 1, 5, 2147483647, -2147483647 - 1 };
    int n = sizeof(values) / sizeof(values[0]);
    long long total = 0;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            total = total * 3 + mask(values[i]) + bit(values[i], values[j]) + sign(values[j]) + bump(values[i] / 2, values[j] / 2);
            total += mask64((long long)values[i] * 3, (long long)values[j]);
        }
    printf("%lld %d %d %lld\n", total, count_positive(values, n), mask(-3), mask64(-5, 4));
    return 0;
}
