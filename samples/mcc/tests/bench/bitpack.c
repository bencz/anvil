/* Bit manipulation over int arrays, repeated: a field inserted into packed
 * words under a mask, an and-not, a mask whose ones wrap around, absolute
 * differences and 64-bit products of two ints. */
#include <stdio.h>

#define N 4096
static int values[N];
static unsigned words[N];

static unsigned long long pack(const int *a, unsigned *w, int n)
{
    unsigned long long h = 0;
    for (int i = 0; i < n; i++) {
        unsigned x = (unsigned)a[i];
        unsigned word = (w[i] & ~0x3ff0u) | ((x << 4) & 0x3ff0u);
        word = (word & ~x) | ((unsigned)i & 0xf000000fu);
        w[i] = word;
        h += (unsigned long long)word << 3;
    }
    return h;
}

static long long distance(const int *a, int n)
{
    long long sum = 0;
    for (int i = 1; i < n; i++) {
        int d = a[i] - a[i - 1];
        sum += d < 0 ? -d : d;
    }
    return sum;
}

static unsigned long long products(const int *a, int n)
{
    unsigned long long sum = 0;
    for (int i = 1; i < n; i++)
        sum += (unsigned long long)((long long)a[i] * a[i - 1]);
    return sum;
}

int main(void)
{
    unsigned seed = 12345;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        values[i] = (int)(seed >> 2) - (1 << 29);
        words[i] = seed * 2654435761u;
    }
    unsigned long long total = 0;
    for (int rep = 0; rep < 20000; rep++) {
        values[rep % N] ^= rep;
        total += pack(values, words, N) + (unsigned long long)distance(values, N) + products(values, N);
    }
    printf("bitpack %llu %u\n", total, words[N / 3]);
    return 0;
}
