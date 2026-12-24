/* Loops that fill or copy memory one element per pass (loop idiom
 * recognition): up and down, by index and by pointer, with empty and
 * negative ranges, inclusive bounds, the variable's value after the loop,
 * copies between arrays, moves within one array both ways, the repeated
 * patterns that must stay loops, and volatile and overlapping copies. */
#include <stdio.h>
#include <string.h>

static int words[64], others[64];
static unsigned char bytes[256];
static double reals[32];
static short halves[40];

static unsigned checksum(const void *data, size_t size)
{
    const unsigned char *at = data;
    unsigned sum = 0;
    for (size_t i = 0; i < size; i++)
        sum = sum * 31 + at[i];
    return sum;
}

static void pattern(void)
{
    for (int i = 0; i < 64; i++) {
        words[i] = i * 3 + 1;
        others[i] = -i * 5;
    }
    for (int i = 0; i < 256; i++)
        bytes[i] = (unsigned char)(i * 11);
    for (int i = 0; i < 32; i++)
        reals[i] = i + 0.5;
    for (int i = 0; i < 40; i++)
        halves[i] = (short)(i * 100);
}

static int fill_words(int *a, int from, int to, int value)
{
    int i;
    for (i = from; i < to; i++)
        a[i] = value;
    return i;
}

static unsigned fill_bytes(unsigned char *p, unsigned from, unsigned to, unsigned char c)
{
    unsigned i;
    for (i = from; i < to; i++)
        p[i] = c;
    return i;
}

static int fill_down(int *a, int n)
{
    int i;
    for (i = n - 1; i >= 0; i--)
        a[i] = 0;
    return i;
}

static void fill_through(short *h)
{
    for (int i = 3; i <= 17; i++)
        h[i] = -1;
}

static char *fill_pointer(char *p, char *e)
{
    while (p != e)
        *p++ = 0x5a;
    return p;
}

static int *fill_pointer_below(int *p, int *e)
{
    for (; p < e; p++)
        *p = 0;
    return p;
}

static void fill_reals(double *d, int n, double value)
{
    for (int i = 0; i < n; i++)
        d[i] = value;
}

static size_t count_down(unsigned char *p, size_t n)
{
    while (n--)
        p[n] = 0xee;
    return n;
}

static void copy_arrays(int n)
{
    for (int i = 0; i < n; i++)
        words[i] = others[i];
}

static void shift_left(int *a, int n)
{
    for (int i = 0; i < n; i++)
        a[i] = a[i + 1];
}

static void shift_right(int *a, int n)
{
    for (int i = n - 1; i >= 0; i--)
        a[i + 1] = a[i];
}

static void repeat_forward(int *a, int n)
{
    for (int i = 0; i < n; i++)
        a[i + 1] = a[i];
}

static void repeat_backward(int *a, int n)
{
    for (int i = n; i > 0; i--)
        a[i - 1] = a[i];
}

static void copy_pointers(char *d, const char *s, size_t n)
{
    while (n--)
        *d++ = *s++;
}

static void copy_volatile(volatile int *d, const int *s, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = s[i];
}

/* Pointers stepping down: a fill of a constant count before the end, and a copy from both ends. */
static int *fill_before(int *end)
{
    for (int i = 0; i < 16; i++)
        *--end = 0x5a5a5a5a;
    return end;
}

static void copy_backward(char *d, const char *s, size_t n)
{
    d += n;
    s += n;
    while (n--)
        *--d = *--s;
}

static void two_fills(int n)
{
    for (int i = 0; i < n; i++) {
        words[i] = 0;
        others[i] = -1;
    }
}

int main(void)
{
    pattern();
    printf("fill %d", fill_words(words, 4, 20, 0));
    printf(" %d", fill_words(words, 30, 30, 7));
    printf(" %d", fill_words(words, 40, 35, 0));
    printf(" %d", fill_words(words, 50, 60, -1));
    int filled = fill_words(words, 21, 24, 0x01010101);
    printf(" %d %u\n", filled, checksum(words, sizeof words));

    pattern();
    printf("bytes %u", fill_bytes(bytes, 3, 200, 0x77));
    printf(" %u", fill_bytes(bytes, 9, 2, 0x11));
    printf(" %u\n", checksum(bytes, sizeof bytes));

    pattern();
    printf("down %d", fill_down(words, 17));
    printf(" %d", fill_down(words + 30, 0));
    printf(" %d %u\n", fill_down(words + 40, -3), checksum(words, sizeof words));

    pattern();
    fill_through(halves);
    printf("through %u\n", checksum(halves, sizeof halves));

    pattern();
    char *end = fill_pointer((char *)bytes + 10, (char *)bytes + 90);
    printf("pointer %d", (int)(end - (char *)bytes));
    printf(" %d", (int)(fill_pointer((char *)bytes, (char *)bytes) - (char *)bytes));
    int *last = fill_pointer_below(words + 5, words + 25);
    printf(" %d", (int)(last - words));
    printf(" %d %u\n", (int)(fill_pointer_below(words + 30, words + 10) - words), checksum(words, sizeof words) ^ checksum(bytes, sizeof bytes));

    pattern();
    fill_reals(reals, 20, 0.0);
    fill_reals(reals + 22, 5, -0.0);
    printf("reals %u\n", checksum(reals, sizeof reals));

    pattern();
    printf("count %zu", count_down(bytes + 100, 50));
    printf(" %zu %u\n", count_down(bytes, 0), checksum(bytes, sizeof bytes));

    pattern();
    copy_arrays(50);
    printf("copy %u", checksum(words, sizeof words));
    copy_arrays(0);
    copy_arrays(-4);
    printf(" %u\n", checksum(words, sizeof words));

    pattern();
    shift_left(words, 40);
    printf("left %u", checksum(words, sizeof words));
    pattern();
    shift_right(words, 40);
    printf(" right %u", checksum(words, sizeof words));
    pattern();
    repeat_forward(words + 2, 30);
    printf(" forward %u", checksum(words, sizeof words));
    pattern();
    repeat_backward(words + 2, 30);
    printf(" backward %u\n", checksum(words, sizeof words));

    pattern();
    copy_pointers((char *)bytes + 1, (char *)bytes, 100);
    printf("pointers %u", checksum(bytes, sizeof bytes));
    pattern();
    copy_pointers((char *)bytes, (char *)bytes + 3, 100);
    printf(" %u", checksum(bytes, sizeof bytes));
    pattern();
    copy_pointers((char *)bytes + 128, (char *)bytes, 100);
    printf(" %u\n", checksum(bytes, sizeof bytes));

    pattern();
    copy_volatile(words, others, 33);
    two_fills(20);
    printf("volatile %u %u\n", checksum(words, sizeof words), checksum(others, sizeof others));

    pattern();
    printf("before %d", (int)(fill_before(words + 40) - words));
    copy_backward((char *)bytes + 7, (const char *)bytes + 150, 61);
    copy_backward((char *)bytes, (const char *)bytes, 0);
    printf(" %u %u\n", checksum(words, sizeof words), checksum(bytes, sizeof bytes));
    return 0;
}
