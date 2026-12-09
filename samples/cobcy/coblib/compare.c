/* Comparisons and class tests. */
#include "numeric.h"

static bool is_zero_figurative(const cob_field *field)
{
    return field->attr->type == COB_TYPE_ALL && (field->attr->flags & COB_FLAG_ZERO);
}

static int32_t compare_numbers(const cob_field *left, const cob_field *right)
{
    if (cob_field_is_float(left) || cob_field_is_float(right)) {
        double a = is_zero_figurative(left) ? 0 : cob_get_double(left);
        double b = is_zero_figurative(right) ? 0 : cob_get_double(right);
        return a < b ? -1 : a > b ? 1 : 0;
    }
    cob_decimal a, b;
    cob_decimal_set_field(&a, left);
    cob_decimal_set_field(&b, right);
    return cob_decimal_compare(&a, &b);
}

/* The bytes an operand compares as characters: a numeric one as the digits
 * of its digit positions. */
typedef struct characters {
    const unsigned char *data;
    int32_t size;
    bool repeat;
    unsigned char digits[COB_DECIMAL_DIGITS_MAX];
} characters;

static void as_characters(const cob_field *field, characters *out)
{
    out->repeat = field->attr->type == COB_TYPE_ALL;
    if (cob_field_is_numeric(field)) {
        out->size = cob_numeric_digit_text(field, out->digits);
        out->data = out->digits;
        return;
    }
    out->data = field->data;
    out->size = field->size;
}

static unsigned char character_at(const characters *c, int32_t i)
{
    if (c->repeat)
        return c->size > 0 ? c->data[i % c->size] : ' ';
    return i < c->size ? c->data[i] : ' ';
}

int32_t cob_compare(const cob_field *left, const cob_field *right)
{
    bool left_numeric = cob_field_is_numeric(left) || is_zero_figurative(left);
    bool right_numeric = cob_field_is_numeric(right) || is_zero_figurative(right);
    if (left_numeric && right_numeric && !(is_zero_figurative(left) && is_zero_figurative(right)))
        return compare_numbers(left, right);
    characters a, b;
    as_characters(left, &a);
    as_characters(right, &b);
    int32_t length;
    if (a.repeat && !b.repeat)
        length = b.size;
    else if (b.repeat && !a.repeat)
        length = a.size;
    else
        length = a.size > b.size ? a.size : b.size;
    for (int32_t i = 0; i < length; i++) {
        unsigned char x = character_at(&a, i), y = character_at(&b, i);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

static bool display_is_numeric(const cob_field *field)
{
    const cob_attr *attr = field->attr;
    bool is_signed = attr->flags & COB_FLAG_SIGNED;
    bool leading = attr->flags & COB_FLAG_SIGN_LEADING;
    bool separate = is_signed && (attr->flags & COB_FLAG_SIGN_SEPARATE);
    int32_t first = separate && leading ? 1 : 0;
    int32_t end = separate && !leading ? field->size - 1 : field->size;
    if (separate) {
        unsigned char sign = field->data[leading ? 0 : field->size - 1];
        if (sign != '+' && sign != '-')
            return false;
    }
    for (int32_t i = first; i < end; i++) {
        unsigned char c = field->data[i];
        bool punched = is_signed && !separate && i == (leading ? first : end - 1);
        bool negative;
        if (punched ? cob_overpunch_digit(c, &negative) < 0 : !cob_is_digit(c))
            return false;
    }
    return end > first;
}

static bool packed_is_numeric(const cob_field *field)
{
    for (int32_t i = 0; i < field->size; i++) {
        int high = field->data[i] >> 4, low = field->data[i] & COB_NIBBLE;
        if (high > 9)
            return false;
        if (i + 1 < field->size && low > 9)
            return false;
    }
    int sign = field->size > 0 ? field->data[field->size - 1] & COB_NIBBLE : 0;
    if (field->attr->flags & COB_FLAG_SIGNED)
        return sign == COB_PACKED_PLUS || sign == COB_PACKED_MINUS || sign == COB_PACKED_UNSIGNED;
    return sign == COB_PACKED_UNSIGNED;
}

int32_t cob_is_numeric(const cob_field *field)
{
    switch (field->attr->type) {
    case COB_TYPE_NUMERIC_DISPLAY:
        return display_is_numeric(field);
    case COB_TYPE_NUMERIC_PACKED:
        return packed_is_numeric(field);
    case COB_TYPE_NUMERIC_BINARY:
    case COB_TYPE_NUMERIC_COMP5:
    case COB_TYPE_NUMERIC_FLOAT:
    case COB_TYPE_NUMERIC_DOUBLE:
    case COB_TYPE_NUMERIC_DECIMAL:
        return 1;
    default:
        if (field->size <= 0)
            return 0;
        for (int32_t i = 0; i < field->size; i++)
            if (!cob_is_digit(field->data[i]))
                return 0;
        return 1;
    }
}

int32_t cob_is_alphabetic(const cob_field *field, int32_t which)
{
    for (int32_t i = 0; i < field->size; i++) {
        unsigned char c = field->data[i];
        bool lower = c >= 'a' && c <= 'z', upper = c >= 'A' && c <= 'Z';
        bool ok = c == ' ' || (which == COB_ALPHABETIC_LOWER ? lower : which == COB_ALPHABETIC_UPPER ? upper : lower || upper);
        if (!ok)
            return 0;
    }
    return 1;
}

int32_t cob_is_class(const cob_field *field, const unsigned char *set)
{
    for (int32_t i = 0; i < field->size; i++)
        if (!set[field->data[i]])
            return 0;
    return 1;
}
