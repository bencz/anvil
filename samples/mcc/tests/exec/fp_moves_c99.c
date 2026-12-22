#include <stdio.h>
#include <string.h>

static double to_double_signed(int x) { return (double)x; }
static double to_double_unsigned(unsigned x) { return (double)x; }
static float to_float_signed(int x) { return (float)x; }
static float to_float_long(long long x) { return (float)x; }
static double to_double_ulong(unsigned long long x) { return (double)x; }
static double to_double_short(short x) { return (double)x; }
static double to_double_uchar(unsigned char x) { return (double)x; }
static int to_int(double x) { return (int)x; }
static unsigned to_unsigned(double x) { return (unsigned)x; }
static long long to_long(double x) { return (long long)x; }
static unsigned long long to_ulong(float x) { return (unsigned long long)x; }

static double maximum(double a, double b) { return a > b ? a : b; }
static double minimum(double a, double b) { return a < b ? a : b; }
static double maximum_swapped(double a, double b) { return b < a ? a : b; }
static double minimum_swapped(double a, double b) { return a > b ? b : a; }
static double select_ge(double a, double b, double p, double q) { return a >= b ? p : q; }
static double select_le(double a, double b, double p, double q) { return a <= b ? p : q; }
static double select_eq(double a, double b, double p, double q) { return a == b ? p : q; }
static double select_ne(double a, double b, double p, double q) { return a != b ? p : q; }
static double select_not_gt(double a, double b, double p, double q) { return !(a > b) ? p : q; }
static double select_not_lt(double a, double b, double p, double q) { return !(a < b) ? p : q; }
static double select_nonnegative(double a, double p, double q) { return a >= 0.0 ? p : q; }
static double select_negative(double a, double p, double q) { return !(a >= 0.0) ? p : q; }
static float select_float(float a, float p, float q) { return 0.0f <= a ? p : q; }

static int less(int a, int b) { return a < b; }
static int not_equal(long a, long b) { return a != b; }
static int below(unsigned a, unsigned b) { return a < b; }

static int remainder_signed(int a, int b) { return a % b; }
static unsigned remainder_unsigned(unsigned a, unsigned b) { return a % b; }
static long long remainder_long(long long a, long long b) { return a % b; }
static unsigned long long remainder_ulong(unsigned long long a, unsigned long long b) { return a % b; }

static long long add_wide(long long x) { return x + 100000; }
static long long sub_wide(long long x) { return x - 100000; }

static unsigned long long carried(unsigned long long a, unsigned long long b)
{
    unsigned long long sum = a + 100000;
    return b + (sum < a);
}

static long scaled_index(int i) { return (long)i << 3; }
static long long product_index(int i) { return (long long)i * 16; }

static unsigned long long bits_of(double x)
{
    unsigned long long bits;
    memcpy(&bits, &x, sizeof(bits));
    return bits;
}

static unsigned bits_of_float(float x)
{
    unsigned bits;
    memcpy(&bits, &x, sizeof(bits));
    return bits;
}

static double constant(int which)
{
    switch (which) {
    case 0:
        return 0.0;
    case 1:
        return -0.0;
    case 2:
        return 1.5;
    case 3:
        return 0.1;
    case 4:
        return -1e300;
    case 5:
        return 3.0e-310;
    default:
        return 65536.0;
    }
}

static float constant_float(int which)
{
    switch (which) {
    case 0:
        return 0.0f;
    case 1:
        return 1e-40f;
    case 2:
        return 0.1f;
    default:
        return -2.5f;
    }
}

static long long big_constant(int which)
{
    switch (which) {
    case 0:
        return 0x12345678LL;
    case 1:
        return -8589934592LL;
    case 2:
        return 0x123456789abcdefLL;
    default:
        return 4000000000LL;
    }
}

static char buffer[300000];

