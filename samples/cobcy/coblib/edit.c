/* Numeric editing and conversion between numbers and text. */
#include "cob_internal.h"

#include <float.h>

/* The integer digits of the largest double. */
enum { DOUBLE_INTEGER_DIGITS_MAX = DBL_MAX_10_EXP + 1 };

static void check_picture(const char *picture)
{
    if (cob_strlen(picture) > COB_NUMERIC_PICTURE_MAX)
        cob_runtime_error("numeric picture too long");
}

/* The edited form of a number (COBOL numeric editing, the item's picture):
 * `integer` and `fraction` its digits, `negative` its sign.
 *
 * '9' prints a digit.  'z' and '*' print one too, but a leading zero they
 * hold prints a blank ('*': an asterisk), up to the first nonzero digit, a
 * '9' or the decimal point; a floating '+', '-' or '$' (written twice or
 * more) does the same, its first occurrence holding no digit, and the
 * character takes the last suppressed position before the number.  ',',
 * '/', '0' and 'b' (a blank) insert themselves, or the fill character
 * inside the suppressed zeros.  '.' prints the decimal point, 'v' marks it
 * without printing.  A single '+' prints the sign ('+' or '-'), a single
 * '-' a '-' or a blank, "cr" and "db" themselves for a negative value and
 * blanks otherwise, 's' a '-' or a blank (the sign shown separately).  A
 * zero value under a picture of only suppressing digits prints fill
 * characters only (the decimal point stays with '*'). */
static int32_t edit_number(char *out, const char *picture, const char *integer, size_t integer_length, const char *fraction, size_t fraction_length,
                           bool negative)
{
    check_picture(picture);
    char floating = cob_picture_floating(picture);
    cob_picture_digits positions = cob_picture_scan(picture);
    size_t before = positions.before, after = positions.after;
    bool has_nine = false;
    bool suppressing = floating != '\0';
    char fill = ' ';
    for (const char *p = picture; *p; p++) {
        has_nine |= *p == '9';
        suppressing |= *p == 'z' || *p == '*';
        if (*p == '*')
            fill = '*';
    }

    /* The digit positions' digits: the integer part right-aligned (leading
     * digits that do not fit are dropped), the fraction left-aligned. */
    char digits[2 * COB_NUMERIC_PICTURE_MAX + 2];
    bool zero = true;
    for (size_t i = 0; i < before; i++) {
        size_t from_right = before - 1 - i;
        digits[i] = from_right < integer_length ? integer[integer_length - 1 - from_right] : '0';
        zero &= digits[i] == '0';
    }
    for (size_t i = 0; i < after; i++) {
        digits[before + i] = i < fraction_length ? fraction[i] : '0';
        zero &= digits[before + i] == '0';
    }
    negative &= !zero;
    bool all_fill = zero && !has_nine && suppressing;

    int32_t length = 0;
    size_t next = 0;
    bool suppress = suppressing;
    int32_t floating_first = -1, floating_last_fill = -1;
    cob_picture_walk walk = cob_picture_walk_start(picture);
    for (const char *p = picture; *p; p++) {
        char c = *p;
        bool floating_position = c == floating && !walk.point;
        bool digit_position = cob_picture_digit(&walk, c);
        if (floating_position) {
            char placed = fill == '*' ? ' ' : fill;
            if (!digit_position) {
                floating_first = length;
                floating_last_fill = length;
                out[length++] = placed;
                continue;
            }
            char d = digits[next++];
            if (suppress && d == '0') {
                floating_last_fill = length;
                out[length++] = placed;
            } else {
                suppress = false;
                out[length++] = d;
            }
            continue;
        }
        switch (c) {
        case '9':
            out[length++] = digits[next++];
            suppress = false;
            break;
        case 'z':
        case '*': {
            char d = digits[next++];
            if ((suppress || all_fill) && d == '0')
                out[length++] = c == '*' ? '*' : ' ';
            else {
                suppress = false;
                out[length++] = d;
            }
            break;
        }
        case ',':
        case '/':
        case '0':
        case 'b':
            if (suppress || all_fill) {
                if (floating_first >= 0 && fill != '*')
                    floating_last_fill = length;
                out[length++] = fill;
            } else
                out[length++] = c == 'b' ? ' ' : c;
            break;
        case '.':
            out[length++] = all_fill && fill != '*' ? ' ' : '.';
            suppress = all_fill;
            break;
        case 'v':
            suppress = all_fill;
            break;
        case 'p':
            break;
        case '+':
            out[length++] = negative ? '-' : '+';
            break;
        case '-':
            out[length++] = negative ? '-' : ' ';
            break;
        case 's':
            out[length++] = negative ? '-' : ' ';
            break;
        case 'c':
        case 'd':
            if (p[1] == (c == 'c' ? 'r' : 'b')) {
                out[length++] = negative ? (char)(c - 'a' + 'A') : ' ';
                out[length++] = negative ? (c == 'c' ? 'R' : 'B') : ' ';
                p++;
            } else
                out[length++] = c;
            break;
        default:
            out[length++] = c;
            break;
        }
    }

    /* The floating character on the last suppressed position.  A zero under
     * blank suppression prints blank throughout, its signs and currency
     * symbol too. */
    if (all_fill && fill != '*')
        cob_fill(out, ' ', (size_t)length);
    else if (floating_first >= 0 && !all_fill) {
        char symbol = floating == '$' ? '$' : negative ? '-' : floating == '+' ? '+' : ' ';
        out[floating_last_fill] = symbol;
    }
    return length;
}

