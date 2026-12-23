#include <stdio.h>

/* Range tests written as chains of branches, merged into one compare,
 * and branches decided by the range an earlier test leaves. */

static int is_alpha(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int classify(int c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
        return 1;
    if (c >= '0' && c <= '9')
        return 2;
    return 0;
}

static int outside(int c)
{
    if (c < '0' || c > '9')
        return -1;
    return c - '0';
}

static unsigned outside_unsigned(unsigned x)
{
    if (x < 1000u || x > 4000000000u)
        return 7;
    return x / 3;
}

static int count_numerals(const char *s)
{
    int n = 0;
    for (; *s; s++)
        if (*s >= '0' && *s <= '9')
            n++;
    return n;
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))
        return (c | 32) - 'a' + 10;
    return -1;
}

static long long wide_alpha(long long c)
{
    return (c >= 0x100000061LL && c <= 0x10000007aLL) || (c >= 0x100000041LL && c <= 0x10000005aLL);
}

static int unrelated(int i, int n)
{
    int hits = 0;
    for (; i < n && i < 100; i++)
        hits += i & 3;
    return hits;
}

static volatile int sink;

static void mark(int v)
{
    sink += v;
}

static int decided(int x)
{
    if (x > 10)
        mark(1);
    else
        mark(2);
    if (x > 5)
        mark(4);
    return sink;
}

static int decided_unsigned(unsigned char c)
{
    unsigned x = c;
    if (x < 16)
        mark(8);
    else
        mark(16);
    if (x <= 255)
        mark(32);
    return sink;
}

static int sequence(int x)
{
    int k = 0;
    if (x > 0) mark(1); else mark(-1);
    if (x > 1) mark(2); else mark(-2);
    if (x > 2) mark(3); else mark(-3);
    if (x > 3) mark(4); else mark(-4);
    if (x > 4) mark(5); else mark(-5);
    if (x > 5) k = 6; else mark(-6);
    if (x > 6) mark(k + 7); else mark(-7);
    return sink;
}

static int case_decided(int v)
{
    switch (v) {
    case 3:
        break;
    case 40:
    default:
        mark(100);
        break;
    }
    if (v > 10)
        mark(v);
    return sink;
}

static int phi_decided(int x)
{
    int p = x;
    if (x > 0) {
        mark(1);
        p = 11;
    }
    if (p > 5)
        mark(p);
    return sink;
}

/* Character classes of bytes the hash reads extended too: the class
 * tests offset that extension. */
static unsigned classes_hash(const unsigned char *s, int n)
{
    unsigned h = 0;
    for (int i = 0; i < n; i++) {
        unsigned c = s[i];
        unsigned k = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? 1 : c >= '0' && c <= '9' ? 2 : 3;
        h = h * 31 + k + (c & 0xf0);
    }
    return h;
}

/* A loop whose header tests what one entry already decided, entered from
 * two places: the decided entry keeps the loop one entry. */
static int two_entries(int x, int start)
{
    int total = 0;
    int i = start;
    if (x > 10)
        total += x;
    else
        i += 3;
    while (x > 5 && i < 40) {
        total += i;
        i += 7;
    }
    return total;
}

/* n - n % 8 and its forms: x - (x & c) for several masks and widths. */
static long long whole_steps(int n, unsigned u, long long w)
{
    int a = n - (n & 7);
    unsigned b = u - (u & 0xf0u);
    long long c = w - (w & 3);
    int d = n - (5 & n);
    return (long long)a * 3 + (long long)b * 5 + c * 7 + d;
}

int main(void)
{
    unsigned long long sum = 0;
    for (int c = -300; c < 300; c++) {
        sum = sum * 31 + is_alpha(c);
        sum = sum * 31 + classify(c);
        sum = sum * 31 + outside(c);
        sum = sum * 31 + hex_value(c);
        sum = sum * 31 + decided(c);
        sum = sum * 31 + sequence(c % 10);
        sum = sum * 31 + case_decided(c / 4);
        sum = sum * 31 + phi_decided(c);
    }
    unsigned probes[] = {0u, 999u, 1000u, 1001u, 123456u, 4000000000u, 4000000001u, 0xffffffffu};
    for (unsigned i = 0; i < sizeof(probes) / sizeof(probes[0]); i++)
        sum = sum * 31 + outside_unsigned(probes[i]);
    for (int c = 0; c < 256; c++)
        sum = sum * 31 + decided_unsigned((unsigned char)c);
    long long wide[] = {0x100000061LL, 0x10000007aLL, 0x10000007bLL, 0x100000041LL, 0x10000005aLL, 0x10000005bLL, 0x61LL, 0x41LL, 0x100000060LL};
    for (unsigned i = 0; i < sizeof(wide) / sizeof(wide[0]); i++)
        sum = sum * 31 + wide_alpha(wide[i]);
    sum = sum * 31 + count_numerals("a1b22c333 9x0 -- 12345678");
    sum = sum * 31 + unrelated(-5, 50) + unrelated(3, 500) + unrelated(200, 10);
    static const unsigned char text[] = "int x1 = (Alpha + beta_7) * 42; { y = z / 3; }\n\tif (k != 0) Run(q);\n\xe9\xff";
    sum = sum * 31 + classes_hash(text, (int)sizeof(text) - 1);
    for (int x = -2; x < 16; x++)
        for (int start = -5; start < 12; start += 4)
            sum = sum * 31 + (unsigned)two_entries(x, start);
    int ns[] = {0, 1, 7, 8, 9, -1, -7, -8, -9, 2147483647, -2147483647 - 1};
    for (unsigned i = 0; i < sizeof(ns) / sizeof(ns[0]); i++)
        sum = sum * 31 + (unsigned long long)whole_steps(ns[i], (unsigned)ns[i] * 2654435761u, (long long)ns[i] * 1000003LL);
    printf("%llu\n", sum);
    return 0;
}
