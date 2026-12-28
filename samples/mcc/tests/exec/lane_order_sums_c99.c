#include <stdio.h>

/* Dot products and sums of widened lanes, whose lanes meet only each other
 * and a sum of every lane: on little-endian PowerPC their widenings keep
 * no lane order.  Run at counts around the vector steps, with a store of
 * widened lanes and a mix with unwidened ones beside them, which keep it. */

static int dot8(const signed char *a, const signed char *b, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

static int dot16(const short *a, const short *b, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * b[i];
    return s;
}

static unsigned dot_unsigned(const unsigned char *a, const unsigned char *b, int n)
{
    unsigned s = 0;
    for (int i = 0; i < n; i++)
        s += (unsigned)a[i] * b[i];
    return s;
}

static int sum8(const signed char *a, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i];
    return s;
}

static unsigned sum_unsigned(const unsigned char *a, int n)
{
    unsigned s = 0;
    for (int i = 0; i < n; i++)
        s += a[i];
    return s;
}

static int squares(const signed char *a, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += a[i] * a[i];
    return s;
}

static int widened_store(const signed char *a, short *out, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++) {
        out[i] = (short)(a[i] * 3);
        s += a[i];
    }
    return s;
}

static int mixed(const signed char *a, const short *b, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
        s += (a[i] + b[i]) * a[i];
    return s;
}

int main(void)
{
    static signed char a[80], b[80];
    static unsigned char ua[80], ub[80];
    static short ha[80], hb[80], out[80];
    for (int i = 0; i < 80; i++) {
        a[i] = (signed char)(i * 37 - 120);
        b[i] = (signed char)(101 - i * 53);
        ua[i] = (unsigned char)(i * 29 + 200);
        ub[i] = (unsigned char)(255 - i * 7);
        ha[i] = (short)(i * 977 - 30000);
        hb[i] = (short)(20000 - i * 613);
    }
    static const int counts[] = {0, 1, 15, 16, 17, 31, 32, 33, 64, 79};
    unsigned long long check = 0;
    for (unsigned k = 0; k < sizeof(counts) / sizeof(counts[0]); k++) {
        int n = counts[k];
        for (int i = 0; i < 80; i++)
            out[i] = 0;
        int stored = widened_store(a, out, n);
        for (int i = 0; i < 80; i++)
            check = check * 31u + (unsigned short)out[i];
        printf("n=%d dot8=%d dot16=%d dotu=%u sum8=%d sumu=%u sq=%d stored=%d mixed=%d\n", n, dot8(a, b, n), dot16(ha, hb, n), dot_unsigned(ua, ub, n),
               sum8(a, n), sum_unsigned(ua, n), squares(a, n), stored, mixed(a, hb, n));
    }
    printf("check=%llu\n", check);
    return 0;
}
