/* <math.h>'s values for IEEE 754 (C11 7.12p3 and p4): HUGE_VAL and
 * HUGE_VALF are the positive infinities, folded from constants that
 * overflow (an infinity, not a diagnostic). */
#ifndef MCC_TARGET_MATH_H
#define MCC_TARGET_MATH_H

#define HUGE_VAL    (1e300 * 1e300)

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define HUGE_VALF   (1e30F * 1e30F)
#define INFINITY    HUGE_VALF
#endif

#endif
