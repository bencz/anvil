/* Integer constant expressions are folded at the width of their type: a
 * signed overflow wraps (with a warning) in every context that needs a
 * constant, the parser's (enumerators, array bounds, member bounds) and
 * the semantic pass's (initializers, case labels) and static floating
 * initializers; unsigned operands convert the other side before a
 * comparison, and unary operators and conditionals convert their operands
 * to their own type. */
#include <stdio.h>

enum {
    WRAPPED = (int)2147483647 - (int)-1,
    QUOTIENT = (-2147483647 - 1) / -1,
    REMAINDER = (-2147483647 - 1) % -1,
    NEGATED = -(-2147483647 - 1),
    SIGN = 1 << 31,
    LOST = 3 << 31,
    SQUARE = 65536 * 65536,
    UNSIGNED_LESS = -1 < 0u,
    UNSIGNED_WRAP = 1u - 2 > 0,
    NARROWED = (unsigned char)300,
    SIZE_WRAP = sizeof(int) - 5 > 0,
    NEGATED_CHAR = -(signed char)-1,
    COMPLEMENT_CHAR = ~(signed char)0,
    NOT_WIDE = !0x100000000LL,
    CONDITIONAL_UNSIGNED = (1 ? -1 : 0UL) == 4294967295UL
};

int negated_bound[-(signed char)-1];
int not_wide_bound[!0x100000000LL ? 5 : 1];
static double double_sum = 2147483647 + 1;
static double double_square = (double)(65536 * 65536);
static double double_unsigned = 0u - 1;

static int global_sum = 2147483647 + 1;
static long long global_wide = 9223372036854775807LL + 1;
static unsigned global_unsigned = 0u - 1;
int global_bound[((int)2147483647 - (int)-1) < 0 ? 1 : 2];

struct bounded {
    int member[(-1 < 0u) + 1];
};

static int label_of(int value)
{
    switch (value) {
    case (int)2147483647 - (int)-1:
        return 1;
    case (int)2147483647 * 2:
        return 2;
    case 3 << 30:
        return 3;
    }
    return 0;
}

int main(void)
{
    int local_bound[(65536 * 65536) == 0 ? 3 : 4];
    static int static_sum = (int)2147483647 - (int)-1;
    int local_sum = (int)2147483647 - (int)-1;
    printf("%d %d %d %d %d %d %d\n", WRAPPED, QUOTIENT, REMAINDER, NEGATED, SIGN, LOST, SQUARE);
    printf("%d %d %d %d\n", UNSIGNED_LESS, UNSIGNED_WRAP, NARROWED, SIZE_WRAP);
    printf("%d %lld %u %d %d\n", global_sum, global_wide, global_unsigned, (int)sizeof global_bound, (int)sizeof(struct bounded));
    printf("%d %d %d\n", (int)sizeof local_bound, static_sum, local_sum);
    printf("%d %d %d %d\n", label_of(-2147483647 - 1), label_of(-2), label_of(-1073741824), label_of(5));
    printf("%d %d %d %d %d %d\n", NEGATED_CHAR, COMPLEMENT_CHAR, NOT_WIDE, CONDITIONAL_UNSIGNED, (int)sizeof negated_bound,
           (int)sizeof not_wide_bound);
    printf("%.1f %.1f %.1f\n", double_sum, double_square, double_unsigned);
    return 0;
}
