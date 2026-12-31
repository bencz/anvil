/* <math.h>'s values for IBM hexadecimal floating point, which has no
 * infinity and no NaN (C11 7.12p3 to p5): HUGE_VAL is the largest double
 * (<float.h>'s DBL_MAX), INFINITY a float constant that overflows at
 * translation time, so each use has a diagnostic, and NAN is not defined. */
#ifndef MCC_TARGET_MATH_H
#define MCC_TARGET_MATH_H

#define HUGE_VAL    7.2370055773322614e+75

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define HUGE_VALF   7.23700515e+75F
#define HUGE_VALL   ((long double)HUGE_VAL)
#define INFINITY    1e80F
#endif

#endif
