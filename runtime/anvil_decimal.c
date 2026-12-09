/* ANVIL's decimal run time: the routines the decimal operations call on a
 * target without decimal instructions (doc/IR.md, "Decimal arithmetic"),
 * and on any target for the shapes its instructions do not take.  A
 * program that uses those operations links this file, built for its target.
 * Freestanding C11: no library function is called.
 *
 * An operand is its storage and a descriptor: precision (1 to 31) in bits
 * 0-7, scale in bits 8-15, the encoding in bits 16-23 (0 packed, 1 zoned
 * with IBM's zones, 2 zoned with ASCII's: anvil_decimal_encoding_t) and bit
 * 24 set for a signed decimal, as anvil_decimal_descriptor builds it
 * (include/anvil/anvil_internal.h; this file is built for the target and
 * includes no ANVIL header).  The arithmetic is exact on the operands'
 * digits; a result is brought to the receiver's scale by dropping the
 * digits past it (toward zero) and to its precision by dropping the
 * high-order digits, which a nonzero result reports.  A receiver may
 * overlap an operand. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    DESC_PRECISION_MASK = 0xFF,
    DESC_SCALE_SHIFT = 8,
    DESC_ENCODING_SHIFT = 16,
    DESC_FIELD_MASK = 0xFF,
    DESC_SIGNED = 1 << 24,
    ENCODING_PACKED = 0,
    ENCODING_ZONED = 1,
    ENCODING_ZONED_ASCII = 2,
    PRECISION_MAX = 31,
    /* A quotient's numerator: a dividend's digits, then as many zeros as the receiver's scale and the divisor's
     * scale ask (31 each at most); a product's digits: both operands'. */
    WORK_DIGITS = 3 * PRECISION_MAX + 1,
    /* Sign nibbles: packed C plus, D minus, F unsigned (B minus too; A and E plus); zoned zones: IBM's F digits with
     * C or D on the last byte, ASCII's 3 with 7 for minus. */
    PACKED_PLUS = 0xC,
    PACKED_MINUS = 0xD,
    PACKED_MINUS_ALTERNATE = 0xB,
    PACKED_UNSIGNED = 0xF,
    IBM_ZONE = 0xF,
    ASCII_ZONE = 0x3,
    ASCII_MINUS_ZONE = 0x7,
    NIBBLE = 0xF,
    NIBBLE_BITS = 4
};

/* A number: its digits, least significant first, at a scale. */
typedef struct number {
    uint8_t digits[WORK_DIGITS];
    int count;
    int scale;
    bool negative;
} number;

typedef struct descriptor {
    int precision;
    int scale;
    int encoding;
    bool is_signed;
} descriptor;

static descriptor decode_descriptor(uint32_t word)
{
    descriptor d;
    d.precision = (int)(word & DESC_PRECISION_MASK);
    d.scale = (int)(word >> DESC_SCALE_SHIFT & DESC_FIELD_MASK);
    d.encoding = (int)(word >> DESC_ENCODING_SHIFT & DESC_FIELD_MASK);
    d.is_signed = (word & DESC_SIGNED) != 0;
    return d;
}

static int packed_size(int precision)
{
    return (precision + 2) / 2;
}

static void clear(number *n)
{
    for (int i = 0; i < WORK_DIGITS; i++)
        n->digits[i] = 0;
    n->count = 0;
    n->scale = 0;
    n->negative = false;
}

/* The count of digits up to the most significant nonzero one. */
static void trim(number *n)
{
    while (n->count > 0 && n->digits[n->count - 1] == 0)
        n->count--;
}

static void read_number(const unsigned char *data, descriptor d, number *n)
{
    clear(n);
    n->scale = d.scale;
    n->count = d.precision;
    if (d.encoding == ENCODING_PACKED) {
        int size = packed_size(d.precision);
        /* Digit nibbles end at the sign; an even precision leaves the first nibble a pad. */
        for (int i = 0; i < d.precision; i++) {
            int nibble = 2 * size - 2 - i;
            unsigned char byte = data[nibble / 2];
            n->digits[i] = (uint8_t)((nibble % 2 ? byte : byte >> NIBBLE_BITS) & NIBBLE);
        }
        unsigned sign = data[size - 1] & NIBBLE;
        n->negative = sign == PACKED_MINUS || sign == PACKED_MINUS_ALTERNATE;
    } else {
        for (int i = 0; i < d.precision; i++)
            n->digits[i] = (uint8_t)(data[d.precision - 1 - i] & NIBBLE);
        unsigned zone = data[d.precision - 1] >> NIBBLE_BITS;
        if (d.encoding == ENCODING_ZONED)
            n->negative = zone == PACKED_MINUS || zone == PACKED_MINUS_ALTERNATE;
        else
            n->negative = zone == ASCII_MINUS_ZONE;
    }
    if (!d.is_signed)
        n->negative = false;
    trim(n);
}

