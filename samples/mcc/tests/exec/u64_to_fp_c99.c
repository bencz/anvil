/* unsigned long long to double and float, values with the top bit set
 * among them: a conversion that halves the value keeps its low bit for
 * the rounding and nothing of its upper bits. */
#include <stdio.h>

static volatile unsigned long long values[] = {
    0ULL,
    1ULL,
    0x7FFFFFFFFFFFFFFFULL,
    0x8000000000000000ULL,
    0x8000000000000001ULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFF000000000001ULL,
    0x9234567890ABCDEFULL,
    0xC000000000000401ULL,
    0x8000000000000C01ULL,
    0xA5A5A5A5A5A5A5A5ULL,
    0x00000000FFFFFFFFULL,
    0x0020000000000001ULL,
};

int main(void)
{
    unsigned long long check = 0;
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        unsigned long long v = values[i];
        double d = (double)v;
        float f = (float)v;
        printf("%016llx %.17g %.9g\n", v, d, (double)f);
        check = check * 31 + (unsigned long long)(d / 4096.0) + (unsigned long long)(f / 4096.0f);
    }
    printf("%llu\n", check);
    return 0;
}
