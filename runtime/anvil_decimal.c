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
 * overlap an operand.
 *
 * A number's digits are packed BCD in machine words (a digit a nibble, the
 * least significant first), so a packed operand is read and written a byte
 * of two digits at a time.  Words are added with every digit's carry found
 * at once: six is added to each digit of one addend, the words are summed
 * in binary, and six is taken back from each digit that did not carry
 * (sum ^ addend ^ addend has a carry's bit at each digit it entered); a
 * difference adds the nines' complement and one.  Products and quotients
 * work a digit of the multiplier or quotient at a time against the nine
 * multiples of the other operand. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The widest word the target's registers hold. */
#if UINTPTR_MAX > 0xFFFFFFFFu
typedef uint64_t word;
#else
typedef uint32_t word;
#endif

/* A one in every digit of a word: 0x11...1. */
#define ONES ((word)-1 / NIBBLE)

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
    NIBBLE_BITS = 4,
    BYTE_BITS = 8,
    RADIX = 10,
    /* What each digit's bias and nines' complement add. */
    DIGIT_BIAS = 6,
    DIGIT_NINE = 9,
    WORD_BITS = (int)sizeof(word) * BYTE_BITS,
    WORD_DIGITS = WORD_BITS / NIBBLE_BITS,
    WORK_WORDS = (WORK_DIGITS + WORD_DIGITS - 1) / WORD_DIGITS
};

/* A number: its digits at a scale; the words from `used` on are zero. */
typedef struct number {
    word digits[WORK_WORDS];
    int used;
    int scale;
    bool negative;
} number;

typedef struct descriptor {
    int precision;
    int scale;
    int encoding;
    bool is_signed;
} descriptor;

static descriptor decode_descriptor(uint32_t value)
{
    descriptor d;
    d.precision = (int)(value & DESC_PRECISION_MASK);
    d.scale = (int)(value >> DESC_SCALE_SHIFT & DESC_FIELD_MASK);
    d.encoding = (int)(value >> DESC_ENCODING_SHIFT & DESC_FIELD_MASK);
    d.is_signed = (value & DESC_SIGNED) != 0;
    return d;
}

static int packed_size(int precision)
{
    return (int)(((unsigned)precision + 2) / 2);
}

static int words_for(int count)
{
    return (int)(((unsigned)count + WORD_DIGITS - 1) / WORD_DIGITS);
}

static void clear(number *n)
{
    for (int i = 0; i < WORK_WORDS; i++)
        n->digits[i] = 0;
    n->used = 0;
    n->scale = 0;
    n->negative = false;
}

static unsigned digit_at(const number *n, int index)
{
    return (unsigned)(n->digits[index / WORD_DIGITS] >> index % WORD_DIGITS * NIBBLE_BITS) & NIBBLE;
}

/* Digit `index`, zero until now, set to `digit`. */
static void put_digit(number *n, int index, unsigned digit)
{
    n->digits[index / WORD_DIGITS] |= (word)digit << index % WORD_DIGITS * NIBBLE_BITS;
}

/* The used count made exact: no zero word at its top. */
static void trim(number *n)
{
    while (n->used > 0 && n->digits[n->used - 1] == 0)
        n->used--;
}

static bool is_zero(const number *n)
{
    for (int i = 0; i < n->used; i++)
        if (n->digits[i])
            return false;
    return true;
}

/* The count of digits up to the most significant nonzero one. */
static int digit_count(const number *n)
{
    int top = n->used;
    while (top > 0 && n->digits[top - 1] == 0)
        top--;
    if (top == 0)
        return 0;
    int count = top * WORD_DIGITS;
    while (digit_at(n, count - 1) == 0)
        count--;
    return count;
}

/* The big-endian integer of `count` bytes, a word's at most. */
static word big_endian_word(const unsigned char *bytes, int count)
{
    word value = 0;
    for (int i = 0; i < count; i++)
        value = value << BYTE_BITS | bytes[i];
    return value;
}

/* The digits shifted up by `count` (times 10^count), the words past the work area never reached. */
static void shift_up(number *n, int count)
{
    if (count <= 0 || n->used == 0)
        return;
    int words = count / WORD_DIGITS, bits = count % WORD_DIGITS * NIBBLE_BITS;
    int used = n->used + words + (bits != 0);
    if (used > WORK_WORDS)
        used = WORK_WORDS;
    for (int i = used - 1; i >= 0; i--) {
        word value = i >= words ? n->digits[i - words] << bits : 0;
        if (bits && i > words)
            value |= n->digits[i - words - 1] >> (WORD_BITS - bits);
        n->digits[i] = value;
    }
    n->used = used;
    trim(n);
}