int32_t cob_edit_int(char *out, int64_t value, const char *picture)
{
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    char digits[24];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    char integer[24];
    for (size_t i = 0; i < count; i++)
        integer[i] = digits[count - 1 - i];
    return edit_number(out, picture, integer, count, "", 0, value < 0);
}

/* The value rounded to the picture's decimal places (half to even, as the
 * binary value is printed exactly), then edited as cob_edit_int edits. */
int32_t cob_edit_float(char *out, double value, const char *picture)
{
    check_picture(picture);
    if (value - value != 0)
        cob_runtime_error("numeric value is not finite");
    unsigned after = cob_picture_scan(picture).after;
    char number[DOUBLE_INTEGER_DIGITS_MAX + COB_NUMERIC_PICTURE_MAX + 2];
    /* The magnitude: -0.0 + 0.0 is +0.0, which prints no sign. */
    int32_t number_length = cob_format_fixed(number, sizeof number, value < 0 ? -value : value + 0.0, 0, after);
    if (number_length < 0)
        cob_runtime_error("numeric value too large to edit");
    int32_t dot = 0;
    while (dot < number_length && number[dot] != '.')
        dot++;
    const char *fraction = dot < number_length ? number + dot + 1 : "";
    size_t fraction_length = dot < number_length ? (size_t)(number_length - dot - 1) : 0;
    return edit_number(out, picture, number, (size_t)dot, fraction, fraction_length, value < 0);
}

/* Arbitrary-precision unsigned integers for the exact decimal expansion of
 * a double: base 2^32 limbs, least significant first.  A double times
 * 10^precision needs at most 1024 + 53 + 4 * precision bits. */
enum { BIG_LIMBS = (1100 + 4 * COB_NUMERIC_PICTURE_MAX) / 32 + 2 };

typedef struct big {
    uint32_t limb[BIG_LIMBS];
    unsigned used;
} big;

static void big_multiply_small(big *number, uint32_t factor)
{
    uint64_t carry = 0;
    for (unsigned i = 0; i < number->used; i++) {
        uint64_t product = (uint64_t)number->limb[i] * factor + carry;
        number->limb[i] = (uint32_t)product;
        carry = product >> 32;
    }
    if (carry)
        number->limb[number->used++] = (uint32_t)carry;
}

static void big_shift_left(big *number, unsigned bits)
{
    unsigned limbs = bits / 32;
    unsigned shift = bits % 32;
    if (number->used == 0)
        return;
    number->limb[number->used] = 0;
    for (unsigned i = number->used + 1; i-- > 0;) {
        uint32_t high = number->limb[i] << shift;
        uint32_t low = shift && i > 0 ? number->limb[i - 1] >> (32 - shift) : 0;
        number->limb[i + limbs] = high | low;
    }
    for (unsigned i = 0; i < limbs; i++)
        number->limb[i] = 0;
    number->used += limbs + 1;
    while (number->used && number->limb[number->used - 1] == 0)
        number->used--;
}

