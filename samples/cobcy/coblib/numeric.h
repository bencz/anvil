/* Declarations shared by the numeric sources of coblib (numeric.c, edit.c,
 * move.c, compare.c, date.c, intrinsic.c, mathematics.c). */
#ifndef COB_NUMERIC_H
#define COB_NUMERIC_H

#include "cob_internal.h"

/* A PACKED-DECIMAL item's last half byte: its sign (C plus, D minus, F unsigned; B is read as minus too).  COB_NIBBLE
 * masks a half byte: a digit of a packed item, or of a zoned one in its low half. */
enum {
    COB_PACKED_PLUS = 0x0C,
    COB_PACKED_MINUS = 0x0D,
    COB_PACKED_MINUS_ALTERNATE = 0x0B,
    COB_PACKED_UNSIGNED = 0x0F,
    COB_NIBBLE = 0x0F
};

/* The digit of a DISPLAY byte that may carry an overpunched sign (either
 * convention), its sign in *negative, or -1 for a byte that is none;
 * COB_OVERPUNCH_NEGATIVE is what a negative digit adds to its character. */
enum { COB_OVERPUNCH_NEGATIVE = 0x40 };
int cob_overpunch_digit(unsigned char c, bool *negative);

/* The digits of a cob_decimal's magnitude: at most 39, plus a NUL. */
enum { COB_DECIMAL_DIGITS_MAX = 40 };
/* 2^53 (the bits of a random number) and 2^64. */
#define COB_TWO_TO_53 9007199254740992.0
#define COB_TWO_TO_64 18446744073709551616.0

void cob_decimal_set_zero(cob_decimal *d);
bool cob_decimal_is_zero(const cob_decimal *d);
/* The magnitude's decimal digits, most significant first (at least "0");
 * returns their count. */
int32_t cob_decimal_digits(const cob_decimal *d, char *out);
/* The value at its own scale, when it fits an int64_t. */
bool cob_decimal_to_int64(const cob_decimal *d, int64_t *out);
/* A double as a decimal of at most 16 significant digits, the binary error
 * of a value that stands for a shorter decimal corrected (0.29 * 100 is
 * 29); `scale` decimals at most (truncated, or rounded when `rounded`). */
void cob_decimal_set_double(cob_decimal *d, double value, int32_t scale, bool rounded);
/* Drops the zeros at the end of the fraction. */
void cob_decimal_normalize(cob_decimal *d);
/* A quotient with as many decimals as COB_DECIMAL_PRECISION - 1 digits
 * hold with its integer part (at least the dividend's; the last digit of the
 * precision is left for a rounding), normalized. */
void cob_decimal_divide_precise(cob_decimal *d, const cob_decimal *other);
/* Truncates toward zero (INTEGER-PART), or toward minus infinity when
 * `floor` (INTEGER). */
void cob_decimal_truncate(cob_decimal *d, bool floor);
/* A value used where no size error applies (DISPLAY, a MOVE): one without
 * a value (a function result past 38 digits) ends the program with a
 * run-time error. */
void cob_decimal_require_value(const cob_decimal *d);

/* An edited picture's digit positions and the scale of the value they
 * hold (P positions included), and its P positions before and after the
 * digits. */
typedef struct cob_picture_digits {
    int32_t digits;
    int32_t scale;
    int32_t scaling_left;
    int32_t scaling_right;
} cob_picture_digits;

/* The integer part of an item's value (P positions counted, decimals truncated); 0 past 64 bits. */
int64_t cob_get_integer(const cob_field *field);
cob_picture_digits cob_picture_scan(const char *picture);
/* Edits the magnitude digits `digits` (`count` of them, the value at the
 * picture's scale, right-aligned on the digit positions) into the numeric
 * edited `target`. */
void cob_edit_number(cob_field *target, const char *digits, int32_t count, bool negative);
/* The value of a numeric edited item (de-editing). */
void cob_de_edit(const cob_field *field, cob_decimal *out);
void cob_edit_alphanumeric(cob_field *target, const unsigned char *data, int32_t size);

/* An alphanumeric store: left-justified (right-justified for JUSTIFIED),
 * padded with spaces or truncated. */
void cob_move_bytes(cob_field *target, const unsigned char *data, int32_t size);
/* The digit string a numeric item moved to an alphanumeric one moves: the
 * unsigned digits of its digit positions (an intermediate result: those of
 * its integer part); at most COB_DECIMAL_DIGITS_MAX bytes; returns the count. */
int32_t cob_numeric_digit_text(const cob_field *field, unsigned char *out);
bool cob_field_is_numeric(const cob_field *field);
bool cob_field_is_float(const cob_field *field);

/* mathematics.c: double precision functions without the C library, in
 * the target's floating point whatever its format (IEEE 754, or IBM
 * hexadecimal floating point, which has no infinity or NaN and stops a
 * program whose result overflows or that divides by zero): none makes an
 * infinity or a NaN of finite arguments, nor a result past DBL_MAX.  The
 * square root of a negative number and the logarithm of one that is not
 * positive are 0 (the callers ask for neither); exp and pow give false
 * for a result past DBL_MAX, pow also for 0 to a negative power and a
 * negative base to a power that is not an integer. */
double cob_math_sqrt(double x);
bool cob_math_exp(double x, double *result);
double cob_math_log(double x);
double cob_math_sin(double x);
double cob_math_cos(double x);
double cob_math_atan(double x);
bool cob_math_pow(double x, double y, double *result);
/* The power of the radix from which every double is an integer multiple
 * of the radix (so even), below which every integer is a double exactly:
 * 2^53 for IEEE binary64, 16^14 = 2^56 for hexadecimal floating point. */
double cob_double_integers(void);
double cob_math_ldexp(double x, int exponent);
/* x = m * 2^*exponent with m in [0.5, 1). */
double cob_math_frexp(double x, int *exponent);
extern const double cob_math_pi;

#endif
