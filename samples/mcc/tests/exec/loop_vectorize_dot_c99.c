#include <stdio.h>

/* Dot products of narrow elements: the vector loop sums the products of
 * extended lanes (sdot/udot/usdot or smull/smlal on ARM64, pmaddwd on x86,
 * vmsum* on PowerPC; bytes widened to halfwords first where the target
 * multiplies no bytes) and must give the scalar loop's sums for every
 * length.  The unsigned sums wrap: the extreme halfwords' products
 * overflow 32 bits, the unsigned words' sums 64 bits (the signed words
 * stay within 24 bits, their sums within 64). */
enum { N = 263 };

static signed char sbytes[N], sbytes2[N];
static unsigned char ubytes[N], ubytes2[N];
static short shalves[N], shalves2[N];
static unsigned short uhalves[N], uhalves2[N];
static int words[N], words2[N];
static unsigned uwords[N], uwords2[N];

static int dot_ss(const signed char *a, const signed char *b, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

static int dot_uu(const unsigned char *a, const unsigned char *b, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

static int dot_us(const unsigned char *a, const signed char *b, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

static int dot_su(const signed char *a, const unsigned char *b, int n)
{
    int s = 7;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

static int squares(const signed char *a, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * a[i];
    return s;
}

static unsigned dot_halves(const short *a, const short *b, int n)
{
    unsigned s = 0;
    for (int i = 0; i < n; i++)
        s += (unsigned)(a[i] * b[i]);
    return s;
}

static unsigned dot_uhalves(const unsigned short *a, const unsigned short *b, int n)
{
    unsigned s = 0;
    for (int i = 0; i < n; i++)
        s += (unsigned)a[i] * b[i];
    return s;
}

static long long dot_halves_long(const short *a, const short *b, int n)
{
    long long s = 0;
    for (int i = 0; i < n; i++)
        s += (long long)a[i] * b[i];
    return s;
}

/* One load read as unsigned and as signed. */
static int dot_both(const signed char *a, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += (unsigned char)a[i] * a[i];
    return s;
}

static long long dot_words_long(const int *a, const int *b, int n)
{
    long long s = 0;
    for (int i = 0; i < n; i++)
        s += (long long)a[i] * b[i];
    return s;
}

static unsigned long long dot_uhalves_long(const unsigned short *a, const unsigned short *b, int n)
{
    unsigned long long s = 0;
    for (int i = 0; i < n; i++)
        s += (unsigned long long)a[i] * b[i];
    return s;
}

static unsigned long long dot_uwords_long(const unsigned *a, const unsigned *b, int n)
{
    unsigned long long s = 0;
    for (int i = 0; i < n; i++)
        s += (unsigned long long)a[i] * b[i];
    return s;
}

int main(void)
{
    unsigned seed = 12345;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        sbytes[i] = (signed char)(seed >> 16);
        sbytes2[i] = (signed char)(seed >> 8);
        ubytes[i] = (unsigned char)(seed >> 20);
        ubytes2[i] = (unsigned char)(seed >> 12);
        shalves[i] = (short)(seed >> 9);
        shalves2[i] = (short)(seed >> 3);
        uhalves[i] = (unsigned short)(seed >> 11);
        uhalves2[i] = (unsigned short)(seed >> 1);
        words[i] = (int)(seed >> 8) - (1 << 23);
        words2[i] = (int)((seed * 2654435761u) >> 8) - (1 << 23);
        uwords[i] = seed ^ 0x9e3779b9u;
        uwords2[i] = seed * 40503u;
    }
    /* The extremes: -128 * -128, 255 * 255, -32768 * -32768. */
    for (int i = 0; i < 40; i += 3) {
        sbytes[i] = sbytes2[i] = -128;
        ubytes[i] = ubytes2[i] = 255;
        shalves[i] = shalves2[i] = -32768;
        uhalves[i] = uhalves2[i] = 65535;
        words[i] = words2[i] = -(1 << 23);
        uwords[i] = uwords2[i] = 4294967295u;
    }
    unsigned long long hash = 0;
    for (int n = 0; n <= N; n++) {
        unsigned long long values[] = {
            (unsigned)dot_ss(sbytes, sbytes2, n), (unsigned)dot_uu(ubytes, ubytes2, n), (unsigned)dot_us(ubytes, sbytes, n),
            (unsigned)dot_su(sbytes2, ubytes2, n), (unsigned)squares(sbytes, n), dot_halves(shalves, shalves2, n),
            dot_uhalves(uhalves, uhalves2, n), (unsigned long long)dot_halves_long(shalves, shalves2, n),
            (unsigned)dot_both(sbytes, n), (unsigned long long)dot_words_long(words, words2, n),
            dot_uhalves_long(uhalves, uhalves2, n), dot_uwords_long(uwords, uwords2, n),
        };
        for (unsigned k = 0; k < sizeof(values) / sizeof(values[0]); k++)
            hash = (hash ^ values[k]) * 1099511628211ULL;
        if (n % 64 == 3)
            printf("%d: %d %d %d %d %d %u %u %lld\n", n, dot_ss(sbytes, sbytes2, n), dot_uu(ubytes, ubytes2, n), dot_us(ubytes, sbytes, n),
                   dot_su(sbytes2, ubytes2, n), squares(sbytes, n), dot_halves(shalves, shalves2, n), dot_uhalves(uhalves, uhalves2, n),
                   dot_halves_long(shalves, shalves2, n));
    }
    printf("%llx\n", hash);
    return 0;
}
