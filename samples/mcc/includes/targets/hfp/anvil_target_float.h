/* <float.h>'s limits for IBM hexadecimal floating point (C11 5.2.4.2.2):
 * radix 16, short with 6 hexadecimal digits (float), long with 14 (double,
 * and MCC's long double), exponents -64 to 63, truncating arithmetic, no
 * infinity, NaN or subnormal.  DBL_MAX is the largest double HFP long
 * holds, (1 - 2^-53) 2^252: a constant is made from a double, and HFP
 * long's own largest, (1 - 16^-14) 16^63, has 56 significant bits (ANVIL's
 * doc/REVIEW.md R458).  The DIG values follow 5.2.4.2.2's formula
 * (PDPCLIB states FLT_DIG 7). */
#ifndef MCC_TARGET_FLOAT_H
#define MCC_TARGET_FLOAT_H

#define FLT_RADIX       16
#define FLT_ROUNDS      0

#define FLT_MANT_DIG    6
#define DBL_MANT_DIG    14
#define LDBL_MANT_DIG   14

#define FLT_DIG         6
#define DBL_DIG         15
#define LDBL_DIG        15

#define FLT_MIN_EXP     (-64)
#define DBL_MIN_EXP     (-64)
#define LDBL_MIN_EXP    (-64)
#define FLT_MIN_10_EXP  (-78)
#define DBL_MIN_10_EXP  (-78)
#define LDBL_MIN_10_EXP (-78)
#define FLT_MAX_EXP     63
#define DBL_MAX_EXP     63
#define LDBL_MAX_EXP    63
#define FLT_MAX_10_EXP  75
#define DBL_MAX_10_EXP  75
#define LDBL_MAX_10_EXP 75

#define FLT_MAX         7.23700515e+75F
#define DBL_MAX         7.2370055773322614e+75
#define LDBL_MAX        7.2370055773322614e+75L
#define FLT_EPSILON     9.53674316e-07F
#define DBL_EPSILON     2.2204460492503131e-16
#define LDBL_EPSILON    2.2204460492503131e-16L
#define FLT_MIN         5.39760535e-79F
#define DBL_MIN         5.3976053469340279e-79
#define LDBL_MIN        5.3976053469340279e-79L

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define DECIMAL_DIG     18
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define FLT_DECIMAL_DIG  9
#define DBL_DECIMAL_DIG  18
#define LDBL_DECIMAL_DIG 18
#define FLT_HAS_SUBNORM  0
#define DBL_HAS_SUBNORM  0
#define LDBL_HAS_SUBNORM 0
#define FLT_TRUE_MIN     FLT_MIN
#define DBL_TRUE_MIN     DBL_MIN
#define LDBL_TRUE_MIN    LDBL_MIN
#endif

#endif
