/* The intrinsic functions (ISO 1989 intrinsic function module, and TRIM). */
#include "numeric.h"

typedef struct result_slot {
    cob_field field;
    cob_attr attr;
    cob_decimal decimal;
    double number;
    unsigned char *buffer;
    int32_t capacity;
} result_slot;

/* The ring of results: each slot allocated once, so that growing the ring moves none. */
static result_slot **slots;
static int32_t slot_count;
static int32_t next_slot;
static uint64_t random_state = 0x2545f4914f6cdd1dULL;

/* The day number of 1600-12-31 in cob_days_from_civil's count (days from 1970-01-01: a negative number): the day
 * before the standard's integer date 1. */
static int64_t integer_date_base(void)
{
    return cob_days_from_civil(1600, 12, 31);
}

void cob_function_reserve(int32_t count)
{
    if (count <= slot_count)
        return;
    result_slot **grown = cob_alloc((size_t)count * sizeof *grown);
    for (int32_t i = 0; i < count; i++) {
        if (i < slot_count)
            grown[i] = slots[i];
        else {
            grown[i] = cob_alloc(sizeof *grown[i]);
            cob_fill(grown[i], 0, sizeof *grown[i]);
        }
    }
    cob_free(slots);
    slots = grown;
    slot_count = count;
}

static result_slot *take_slot(void)
{
    if (slot_count == 0)
        cob_function_reserve(1);
    result_slot *slot = slots[next_slot];
    next_slot = (next_slot + 1) % slot_count;
    slot->field.attr = &slot->attr;
    cob_fill(&slot->attr, 0, sizeof slot->attr);
    return slot;
}

static cob_field *decimal_result(const cob_decimal *value)
{
    result_slot *slot = take_slot();
    slot->decimal = *value;
    if (slot->decimal.state == COB_DECIMAL_OK)
        cob_decimal_normalize(&slot->decimal);
    if (slot->decimal.scale > COB_DECIMAL_PRECISION || slot->decimal.scale < -COB_DECIMAL_PRECISION)
        cob_decimal_rescale(&slot->decimal, slot->decimal.scale > 0 ? COB_DECIMAL_PRECISION : 0, 0);
    /* An integer part past 38 digits (128 bits hold 39) is past the precision of decimals: no value.  Decimals past it
     * leave a value, which a store rounds or truncates. */
    char digits[COB_DECIMAL_DIGITS_MAX];
    if (slot->decimal.state == COB_DECIMAL_OK && cob_decimal_digits(&slot->decimal, digits) - slot->decimal.scale > COB_DECIMAL_PRECISION)
        slot->decimal.state = COB_DECIMAL_OVERFLOW;
    /* A result without a value stays one: its store is a size error (cob_decimal_get_field), any other use a
     * run-time error (cob_decimal_require_value). */
    if (slot->decimal.state != COB_DECIMAL_OK) {
        uint8_t state = slot->decimal.state;
        cob_decimal_set_zero(&slot->decimal);
        slot->decimal.state = state;
    }
    slot->attr.type = COB_TYPE_NUMERIC_DECIMAL;
    slot->attr.digits = COB_DECIMAL_PRECISION;
    slot->attr.scale = (int8_t)slot->decimal.scale;
    slot->attr.flags = COB_FLAG_SIGNED;
    slot->field.data = (unsigned char *)&slot->decimal;
    slot->field.size = (int32_t)sizeof slot->decimal;
    return &slot->field;
}

static cob_field *integer_result(int64_t value)
{
    cob_decimal d;
    cob_decimal_set_int(&d, value, 0);
    return decimal_result(&d);
}

static cob_field *double_result(double value)
{
    result_slot *slot = take_slot();
    slot->number = value - value == 0 ? value : 0;
    slot->attr.type = COB_TYPE_NUMERIC_DOUBLE;
    slot->attr.flags = COB_FLAG_SIGNED;
    slot->field.data = (unsigned char *)&slot->number;
    slot->field.size = (int32_t)sizeof slot->number;
    return &slot->field;
}

