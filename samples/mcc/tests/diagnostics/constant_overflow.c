/* mcc-flags: -std=c99 -fsyntax-only */
/* Signed overflow in an integer constant expression wraps to the type's
 * width with a warning, as clang folds it; INT_MIN / -1 and INT_MIN % -1
 * warn as GCC's -Woverflow does, a left shift that loses bits warns
 * without -fwrapv only and a shift into the sign bit does not warn.  The
 * integer operand of a floating initializer warns once, with or without
 * code generation. */
enum { WRAPPED = (int)2147483647 - (int)-1, QUOTIENT = (-2147483647 - 1) / -1, SIGN = 1 << 31, LOST = 3 << 31, REMAINDER = (-2147483647 - 1) % -1 };
static int sum = 2147483647 + 1;
static long long wide = 9223372036854775807LL + 1;
int bound[(2147483647 * 2) < 0 ? 1 : 2];

int pick(int value)
{
    switch (value) {
    case -(-2147483647 - 1):
        return 1;
    }
    return sum + (int)wide + (int)sizeof bound + WRAPPED + QUOTIENT + SIGN + LOST + REMAINDER;
}

static double real = 1.5 + (2147483647 + 1);

double scaled(void)
{
    double local = 0.5 * (2147483647 * 4);
    return real + local;
}
