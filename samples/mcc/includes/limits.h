/*
 * MCC Standard Library - limits.h
 * Implementation limits
 */

#ifndef _LIMITS_H
#define _LIMITS_H

/* Number of bits in a char */
#define CHAR_BIT    8

/* Minimum and maximum values for signed char */
#define SCHAR_MIN   (-128)
#define SCHAR_MAX   127

/* Maximum value for unsigned char */
#define UCHAR_MAX   255

/* Minimum and maximum values for char: the target's plain char */
#ifdef __CHAR_UNSIGNED__
#define CHAR_MIN    0
#define CHAR_MAX    UCHAR_MAX
#else
#define CHAR_MIN    SCHAR_MIN
#define CHAR_MAX    SCHAR_MAX
#endif

/* Minimum and maximum values for short */
#define SHRT_MIN    (-32768)
#define SHRT_MAX    32767

/* Maximum value for unsigned short */
#define USHRT_MAX   65535

/* Minimum and maximum values for int */
#define INT_MIN     (-2147483647 - 1)
#define INT_MAX     2147483647

/* Maximum value for unsigned int */
#define UINT_MAX    4294967295U

/* Minimum and maximum values for long: the target's width */
#if __SIZEOF_LONG__ == 8
#define LONG_MAX    9223372036854775807L
#define ULONG_MAX   18446744073709551615UL
#else
#define LONG_MAX    2147483647L
#define ULONG_MAX   4294967295UL
#endif
#define LONG_MIN    (-LONG_MAX - 1L)

/* Minimum and maximum values for long long (C99) */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define LLONG_MAX   9223372036854775807LL
#define LLONG_MIN   (-LLONG_MAX - 1LL)
#define ULLONG_MAX  18446744073709551615ULL
#endif

/* Minimum and maximum values for multibyte character */
#define MB_LEN_MAX  1

#endif /* _LIMITS_H */
