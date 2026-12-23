/* __builtin_expect and the cold and noreturn attributes steer only which
 * way branches are laid out: every path still computes what C says. */
#include <stdio.h>
#include <stdlib.h>

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

static int reports;

__attribute__((cold)) static void report(const char *what, int value)
{
    reports++;
    printf("report %s %d\n", what, value);
}

static void stop(int code) __attribute__((noreturn));
static void stop(int code)
{
    printf("stop %d after %d reports\n", code, reports);
    exit(code);
}

static int __attribute__((__cold__, __noreturn__)) never(void)
{
    abort();
}

static long checked_sum(const int *values, int count)
{
    long sum = 0;
    for (int i = 0; likely(i < count); i++) {
        if (unlikely(values[i] < 0)) {
            report("negative", values[i]);
            continue;
        }
        if (__builtin_expect(values[i], 7) == 7)
            sum += 100;
        else if (__builtin_expect(values[i] == 3, 0))
            sum -= 3;
        sum += values[i];
    }
    return sum;
}

static int classify_long(long value)
{
    switch (__builtin_expect(value, 2L)) {
    case 1L:
        return 4;
    case 2L:
        return 8;
    case 5L:
        return 16;
    default:
        return 0;
    }
}

static int either(int a, int b)
{
    if (unlikely(a < 0) || unlikely(b < 0))
        return -1;
    return likely(a > 0) && likely(b > 0) ? a * b : a + b;
}

static int classify(int value)
{
    switch (__builtin_expect(value, 2)) {
    case 1:
        return 10;
    case 2:
        return 20;
    case 3:
        return 30;
    default:
        return value > 100 ? never() : -1;
    }
}

int main(void)
{
    int values[] = {7, 1, -4, 3, 7, 9, -1, 2, 3, 100};
    int count = (int)(sizeof(values) / sizeof(values[0]));
    printf("sum %ld\n", checked_sum(values, count));
    long expected = __builtin_expect(checked_sum(values, 4), 0L);
    printf("expected %ld\n", expected);
    int total = 0;
    for (int i = 0; i < 6; i++)
        total += classify(i);
    printf("classify %d\n", total);
    printf("either %d %d %d %d\n", either(3, 4), either(-1, 4), either(3, -2), either(0, 5));
    for (long v = 0; v < 7; v++)
        total += classify_long(v);
    printf("classify_long %d\n", total);
    int k = 0;
    while (__builtin_expect(k < 5, 1))
        k += 2;
    do
        k--;
    while (unlikely(k > 3));
    printf("k %d, ternary %d\n", k, likely(k == 3) ? 1 : 2);
    if (reports != 3)
        stop(1);
    stop(0);
}
