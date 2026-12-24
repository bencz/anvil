/* Orders an in-order core's scheduler must keep (MCC schedules at -O2 for
 * in-order CPUs, and for every CPU with -fschedule-insns): a load after a
 * store through a pointer that may be the same, called with it the same
 * and different; stores and loads of distinct globals and locals it may
 * reorder; a volatile access among them; independent multiplies and loads
 * mixed with compares whose flags a select and a branch read; a value
 * carried round a loop beside its narrowed copy; and a rotated loop whose
 * copied test reads what the body stored. */
#include <stdio.h>

static int first_global, second_global;
static volatile int counter;

static int store_then_load(int *p, int *q, int v)
{
    *p = v * 3;
    int x = *q;
    *p += x;
    return x + *p;
}

static long mixed(long *a, const long *b, long n)
{
    long m = a[0] * n, k = b[1] * 7;
    a[2] = m;
    long t = b[2] + a[1];
    counter = (int)t;
    long s = m < k ? m : k;
    if (t > s)
        s += b[0];
    return s + t + counter;
}

static unsigned carried(const unsigned char *bytes, unsigned n)
{
    unsigned i = 0, sum = 0;
    unsigned short narrow = 0;
    while (i < n) {
        sum = sum * 31 + bytes[i] + narrow;
        narrow = (unsigned short)i;
        i++;
    }
    return sum ^ narrow;
}

/* A rotated loop: the test's load, copied after the body, reads the
 * element the body's store has just written. */
static int clear_ahead(int *p)
{
    int *start = p;
    while (p[1]) {
        p[2] = 0;
        p++;
    }
    return (int)(p - start);
}

int main(void)
{
    int one = 5, two = 9;
    int loaded = store_then_load(&one, &one, 4);
    printf("%d %d\n", loaded, one);
    loaded = store_then_load(&one, &two, 4);
    printf("%d %d %d\n", loaded, one, two);
    first_global = 3;
    second_global = first_global * 11;
    first_global = second_global - 1;
    printf("%d %d\n", first_global, second_global);
    long values[4] = {6, -2, 40, 1};
    long result = mixed(values, values, 3);
    printf("%ld %ld\n", result, values[2]);
    long others[4] = {1, 2, 3, 4};
    result = mixed(values, others, -4);
    printf("%ld %ld %d\n", result, values[2], counter);
    unsigned char bytes[300];
    for (int i = 0; i < 300; i++)
        bytes[i] = (unsigned char)(i * 37 + 11);
    printf("%u %u\n", carried(bytes, 300), carried(bytes, 7));
    int ahead[8] = {1, 2, 3, 4, 5, 6, 7, 0};
    int steps = clear_ahead(ahead);
    printf("%d %d %d %d\n", steps, ahead[2], ahead[3], ahead[7]);
    return 0;
}
