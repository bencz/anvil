/* <math.h>'s values for IEEE 754 (C11 7.12p3 and p4): HUGE_VAL, HUGE_VALF
 * and HUGE_VALL are the positive infinities, products of constants that
 * overflow (an infinity, not a diagnostic); a static initializer folds
 * them, code computes them (MCC has no constant builtin for an infinity
 * or a NaN, so NAN is not defined: ANVIL's doc/REVIEW.md R459). */
#ifndef MCC_TARGET_MATH_H
#define MCC_TARGET_MATH_H

#define HUGE_VAL    (1e300 * 1e300)

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define HUGE_VALF   (1e30F * 1e30F)
#define HUGE_VALL   ((long double)HUGE_VAL)
#define INFINITY    HUGE_VALF
#endif

#endif
