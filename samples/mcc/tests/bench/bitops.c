/* Bit counts and byte swaps, written both ways C programs write them:
 * the builtins (a bitset scan by trailing zeros, population and leading
 * zeros) and the portable idioms (the SWAR population count, a byte swap
 * by shifts and masks of big-endian records, a loop clearing the lowest
 * set bit). */
#include <stdio.h>

#define N 4096
static unsigned long long words[N];
static unsigned records[N];

static unsigned swar_count(unsigned long long x)
{
    x = x - ((x >> 1) & 0x5555555555555555ull);
    x = (x & 0x3333333333333333ull) + ((x >> 2) & 0x3333333333333333ull);
    x = (x + (x >> 4)) & 0x0f0f0f0f0f0f0f0full;
    return (unsigned)((x * 0x0101010101010101ull) >> 56);
}

static unsigned from_big_endian(unsigned x)
{
    return (x >> 24) | ((x >> 8) & 0xff00u) | ((x << 8) & 0xff0000u) | (x << 24);
}

static unsigned kernighan(unsigned x)
{
    unsigned n = 0;
    for (; x; x &= x - 1)
        n++;
    return n;
}

static unsigned long long scan(const unsigned long long *w, int n)
{
    unsigned long long sum = 0;
    for (int i = 0; i < n; i++) {
        unsigned long long x = w[i];
        sum += (unsigned long long)__builtin_popcountll(x) << 8;
        sum += (unsigned long long)(x ? __builtin_clzll(x) : 64) << 16;
        for (; x; x &= x - 1)
            sum += (unsigned)__builtin_ctzll(x);
    }
    return sum;
}

static unsigned long long portable(const unsigned long long *w, const unsigned *r, int n)
{
    unsigned long long sum = 0;
    for (int i = 0; i < n; i++)
        sum += swar_count(w[i]) + from_big_endian(r[i]) + kernighan(r[i] & 0xffffu);
    return sum;
}

int main(void)
{
    unsigned long long state = 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < N; i++) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        unsigned long long r = state ^ (state >> 29);
        words[i] = i % 3 == 0 ? r & (r >> 17) & (r >> 31) : i % 3 == 1 ? r : r | (r << 7);
        records[i] = (unsigned)(r >> 32);
    }
    words[0] = 0;
    unsigned long long total = 0;
    for (int rep = 0; rep < 3000; rep++)
        total += scan(words, N) + portable(words, records, N - rep % 7);
    printf("bitops %llu\n", total);
    return 0;
}
