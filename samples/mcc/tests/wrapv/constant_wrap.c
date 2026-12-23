/* Signed overflow in a constant expression wraps to the type's width, with
 * or without -fwrapv, as clang folds it. */
_Static_assert(2147483647 + 1 == -2147483647 - 1, "add wraps");
_Static_assert(-2147483647 - 2 == 2147483647, "subtract wraps");
_Static_assert(65536 * 65536 == 0, "multiply wraps");
_Static_assert(-(-2147483647 - 1) == -2147483647 - 1, "negation wraps");
_Static_assert((1 << 31) == -2147483647 - 1, "shift into the sign bit wraps");
static int wrapped = 2147483647 + 2;

int main(void)
{
    return wrapped == -2147483647 ? 0 : 1;
}