static result_slot *text_slot(int32_t size)
{
    result_slot *slot = take_slot();
    if (slot->capacity < size || !slot->buffer) {
        cob_free(slot->buffer);
        slot->capacity = size < 64 ? 64 : size;
        slot->buffer = cob_alloc((size_t)slot->capacity);
    }
    slot->attr.type = COB_TYPE_ALPHANUMERIC;
    slot->field.data = slot->buffer;
    slot->field.size = size;
    return slot;
}

static cob_field *text_result(const unsigned char *data, int32_t size)
{
    result_slot *slot = text_slot(size);
    cob_copy(slot->buffer, data, (size_t)size);
    return &slot->field;
}

/* An argument's value without the zeros that end its fraction (an
 * intermediate result has many), so that squares and products keep their
 * digits. */
static void argument_decimal(const cob_field *argument, cob_decimal *out)
{
    cob_decimal_set_field(out, argument);
    cob_decimal_normalize(out);
}

static int64_t argument_int(const cob_field *argument)
{
    return cob_get_integer(argument);
}

static double argument_double(const cob_field *argument)
{
    return cob_get_double(argument);
}

static bool valid_date(int64_t year, int64_t month, int64_t day)
{
    static const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 1601 || year > 9999 || month < 1 || month > 12 || day < 1)
        return false;
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= lengths[month - 1] + (month == 2 && leap);
}

static int64_t integer_of_date(int64_t date)
{
    int64_t year = date / 10000, month = date / 100 % 100, day = date % 100;
    if (!valid_date(year, month, day))
        return 0;
    return cob_days_from_civil((int)year, (int)month, (int)day) - integer_date_base();
}

static int64_t integer_of_day(int64_t date)
{
    int64_t year = date / 1000, day = date % 1000;
    if (!valid_date(year, 1, 1) || day < 1 || day > 365 + valid_date(year, 2, 29))
        return 0;
    return cob_days_from_civil((int)year, 1, 1) - integer_date_base() + day - 1;
}

/* The highest integer date, 9999-12-31. */
enum { INTEGER_DATE_MAX = 3067671 };

static bool civil_of_integer(int64_t days, int *year, int *month, int *day)
{
    if (days < 1 || days > INTEGER_DATE_MAX)
        return false;
    cob_civil_from_days(days + integer_date_base(), year, month, day);
    return true;
}

/* A two-digit year in the window ending `window` years after `current`. */
enum { WINDOW_FIRST_YEAR = 1700, WINDOW_LAST_YEAR = 9999 };

static int64_t window_year(int64_t two_digits, int64_t window, int64_t current)
{
    int64_t last = current + window;
    return last - ((last % 100 - two_digits) % 100 + 100) % 100;
}

static int64_t current_year(void)
{
    cob_os_time now;
    cob_os_local_time(&now);
    return now.year;
}

static cob_field *current_date(void)
{
    cob_os_time now;
    cob_os_local_time(&now);
    int values[] = {now.year, now.month, now.day, now.hour, now.minute, now.second, now.centisecond};
    int widths[] = {4, 2, 2, 2, 2, 2, 2};
    unsigned char text[COB_DATE_TIME_SIZE];
    int32_t at = 0;
    for (int i = 0; i < 7; i++) {
        cob_padded_digits((uint64_t)values[i], widths[i], text + at);
        at += widths[i];
    }
    /* No offset from UTC is known: zeros. */
    cob_fill(text + at, '0', (size_t)(COB_DATE_TIME_SIZE - at));
    return text_result(text, COB_DATE_TIME_SIZE);
}

static cob_field *change_case(const cob_field *argument, bool upper)
{
    result_slot *slot = text_slot(argument->size);
    for (int32_t i = 0; i < argument->size; i++)
        slot->buffer[i] = (unsigned char)(upper ? cob_to_upper(argument->data[i]) : cob_to_lower(argument->data[i]));
    return &slot->field;
}

