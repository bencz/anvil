#include <stdio.h>
#include <string.h>

/* FP selects between two variables, each a bound (maximum or minimum) or
 * a mask choosing between other values, in every predicate and arm order,
 * on NaN, infinities, zeros of both signs and equal values: each result's
 * bits are folded per shape. */
#define SHAPES(T, P)                                                                    \
    static T P##max_gt(T a, T b) { return a > b ? a : b; }                             \
    static T P##max_ge(T a, T b) { return a >= b ? a : b; }                            \
    static T P##min_lt(T a, T b) { return a < b ? a : b; }                             \
    static T P##min_le(T a, T b) { return a <= b ? a : b; }                            \
    static T P##min_gt(T a, T b) { return a > b ? b : a; }                             \
    static T P##max_lt(T a, T b) { return a < b ? b : a; }                             \
    static T P##not_le(T a, T b) { return !(a <= b) ? a : b; }                         \
    static T P##not_ge(T a, T b) { return !(a >= b) ? a : b; }                         \
    static T P##not_lt(T a, T b) { return !(a < b) ? a : b; }                          \
    static T P##not_gt(T a, T b) { return !(a > b) ? a : b; }                          \
    static T P##not_lt_swapped(T a, T b) { return !(a < b) ? b : a; }                  \
    static T P##not_gt_swapped(T a, T b) { return !(a > b) ? b : a; }                  \
    static T P##zero_max(T a, T b) { (void)b; return a > 0 ? a : 0; }                  \
    static T P##zero_min(T a, T b) { (void)b; return a < 0 ? a : 0; }                  \
    static T P##bound_ge(T a, T b) { (void)b; return a >= 2.5 ? a : 2.5; }              \
    static T P##bound_not_le(T a, T b) { (void)b; return !(a <= 2.5) ? a : 2.5; }       \
    static T P##bound_gt_min(T a, T b) { (void)b; return a > -1.5 ? -1.5 : a; }         \
    static T P##bound_not_ge_min(T a, T b) { (void)b; return !(a >= -1.5) ? a : -1.5; } \
    static T P##pick_gt(T a, T b, T c, T d) { return a > b ? c : d; }                  \
    static T P##pick_ge(T a, T b, T c, T d) { return a >= b ? c : d; }                 \
    static T P##pick_eq(T a, T b, T c, T d) { return a == b ? c : d; }                 \
    static T P##pick_ne(T a, T b, T c, T d) { return a != b ? c : d; }                 \
    static T P##pick_not_lt(T a, T b, T c, T d) { return !(a < b) ? c : d; }           \
    static T P##pick_self(T a, T b, T c, T d) { (void)b; (void)d; return a == a ? c : a; } \
    static T P##pick_shifted(T a, T b, T c, T d) { (void)c; (void)d; return a > b ? b - a : a; } \
    static T P##pick_twice(T a, T b, T c, T d) { int k = a == b; return (k ? c : d) - (k ? a : c); } \
    static T P##pick_unequal(T a, T b, T c, T d) { int k = a != b; return (k ? c : d) * (k ? d : b); } \
    static T P##pick_pressure(T a, T b, T c, T d)                                       \
    {                                                                                   \
        T x = a * b, y = c - d, e = a + c, f = b + d, g = a - d, h = c * d, k = a * c, m = b * d; \
        T s = x > y ? e : f;                                                            \
        return s + e + f + g + h + k + m;                                               \
    }

SHAPES(double, d_)
SHAPES(float, f_)

typedef double (*two_d)(double, double);
typedef float (*two_f)(float, float);
typedef double (*four_d)(double, double, double, double);
typedef float (*four_f)(float, float, float, float);

static unsigned long long fold;

static void mix(unsigned long long bits)
{
    fold = fold * 1000003u + bits;
}

static void mix_d(double d)
{
    unsigned long long u;
    memcpy(&u, &d, sizeof(u));
    mix(u);
}

static void mix_f(float f)
{
    unsigned u;
    memcpy(&u, &f, sizeof(u));
    mix(u);
}

int main(void)
{
    volatile double zero = 0.0;
    double nan = zero / zero, inf = 1.0 / zero;
    double values[] = {nan, inf, -inf, 0.0, -0.0, 2.5, -1.5, 2.5, 1e-310, -7.25};
    size_t count = sizeof(values) / sizeof(values[0]);
    static const struct { const char *name; two_d d; two_f f; } twos[] = {
        {"max_gt", d_max_gt, f_max_gt}, {"max_ge", d_max_ge, f_max_ge}, {"min_lt", d_min_lt, f_min_lt}, {"min_le", d_min_le, f_min_le},
        {"min_gt", d_min_gt, f_min_gt}, {"max_lt", d_max_lt, f_max_lt}, {"not_le", d_not_le, f_not_le}, {"not_ge", d_not_ge, f_not_ge},
        {"not_lt", d_not_lt, f_not_lt}, {"not_gt", d_not_gt, f_not_gt}, {"not_lt_swapped", d_not_lt_swapped, f_not_lt_swapped},
        {"not_gt_swapped", d_not_gt_swapped, f_not_gt_swapped}, {"zero_max", d_zero_max, f_zero_max}, {"zero_min", d_zero_min, f_zero_min},
        {"bound_ge", d_bound_ge, f_bound_ge}, {"bound_not_le", d_bound_not_le, f_bound_not_le}, {"bound_gt_min", d_bound_gt_min, f_bound_gt_min},
        {"bound_not_ge_min", d_bound_not_ge_min, f_bound_not_ge_min},
    };
    static const struct { const char *name; four_d d; four_f f; } fours[] = {
        {"pick_gt", d_pick_gt, f_pick_gt}, {"pick_ge", d_pick_ge, f_pick_ge}, {"pick_eq", d_pick_eq, f_pick_eq}, {"pick_ne", d_pick_ne, f_pick_ne},
        {"pick_not_lt", d_pick_not_lt, f_pick_not_lt}, {"pick_self", d_pick_self, f_pick_self}, {"pick_shifted", d_pick_shifted, f_pick_shifted},
        {"pick_twice", d_pick_twice, f_pick_twice}, {"pick_unequal", d_pick_unequal, f_pick_unequal},
        {"pick_pressure", d_pick_pressure, f_pick_pressure},
    };
    for (size_t s = 0; s < sizeof(twos) / sizeof(twos[0]); s++) {
        fold = 0;
        for (size_t i = 0; i < count; i++) {
            for (size_t j = 0; j < count; j++) {
                mix_d(twos[s].d(values[i], values[j]));
                mix_f(twos[s].f((float)values[i], (float)values[j]));
            }
        }
        printf("%-16s %016llx\n", twos[s].name, fold);
    }
    for (size_t s = 0; s < sizeof(fours) / sizeof(fours[0]); s++) {
        fold = 0;
        for (size_t i = 0; i < count; i++) {
            for (size_t j = 0; j < count; j++) {
                mix_d(fours[s].d(values[i], values[j], 3.0 + (double)i, -(double)j));
                mix_f(fours[s].f((float)values[i], (float)values[j], 3.0f + (float)i, -(float)j));
            }
        }
        printf("%-16s %016llx\n", fours[s].name, fold);
    }
    /* A sum of the positive values, the bound inside a loop. */
    float lanes[64];
    for (int i = 0; i < 64; i++)
        lanes[i] = (float)((i * 37) % 23) - 11.0f;
    float sum = 0;
    for (int i = 0; i < 64; i++)
        sum += lanes[i] > 0 ? lanes[i] : 0;
    printf("relu %.1f\n", (double)sum);
    return 0;
}
