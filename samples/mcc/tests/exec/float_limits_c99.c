/* Test: <float.h> and <math.h> state the target's floating format, here
 * IEEE 754 as clang's headers do: the limits (not DECIMAL_DIG, which
 * follows long double), FLT_EVAL_METHOD 0 with
 * float_t and double_t, and HUGE_VAL, HUGE_VALF and INFINITY the positive
 * infinities, in a static initializer and in code alike. */
#include <float.h>
#include <math.h>
#include <stdio.h>

static const double huge_data = HUGE_VAL;
static const float hugef_data = HUGE_VALF;
static const float infinity_data = INFINITY;
static const double limits[] = {DBL_MAX, DBL_MIN, DBL_EPSILON, FLT_MAX, FLT_MIN, FLT_EPSILON};

static int is_positive_infinity(double value)
{
    return value > DBL_MAX;
}

int main(void)
{
    volatile double huge_code = HUGE_VAL;
    volatile float infinity_code = INFINITY;
    int i;
    printf("radix %d rounds %d eval %d\n", FLT_RADIX, FLT_ROUNDS, FLT_EVAL_METHOD);
    printf("mant %d %d dig %d %d\n", FLT_MANT_DIG, DBL_MANT_DIG, FLT_DIG, DBL_DIG);
    printf("exp %d %d %d %d\n", FLT_MIN_EXP, FLT_MAX_EXP, DBL_MIN_EXP, DBL_MAX_EXP);
    printf("10exp %d %d %d %d\n", FLT_MIN_10_EXP, FLT_MAX_10_EXP, DBL_MIN_10_EXP, DBL_MAX_10_EXP);
    for (i = 0; i < (int)(sizeof(limits) / sizeof(limits[0])); i++)
        printf("limit %d %.17g\n", i, limits[i]);
    printf("float_t %d double_t %d\n", (int)sizeof(float_t), (int)sizeof(double_t));
    printf("huge %d %d %d\n", is_positive_infinity(huge_data), is_positive_infinity(hugef_data), is_positive_infinity(infinity_data));
    printf("code %d %d\n", is_positive_infinity(huge_code), is_positive_infinity(infinity_code));
    return 0;
}
