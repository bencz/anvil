/* The numbers of a COBOL record's items, as the numeric fields of a table hold them (Clipper's Str() text) and as
 * Clipper's NTX indexes key them.  An item's storage is read and written by numeric.c, the one implementation of the
 * zoned, binary and packed items of coblib. */
#include "rdd_internal.h"
#include "numeric.h"

enum {
    /* Clipper's NTX key of a negative number: each digit d as 0x5C - d. */
    NUMBER_FLIP = 0x5C,
    PACKED_BYTES_MAX = (COB_RDD_DIGITS_MAX + 1) / 2
};

int cob_rdd_item_kind(const cob_rdd_item *item)
{
    switch (item->attr ? item->attr->type : COB_TYPE_ALPHANUMERIC) {
    case COB_TYPE_NUMERIC_DISPLAY:
        return COB_RDD_DISPLAY;
    case COB_TYPE_NUMERIC_BINARY:
    case COB_TYPE_NUMERIC_COMP5:
        return COB_RDD_BINARY;
    case COB_TYPE_NUMERIC_PACKED:
        return COB_RDD_PACKED;
    default:
        return COB_RDD_ALPHANUMERIC;
    }
}

void cob_rdd_item_bytes(const cob_rdd_item *item, const unsigned char *from, unsigned char *to, uint32_t length)
{
    static const uint16_t probe = 1;
    bool native_big = *(const unsigned char *)&probe == 0;
    bool swap = native_big && item->attr && item->attr->type == COB_TYPE_NUMERIC_COMP5;
    for (uint32_t i = 0; i < length; i++)
        to[i] = from[swap ? length - 1 - i : i];
}

static bool is_signed(const cob_rdd_item *item)
{
    return cob_rdd_item_kind(item) != COB_RDD_ALPHANUMERIC && (item->attr->flags & COB_FLAG_SIGNED);
}

static bool separate_sign(const cob_rdd_item *item)
{
    return cob_rdd_item_kind(item) == COB_RDD_DISPLAY && is_signed(item) && (item->attr->flags & COB_FLAG_SIGN_SEPARATE);
}

int32_t cob_rdd_item_scale(const cob_rdd_item *item)
{
    return cob_rdd_item_kind(item) == COB_RDD_ALPHANUMERIC ? 0 : item->attr->scale;
}

/* The digit positions of a numeric item, from its storage. */
static uint32_t item_digits(const cob_rdd_item *item)
{
    uint32_t length = (uint32_t)item->length;
    switch (cob_rdd_item_kind(item)) {
    case COB_RDD_DISPLAY:
        return length - (separate_sign(item) ? 1 : 0);
    case COB_RDD_PACKED:
        return 2 * length - 1;
    case COB_RDD_BINARY:
        /* The unsigned range's digits for both signs: a binary item's numeric field and key have one width. */
        return (uint32_t)cob_binary_digits((int32_t)length, 0);
    default:
        return 0;
    }
}

bool cob_rdd_item_valid(const cob_rdd_item *item)
{
    int kind = cob_rdd_item_kind(item);
    bool separate = separate_sign(item);
    int32_t limit = kind == COB_RDD_DISPLAY ? COB_RDD_DIGITS_MAX + (separate ? 1 : 0)
                    : kind == COB_RDD_PACKED ? PACKED_BYTES_MAX
                    : kind == COB_RDD_BINARY ? COB_BINARY_SIZE_MAX
                    : UINT16_MAX;
    int32_t scale = cob_rdd_item_scale(item);
    return item->length >= (separate ? 2 : 1) && item->length <= limit && scale >= 0 && scale <= (int32_t)item_digits(item);
}

/* The digit of the number's place 10^power ('0' past its digits). */
static char digit_at(const cob_rdd_number *number, int32_t power)
{
    int64_t index = (int64_t)number->count - number->scale - 1 - power;
    return index >= 0 && index < number->count ? number->digits[index] : '0';
}

bool cob_rdd_item_get(const cob_rdd_item *item, const unsigned char *data, cob_rdd_number *number)
{
    bool blank = cob_rdd_item_kind(item) == COB_RDD_DISPLAY;
    for (int32_t i = 0; blank && i < item->length; i++)
        blank = data[i] == ' ';
    cob_field field = { (unsigned char *)data, item->attr, item->length };
    cob_decimal value;
    cob_decimal_set_field(&value, &field);
    char digits[COB_DECIMAL_DIGITS_MAX];
    uint32_t count = (uint32_t)cob_decimal_digits(&value, digits);
    uint32_t width = item_digits(item);
    uint32_t pad = width > count ? width - count : 0;
    cob_fill(number->digits, '0', pad);
    cob_copy(number->digits + pad, digits, count);
    number->count = pad + count;
    number->scale = (uint32_t)value.scale;
    number->negative = value.negative != 0;
    return !blank;
}