static cob_field *trim(const cob_field *argument, bool leading, bool trailing)
{
    int32_t first = 0, end = argument->size;
    while (leading && first < end && argument->data[first] == ' ')
        first++;
    while (trailing && end > first && argument->data[end - 1] == ' ')
        end--;
    return text_result(argument->data + first, end - first);
}

static bool all_numeric(int32_t count, cob_field **arguments)
{
    for (int32_t i = 0; i < count; i++)
        if (!cob_field_is_numeric(arguments[i]))
            return false;
    return true;
}

/* The position (from 0) of the largest or the smallest argument, the
 * leftmost of equal ones. */
static int32_t extreme(int32_t count, cob_field **arguments, bool largest)
{
    int32_t best = 0;
    for (int32_t i = 1; i < count; i++) {
        int32_t order = cob_compare(arguments[i], arguments[best]);
        if (largest ? order > 0 : order < 0)
            best = i;
    }
    return best;
}

static cob_field *copy_argument(const cob_field *argument, bool numeric)
{
    if (numeric) {
        cob_decimal d;
        argument_decimal(argument, &d);
        return decimal_result(&d);
    }
    return text_result(argument->data, argument->size);
}

static void sum_of(int32_t count, cob_field **arguments, cob_decimal *sum)
{
    cob_decimal_set_zero(sum);
    for (int32_t i = 0; i < count; i++) {
        cob_decimal d;
        argument_decimal(arguments[i], &d);
        cob_decimal_add(sum, &d);
    }
}

static void mean_of(int32_t count, cob_field **arguments, cob_decimal *mean)
{
    sum_of(count, arguments, mean);
    cob_decimal n;
    cob_decimal_set_int(&n, count, 0);
    cob_decimal_divide_precise(mean, &n);
}

/* The population variance as (n * sum(x^2) - sum(x)^2) / n^2: exact sums and one division (the deviations from a mean
 * of many decimals, squared, would pass 38 digits). */
static void variance_of(int32_t count, cob_field **arguments, cob_decimal *variance)
{
    cob_decimal sum;
    cob_decimal_set_zero(&sum);
    cob_decimal_set_zero(variance);
    for (int32_t i = 0; i < count; i++) {
        cob_decimal d;
        argument_decimal(arguments[i], &d);
        cob_decimal_add(&sum, &d);
        cob_decimal_multiply(&d, &d);
        cob_decimal_add(variance, &d);
    }
    cob_decimal n;
    cob_decimal_set_int(&n, count, 0);
    cob_decimal_multiply(variance, &n);
    cob_decimal_multiply(&sum, &sum);
    cob_decimal_subtract(variance, &sum);
    cob_decimal_multiply(&n, &n);
    cob_decimal_divide_precise(variance, &n);
}

static cob_field *median(int32_t count, cob_field **arguments)
{
    cob_decimal *values = cob_alloc((size_t)count * sizeof *values);
    for (int32_t i = 0; i < count; i++) {
        cob_decimal d;
        argument_decimal(arguments[i], &d);
        int32_t j = i;
        while (j > 0 && cob_decimal_compare(&values[j - 1], &d) > 0) {
            values[j] = values[j - 1];
            j--;
        }
        values[j] = d;
    }
    cob_decimal result = values[count / 2];
    if (count % 2 == 0) {
        cob_decimal two;
        cob_decimal_set_int(&two, 2, 0);
        cob_decimal_add(&result, &values[count / 2 - 1]);
        cob_decimal_divide_precise(&result, &two);
    }
    cob_free(values);
    return decimal_result(&result);
}