/* The digits shifted down by `count`, the lowest dropped. */
static void shift_down(number *n, int count)
{
    if (count <= 0 || n->used == 0)
        return;
    int words = count / WORD_DIGITS, bits = count % WORD_DIGITS * NIBBLE_BITS;
    int used = n->used;
    for (int i = 0; i < used; i++) {
        int from = i + words;
        word value = from < used ? n->digits[from] >> bits : 0;
        if (bits && from + 1 < used)
            value |= n->digits[from + 1] << (WORD_BITS - bits);
        n->digits[i] = value;
    }
    n->used = used > words ? used - words : 0;
    trim(n);
}

static void read_number(const unsigned char *data, descriptor d, number *n)
{
    clear(n);
    n->scale = d.scale;
    n->used = words_for(d.precision);
    if (d.encoding == ENCODING_PACKED) {
        int size = packed_size(d.precision);
        /* The field as a big-endian integer, a word of its bytes at a time from its end; its digits are that integer
         * past the sign nibble, those from the precision on (an even precision's pad nibble) none. */
        word field[WORK_WORDS];
        int words = 0;
        for (int end = size; end > 0; end -= (int)sizeof(word)) {
            int count = end < (int)sizeof(word) ? end : (int)sizeof(word);
            field[words++] = big_endian_word(data + end - count, count);
        }
        for (int i = 0; i < n->used; i++)
            n->digits[i] = field[i] >> NIBBLE_BITS | (i + 1 < words ? field[i + 1] << (WORD_BITS - NIBBLE_BITS) : 0);
        int partial = d.precision % WORD_DIGITS;
        if (partial)
            n->digits[n->used - 1] &= ((word)1 << partial * NIBBLE_BITS) - 1;
        unsigned sign = data[size - 1] & NIBBLE;
        n->negative = sign == PACKED_MINUS || sign == PACKED_MINUS_ALTERNATE;
    } else {
        for (int i = 0; i < d.precision; i++)
            put_digit(n, i, data[d.precision - 1 - i] & NIBBLE);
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
    if (scale < n->scale)
        shift_down(n, n->scale - scale);
    else
        shift_up(n, scale - n->scale);
    n->scale = scale;
}

/* Writes `n` (at the receiver's scale) to the receiver; whether nonzero high-order digits did not fit. */
static bool write_number(unsigned char *data, descriptor d, number *n)
{
    /* The digits from the precision up are the overflow, then cleared. */
    bool overflow = false;
    int kept_words = words_for(d.precision);
    for (int i = kept_words; i < n->used; i++)
        if (n->digits[i]) {
            overflow = true;
            n->digits[i] = 0;
        }
    if (n->used > kept_words)
        n->used = kept_words;
    int partial = d.precision % WORD_DIGITS;
    if (partial && kept_words <= n->used) {
        word high = n->digits[kept_words - 1] >> partial * NIBBLE_BITS;
        overflow |= high != 0;
        n->digits[kept_words - 1] &= ((word)1 << partial * NIBBLE_BITS) - 1;
    }
    bool negative = d.is_signed && n->negative && !is_zero(n);
    if (d.encoding == ENCODING_PACKED) {
        int size = packed_size(d.precision);
        /* The digits over the sign nibble as a big-endian integer, a word of its bytes at a time from the field's
         * end. */
        word carried = !d.is_signed ? PACKED_UNSIGNED : negative ? PACKED_MINUS : PACKED_PLUS;
        for (int i = 0, end = size; end > 0; i++, end -= (int)sizeof(word)) {
            word digits = i < n->used ? n->digits[i] : 0;
            word bits = digits << NIBBLE_BITS | carried;
            carried = digits >> (WORD_BITS - NIBBLE_BITS);
            int count = end < (int)sizeof(word) ? end : (int)sizeof(word);
            for (int k = end - 1; k >= end - count; k--) {
                data[k] = (unsigned char)bits;
                bits >>= BYTE_BITS;
            }
        }
    } else {
        unsigned zone = d.encoding == ENCODING_ZONED ? IBM_ZONE : ASCII_ZONE;
        for (int i = 0; i < d.precision; i++)
            data[d.precision - 1 - i] = (unsigned char)(zone << NIBBLE_BITS | digit_at(n, i));
        if (d.is_signed) {
            unsigned last = d.encoding == ENCODING_ZONED ? (negative ? PACKED_MINUS : PACKED_PLUS) : (negative ? ASCII_MINUS_ZONE : ASCII_ZONE);
            data[d.precision - 1] = (unsigned char)(last << NIBBLE_BITS | (data[d.precision - 1] & NIBBLE));
        }
    }
    return overflow;
}

static int compare_magnitude(const number *a, const number *b)
{
    int top = a->used > b->used ? a->used : b->used;
    for (int i = top - 1; i >= 0; i--) {
        word x = i < a->used ? a->digits[i] : 0, y = i < b->used ? b->digits[i] : 0;
        /* Digits in order of significance: words of BCD order as their values do. */
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

/* The digits of a and b plus `*carry` (0 or 1): the sum's; *carry the carry out of its last digit. */
static word add_word(word a, word b, word *carry)
{
    word biased = a + DIGIT_BIAS * ONES;
    word sum = biased + b;
    word out = sum < biased;
    sum += *carry;
    out |= sum < *carry;
    word carried = (sum ^ biased ^ b) >> NIBBLE_BITS | out << (WORD_BITS - NIBBLE_BITS);
    word kept = ~carried & ONES;
    *carry = out;
    return sum - (kept << 1 | kept << 2);
}

/* *a = |a| + |b| (the same scale). */
static void add_magnitude(number *a, const number *b)
{
    int count = a->used > b->used ? a->used : b->used;
    word carry = 0;
    for (int i = 0; i < count; i++)
        a->digits[i] = add_word(i < a->used ? a->digits[i] : 0, i < b->used ? b->digits[i] : 0, &carry);
    a->used = count;
    if (carry && count < WORK_WORDS)
        a->digits[a->used++] = 1;
}

/* *a = |a| - |b|, |a| >= |b| (the same scale): a + (nines of b) + 1, the carry out of a's words dropped. */
static void subtract_magnitude(number *a, const number *b)
{
    word carry = 1;
    for (int i = 0; i < a->used; i++)
        a->digits[i] = add_word(a->digits[i], DIGIT_NINE * ONES - (i < b->used ? b->digits[i] : 0), &carry);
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

/* multiples[k] = k * |n| for k from 0 to 9. */
static void multiples_of(const number *n, number *multiples)
{
    clear(&multiples[0]);
    multiples[0].scale = n->scale;
    for (int k = 1; k <= DIGIT_NINE; k++) {
        multiples[k] = multiples[k - 1];
        add_magnitude(&multiples[k], n);
    }
}

static void multiply_numbers(number *a, const number *b)
{
    number multiples[DIGIT_NINE + 1];
    multiples_of(a, multiples);
    number product;
    clear(&product);
    for (int i = digit_count(b) - 1; i >= 0; i--) {
        shift_up(&product, 1);
        add_magnitude(&product, &multiples[digit_at(b, i)]);
    }
    product.scale = a->scale + b->scale;
    product.negative = a->negative != b->negative;
    trim(&product);
    *a = product;
}

/* The quotient of |n| by |b|, nonzero, truncated: long division, a digit of the quotient at a time, the largest of
 * b's multiples the remainder holds taken from it. */
static void divide_magnitude(number *n, const number *b)
{
    number multiples[DIGIT_NINE + 1];
    multiples_of(b, multiples);
    number quotient;
    number remainder;
    clear(&quotient);
    clear(&remainder);
    int count = digit_count(n);
    quotient.used = words_for(count);
    for (int i = count - 1; i >= 0; i--) {
        shift_up(&remainder, 1);
        if (remainder.used == 0)
            remainder.used = 1;
        remainder.digits[0] |= digit_at(n, i);
        trim(&remainder);
        unsigned digit = DIGIT_NINE;
        while (digit > 0 && compare_magnitude(&remainder, &multiples[digit]) < 0)
            digit--;
        if (digit)
            subtract_magnitude(&remainder, &multiples[digit]);
        put_digit(&quotient, i, digit);
    }
    trim(&quotient);
    for (int i = 0; i < WORK_WORDS; i++)
        n->digits[i] = quotient.digits[i];
    n->used = quotient.used;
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
    if (is_zero(&y))
        return 1;
    bool negative = x.negative != y.negative;
    /* rescale moves the digits and keeps the value's scale apart: here the shift alone counts. */
    int shift = d.scale - x.scale + y.scale;
    rescale(&x, x.scale + shift);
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
    bool x_negative = x.negative && !is_zero(&x);
    bool y_negative = y.negative && !is_zero(&y);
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
    for (int i = digit_count(&x) - 1; i >= 0; i--)
        value = value * RADIX + digit_at(&x, i);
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
    for (int i = 0; magnitude; i++) {
        put_digit(&x, i, (unsigned)(magnitude % RADIX));
        x.used = i / WORD_DIGITS + 1;
        magnitude /= RADIX;
    }
    return write_number(dst, d, &x);
}
