/* Compares of a loaded word or doubleword with a register value, the load
 * on either side, signed and unsigned (one compare reading storage where
 * the target has it: x86 cmp, SystemZ C/CL/CG/CLG): the C values on every
 * target. */
#include <stdio.h>

static int below(const int *p, int x) { return p[1] < x; }
static int above(const int *p, int x) { return x < p[1]; }
static int below_unsigned(const unsigned *p, unsigned x) { return p[1] < x; }
static int above_unsigned(const unsigned *p, unsigned x) { return x < p[1]; }
static int below_wide(const long long *p, long long x) { return p[1] <= x; }
static int above_wide_unsigned(const unsigned long long *p, unsigned long long x) { return x >= p[1]; }

static int count_greater(const int *a, int n, int key)
{
    int count = 0;
    for (int i = 0; i < n; i++)
        if (key < a[i])
            count++;
    return count;
}

int main(void)
{
    static const long long values[] = { 0, 1, -1, 0x7fffffff, -0x7fffffff - 1, 0xffffffffLL, 0x100000000LL, 0x7fffffffffffffffLL };
    unsigned n = sizeof(values) / sizeof(values[0]);
    unsigned long long sum = 0;
    for (unsigned i = 0; i < n; i++)
        for (unsigned j = 0; j < n; j++) {
            int w[2] = { 0, (int)values[i] };
            unsigned u[2] = { 0, (unsigned)values[i] };
            long long d[2] = { 0, values[i] };
            unsigned long long q[2] = { 0, (unsigned long long)values[i] };
            int bits = below(w, (int)values[j]) | above(w, (int)values[j]) << 1 | below_unsigned(u, (unsigned)values[j]) << 2 |
                       above_unsigned(u, (unsigned)values[j]) << 3 | below_wide(d, values[j]) << 4 |
                       above_wide_unsigned(q, (unsigned long long)values[j]) << 5;
            sum = sum * 7 + (unsigned)bits;
        }
    int table[] = { 5, -3, 9, 0, 12, 7, -8, 4 };
    printf("%llu %d %d %d\n", sum, count_greater(table, 8, 4), count_greater(table, 8, -10), count_greater(table, 8, 12));
    return 0;
}