/* MOD (floor) and REM (truncation): a - b * INTEGER(a / b). */
static cob_field *modulo(const cob_field *left, const cob_field *right, bool floor)
{
    cob_decimal a, b;
    argument_decimal(left, &a);
    argument_decimal(right, &b);
    if (cob_decimal_is_zero(&b))
        return integer_result(0);
    /* The quotient truncated to an integer (exact, whatever its digits), the remainder a - b * q; MOD moves a
     * remainder of the other sign than b by b (the floored quotient's). */
    cob_decimal quotient = a;
    cob_decimal_divide(&quotient, &b, 0);
    cob_decimal_truncate(&quotient, false);
    cob_decimal_multiply(&quotient, &b);
    cob_decimal_subtract(&a, &quotient);
    bool a_negative = a.negative && !cob_decimal_is_zero(&a);
    if (floor && !cob_decimal_is_zero(&a) && a_negative != (b.negative != 0))
        cob_decimal_add(&a, &b);
    return decimal_result(&a);
}

static cob_field *factorial(int64_t n)
{
    cob_decimal result;
    cob_decimal_set_int(&result, 1, 0);
    if (n < 0)
        return integer_result(0);
    for (int64_t i = 2; i <= n && result.state == COB_DECIMAL_OK; i++) {
        cob_decimal factor;
        cob_decimal_set_int(&factor, i, 0);
        cob_decimal_multiply(&result, &factor);
    }
    return decimal_result(&result);
}

static cob_field *constant(const char *digits)
{
    cob_decimal d;
    cob_decimal_from_text(&d, (const unsigned char *)digits, (int32_t)cob_strlen(digits), 0);
    return decimal_result(&d);
}

static double arcsine(double x)
{
    if (x >= 1)
        return cob_math_pi / 2;
    if (x <= -1)
        return -cob_math_pi / 2;
    return cob_math_atan(x / cob_math_sqrt(1 - x * x));
}

static cob_field *numval_c(int32_t count, cob_field **arguments)
{
    const cob_field *text = arguments[0];
    const cob_field *currency = count > 1 ? arguments[1] : NULL;
    unsigned char *copy = cob_alloc((size_t)text->size + 1);
    int32_t length = 0;
    for (int32_t i = 0; i < text->size; i++) {
        if (currency && currency->size > 0 && i + currency->size <= text->size &&
            cob_memcmp(text->data + i, currency->data, (size_t)currency->size) == 0) {
            i += currency->size - 1;
            continue;
        }
        copy[length++] = text->data[i];
    }
    cob_decimal d;
    cob_decimal_from_text(&d, copy, length, (text->attr->flags & COB_FLAG_DECIMAL_COMMA) != 0);
    cob_free(copy);
    return decimal_result(&d);
}

static cob_field *present_value(int32_t count, cob_field **arguments)
{
    double rate = argument_double(arguments[0]);
    double factor = 1, sum = 0;
    for (int32_t i = 1; i < count; i++) {
        factor *= 1 + rate;
        /* A rate of -1 has no present value (a division by zero). */
        if (factor == 0)
            return double_result(0);
        sum += argument_double(arguments[i]) / factor;
    }
    return double_result(sum);
}

static double next_random(void)
{
    random_state = random_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (double)(random_state >> 11) * (1.0 / COB_TWO_TO_53);
}