/* `n` at scale `scale`: digits past it dropped, zeros appended below it. */
static void rescale(number *n, int scale)
{
    if (scale < n->scale) {
        int drop = n->scale - scale;
        for (int i = 0; i < WORK_DIGITS; i++)
            n->digits[i] = i + drop < WORK_DIGITS ? n->digits[i + drop] : 0;
        n->count = n->count > drop ? n->count - drop : 0;
    } else if (scale > n->scale) {
        int add = scale - n->scale;
        for (int i = WORK_DIGITS - 1; i >= 0; i--)
            n->digits[i] = i >= add ? n->digits[i - add] : 0;
        n->count = n->count ? n->count + add : 0;
    }
    n->scale = scale;
    trim(n);
}

/* Writes `n` (at the receiver's scale) to the receiver; whether nonzero high-order digits did not fit. */
static bool write_number(unsigned char *data, descriptor d, const number *n)
{
    bool negative = d.is_signed && n->negative;
    bool overflow = n->count > d.precision;
    bool zero = true;
    for (int i = 0; i < d.precision && i < n->count; i++)
        if (n->digits[i])
            zero = false;
    if (zero)
        negative = false;
    if (d.encoding == ENCODING_PACKED) {
        int size = packed_size(d.precision);
        for (int i = 0; i < size; i++)
            data[i] = 0;
        for (int i = 0; i < d.precision; i++) {
            int nibble = 2 * size - 2 - i;
            unsigned digit = i < n->count ? n->digits[i] : 0;
            data[nibble / 2] |= (unsigned char)(nibble % 2 ? digit : digit << NIBBLE_BITS);
        }
        unsigned sign = !d.is_signed ? PACKED_UNSIGNED : negative ? PACKED_MINUS : PACKED_PLUS;
        data[size - 1] |= (unsigned char)sign;
    } else {
        unsigned zone = d.encoding == ENCODING_ZONED ? IBM_ZONE : ASCII_ZONE;
        for (int i = 0; i < d.precision; i++) {
            unsigned digit = i < n->count ? n->digits[i] : 0;
            data[d.precision - 1 - i] = (unsigned char)(zone << NIBBLE_BITS | digit);
        }
        if (d.is_signed) {
            unsigned last = d.encoding == ENCODING_ZONED ? (negative ? PACKED_MINUS : PACKED_PLUS) : (negative ? ASCII_MINUS_ZONE : ASCII_ZONE);
            data[d.precision - 1] = (unsigned char)(last << NIBBLE_BITS | (data[d.precision - 1] & NIBBLE));
        }
    }
    return overflow;
}

static int compare_magnitude(const number *a, const number *b)
{
    if (a->count != b->count)
        return a->count < b->count ? -1 : 1;
    for (int i = a->count - 1; i >= 0; i--)
        if (a->digits[i] != b->digits[i])
            return a->digits[i] < b->digits[i] ? -1 : 1;
    return 0;
}

/* *a = |a| + |b| (the same scale). */
static void add_magnitude(number *a, const number *b)
{
    int carry = 0;
    int count = a->count > b->count ? a->count : b->count;
    for (int i = 0; i < count || carry; i++) {
        int sum = a->digits[i] + (i < b->count ? b->digits[i] : 0) + carry;
        a->digits[i] = (uint8_t)(sum % 10);
        carry = sum / 10;
        if (i + 1 > a->count)
            a->count = i + 1;
    }
    trim(a);
}

/* *a = |a| - |b|, |a| >= |b| (the same scale). */
static void subtract_magnitude(number *a, const number *b)
{
    int borrow = 0;
    for (int i = 0; i < a->count; i++) {
        int difference = a->digits[i] - (i < b->count ? b->digits[i] : 0) - borrow;
        borrow = difference < 0;
        a->digits[i] = (uint8_t)(difference + (borrow ? 10 : 0));
    }
    trim(a);
}

/* a + b, or a - b when `subtract`: both at the larger scale, exact. */
static void add_numbers(number *a, number *b, bool subtract)
{
    int scale = a->scale > b->scale ? a->scale : b->scale;
    rescale(a, scale);
    rescale(b, scale);
    bool b_negative = subtract ? !b->negative : b->negative;
    if (a->negative == b_negative) {
        add_magnitude(a, b);
        return;
    }
    if (compare_magnitude(a, b) >= 0)
        subtract_magnitude(a, b);
    else {
        number difference = *b;
        subtract_magnitude(&difference, a);
        difference.negative = b_negative;
        *a = difference;
    }
}

static void multiply_numbers(number *a, const number *b)
{
    number product;
    clear(&product);
    for (int i = 0; i < a->count; i++) {
        int carry = 0;
        for (int j = 0; j < b->count || carry; j++) {
            int sum = product.digits[i + j] + a->digits[i] * (j < b->count ? b->digits[j] : 0) + carry;
            product.digits[i + j] = (uint8_t)(sum % 10);
            carry = sum / 10;
        }
    }
    product.count = a->count + b->count + 1;
    product.scale = a->scale + b->scale;
    product.negative = a->negative != b->negative;
    trim(&product);
    *a = product;
}

