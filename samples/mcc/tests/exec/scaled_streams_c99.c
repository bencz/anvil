/* Indexes that are the loop counter times a constant (a[2 * i], a[2 * i +
 * 1], a[3 * i + 2], a[4 * i]): bytes, halfwords, words and doublewords,
 * loads and stores, a start other than zero, a descending counter, and
 * counts of zero and one. */
#include <stdio.h>

#define N 61

static unsigned char bytes[4 * N + 4];
static unsigned short halves[3 * N + 3];
static unsigned words[4 * N + 4];
static unsigned long long wide[2 * N + 2];

static unsigned checksum(const unsigned char *p, unsigned long n)
{
    unsigned h = 0;
    for (unsigned long i = 0; i < n; i++)
        h = h * 31 + p[i];
    return h;
}

static void spread_bytes(const unsigned char *s, unsigned long n, unsigned char *out)
{
    for (unsigned long i = 0; i < n; i++) {
        out[2 * i] = (unsigned char)(s[i] >> 4);
        out[2 * i + 1] = (unsigned char)(s[i] & 15);
    }
}

static void triples(unsigned short *out, unsigned long from, unsigned long to)
{
    for (unsigned long i = from; i < to; i++) {
        out[3 * i] = (unsigned short)(i * 7);
        out[3 * i + 2] = (unsigned short)(i ^ 0x5a5a);
    }
}

static unsigned long long sum_pairs(const unsigned *a, unsigned long n)
{
    unsigned long long total = 0;
    for (unsigned long i = 0; i < n; i++)
        total += (unsigned long long)a[4 * i] * 3 + a[4 * i + 3];
    return total;
}

static void descending(unsigned long long *out, unsigned long n)
{
    for (unsigned long i = n; i-- > 0;) {
        out[2 * i] = i * 0x100000001ull;
        out[2 * i + 1] = ~(unsigned long long)i;
    }
}

int main(void)
{
    unsigned char source[N];
    for (int i = 0; i < N; i++)
        source[i] = (unsigned char)(i * 37 + 11);
    for (unsigned long n = 0; n <= 2; n++) {
        spread_bytes(source, n, bytes);
        printf("bytes %lu: %u\n", n, checksum(bytes, sizeof(bytes)));
    }
    spread_bytes(source, N, bytes);
    printf("bytes: %u\n", checksum(bytes, sizeof(bytes)));
    triples(halves, 5, N);
    triples(halves, 3, 3);
    unsigned h = 0;
    for (int i = 0; i < 3 * N + 3; i++)
        h = h * 31 + halves[i];
    printf("halves: %u\n", h);
    for (int i = 0; i < 4 * N + 4; i++)
        words[i] = (unsigned)(i * 2654435761u);
    printf("pairs: %llu %llu %llu\n", sum_pairs(words, N), sum_pairs(words, 1), sum_pairs(words, 0));
    descending(wide, N);
    descending(wide, 0);
    unsigned long long folded = 0;
    for (int i = 0; i < 2 * N + 2; i++)
        folded = folded * 1099511628211ull ^ wide[i];
    printf("wide: %llu\n", folded);
    return 0;
}