cob_field *cob_function(int32_t function, int32_t count, cob_field **arguments)
{
    cob_decimal d;
    /* An arithmetic expression without a value (a division by zero, a result past 38 digits) is no argument: the
     * standard's EC-ARGUMENT-FUNCTION condition, fatal here. */
    for (int32_t i = 0; i < count; i++)
        if (arguments[i]->attr->type == COB_TYPE_NUMERIC_DECIMAL) {
            cob_decimal_set_field(&d, arguments[i]);
            if (d.state != COB_DECIMAL_OK)
                cob_runtime_error("a function argument has no value (a division by zero or a result past 38 digits)");
        }
    switch (function) {
    case COB_FN_ABS:
        argument_decimal(arguments[0], &d);
        d.negative = 0;
        return decimal_result(&d);
    case COB_FN_ACOS:
        return double_result(cob_math_pi / 2 - arcsine(argument_double(arguments[0])));
    case COB_FN_ANNUITY: {
        double rate = argument_double(arguments[0]), periods = argument_double(arguments[1]);
        if (rate == 0)
            return double_result(periods == 0 ? 0 : 1 / periods);
        double power;
        if (!cob_math_pow(1 + rate, -periods, &power) || power == 1)
            return double_result(0);
        return double_result(rate / (1 - power));
    }
    case COB_FN_ASIN:
        return double_result(arcsine(argument_double(arguments[0])));
    case COB_FN_ATAN:
        return double_result(cob_math_atan(argument_double(arguments[0])));
    case COB_FN_CHAR: {
        /* The character of ordinal n is n - 1, taken modulo 256 for an ordinal outside 1 to 256. */
        unsigned char c = (unsigned char)((uint64_t)argument_int(arguments[0]) - 1);
        return text_result(&c, 1);
    }
    case COB_FN_COS:
        return double_result(cob_math_cos(argument_double(arguments[0])));
    case COB_FN_CURRENT_DATE:
        return current_date();
    case COB_FN_DATE_OF_INTEGER:
    case COB_FN_DAY_OF_INTEGER: {
        int year, month, day;
        if (!civil_of_integer(argument_int(arguments[0]), &year, &month, &day))
            return integer_result(0);
        if (function == COB_FN_DATE_OF_INTEGER)
            return integer_result((int64_t)year * 10000 + month * 100 + day);
        return integer_result((int64_t)year * 1000 + cob_days_from_civil(year, month, day) - cob_days_from_civil(year, 1, 1) + 1);
    }
    case COB_FN_DATE_TO_YYYYMMDD:
    case COB_FN_DAY_TO_YYYYDDD: {
        int64_t value = argument_int(arguments[0]);
        int64_t window = count > 1 ? argument_int(arguments[1]) : 50;
        int64_t year = count > 2 ? argument_int(arguments[2]) : current_year();
        int64_t unit = function == COB_FN_DATE_TO_YYYYMMDD ? 10000 : 1000;
        /* The year and the window's end, year + window, lie from 1700 to 9999 (ISO 1989); else the result is 0. */
        if (year < WINDOW_FIRST_YEAR || year > WINDOW_LAST_YEAR || window < WINDOW_FIRST_YEAR - year || window > WINDOW_LAST_YEAR - year)
            return integer_result(0);
        return integer_result(window_year(value / unit, window, year) * unit + value % unit);
    }
    case COB_FN_E:
        return constant("2.7182818284590452353602874713526625");
    case COB_FN_EXP: {
        double power;
        return double_result(cob_math_exp(argument_double(arguments[0]), &power) ? power : 0);
    }
    case COB_FN_EXP10: {
        double power;
        return double_result(cob_math_pow(10, argument_double(arguments[0]), &power) ? power : 0);
    }
    case COB_FN_FACTORIAL:
        return factorial(argument_int(arguments[0]));
    case COB_FN_FRACTION_PART: {
        argument_decimal(arguments[0], &d);
        cob_decimal whole = d;
        cob_decimal_truncate(&whole, false);
        cob_decimal_subtract(&d, &whole);
        return decimal_result(&d);
    }
    case COB_FN_INTEGER:
    case COB_FN_INTEGER_PART:
        argument_decimal(arguments[0], &d);
        cob_decimal_truncate(&d, function == COB_FN_INTEGER);
        return decimal_result(&d);
    case COB_FN_INTEGER_OF_DATE:
        return integer_result(integer_of_date(argument_int(arguments[0])));
    case COB_FN_INTEGER_OF_DAY:
        return integer_result(integer_of_day(argument_int(arguments[0])));
    case COB_FN_LENGTH:
        return integer_result(arguments[0]->size);
    case COB_FN_LOG: {
        double x = argument_double(arguments[0]);
        return double_result(x > 0 ? cob_math_log(x) : 0);
    }
    case COB_FN_LOG10: {
        double x = argument_double(arguments[0]);
        return double_result(x > 0 ? cob_math_log(x) / cob_math_log(10) : 0);
    }
    case COB_FN_LOWER_CASE:
        return change_case(arguments[0], false);
    case COB_FN_UPPER_CASE:
        return change_case(arguments[0], true);
    case COB_FN_MAX:
    case COB_FN_MIN:
        return copy_argument(arguments[extreme(count, arguments, function == COB_FN_MAX)], all_numeric(count, arguments));
    case COB_FN_ORD_MAX:
    case COB_FN_ORD_MIN:
        return integer_result(extreme(count, arguments, function == COB_FN_ORD_MAX) + 1);
    case COB_FN_MEAN:
        mean_of(count, arguments, &d);
        return decimal_result(&d);
    case COB_FN_MEDIAN:
        return median(count, arguments);
    case COB_FN_MIDRANGE: {
        cob_decimal low, two;
        argument_decimal(arguments[extreme(count, arguments, true)], &d);
        argument_decimal(arguments[extreme(count, arguments, false)], &low);
        cob_decimal_add(&d, &low);
        cob_decimal_set_int(&two, 2, 0);
        cob_decimal_divide_precise(&d, &two);
        return decimal_result(&d);
    }
    case COB_FN_RANGE: {
        cob_decimal low;
        argument_decimal(arguments[extreme(count, arguments, true)], &d);
        argument_decimal(arguments[extreme(count, arguments, false)], &low);
        cob_decimal_subtract(&d, &low);
        return decimal_result(&d);
    }
    case COB_FN_MOD:
        return modulo(arguments[0], arguments[1], true);
    case COB_FN_REM:
        return modulo(arguments[0], arguments[1], false);
    case COB_FN_NUMVAL:
        cob_decimal_from_text(&d, arguments[0]->data, arguments[0]->size, (arguments[0]->attr->flags & COB_FLAG_DECIMAL_COMMA) != 0);
        return decimal_result(&d);
    case COB_FN_NUMVAL_C:
        return numval_c(count, arguments);
    case COB_FN_ORD:
        return integer_result(arguments[0]->size > 0 ? arguments[0]->data[0] + 1 : 1);
    case COB_FN_PI:
        return constant("3.1415926535897932384626433832795029");
    case COB_FN_PRESENT_VALUE:
        return present_value(count, arguments);
    case COB_FN_RANDOM:
        if (count > 0)
            random_state = (uint64_t)argument_int(arguments[0]) * 2654435761ULL + 1;
        return double_result(next_random());
    case COB_FN_REVERSE: {
        result_slot *slot = text_slot(arguments[0]->size);
        for (int32_t i = 0; i < arguments[0]->size; i++)
            slot->buffer[i] = arguments[0]->data[arguments[0]->size - 1 - i];
        return &slot->field;
    }
    case COB_FN_SIGN:
        argument_decimal(arguments[0], &d);
        return integer_result(cob_decimal_is_zero(&d) ? 0 : d.negative ? -1 : 1);
    case COB_FN_SIN:
        return double_result(cob_math_sin(argument_double(arguments[0])));
    case COB_FN_SQRT: {
        double x = argument_double(arguments[0]);
        return double_result(x >= 0 ? cob_math_sqrt(x) : 0);
    }
    case COB_FN_STANDARD_DEVIATION:
        variance_of(count, arguments, &d);
        return double_result(cob_math_sqrt(cob_decimal_get_double(&d)));
    case COB_FN_SUM:
        sum_of(count, arguments, &d);
        return decimal_result(&d);
    case COB_FN_TAN: {
        double x = argument_double(arguments[0]);
        return double_result(cob_math_sin(x) / cob_math_cos(x));
    }
    case COB_FN_TRIM:
        return trim(arguments[0], true, true);
    case COB_FN_TRIM_LEADING:
        return trim(arguments[0], true, false);
    case COB_FN_TRIM_TRAILING:
        return trim(arguments[0], false, true);
    case COB_FN_VARIANCE:
        variance_of(count, arguments, &d);
        return decimal_result(&d);
    case COB_FN_WHEN_COMPILED:
        return text_result(arguments[0]->data, arguments[0]->size);
    default:
        cob_runtime_error("unknown intrinsic function");
    }
}
