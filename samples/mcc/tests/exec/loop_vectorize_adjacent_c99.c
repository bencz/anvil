#include <stdio.h>

/* Loops one after another: the first loop's exit test leads to the
 * second loop's header, through an empty block or none.  Every loop keeps
 * or gets a preheader, so each of them gets its vector copy, and every
 * length must give the scalar loops' results.  Searches inside a loop:
 * one resuming where the previous ended (kept scalar), one starting from
 * the outer index (vectorized). */
enum { N = 211 };

static int words[N], other[N];
static float singles[N];
static unsigned char bytes[N];

static unsigned long long hash;

static void mix(unsigned long long value)
{
    hash = (hash ^ value) * 1099511628211ULL;
}

static void adjacent(int n, int k)
{
    for (int i = 0; i < n; i++)
        words[i] += k;
    for (int j = 0; j < n; j++)
        other[j] ^= words[j] * 3;
    for (int j = 0; j < n; j++)
        singles[j] = singles[j] * 0.5f + (float)j;
}

/* Three loops, the middle one guarded: the third is entered from two
 * blocks (the guard's test and the middle loop's exit). */
static int sum_then(int n)
{
    int total = 0;
    for (int i = 0; i < n; i++)
        total += words[i];
    if (total > 0)
        for (int i = 0; i < n; i++)
            bytes[i] = (unsigned char)(bytes[i] + 7);
    for (int i = 0; i < n; i++)
        total += bytes[i];
    return total;
}

/* Runs of words below k: each search resumes after the previous one. */
static int runs(int n, int k)
{
    int count = 0;
    for (int i = 0; i < n; i++) {
        int j = i;
        while (words[j] < k)
            j++;
        count += j - i;
        i = j;
    }
    return count;
}

/* The distance from every word to the next one at least k. */
static int distances(int n, int k)
{
    int total = 0;
    for (int i = 0; i < n; i++) {
        int j = i;
        while (words[j] < k)
            j++;
        total += j - i;
    }
    return total;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        words[i] = i * 37 - 1000;
        other[i] = i * 11 + 5;
        singles[i] = (float)(i % 17) - 4.0f;
        bytes[i] = (unsigned char)(i * 13);
    }
    for (int n = 0; n <= N; n += 7) {
        adjacent(n, n - 50);
        mix((unsigned long long)(unsigned)sum_then(n));
        /* The last word stops every search. */
        int saved = words[N - 1];
        words[N - 1] = 1 << 30;
        mix((unsigned long long)(unsigned)runs(n < N ? n : N - 1, n * 20 - 900));
        mix((unsigned long long)(unsigned)distances(n < N ? n : N - 1, n * 20 - 900));
        words[N - 1] = saved;
    }
    for (int i = 0; i < N; i++) {
        mix((unsigned long long)(unsigned)words[i]);
        mix((unsigned long long)(unsigned)other[i]);
        mix((unsigned long long)(long long)(singles[i] * 4.0f));
        mix(bytes[i]);
    }
    printf("%llx\n", hash);
    return 0;
}