static bool big_bit(const big *number, unsigned bit)
{
    unsigned limb = bit / 32;
    return limb < number->used && (number->limb[limb] >> (bit % 32)) & 1;
}

static bool big_any_below(const big *number, unsigned bits)
{
    for (unsigned i = 0; i < bits / 32 && i < number->used; i++)
        if (number->limb[i])
            return true;
    unsigned limb = bits / 32;
    return bits % 32 && limb < number->used && (number->limb[limb] & ((1u << (bits % 32)) - 1)) != 0;
}

static void big_shift_right(big *number, unsigned bits)
{
    unsigned limbs = bits / 32;
    unsigned shift = bits % 32;
    if (limbs >= number->used) {
        number->used = 0;
        return;
    }
    for (unsigned i = 0; i + limbs < number->used; i++) {
        uint32_t low = number->limb[i + limbs] >> shift;
        uint32_t high = shift && i + limbs + 1 < number->used ? number->limb[i + limbs + 1] << (32 - shift) : 0;
        number->limb[i] = low | high;
    }
    number->used -= limbs;
    while (number->used && number->limb[number->used - 1] == 0)
        number->used--;
}

static void big_add_one(big *number)
{
    for (unsigned i = 0; i < number->used; i++)
        if (++number->limb[i] != 0)
            return;
    number->limb[number->used++] = 1;
}

/* Divides by 10^9 and returns the remainder. */
static uint32_t big_divide_billion(big *number)
{
    uint64_t remainder = 0;
    for (unsigned i = number->used; i-- > 0;) {
        uint64_t current = (remainder << 32) | number->limb[i];
        number->limb[i] = (uint32_t)(current / 1000000000u);
        remainder = current % 1000000000u;
    }
    while (number->used && number->limb[number->used - 1] == 0)
        number->used--;
    return (uint32_t)remainder;
}

/* The decimal digits of `number` (consumed), most significant first, into
 * `digits`; returns their count (at least one). */
static size_t big_to_decimal(big *number, char *digits, size_t capacity)
{
    char reversed[BIG_LIMBS * 10 + 10];
    size_t count = 0;
    do {
        uint32_t chunk = big_divide_billion(number);
        for (int i = 0; i < 9; i++) {
            reversed[count++] = (char)('0' + chunk % 10);
            chunk /= 10;
        }
    } while (number->used);
    while (count > 1 && reversed[count - 1] == '0')
        count--;
    if (count > capacity)
        return 0;
    for (size_t i = 0; i < count; i++)
        digits[i] = reversed[count - 1 - i];
    return count;
}

static int32_t pad_and_finish(char *out, size_t capacity, const char *text, size_t length, unsigned width)
{
    size_t padding = width > length ? width - length : 0;
    if (padding + length + 1 > capacity)
        return -1;
    cob_fill(out, ' ', padding);
    cob_copy(out + padding, text, length);
    out[padding + length] = '\0';
    return (int32_t)(padding + length);
}

/* The exact result of printf("%*.*f"): the binary value scaled by
 * 10^precision, rounded to an integer half to even, then printed. */