int main(void)
{
    static const int ints[] = {0, 1, -1, 7, -7, 2147483647, -2147483647 - 1, 123456789};
    static const double doubles[] = {0.0, -0.0, 0.5, -0.5, 1.75, -1.75, 2147483647.0, -2147483648.0, 4294967295.0, 1e15, -1e15, 3.999999};
    volatile double zero = 0.0;
    double infinity = 1.0 / zero, nan = zero / zero;
    double specials[10];
    size_t i, j;

    specials[0] = 0.0;
    specials[1] = -0.0;
    specials[2] = 1.0;
    specials[3] = -1.0;
    specials[4] = 2.5;
    specials[5] = nan;
    specials[6] = -nan;
    specials[7] = infinity;
    specials[8] = -infinity;
    specials[9] = 1e-310;

    for (i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        int x = ints[i];
        printf("int %d: %.17g %.17g %.9g %.9g %.17g %.17g %.17g\n", x, to_double_signed(x), to_double_unsigned((unsigned)x), (double)to_float_signed(x),
               (double)to_float_long((long long)x * 3), to_double_ulong((unsigned long long)x * 5), to_double_short((short)x), to_double_uchar((unsigned char)x));
        printf("  index %ld %lld\n", scaled_index(x), product_index(x));
    }
    for (i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        double x = doubles[i];
        printf("double %.17g: %d %lld %llu\n", x, to_int(x > 2147483647.0 || x < -2147483648.0 ? 0.0 : x), to_long(x),
               to_ulong((float)(x < 0 ? -x : x)));
        if (x >= 0 && x < 4294967296.0)
            printf("  unsigned %u\n", to_unsigned(x));
    }
    for (i = 0; i < sizeof(specials) / sizeof(specials[0]); i++) {
        for (j = 0; j < sizeof(specials) / sizeof(specials[0]); j++) {
            double a = specials[i], b = specials[j];
            printf("%zu %zu: %016llx %016llx %016llx %016llx", i, j, bits_of(maximum(a, b)), bits_of(minimum(a, b)), bits_of(maximum_swapped(a, b)),
                   bits_of(minimum_swapped(a, b)));
            printf(" %g %g %g %g %g %g\n", select_ge(a, b, 1, 2), select_le(a, b, 3, 4), select_eq(a, b, 5, 6), select_ne(a, b, 7, 8),
                   select_not_gt(a, b, 9, 10), select_not_lt(a, b, 11, 12));
        }
        double a = specials[i];
        printf("%zu: %g %g %g\n", i, select_nonnegative(a, 1, 2), select_negative(a, 3, 4), (double)select_float((float)a, 5, 6));
    }
    for (i = 0; i < 8; i++)
        printf("constant %zu: %016llx %08x %lld\n", i, bits_of(constant((int)i)), bits_of_float(constant_float((int)i)), big_constant((int)i));
    for (i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        for (j = 1; j < sizeof(ints) / sizeof(ints[0]); j++) {
            int a = ints[i], b = ints[j];
            if (b == -1)
                continue;
            printf("%d %% %d = %d %u %lld %llu; %d %d %d\n", a, b, remainder_signed(a, b), remainder_unsigned((unsigned)a, (unsigned)b),
                   remainder_long((long long)a * 1000003, b), remainder_ulong((unsigned long long)a * 77, (unsigned long long)(unsigned)b), less(a, b),
                   not_equal(a, b), below((unsigned)a, (unsigned)b));
        }
    }
    {
        static const unsigned long long wide[] = {0, 1, 0xfffe7960ULL, 0xffffffffULL, 0x7fffffffffffffffULL, 0xfffffffffffe7960ULL, 0xffffffffffffffffULL};
        for (i = 0; i < sizeof(wide) / sizeof(wide[0]); i++)
            printf("wide %llu: %lld %lld %llu\n", wide[i], add_wide((long long)(wide[i] >> 1)), sub_wide((long long)(wide[i] >> 1)), carried(wide[i], 5));
    }
    for (i = 0; i < sizeof(buffer); i += 4099)
        buffer[i] = (char)i;
    buffer[250000] = 42;
    printf("far %d %d\n", buffer[250000], buffer[4099 * 7]);
    return 0;
}
