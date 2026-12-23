/* Pointers advancing in lockstep over elements wider than a byte, and over
 * unsigned bytes: the shared index addresses each element type. */
#include <stdio.h>

static int compare_ints(const int *a, const int *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a - *b;
}

static int compare_bytes(const unsigned char *a, const unsigned char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a - *b;
}

static void copy_shorts(short *d, const short *s)
{
    short c;
    do {
        c = *s;
        *d = c;
        s++;
        d++;
    } while (c);
}

static long sum_pairs(const long long *a, const long long *b, int n)
{
    long total = 0;
    while (n-- > 0) {
        total += (long)(*a - *b);
        a += 2;
        b += 2;
    }
    return total;
}

/* The same bytes per step in different counts of elements. */
static void low_bytes(unsigned char *d, const int *s)
{
    int c;
    do {
        c = *s;
        *d = (unsigned char)c;
        s++;
        d += sizeof(int);
    } while (c);
}

int main(int argc, char **argv)
{
    (void)argv;
    int x[] = {5, 9, -3, 7, 0};
    int y[] = {5, 9, -3, 4, 0};
    unsigned char p[] = {200, 17, 255, 3, 0};
    unsigned char q[] = {200, 17, 255, 9, 0};
    short source[] = {-1, 300, -32768, 32767, 12, 0};
    short target[6] = {0};
    long long u[] = {10, 1, 20, 2, 30, 3, 40, 4};
    long long v[] = {1, 0, 2, 0, 3, 0, 4, 0};
    copy_shorts(target, source);
    printf("%d %d %d\n", compare_ints(x, y), compare_ints(x, x), compare_ints(y, x));
    printf("%d %d %d\n", compare_bytes(p, q), compare_bytes(p, p), compare_bytes(q, p));
    printf("%d %d %d %d %d %d\n", target[0], target[1], target[2], target[3], target[4], target[5]);
    printf("%ld\n", sum_pairs(u, v, argc + 3)); /* four pairs, counted at run time */
    int words[] = {0x101, 0x202, 0x7f03, 0};
    unsigned char spread[4 * sizeof(int)] = {0};
    low_bytes(spread, words);
    for (unsigned k = 0; k < sizeof(spread); k++)
        printf("%u%c", spread[k], k + 1 < sizeof(spread) ? ' ' : '\n');
    return 0;
}
