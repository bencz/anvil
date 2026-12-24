#include <stddef.h>
#include <stdio.h>

/* size_t indexes counting down that only address memory: on targets whose
 * accesses advance their own base, loop strength reduction turns the
 * unrolled copies' addresses into one stream stepping down, whose step and
 * offsets are negative. */

static unsigned long long fold_before(const unsigned char *p, size_t n)
{
    unsigned long long s = 0;
    for (size_t i = n; i > 0; i--)
        s = s * 3 + p[i - 1];
    return s;
}

static unsigned long long fold_at(const unsigned char *p, size_t n)
{
    unsigned long long s = 0;
    for (size_t i = n; i != 0; i--)
        s = s * 3 + p[i];
    return s;
}

static unsigned sum_words_down(const unsigned *p, size_t n)
{
    unsigned s = 0;
    for (size_t i = n; i > 0; i--)
        s = s * 31 + p[i - 1];
    return s;
}

static void copy_backwards(unsigned short *d, const unsigned short *s, size_t n)
{
    for (size_t i = n; i != 0; i--)
        d[i - 1] = (unsigned short)(s[i - 1] + 1);
}

int main(void)
{
    unsigned char bytes[80];
    unsigned words[80];
    unsigned short halves[80], copied[80];
    for (int i = 0; i < 80; i++) {
        bytes[i] = (unsigned char)(i * 29 + 5);
        words[i] = (unsigned)i * 2246822519u;
        halves[i] = (unsigned short)(i * 977);
    }
    unsigned long long check = 0;
    for (size_t n = 0; n < 40; n++) {
        check = check * 1000003u + fold_before(bytes, n);
        check = check * 1000003u + fold_at(bytes, n);
        check = check * 1000003u + sum_words_down(words, n);
        for (int i = 0; i < 80; i++)
            copied[i] = 0;
        copy_backwards(copied, halves, n);
        for (int i = 0; i < 80; i++)
            check = check * 31u + copied[i];
    }
    printf("before=%llu at=%llu words=%u\n", fold_before(bytes, 79), fold_at(bytes, 79), sum_words_down(words, 80));
    printf("check=%llu\n", check);
    return 0;
}
