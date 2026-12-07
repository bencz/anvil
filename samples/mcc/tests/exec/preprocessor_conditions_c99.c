/* #if and #elif evaluate their line after macro expansion (C11 6.10.1p4):
 * object-like and function-like macros of any expression, `defined` before
 * expansion, __LINE__ (also through a macro) and #line, short circuit and
 * the arm not taken silent, intmax_t and uintmax_t arithmetic, #elif in a
 * skipped group never evaluated, and identifiers left standing for 0. */
#include <stdio.h>

#define TWO (1 + 1)
#define SEVEN 7
#define ALIAS SEVEN
#define TRIPLE(x) ((x) * 3)
#define HERE __LINE__

static int taken;

int main(void)
{
#if ALIAS == 7 && TWO == 2 && TRIPLE(TWO) == 6
    taken |= 1;
#endif
#if defined(SEVEN) && defined ALIAS && !defined(MISSING) && !MISSING
    taken |= 2;
#endif
#if __LINE__ == 23 && HERE == 23
    taken |= 4;
#endif
#if 0 && 1 / 0
    taken |= 8;
#elif (TWO > 1 ? 4 : 5) == 4 && -1 < 0 && ~0 == -1 && (1 << 4) == 16 && SEVEN % 4 == 3
    taken |= 16;
#endif
#if -1 > 0u && 0xFFFFFFFFFFFFFFFF > 0 && (0u - 1) == 18446744073709551615u && (2 ? 1u : -1) > 0
    taken |= 32;
#endif
#if 1 ? 2 : (1 / 0)
    taken |= 64;
#endif
#if (-9223372036854775807 - 1) / -1 < 0 && (-8 >> 1) == -4
    taken |= 128;
#endif
#if 0
#if MISSING
#elif 1 / 0
#endif
#elif SEVEN
    taken |= 256;
#endif
    /* A character constant has one value, in #if and in code. */
#if '\xff' < 0
    int negative_char = 1;
#else
    int negative_char = 0;
#endif
#line 100
    int line = __LINE__;
    printf("%d %d %d\n", taken, line, negative_char == ('\xff' < 0));
    return 0;
}