int32_t cob_format_fixed(char *out, size_t capacity, double value, unsigned width, unsigned precision)
{
    if (precision > COB_NUMERIC_PICTURE_MAX)
        return -1;
    uint64_t bits;
    cob_copy(&bits, &value, sizeof bits);
    bool negative = bits >> 63;
    unsigned exponent = (unsigned)(bits >> 52) & 0x7ff;
    uint64_t fraction = bits & ((UINT64_C(1) << 52) - 1);

    char text[BIG_LIMBS * 10 + COB_NUMERIC_PICTURE_MAX + 8];
    size_t length = 0;
    if (negative)
        text[length++] = '-';
    if (exponent == 0x7ff) {
        const char *word = fraction ? "nan" : "inf";
        for (int i = 0; i < 3; i++)
            text[length++] = word[i];
        return pad_and_finish(out, capacity, text, length, width);
    }

    uint64_t mantissa = exponent ? fraction | (UINT64_C(1) << 52) : fraction;
    int binary_exponent = exponent ? (int)exponent - 1075 : -1074;
    big number = { { (uint32_t)mantissa, (uint32_t)(mantissa >> 32) }, 2 };
    while (number.used && number.limb[number.used - 1] == 0)
        number.used--;
    for (unsigned i = 0; i < precision; i++)
        big_multiply_small(&number, 10);
    if (binary_exponent >= 0)
        big_shift_left(&number, (unsigned)binary_exponent);
    else {
        unsigned shift = (unsigned)-binary_exponent;
        bool half = big_bit(&number, shift - 1);
        bool sticky = big_any_below(&number, shift - 1);
        big_shift_right(&number, shift);
        if (half && (sticky || big_bit(&number, 0)))
            big_add_one(&number);
    }

    char digits[BIG_LIMBS * 10 + 10];
    size_t count = big_to_decimal(&number, digits, sizeof digits);
    if (count == 0)
        return -1;
    size_t integer_digits = count > precision ? count - precision : 0;
    if (integer_digits == 0)
        text[length++] = '0';
    for (size_t i = 0; i < integer_digits; i++)
        text[length++] = digits[i];
    if (precision) {
        text[length++] = '.';
        for (size_t i = count; i < precision; i++)
            text[length++] = '0';
        for (size_t i = integer_digits; i < count; i++)
            text[length++] = digits[i];
    }
    return pad_and_finish(out, capacity, text, length, width);
}

int64_t cob_parse_int(const char *text, int32_t length)
{
    int32_t i = 0;
    while (i < length && cob_is_blank(text[i]))
        i++;
    bool negative = false;
    if (i < length && (text[i] == '-' || text[i] == '+'))
        negative = text[i++] == '-';
    uint64_t value = 0;
    for (; i < length && text[i] >= '0' && text[i] <= '9'; i++)
        value = cob_append_digit(value, text[i]);
    return negative ? -(int64_t)value : (int64_t)value;
}

/* Decimal text to double.  Up to 19 significant digits are kept; values
 * whose digits fit in 53 bits with a power of ten up to 10^22 convert with
 * one correctly rounded operation, others by repeated scaling. */
double cob_parse_float(const char *text, int32_t length)
{
    int32_t i = 0;
    while (i < length && cob_is_blank(text[i]))
        i++;
    bool negative = false;
    if (i < length && (text[i] == '-' || text[i] == '+'))
        negative = text[i++] == '-';
    uint64_t mantissa = 0;
    int significant = 0;
    int exponent = 0;
    bool point = false;
    for (; i < length; i++) {
        char c = text[i];
        if (c == '.' && !point) {
            point = true;
            continue;
        }
        if (c < '0' || c > '9')
            break;
        if (significant < 19) {
            if (mantissa || c != '0')
                significant++;
            mantissa = mantissa * 10 + (uint64_t)(c - '0');
            if (point)
                exponent--;
        } else if (!point)
            exponent++;
    }
    if (i < length && (text[i] == 'e' || text[i] == 'E')) {
        int32_t j = i + 1;
        bool exponent_negative = false;
        if (j < length && (text[j] == '-' || text[j] == '+'))
            exponent_negative = text[j++] == '-';
        if (j < length && text[j] >= '0' && text[j] <= '9') {
            int written = 0;
            for (; j < length && text[j] >= '0' && text[j] <= '9'; j++)
                if (written < 10000)
                    written = written * 10 + (text[j] - '0');
            exponent += exponent_negative ? -written : written;
        }
    }

    double result = (double)mantissa;
    if (mantissa <= (UINT64_C(1) << 53) && exponent >= -COB_EXACT_POWER_MAX && exponent <= COB_EXACT_POWER_MAX)
        result = exponent < 0 ? result / cob_power_of_ten(-exponent) : result * cob_power_of_ten(exponent);
    else {
        for (; exponent > 0; exponent--)
            result *= 10.0;
        for (; exponent < 0; exponent++)
            result /= 10.0;
    }
    return negative ? -result : result;
}