/* The quotient of |n| by |b|, truncated: long division, a digit of the quotient at a time. */
static void divide_magnitude(number *n, const number *b)
{
    number quotient;
    number remainder;
    clear(&quotient);
    clear(&remainder);
    for (int i = n->count - 1; i >= 0; i--) {
        for (int k = remainder.count; k > 0; k--)
            remainder.digits[k] = remainder.digits[k - 1];
        remainder.digits[0] = n->digits[i];
        remainder.count++;
        trim(&remainder);
        int digit = 0;
        while (compare_magnitude(&remainder, b) >= 0) {
            subtract_magnitude(&remainder, b);
            digit++;
        }
        quotient.digits[i] = (uint8_t)digit;
    }
    quotient.count = n->count;
    trim(&quotient);
    for (int i = 0; i < WORK_DIGITS; i++)
        n->digits[i] = quotient.digits[i];
    n->count = quotient.count;
}

static int32_t store(void *dst, uint32_t dst_desc, number *n)
{
    descriptor d = decode_descriptor(dst_desc);
    rescale(n, d.scale);
    return write_number(dst, d, n);
}

int32_t __anvil_decimal_add(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc)
{
    number x;
    number y;
    read_number(a, decode_descriptor(a_desc), &x);
    read_number(b, decode_descriptor(b_desc), &y);
    add_numbers(&x, &y, false);
    return store(dst, dst_desc, &x);
}

int32_t __anvil_decimal_sub(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc)
{
    number x;
    number y;
    read_number(a, decode_descriptor(a_desc), &x);
    read_number(b, decode_descriptor(b_desc), &y);
    add_numbers(&x, &y, true);
    return store(dst, dst_desc, &x);
}

int32_t __anvil_decimal_mul(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc)
{
    number x;
    number y;
    read_number(a, decode_descriptor(a_desc), &x);
    read_number(b, decode_descriptor(b_desc), &y);
    multiply_numbers(&x, &y);
    return store(dst, dst_desc, &x);
}

/* The quotient at the receiver's scale, truncated: a's digits times 10^(dst scale - a scale + b scale), divided by
 * b's digits.  A zero divisor leaves the receiver as it is. */
int32_t __anvil_decimal_div(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc)
{
    number x;
    number y;
    descriptor d = decode_descriptor(dst_desc);
    read_number(a, decode_descriptor(a_desc), &x);
    read_number(b, decode_descriptor(b_desc), &y);
    if (y.count == 0)
        return 1;
    bool negative = x.negative != y.negative;
    /* rescale moves the digits and keeps the value's scale apart: here the shift alone counts. */
    int shift = d.scale - x.scale + y.scale;
    int target = x.scale + shift;
    rescale(&x, target);
    divide_magnitude(&x, &y);
    x.scale = d.scale;
    x.negative = negative;
    return write_number(dst, d, &x);
}

int32_t __anvil_decimal_move(void *dst, uint32_t dst_desc, const void *src, uint32_t src_desc)
{
    number x;
    read_number(src, decode_descriptor(src_desc), &x);
    return store(dst, dst_desc, &x);
}

int32_t __anvil_decimal_compare(const void *a, uint32_t a_desc, const void *b, uint32_t b_desc)
{
    number x;
    number y;
    read_number(a, decode_descriptor(a_desc), &x);
    read_number(b, decode_descriptor(b_desc), &y);
    int scale = x.scale > y.scale ? x.scale : y.scale;
    rescale(&x, scale);
    rescale(&y, scale);
    bool x_negative = x.negative && x.count > 0;
    bool y_negative = y.negative && y.count > 0;
    if (x_negative != y_negative)
        return x_negative ? -1 : 1;
    int order = compare_magnitude(&x, &y);
    return x_negative ? -order : order;
}

/* The digits as an integer (the value times 10^scale); a precision of 18 at most. */
int64_t __anvil_decimal_to_int(const void *src, uint32_t desc)
{
    number x;
    read_number(src, decode_descriptor(desc), &x);
    int64_t value = 0;
    for (int i = x.count - 1; i >= 0; i--)
        value = value * 10 + x.digits[i];
    return x.negative ? -value : value;
}

/* An integer as the digits of the receiver (the value divided by 10^scale). */
int32_t __anvil_decimal_from_int(void *dst, uint32_t desc, int64_t value)
{
    number x;
    clear(&x);
    descriptor d = decode_descriptor(desc);
    x.scale = d.scale;
    x.negative = value < 0;
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    while (magnitude) {
        x.digits[x.count++] = (uint8_t)(magnitude % 10);
        magnitude /= 10;
    }
    return write_number(dst, d, &x);
}
