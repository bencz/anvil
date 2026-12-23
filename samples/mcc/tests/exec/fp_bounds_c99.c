#include <stdio.h>
#include <string.h>

/* Selects bounding a value by a constant, in every arm order and
 * predicate, on NaN, infinities, zeros of both signs and the bound
 * itself: each result's bits must match. */
static double max_gt(double x) { return x > 2.5 ? x : 2.5; }
static double max_ge(double x) { return x >= 2.5 ? x : 2.5; }
static double min_lt(double x) { return x < -1.5 ? x : -1.5; }
static double min_le(double x) { return x <= -1.5 ? x : -1.5; }
static double min_swapped(double x) { return x > 2.5 ? 2.5 : x; }
static double max_swapped(double x) { return 2.5 > x ? 2.5 : x; }
static double not_le(double x) { return !(x <= 2.5) ? x : 2.5; }
static double not_ge(double x) { return !(x >= -1.5) ? x : -1.5; }
static double zero_bound(double x) { return x > 0.0 ? x : 0.0; }
static double neg_zero_bound(double x) { return x < -0.0 ? x : -0.0; }
static float max_float(float x) { return x > 0.75f ? x : 0.75f; }
static float min_float(float x) { return x < 0.75f ? x : 0.75f; }
/* A NaN constant bound (its sign the compilers may set apart): x > NaN
 * never holds, so the first is NaN and the second x. */
static const double nan_bound = 0.0 / 0.0;
static double nan_max(double x) { return x > nan_bound ? x : nan_bound; }
static double nan_min(double x) { return x > nan_bound ? nan_bound : x; }

static unsigned long long bits(double d)
{
    unsigned long long u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static unsigned fbits(float f)
{
    unsigned u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

int main(void)
{
    volatile double zero = 0.0;
    double nan = zero / zero, inf = 1.0 / zero;
    double values[] = {nan, -nan, inf, -inf, 0.0, -0.0, 2.5, -1.5, 3.0, -7.25, 1e-310, -1e-310, 2.4999999999999996};
    unsigned long long sum = 0;
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        double x = values[i];
        printf("%2u %016llx %016llx %016llx %016llx %016llx %016llx\n", i, bits(max_gt(x)), bits(max_ge(x)), bits(min_lt(x)), bits(min_le(x)),
               bits(min_swapped(x)), bits(max_swapped(x)));
        printf("   %016llx %016llx %016llx %016llx %08x %08x\n", bits(not_le(x)), bits(not_ge(x)), bits(zero_bound(x)), bits(neg_zero_bound(x)),
               fbits(max_float((float)x)), fbits(min_float((float)x)));
        double nan_bounded = nan_max(x);
        printf("   %d %016llx\n", nan_bounded != nan_bounded, bits(nan_min(x)));
    }
    /* The same bounds inside a loop, where the constant stays in a register. */
    for (int k = -40; k < 40; k++) {
        double x = k * 0.125;
        sum = sum * 31 + bits(max_gt(x)) + bits(min_swapped(x)) + bits(not_le(x)) + fbits(min_float((float)x));
    }
    printf("%016llx\n", sum);
    return 0;
}
