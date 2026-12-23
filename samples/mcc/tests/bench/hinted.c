/* Loops whose rare paths __builtin_expect marks: a sum clipping the rare
 * large value (the rare path writes memory) and a digit loop whose rare
 * escape calls a reporting function.  The hot paths fall through. */
#include <stdio.h>

#define N 8192
static int data[N];
static long clipped;
static int escapes;

static void report(int at)
{
    escapes++;
    if (escapes < 0)
        printf("escape at %d\n", at);
}

static long clip_sum(const int *a, int n, int limit)
{
    long sum = 0;
    for (int i = 0; i < n; i++) {
        int x = a[i];
        if (__builtin_expect(x > limit, 0)) {
            clipped += x;
            x = limit;
        }
        sum += x;
    }
    return sum;
}

static unsigned long digits(const int *a, int n)
{
    unsigned long value = 0;
    for (int i = 0; i < n; i++) {
        unsigned d = (unsigned)a[i] & 0xFF;
        if (__builtin_expect(d == 0xFF, 0)) {
            report(i);
            continue;
        }
        value = value * 3 + d;
    }
    return value;
}

int main(void)
{
    unsigned seed = 12345;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        data[i] = (int)(seed >> 16) % 100000 + (i % 1021 == 0 ? 400000 : 0);
    }
    long total = 0;
    for (int rep = 0; rep < 20000; rep++)
        total += clip_sum(data, N, 100000 + rep % 7) + (long)(digits(data, N) % 1000);
    printf("hinted %ld %ld %d\n", total, clipped, escapes);
    return 0;
}
