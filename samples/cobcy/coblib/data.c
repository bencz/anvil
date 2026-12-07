/* Data movement, comparison, class tests and the date and time items. */
#include "cob_internal.h"

#include <float.h>

size_t cob_strlen(const char *text)
{
    size_t length = 0;
    while (text[length])
        length++;
    return length;
}

bool cob_is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

bool cob_in_set(char c, const char *set)
{
    for (; *set; set++)
        if (*set == c)
            return true;
    return false;
}

void cob_copy(void *target, const void *source, size_t size)
{
    unsigned char *out = target;
    const unsigned char *in = source;
    if (out < in) {
        for (size_t i = 0; i < size; i++)
            out[i] = in[i];
    } else {
        for (size_t i = size; i-- > 0;)
            out[i] = in[i];
    }
}

void cob_fill(void *target, unsigned char value, size_t size)
{
    unsigned char *out = target;
    for (size_t i = 0; i < size; i++)
        out[i] = value;
}

void *cob_alloc(size_t size)
{
    void *memory = cob_os_alloc(size ? size : 1);
    if (!memory)
        cob_runtime_error("out of memory");
    return memory;
}

void cob_move_alnum(char *target, int32_t target_length, const char *source, int32_t source_length)
{
    int32_t count = source_length < target_length ? source_length : target_length;
    cob_copy(target, source, (size_t)(count > 0 ? count : 0));
    if (count < target_length)
        cob_fill(target + (count > 0 ? count : 0), ' ', (size_t)(target_length - (count > 0 ? count : 0)));
}

/* Every product on the way to 10^COB_EXACT_POWER_MAX is exact. */
double cob_power_of_ten(int32_t digits)
{
    double power = 1;
    for (int32_t i = 0; i < digits; i++)
        power *= 10;
    return power;
}

int64_t cob_fit_int(int64_t value, int32_t before, int32_t is_signed)
{
    if (before < 0 || before > COB_INTEGER_DIGITS_MAX)
        before = COB_INTEGER_DIGITS_MAX;
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    magnitude %= (uint64_t)cob_power_of_ten(before);
    return value < 0 && is_signed ? -(int64_t)magnitude : (int64_t)magnitude;
}

/* From 2^52 up every double is an integer; from 2^50 up (16 significant
 * digits) a double has no digit to spare for the decimal fraction it
 * stands for. */
static const double INTEGERS_FROM = 4503599627370496.0;
static const double CORRECTED_BELOW = 1125899906842624.0;
/* The largest correction: a quarter, so that neither a digit truncated
 * from a value of 15 significant digits nor the half ROUNDED adds is
 * mistaken for binary error. */
static const double CORRECTION_MAX = 0.25;

/* `scaled` (nonnegative, finite) truncated to an integer.  A double holds a
 * decimal value only approximately, and a product or quotient adds an
 * error of the same order: a fraction within four units in the last place
 * (at most CORRECTION_MAX) of the next integer (0.29 * 100 is
 * 28.999999999999996) counts as that integer.  From CORRECTED_BELOW up the
 * double truncates as it is. */
static double truncate_scaled(double scaled)
{
    if (scaled >= INTEGERS_FROM)
        return scaled;
    double whole = (double)(int64_t)scaled;
    double tolerance = scaled * 4 * DBL_EPSILON;
    if (scaled != whole && scaled < CORRECTED_BELOW && whole + 1 - scaled <= (tolerance < CORRECTION_MAX ? tolerance : CORRECTION_MAX))
        whole++;
    return whole;
}

/* `whole` modulo `modulus`, both integers, the modulus a power of ten up to
 * 10^22: subtracting the modulus times powers of two, largest first, each
 * difference exact (Sterbenz: the step lies between half the value and the
 * value). */
static double remainder_exact(double whole, double modulus)
{
    double step = modulus;
    while (step <= whole / 2)
        step *= 2;
    for (; step >= modulus; step /= 2)
        if (whole >= step)
            whole -= step;
    return whole;
}

double cob_fit_float(double value, int32_t before, int32_t after, int32_t is_signed)
{
    if (value - value != 0 || before < 0 || after < 0 || after > COB_EXACT_POWER_MAX)
        return value;
    double magnitude = value < 0 ? -value : value;
    double scale = cob_power_of_ten(after);
    double scaled = magnitude * scale;
    if (scaled - scaled != 0)
        return value;
    double whole = truncate_scaled(scaled);
    if (before + after <= COB_EXACT_POWER_MAX)
        whole = remainder_exact(whole, cob_power_of_ten(before + after));
    double fitted = whole / scale;
    return value < 0 && is_signed && fitted != 0 ? -fitted : fitted;
}

double cob_round(double value, int32_t after)
{
    if (value - value != 0 || after < 0 || after > COB_EXACT_POWER_MAX)
        return value;
    double scale = cob_power_of_ten(after);
    double scaled = (value < 0 ? -value : value) * scale;
    if (scaled - scaled != 0 || scaled >= INTEGERS_FROM)
        return value;
    double rounded = truncate_scaled(scaled + 0.5) / scale;
    return value < 0 && rounded != 0 ? -rounded : rounded;
}

