/* Counted loops that also leave on a test of their body (counted loops
 * with breaks): a counter stepped down to zero or up to zero, read at the
 * break, read in the body, or read nowhere else; narrow counters that wrap
 * from zero; the counter's test leaving the loop, going back, or staying
 * in the loop on both sides; a path back to the loop's top that skips the
 * counter's step (`continue`).  Targets
 * with a decrement-and-branch counter may count these loops in it. */
#include <stddef.h>
#include <stdio.h>

static unsigned char text[600];

static size_t left_at(const unsigned char *p, size_t n, unsigned char key)
{
    do {
        if (*p == key)
            return n;
        p++;
    } while (--n);
    return 0;
}

static unsigned hash_until(const unsigned char *p, size_t n, unsigned char key)
{
    unsigned h = 0;
    while (n != 0) {
        if (*p == key)
            return h ^ 0x80000000u;
        h = h * 31 + *p++;
        n--;
    }
    return h;
}

static unsigned weigh(const unsigned char *p, size_t n)
{
    unsigned h = 0;
    do {
        h += (unsigned)n * *p;
        if (h > 4000000000u)
            break;
        p++;
    } while (--n);
    return h;
}

static int narrow_steps(unsigned char n, unsigned char key)
{
    int steps = 0;
    const unsigned char *p = text;
    do {
        if (*p++ == key)
            return steps * 1000 + n;
        steps++;
    } while (--n);
    return steps;
}

static int short_steps(unsigned short n, unsigned char key)
{
    int steps = 0;
    const unsigned char *p = text;
    do {
        if (p[steps % 512] == key)
            return -n;
        steps++;
    } while (--n);
    return steps;
}

static long up_to_zero(const unsigned char *p, long n, unsigned char key)
{
    for (long i = -n; i != 0; i++) {
        if (p[i + n] == key)
            return i;
    }
    return 1;
}

static unsigned two_breaks(const unsigned char *p, size_t n)
{
    unsigned h = 7;
    for (; n != 0; n--, p++) {
        unsigned c = *p;
        if (c - '0' < 10)
            return h * 10 + (unsigned)n;
        if ((c | 32) - 'a' < 26)
            return h * 31 + c;
        h = h * 5 + 3;
    }
    return h ^ 1;
}

/* Each 7 goes back to the top without counting (n counts the others). */
static unsigned skip_sevens(const unsigned char *p, size_t n)
{
    const unsigned char *start = p;
    unsigned s = 0;
    for (;;) {
        unsigned c = *p++;
        unsigned m = c;
        m = ((m << 1) * s) ^ m;
        m = ((m << 2) * s) ^ m;
        m = ((m << 3) * s) ^ m;
        m = ((m << 4) * s) ^ m;
        m = ((m << 5) * s) ^ m;
        m = ((m << 6) * s) ^ m;
        if (c == 7) {
            s ^= 1;
            continue;
        }
        s += m;
        if (--n == 0)
            return s ^ (unsigned)(p - start);
    }
}

/* A narrow counter whose own test stays in the loop on both sides: the
 * loop runs on past j's zeros, which come every 256 or 65536 steps; each
 * zero records where it came. */
static long zeros[64];

static int byte_wraps(const unsigned char *p, unsigned char key)
{
    int hits = 0;
    unsigned char j = 3;
    long i = 0;
    while (p[i] != key) {
        j--;
        if (j == 0)
            zeros[hits++ & 63] = i;
        i++;
    }
    return hits * 10000 + (int)zeros[1];
}

static int byte_wraps_up(const unsigned char *p, size_t n)
{
    int hits = 0;
    unsigned char j = 250;
    for (size_t i = 0; i < n; i++) {
        j++;
        if (j == 0)
            zeros[hits++ & 63] = (long)i + p[i];
    }
    return hits * 10000 + (int)zeros[2];
}

static long short_wraps(long n)
{
    int hits = 0;
    unsigned short j = 5;
    for (long i = 0; i < n; i++) {
        j--;
        if (j == 0)
            zeros[hits++ & 63] = i;
    }
    return hits * 1000000L + zeros[1];
}

int main(void)
{
    for (int i = 0; i < 600; i++)
        text[i] = (unsigned char)((i * 37 + 11) % 251);
    text[400] = 0;
    printf("%zu %zu %zu\n", left_at(text, 600, 0), left_at(text, 10, 0), left_at(text, 1, text[0]));
    printf("%u %u\n", hash_until(text, 600, 0), hash_until(text, 300, 0));
    printf("%u %u\n", weigh(text, 600), weigh(text, 3));
    printf("%d %d %d\n", narrow_steps(0, 0), narrow_steps(5, 0), narrow_steps(0, 255));
    printf("%d %d\n", short_steps(0, 255), short_steps(700, text[600 % 512]));
    printf("%ld %ld\n", up_to_zero(text, 600, 0), up_to_zero(text, 100, 0));
    static const unsigned char mixed[] = "  .,;:!?--==a1";
    printf("%u %u %u\n", two_breaks(mixed, 14), two_breaks(mixed, 12), two_breaks(mixed + 13, 1));
    static unsigned char ring[2000];
    for (int i = 0; i < 2000; i++)
        ring[i] = (unsigned char)(i % 199 + 1);
    ring[1999] = 0;
    /* One call a statement: they share `zeros`, and the order of a call's
     * arguments is unspecified. */
    int wrapped = byte_wraps(ring, 0);
    int wrapped_at = byte_wraps(ring, ring[600]);
    printf("%d %d %d\n", wrapped, wrapped_at, byte_wraps_up(ring, 2000));
    long long_wraps = short_wraps(200000);
    printf("%ld %ld\n", long_wraps, short_wraps(4));
    static unsigned char sevens[600];
    for (int i = 0; i < 600; i++)
        sevens[i] = i % 5 == 2 || i % 11 == 0 ? 7 : (unsigned char)(i * 13 + 1);
    printf("%u %u %u\n", skip_sevens(sevens, 300), skip_sevens(sevens, 1), skip_sevens(sevens + 2, 1));
    return 0;
}