void cob_rdd_item_put(const cob_rdd_item *item, unsigned char *data, const cob_rdd_number *number)
{
    cob_attr digits_attr = { COB_TYPE_NUMERIC_DISPLAY, (uint8_t)number->count, (int8_t)number->scale, 0, '$', NULL };
    cob_field digits = { (unsigned char *)number->digits, &digits_attr, (int32_t)number->count };
    cob_decimal value;
    cob_decimal_set_field(&value, &digits);
    value.negative = number->negative && !cob_decimal_is_zero(&value);
    cob_field field = { data, item->attr, item->length };
    cob_decimal_get_field(&value, &field, 0);
}

uint32_t cob_rdd_number_width(const cob_rdd_item *item)
{
    int32_t scale = cob_rdd_item_scale(item);
    int32_t integer = (int32_t)item_digits(item) - scale;
    uint32_t columns = (uint32_t)(integer > 1 ? integer : 1) + (is_signed(item) ? 1 : 0);
    return columns + (scale ? (uint32_t)scale + 1 : 0);
}

void cob_rdd_number_text(const cob_rdd_number *number, uint32_t width, uint32_t decimals, char *out)
{
    uint32_t columns = decimals ? width - decimals - 1 : width;
    int32_t top = (int32_t)number->count - (int32_t)number->scale - 1;
    while (top > 0 && digit_at(number, top) == '0')
        top--;
    if (top < 0)
        top = 0;
    bool nonzero = false;
    for (int32_t p = top; p >= -(int32_t)decimals; p--)
        nonzero = nonzero || digit_at(number, p) != '0';
    bool negative = number->negative && nonzero;
    uint32_t length = (uint32_t)top + 1;
    if (decimals >= width || length + (negative ? 1 : 0) > columns) {
        cob_fill(out, '*', width);
        return;
    }
    cob_fill(out, ' ', columns);
    char *p = out + columns - length;
    for (int32_t power = top; power >= 0; power--)
        *p++ = digit_at(number, power);
    if (negative)
        out[columns - length - 1] = '-';
    if (decimals) {
        out[columns] = '.';
        for (uint32_t i = 0; i < decimals; i++)
            out[columns + 1 + i] = digit_at(number, -1 - (int32_t)i);
    }
}

bool cob_rdd_number_parse(const char *text, uint32_t width, uint32_t decimals, cob_rdd_number *number)
{
    uint32_t scale = decimals < COB_RDD_DIGITS_MAX ? decimals : COB_RDD_DIGITS_MAX;
    uint32_t room = COB_RDD_DIGITS_MAX - scale;
    number->negative = false;
    number->scale = scale;
    uint32_t i = 0;
    while (i < width && text[i] == ' ')
        i++;
    bool blank = i == width;
    if (i < width && (text[i] == '-' || text[i] == '+'))
        number->negative = text[i++] == '-';
    uint32_t integer_count = 0;
    for (; i < width && text[i] >= '0' && text[i] <= '9'; i++) {
        if (room == 0)
            continue;
        if (integer_count == room) {
            cob_copy(number->digits, number->digits + 1, room - 1);
            integer_count--;
        }
        number->digits[integer_count++] = text[i];
    }
    cob_fill(number->digits + integer_count, '0', scale);
    uint32_t fraction = 0;
    if (i < width && text[i] == '.')
        for (i++; i < width && text[i] >= '0' && text[i] <= '9'; i++)
            if (fraction < scale)
                number->digits[integer_count + fraction++] = text[i];
    number->count = integer_count + scale;
    return !blank;
}

void cob_rdd_numeric_key(unsigned char *text, uint32_t width)
{
    bool negative = false;
    for (uint32_t i = 0; i < width; i++)
        negative = negative || text[i] == '-';
    for (uint32_t i = 0; i < width; i++) {
        if (text[i] == ' ' || text[i] == '-')
            text[i] = '0';
        if (negative && text[i] >= '0' && text[i] <= '9')
            text[i] = (unsigned char)(NUMBER_FLIP - text[i]);
    }
}