int64_t cob_fit_float_int(double value, int32_t before, int32_t is_signed)
{
    if (value - value != 0)
        return 0;
    if (before < 0 || before > COB_INTEGER_DIGITS_MAX)
        before = COB_INTEGER_DIGITS_MAX;
    return (int64_t)cob_fit_float(value, before, 0, is_signed);
}

/* A numeric item moved to an alphanumeric one: its edited text, every
 * position its picture prints (insertion characters included).  An
 * unedited item ('9', 's', 'v' and 'p' only) moves its digits without the
 * sign. */
static bool unsigned_form(const char *picture, char *without_sign)
{
    size_t length = 0;
    for (const char *p = picture; *p; p++) {
        if (!cob_in_set(*p, "9svp"))
            return false;
        if (*p != 's')
            without_sign[length++] = *p;
    }
    without_sign[length] = '\0';
    return true;
}

void cob_move_int_alnum(char *target, int32_t target_length, int64_t value, const char *picture)
{
    char edited[COB_NUMERIC_PICTURE_MAX], without_sign[COB_NUMERIC_PICTURE_MAX + 1];
    if (cob_strlen(picture) <= COB_NUMERIC_PICTURE_MAX && unsigned_form(picture, without_sign)) {
        picture = without_sign;
        value = cob_fit_int(value, COB_INTEGER_DIGITS_MAX, 0);
    }
    cob_move_alnum(target, target_length, edited, cob_edit_int(edited, value, picture));
}

void cob_move_float_alnum(char *target, int32_t target_length, double value, const char *picture)
{
    char edited[COB_NUMERIC_PICTURE_MAX], without_sign[COB_NUMERIC_PICTURE_MAX + 1];
    if (cob_strlen(picture) <= COB_NUMERIC_PICTURE_MAX && unsigned_form(picture, without_sign)) {
        picture = without_sign;
        value = value < 0 ? -value : value;
    }
    cob_move_alnum(target, target_length, edited, cob_edit_float(edited, value, picture));
}

int64_t cob_alnum_to_int(const char *source, int32_t length)
{
    return cob_parse_int(source, length);
}

double cob_alnum_to_float(const char *source, int32_t length)
{
    return cob_parse_float(source, length);
}

int32_t cob_compare_alnum(const char *left, int32_t left_length, const char *right, int32_t right_length)
{
    int32_t length = left_length > right_length ? left_length : right_length;
    for (int32_t i = 0; i < length; i++) {
        unsigned char a = i < left_length ? (unsigned char)left[i] : ' ';
        unsigned char b = i < right_length ? (unsigned char)right[i] : ' ';
        if (a != b)
            return a < b ? -1 : 1;
    }
    return 0;
}

/* Letters and blanks up to the item's end or its first NUL; LOWER and
 * UPPER also reject letters of the other case. */
int32_t cob_is_alphabetic(const char *data, int32_t length, int32_t which)
{
    for (int32_t i = 0; i < length && data[i]; i++) {
        char c = data[i];
        bool lower = c >= 'a' && c <= 'z';
        bool upper = c >= 'A' && c <= 'Z';
        if (!lower && !upper && !cob_is_blank(c))
            return 0;
        if ((which == COB_ALPHABETIC_UPPER && lower) || (which == COB_ALPHABETIC_LOWER && upper))
            return 0;
    }
    return 1;
}

/* Howard Hinnant's days_from_civil / civil_from_days. */
int64_t cob_days_from_civil(int year, int month, int day)
{
    int64_t y = month <= 2 ? year - 1 : year;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t year_of_era = y - era * 400;
    int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

void cob_civil_from_days(int64_t days, int *year, int *month, int *day)
{
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t day_of_era = days - era * 146097;
    int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    int64_t month_index = (5 * day_of_year + 2) / 153;
    *day = (int)(day_of_year - (153 * month_index + 2) / 5 + 1);
    *month = (int)(month_index < 10 ? month_index + 3 : month_index - 9);
    *year = (int)(year_of_era + era * 400 + (*month <= 2));
}

int64_t cob_accept_date(void)
{
    cob_os_time now;
    cob_os_local_time(&now);
    return (int64_t)(now.year % 100) * 10000 + now.month * 100 + now.day;
}

int64_t cob_accept_day(void)
{
    cob_os_time now;
    cob_os_local_time(&now);
    int64_t day_of_year = cob_days_from_civil(now.year, now.month, now.day) - cob_days_from_civil(now.year, 1, 1) + 1;
    return (int64_t)(now.year % 100) * 1000 + day_of_year;
}

int64_t cob_accept_time(void)
{
    cob_os_time now;
    cob_os_local_time(&now);
    return (int64_t)now.hour * 1000000 + now.minute * 10000 + now.second * 100 + now.centisecond;
}

int64_t cob_accept_weekday(void)
{
    cob_os_time now;
    cob_os_local_time(&now);
    /* 1970-01-01 was a Thursday (4). */
    int64_t days = cob_days_from_civil(now.year, now.month, now.day);
    int64_t weekday = (days % 7 + 7 + 3) % 7;
    return weekday + 1;
}
