/* Numeric items and intermediate values: the storage formats, the 128-bit
 * decimal arithmetic and numeric text. */
#include "numeric.h"

/* Where 64-bit integers are 2-aligned (m68k) the record is 22 bytes. */
_Static_assert(sizeof(cob_decimal) <= COB_DECIMAL_SIZE, "the generated code allocates COB_DECIMAL_SIZE bytes");

#include <float.h>

typedef struct u128 {
    uint64_t low;
    uint64_t high;
} u128;

enum { POWERS = 39 };

/* 10^0 to 10^38, the low and high halves. */
static const u128 powers_of_ten[POWERS] = {
    { 0x0000000000000001u, 0x0000000000000000u },
    { 0x000000000000000au, 0x0000000000000000u },
    { 0x0000000000000064u, 0x0000000000000000u },
    { 0x00000000000003e8u, 0x0000000000000000u },
    { 0x0000000000002710u, 0x0000000000000000u },
    { 0x00000000000186a0u, 0x0000000000000000u },
    { 0x00000000000f4240u, 0x0000000000000000u },
    { 0x0000000000989680u, 0x0000000000000000u },
    { 0x0000000005f5e100u, 0x0000000000000000u },
    { 0x000000003b9aca00u, 0x0000000000000000u },
    { 0x00000002540be400u, 0x0000000000000000u },
    { 0x000000174876e800u, 0x0000000000000000u },
    { 0x000000e8d4a51000u, 0x0000000000000000u },
    { 0x000009184e72a000u, 0x0000000000000000u },
    { 0x00005af3107a4000u, 0x0000000000000000u },
    { 0x00038d7ea4c68000u, 0x0000000000000000u },
    { 0x002386f26fc10000u, 0x0000000000000000u },
    { 0x016345785d8a0000u, 0x0000000000000000u },
    { 0x0de0b6b3a7640000u, 0x0000000000000000u },
    { 0x8ac7230489e80000u, 0x0000000000000000u },
    { 0x6bc75e2d63100000u, 0x0000000000000005u },
    { 0x35c9adc5dea00000u, 0x0000000000000036u },
    { 0x19e0c9bab2400000u, 0x000000000000021eu },
    { 0x02c7e14af6800000u, 0x000000000000152du },
    { 0x1bcecceda1000000u, 0x000000000000d3c2u },
    { 0x161401484a000000u, 0x0000000000084595u },
    { 0xdcc80cd2e4000000u, 0x000000000052b7d2u },
    { 0x9fd0803ce8000000u, 0x00000000033b2e3cu },
    { 0x3e25026110000000u, 0x00000000204fce5eu },
    { 0x6d7217caa0000000u, 0x00000001431e0faeu },
    { 0x4674edea40000000u, 0x0000000c9f2c9cd0u },
    { 0xc0914b2680000000u, 0x0000007e37be2022u },
    { 0x85acef8100000000u, 0x000004ee2d6d415bu },
    { 0x38c15b0a00000000u, 0x0000314dc6448d93u },
    { 0x378d8e6400000000u, 0x0001ed09bead87c0u },
    { 0x2b878fe800000000u, 0x0013426172c74d82u },
    { 0xb34b9f1000000000u, 0x00c097ce7bc90715u },
    { 0x00f436a000000000u, 0x0785ee10d5da46d9u },
    { 0x098a224000000000u, 0x4b3b4ca85a86c47au },
};

static u128 u128_of(uint64_t value)
{
    u128 result = {value, 0};
    return result;
}

static bool u128_is_zero(u128 a)
{
    return a.low == 0 && a.high == 0;
}

static int u128_compare(u128 a, u128 b)
{
    if (a.high != b.high)
        return a.high < b.high ? -1 : 1;
    if (a.low != b.low)
        return a.low < b.low ? -1 : 1;
    return 0;
}

static u128 u128_add(u128 a, u128 b, bool *carry)
{
    u128 sum;
    sum.low = a.low + b.low;
    uint64_t low_carry = sum.low < a.low;
    sum.high = a.high + b.high + low_carry;
    *carry = sum.high < a.high || (sum.high == a.high && (b.high != 0 || low_carry));
    return sum;
}

/* a - b for a >= b. */
static u128 u128_subtract(u128 a, u128 b)
{
    u128 difference;
    difference.low = a.low - b.low;
    difference.high = a.high - b.high - (a.low < b.low);
    return difference;
}

/* The 128-bit product of two 64-bit numbers from 32-bit halves. */
static u128 multiply_64(uint64_t a, uint64_t b)
{
    uint64_t a0 = a & 0xffffffffu, a1 = a >> 32;
    uint64_t b0 = b & 0xffffffffu, b1 = b >> 32;
    uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    uint64_t middle = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    u128 product;
    product.low = (middle << 32) | (p00 & 0xffffffffu);
    product.high = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
    return product;
}

/* false when the product does not fit 128 bits. */
static bool u128_multiply(u128 a, u128 b, u128 *out)
{
    if (a.high != 0 && b.high != 0)
        return false;
    u128 product = multiply_64(a.low, b.low);
    u128 cross_a = multiply_64(a.high, b.low);
    u128 cross_b = multiply_64(a.low, b.high);
    if (cross_a.high != 0 || cross_b.high != 0)
        return false;
    uint64_t cross = cross_a.low + cross_b.low;
    if (cross < cross_a.low)
        return false;
    product.high += cross;
    if (product.high < cross)
        return false;
    *out = product;
    return true;
}

static unsigned u128_bits(u128 a)
{
    unsigned bits = 0;
    uint64_t word = a.high ? a.high : a.low;
    while (word) {
        bits++;
        word >>= 1;
    }
    return a.high ? bits + 64 : bits;
}

static u128 u128_shift_left(u128 a, unsigned count)
{
    if (count == 0)
        return a;
    if (count >= 64) {
        u128 result = {0, a.low << (count - 64)};
        return result;
    }
    u128 result = {a.low << count, (a.high << count) | (a.low >> (64 - count))};
    return result;
}

static u128 u128_shift_right(u128 a, unsigned count)
{
    if (count == 0)
        return a;
    if (count >= 64) {
        u128 result = {a.high >> (count - 64), 0};
        return result;
    }
    u128 result = {(a.low >> count) | (a.high << (64 - count)), a.high >> count};
    return result;
}

/* n / d and n % d for d != 0. */
static u128 u128_divide(u128 n, u128 d, u128 *remainder)
{
    if (n.high == 0 && d.high == 0) {
        if (remainder)
            *remainder = u128_of(n.low % d.low);
        return u128_of(n.low / d.low);
    }
    if (d.high == 0 && d.low <= 0xffffffffu) {
        uint32_t limbs[4] = {(uint32_t)(n.high >> 32), (uint32_t)n.high, (uint32_t)(n.low >> 32), (uint32_t)n.low};
        uint64_t rest = 0;
        for (int i = 0; i < 4; i++) {
            uint64_t current = (rest << 32) | limbs[i];
            limbs[i] = (uint32_t)(current / d.low);
            rest = current % d.low;
        }
        if (remainder)
            *remainder = u128_of(rest);
        u128 quotient = {((uint64_t)limbs[2] << 32) | limbs[3], ((uint64_t)limbs[0] << 32) | limbs[1]};
        return quotient;
    }
    u128 quotient = {0, 0};
    if (u128_compare(n, d) < 0) {
        if (remainder)
            *remainder = n;
        return quotient;
    }
    unsigned shift = u128_bits(n) - u128_bits(d);
    u128 divisor = u128_shift_left(d, shift);
    for (unsigned i = 0; i <= shift; i++) {
        quotient = u128_shift_left(quotient, 1);
        if (u128_compare(n, divisor) >= 0) {
            n = u128_subtract(n, divisor);
            quotient.low |= 1;
        }
        divisor = u128_shift_right(divisor, 1);
    }
    if (remainder)
        *remainder = n;
    return quotient;
}

static u128 power_of_ten(int32_t n)
{
    return powers_of_ten[n];
}

/* The decimal digits of a magnitude (0 for zero). */
static int32_t u128_digit_count(u128 a)
{
    int32_t count = 0;
    while (count < POWERS && u128_compare(a, powers_of_ten[count]) >= 0)
        count++;
    return count;
}

static u128 magnitude(const cob_decimal *d)
{
    u128 result = {d->low, d->high};
    return result;
}

static void set_magnitude(cob_decimal *d, u128 value)
{
    d->low = value.low;
    d->high = value.high;
    if (u128_is_zero(value))
        d->negative = 0;
}

void cob_decimal_set_zero(cob_decimal *d)
{
    d->low = 0;
    d->high = 0;
    d->scale = 0;
    d->negative = 0;
    d->state = COB_DECIMAL_OK;
}

static void decimal_set_uint(cob_decimal *d, uint64_t value, int32_t scale)
{
    cob_decimal_set_zero(d);
    d->low = value;
    d->scale = scale;
}

void cob_decimal_set_int(cob_decimal *d, int64_t value, int32_t scale)
{
    decimal_set_uint(d, value < 0 ? 0 - (uint64_t)value : (uint64_t)value, scale);
    d->negative = value < 0;
}

bool cob_decimal_is_zero(const cob_decimal *d)
{
    return d->low == 0 && d->high == 0;
}

int32_t cob_decimal_digits(const cob_decimal *d, char *out)
{
    u128 value = magnitude(d);
    char reversed[COB_DECIMAL_DIGITS_MAX];
    int32_t count = 0;
    do {
        u128 digit;
        value = u128_divide(value, u128_of(10), &digit);
        reversed[count++] = (char)('0' + digit.low);
    } while (!u128_is_zero(value));
    for (int32_t i = 0; i < count; i++)
        out[i] = reversed[count - 1 - i];
    out[count] = '\0';
    return count;
}

bool cob_decimal_to_int64(const cob_decimal *d, int64_t *out)
{
    if (d->high != 0 || d->low > (uint64_t)INT64_MAX + d->negative)
        return false;
    *out = d->negative ? (int64_t)(0 - d->low) : (int64_t)d->low;
    return true;
}

static void multiply_power(cob_decimal *d, int32_t count)
{
    if (count <= 0 || d->state != COB_DECIMAL_OK || cob_decimal_is_zero(d))
        return;
    u128 product;
    if (count >= POWERS || !u128_multiply(magnitude(d), power_of_ten(count), &product))
        d->state = COB_DECIMAL_OVERFLOW;
    else
        set_magnitude(d, product);
}

static void divide_power(cob_decimal *d, int32_t count, bool rounded)
{
    if (count <= 0 || d->state != COB_DECIMAL_OK)
        return;
    if (count > POWERS) {
        set_magnitude(d, u128_of(0));
        return;
    }
    u128 value = magnitude(d);
    if (count == POWERS) {
        value = u128_divide(value, power_of_ten(POWERS - 1), NULL);
        count = 1;
    }
    u128 last;
    u128 quotient = u128_divide(value, power_of_ten(count - 1), NULL);
    quotient = u128_divide(quotient, u128_of(10), &last);
    if (rounded && last.low >= 5) {
        bool carry;
        quotient = u128_add(quotient, u128_of(1), &carry);
    }
    set_magnitude(d, quotient);
}

void cob_decimal_rescale(cob_decimal *d, int32_t scale, int32_t rounded)
{
    if (d->state != COB_DECIMAL_OK)
        return;
    if (scale > d->scale)
        multiply_power(d, scale - d->scale);
    else
        divide_power(d, d->scale - scale, rounded != 0);
    d->scale = scale;
}

void cob_decimal_normalize(cob_decimal *d)
{
    if (d->state != COB_DECIMAL_OK)
        return;
    if (cob_decimal_is_zero(d)) {
        d->scale = d->scale > 0 ? 0 : d->scale;
        return;
    }
    while (d->scale > 0) {
        u128 digit;
        u128 quotient = u128_divide(magnitude(d), u128_of(10), &digit);
        if (digit.low != 0)
            break;
        set_magnitude(d, quotient);
        d->scale--;
    }
}

static uint8_t combined_state(const cob_decimal *a, const cob_decimal *b)
{
    return a->state != COB_DECIMAL_OK ? a->state : b->state;
}

/* Brings a and b to the larger scale (an operand that does not fit there
 * is no longer valid). */
static void align(cob_decimal *a, cob_decimal *b)
{
    if (a->scale < b->scale)
        cob_decimal_rescale(a, b->scale, 0);
    else if (b->scale < a->scale)
        cob_decimal_rescale(b, a->scale, 0);
}

/* The sum (or difference) of a and b at `scale`: false when an operand or
 * the sum does not fit 128 bits there. */
static bool sum_at(const cob_decimal *a, const cob_decimal *b, int32_t scale, cob_decimal *out)
{
    cob_decimal left = *a;
    cob_decimal right = *b;
    cob_decimal_rescale(&left, scale, 0);
    cob_decimal_rescale(&right, scale, 0);
    if (left.state != COB_DECIMAL_OK || right.state != COB_DECIMAL_OK)
        return false;
    u128 x = magnitude(&left), y = magnitude(&right);
    *out = left;
    if (left.negative == right.negative || cob_decimal_is_zero(&left)) {
        bool carry;
        u128 sum = u128_add(x, y, &carry);
        if (carry)
            return false;
        out->negative = cob_decimal_is_zero(&left) ? right.negative : left.negative;
        set_magnitude(out, sum);
    } else if (u128_compare(x, y) >= 0)
        set_magnitude(out, u128_subtract(x, y));
    else {
        out->negative = right.negative;
        set_magnitude(out, u128_subtract(y, x));
    }
    return true;
}

/* A sum past 128 bits keeps its integer part, as a product does: the
 * decimals past the scale both operands fit at are dropped. */
static void add_signed(cob_decimal *d, const cob_decimal *other, bool subtract)
{
    d->state = combined_state(d, other);
    if (d->state != COB_DECIMAL_OK)
        return;
    cob_decimal right = *other;
    if (subtract && !cob_decimal_is_zero(&right))
        right.negative = !right.negative;
    int32_t lowest = d->scale < right.scale ? d->scale : right.scale;
    for (int32_t scale = d->scale > right.scale ? d->scale : right.scale; scale >= lowest; scale--) {
        cob_decimal sum;
        if (sum_at(d, &right, scale, &sum)) {
            *d = sum;
            return;
        }
    }
    d->state = COB_DECIMAL_OVERFLOW;
}

void cob_decimal_add(cob_decimal *d, const cob_decimal *other)
{
    add_signed(d, other, false);
}

void cob_decimal_subtract(cob_decimal *d, const cob_decimal *other)
{
    add_signed(d, other, true);
}

/* A product past 128 bits keeps its integer part: the operand with more
 * decimals loses its last ones first. */
void cob_decimal_multiply(cob_decimal *d, const cob_decimal *other)
{
    d->state = combined_state(d, other);
    if (d->state != COB_DECIMAL_OK)
        return;
    cob_decimal right = *other;
    u128 product;
    while (!u128_multiply(magnitude(d), magnitude(&right), &product)) {
        cob_decimal *trimmed = d->scale >= right.scale ? d : &right;
        if (trimmed->scale <= 0) {
            d->state = COB_DECIMAL_OVERFLOW;
            return;
        }
        cob_decimal_rescale(trimmed, trimmed->scale - 1, 0);
    }
    bool negative = d->negative != right.negative;
    d->scale += right.scale;
    set_magnitude(d, product);
    d->negative = negative && !u128_is_zero(product);
}

static bool divide_magnitudes(u128 numerator, u128 divisor, int32_t exponent, u128 *out)
{
    if (exponent < 0) {
        u128 scaled;
        if (-exponent >= POWERS || !u128_multiply(divisor, power_of_ten(-exponent), &scaled)) {
            *out = u128_of(0);
            return true;
        }
        *out = u128_divide(numerator, scaled, NULL);
        return true;
    }
    u128 scaled;
    if (exponent < POWERS && u128_multiply(numerator, power_of_ten(exponent), &scaled)) {
        *out = u128_divide(scaled, divisor, NULL);
        return true;
    }
    u128 rest;
    u128 quotient = u128_divide(numerator, divisor, &rest);
    for (int32_t i = 0; i < exponent; i++) {
        u128 shifted, tenfold;
        if (!u128_multiply(quotient, u128_of(10), &shifted) || !u128_multiply(rest, u128_of(10), &tenfold))
            return false;
        u128 digit = u128_divide(tenfold, divisor, &rest);
        bool carry;
        quotient = u128_add(shifted, digit, &carry);
        if (carry)
            return false;
    }
    *out = quotient;
    return true;
}

void cob_decimal_divide(cob_decimal *d, const cob_decimal *other, int32_t scale)
{
    d->state = combined_state(d, other);
    if (d->state != COB_DECIMAL_OK)
        return;
    if (cob_decimal_is_zero(other)) {
        d->state = COB_DECIMAL_DIVIDE_BY_ZERO;
        return;
    }
    int32_t result_scale = scale;
    if (d->scale > result_scale)
        result_scale = d->scale;
    if (other->scale > result_scale)
        result_scale = other->scale;
    /* A quotient past 128 bits keeps its integer part: it drops decimals. */
    int32_t lowest = d->scale < other->scale ? d->scale : other->scale;
    lowest = lowest < 0 ? lowest : 0;
    u128 quotient;
    while (!divide_magnitudes(magnitude(d), magnitude(other), result_scale - d->scale + other->scale, &quotient)) {
        if (result_scale <= lowest) {
            d->state = COB_DECIMAL_OVERFLOW;
            return;
        }
        result_scale--;
    }
    bool negative = d->negative != other->negative;
    d->scale = result_scale;
    set_magnitude(d, quotient);
    d->negative = negative && !u128_is_zero(quotient);
}

void cob_decimal_divide_precise(cob_decimal *d, const cob_decimal *other)
{
    if (d->state != COB_DECIMAL_OK || other->state != COB_DECIMAL_OK || cob_decimal_is_zero(other)) {
        cob_decimal_divide(d, other, 0);
        return;
    }
    cob_decimal whole = *d;
    cob_decimal_divide(&whole, other, 0);
    cob_decimal_rescale(&whole, 0, 0);
    int32_t integer_digits = u128_digit_count(magnitude(&whole));
    int32_t scale = COB_DECIMAL_PRECISION - 1 - integer_digits;
    cob_decimal_divide(d, other, scale < 0 ? 0 : scale);
    cob_decimal_normalize(d);
}

void cob_decimal_truncate(cob_decimal *d, bool floor)
{
    if (d->state != COB_DECIMAL_OK || d->scale <= 0)
        return;
    cob_decimal exact = *d;
    cob_decimal_rescale(d, 0, 0);
    if (floor && exact.negative) {
        cob_decimal back = *d;
        cob_decimal_rescale(&back, exact.scale, 0);
        if (cob_decimal_compare(&back, &exact) != 0) {
            cob_decimal one;
            cob_decimal_set_int(&one, 1, 0);
            cob_decimal_subtract(d, &one);
        }
    }
}

static bool decimal_is_integer(const cob_decimal *d)
{
    cob_decimal whole = *d;
    cob_decimal_truncate(&whole, false);
    return cob_decimal_compare(&whole, d) == 0;
}

/* The decimals a power's factors keep: past twice the precision a factor is below 10^-38, which is 0 at every scale
 * a decimal holds, and the scale stays bounded however many times a fraction is squared. */
enum { POWER_SCALE_MAX = 2 * COB_DECIMAL_PRECISION };

static void power_factor_bounded(cob_decimal *x)
{
    if (x->state == COB_DECIMAL_OK && x->scale > POWER_SCALE_MAX)
        cob_decimal_rescale(x, POWER_SCALE_MAX, 0);
}

void cob_decimal_power(cob_decimal *d, const cob_decimal *other)
{
    d->state = combined_state(d, other);
    if (d->state != COB_DECIMAL_OK)
        return;
    bool zero_base = cob_decimal_is_zero(d);
    if (zero_base && (cob_decimal_is_zero(other) || other->negative)) {
        d->state = COB_DECIMAL_OVERFLOW;
        return;
    }
    if (zero_base) {
        cob_decimal_set_zero(d);
        return;
    }
    int64_t exponent;
    cob_decimal whole = *other;
    cob_decimal_rescale(&whole, 0, 0);
    if (decimal_is_integer(other) && cob_decimal_to_int64(&whole, &exponent)) {
        uint64_t count = exponent < 0 ? 0 - (uint64_t)exponent : (uint64_t)exponent;
        cob_decimal base = *d;
        cob_decimal_set_int(d, 1, 0);
        while (count && d->state == COB_DECIMAL_OK) {
            if (count & 1) {
                cob_decimal_multiply(d, &base);
                power_factor_bounded(d);
            }
            count >>= 1;
            if (count) {
                cob_decimal_multiply(&base, &base);
                power_factor_bounded(&base);
            }
            if (base.state != COB_DECIMAL_OK)
                d->state = base.state;
        }
        if (exponent < 0 && d->state == COB_DECIMAL_OVERFLOW) {
            /* A power past 128 bits of a base of magnitude 1 or more: its reciprocal is 0 to every precision held. */
            cob_decimal_set_zero(d);
            return;
        }
        if (exponent < 0 && d->state == COB_DECIMAL_OK) {
            cob_decimal quotient;
            cob_decimal_set_int(&quotient, 1, 0);
            cob_decimal_divide_precise(&quotient, d);
            *d = quotient;
        }
        return;
    }
    if (d->negative) {
        d->state = COB_DECIMAL_OVERFLOW;
        return;
    }
    double result;
    if (!cob_math_pow(cob_decimal_get_double(d), cob_decimal_get_double(other), &result) || !(result - result == 0)) {
        d->state = COB_DECIMAL_OVERFLOW;
        return;
    }
    cob_decimal_set_double(d, result, COB_DECIMAL_PRECISION, false);
}

void cob_decimal_require_value(const cob_decimal *d)
{
    if (d->state != COB_DECIMAL_OK)
        cob_runtime_error("a function result has no value (a division by zero or a result past 38 digits)");
}

int64_t cob_decimal_get_integer(const cob_decimal *d)
{
    if (d->state != COB_DECIMAL_OK)
        cob_runtime_error("an arithmetic expression used as an integer has no value (a division by zero or a result past 38 digits)");
    cob_decimal whole = *d;
    cob_decimal_truncate(&whole, false);
    cob_decimal_rescale(&whole, 0, 0);
    int64_t value;
    if (whole.state != COB_DECIMAL_OK || !cob_decimal_to_int64(&whole, &value))
        cob_runtime_error("an arithmetic expression used as an integer is past 64 bits");
    return value;
}

int32_t cob_decimal_compare(const cob_decimal *a, const cob_decimal *b)
{
    /* A relation of an expression without a value (the standard's EC-SIZE condition) is decided by none: fatal. */
    if (a->state != COB_DECIMAL_OK || b->state != COB_DECIMAL_OK)
        cob_runtime_error("a compared arithmetic expression has no value (a division by zero or a result past 38 digits)");
    bool a_negative = a->negative && !cob_decimal_is_zero(a);
    bool b_negative = b->negative && !cob_decimal_is_zero(b);
    if (a_negative != b_negative)
        return a_negative ? -1 : 1;
    cob_decimal left = *a, right = *b;
    align(&left, &right);
    int order;
    if (left.state != COB_DECIMAL_OK)
        order = 1;
    else if (right.state != COB_DECIMAL_OK)
        order = -1;
    else
        order = u128_compare(magnitude(&left), magnitude(&right));
    return a_negative ? -order : order;
}

/* 10^n, for n from 0 to EXACT_POWER_MAX: every such power is a double exactly. */
enum { EXACT_POWER_MAX = 22 };

static double exact_power_of_ten(int32_t n)
{
    double power = 1;
    for (int32_t i = 0; i < n; i++)
        power *= 10;
    return power;
}

double cob_decimal_get_double(const cob_decimal *d)
{
    double value = (double)d->high * COB_TWO_TO_64 + (double)d->low;
    int32_t scale = d->scale;
    for (; scale > EXACT_POWER_MAX; scale -= EXACT_POWER_MAX)
        value /= exact_power_of_ten(EXACT_POWER_MAX);
    for (; scale < -EXACT_POWER_MAX; scale += EXACT_POWER_MAX)
        value *= exact_power_of_ten(EXACT_POWER_MAX);
    value = scale < 0 ? value * exact_power_of_ten(-scale) : value / exact_power_of_ten(scale);
    return d->negative ? -value : value;
}

/* Significant digits a double conversion keeps: the scaled value stays
 * below 2^53, where every integer is exact.  A value below 10^-DOUBLE_TINY_DIGITS
 * is 0 at every scale a decimal holds. */
enum { DOUBLE_DIGITS = 16, DOUBLE_TINY_DIGITS = 300 };

void cob_decimal_set_double(cob_decimal *d, double value, int32_t scale, bool rounded)
{
    cob_decimal_set_zero(d);
    if (!(value - value == 0)) {
        d->state = COB_DECIMAL_OVERFLOW;
        return;
    }
    bool negative = value < 0;
    double x = negative ? -value : value;
    if (x == 0)
        return;
    if (x >= exact_power_of_ten(DOUBLE_DIGITS + 1)) {
        /* x = integer 2^(exponent - 64), the integer exact for any double of at most 64 bits of precision (its low
         * bits are zero, so a shift right drops none); a magnitude of 2^127 or more does not fit. */
        enum { INTEGER_BITS = 64, MAGNITUDE_BITS = 127 };
        int exponent;
        double mantissa = cob_math_frexp(x, &exponent);
        uint64_t integer = (uint64_t)cob_math_ldexp(mantissa, INTEGER_BITS);
        if (exponent > MAGNITUDE_BITS) {
            d->state = COB_DECIMAL_OVERFLOW;
            return;
        }
        set_magnitude(d, exponent >= INTEGER_BITS ? u128_shift_left(u128_of(integer), (unsigned)(exponent - INTEGER_BITS))
                                                  : u128_of(integer >> (INTEGER_BITS - exponent)));
        d->negative = negative;
        if (d->scale > scale)
            cob_decimal_rescale(d, scale, rounded);
        return;
    }
    int32_t integer_digits = 0;
    while (integer_digits < DOUBLE_DIGITS + 1 && x >= exact_power_of_ten(integer_digits))
        integer_digits++;
    if (integer_digits == 0) {
        double probe = x;
        while (probe < 0.1 && integer_digits > -DOUBLE_TINY_DIGITS) {
            probe *= 10;
            integer_digits--;
        }
    }
    int32_t wanted = scale + (rounded ? 1 : 0);
    int32_t places = DOUBLE_DIGITS - integer_digits;
    if (places > wanted)
        places = wanted;
    if (places > COB_DECIMAL_PRECISION)
        places = COB_DECIMAL_PRECISION;
    double y = x;
    for (int32_t remaining = places; remaining > 0; remaining -= EXACT_POWER_MAX)
        y *= exact_power_of_ten(remaining > EXACT_POWER_MAX ? EXACT_POWER_MAX : remaining);
    for (int32_t remaining = -places; remaining > 0; remaining -= EXACT_POWER_MAX)
        y /= exact_power_of_ten(remaining > EXACT_POWER_MAX ? EXACT_POWER_MAX : remaining);
    if (y >= cob_double_integers()) {
        y /= 10;
        places--;
    }
    uint64_t integer = (uint64_t)y;
    double fraction = y - (double)integer;
    double tolerance = y * (4.0 * DBL_EPSILON);
    if (tolerance > 0.25)
        tolerance = 0.25;
    if (1 - fraction <= tolerance)
        integer++;
    d->low = integer;
    d->scale = places;
    d->negative = negative && integer != 0;
    if (d->scale > scale)
        cob_decimal_rescale(d, scale, rounded);
}

/* An overpunched digit: positive digits as they are, negative ones + 0x40;
 * the EBCDIC-style letters read too. */
int cob_overpunch_digit(unsigned char c, bool *negative)
{
    *negative = false;
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'p' && c <= 'y') {
        *negative = true;
        return c - 'p';
    }
    if (c == '{')
        return 0;
    if (c >= 'A' && c <= 'I')
        return c - 'A' + 1;
    if (c == '}') {
        *negative = true;
        return 0;
    }
    if (c >= 'J' && c <= 'R') {
        *negative = true;
        return c - 'J' + 1;
    }
    return -1;
}

static void accumulate_digit(u128 *value, int digit)
{
    u128 shifted;
    bool carry;
    if (!u128_multiply(*value, u128_of(10), &shifted))
        shifted = u128_of(0);
    *value = u128_add(shifted, u128_of((uint64_t)digit), &carry);
}

static void get_display(cob_decimal *d, const cob_field *field)
{
    const cob_attr *attr = field->attr;
    bool is_signed = attr->flags & COB_FLAG_SIGNED;
    bool leading = attr->flags & COB_FLAG_SIGN_LEADING;
    bool separate = is_signed && (attr->flags & COB_FLAG_SIGN_SEPARATE);
    const unsigned char *digits = field->data;
    int32_t count = field->size;
    bool negative = false;
    if (separate) {
        unsigned char sign = leading ? field->data[0] : field->data[field->size - 1];
        negative = sign == '-';
        count--;
        if (leading)
            digits++;
    }
    u128 value = u128_of(0);
    for (int32_t i = 0; i < count; i++) {
        unsigned char c = digits[i];
        int digit;
        bool punched = is_signed && !separate && (leading ? i == 0 : i == count - 1);
        if (punched) {
            bool minus;
            digit = cob_overpunch_digit(c, &minus);
            if (digit < 0)
                digit = c & COB_NIBBLE;
            negative = minus;
        } else
            digit = c & COB_NIBBLE;
        accumulate_digit(&value, digit > 9 ? 0 : digit);
    }
    set_magnitude(d, value);
    d->negative = negative && !u128_is_zero(value);
}

static void get_binary(cob_decimal *d, const cob_field *field, bool native)
{
    uint64_t bits = 0;
    int32_t size = field->size > 8 ? 8 : field->size;
    bool is_signed = field->attr->flags & COB_FLAG_SIGNED;
    if (native) {
        if (size == 1) {
            uint8_t v;
            cob_copy(&v, field->data, 1);
            bits = v;
        } else if (size == 2) {
            uint16_t v;
            cob_copy(&v, field->data, 2);
            bits = v;
        } else if (size == 4) {
            uint32_t v;
            cob_copy(&v, field->data, 4);
            bits = v;
        } else
            cob_copy(&bits, field->data, 8);
    } else {
        for (int32_t i = 0; i < size; i++)
            bits = (bits << 8) | field->data[i];
    }
    if (is_signed && size < 8 && (bits >> (size * 8 - 1)) & 1)
        bits |= ~(uint64_t)0 << (size * 8);
    if (is_signed)
        cob_decimal_set_int(d, (int64_t)bits, d->scale);
    else
        decimal_set_uint(d, bits, d->scale);
}

static void get_packed(cob_decimal *d, const cob_field *field)
{
    u128 value = u128_of(0);
    for (int32_t i = 0; i < field->size; i++) {
        unsigned char byte = field->data[i];
        int high = byte >> 4, low = byte & COB_NIBBLE;
        accumulate_digit(&value, high > 9 ? 0 : high);
        if (i + 1 < field->size)
            accumulate_digit(&value, low > 9 ? 0 : low);
    }
    int sign = field->size > 0 ? field->data[field->size - 1] & COB_NIBBLE : COB_PACKED_UNSIGNED;
    set_magnitude(d, value);
    d->negative = (sign == COB_PACKED_MINUS || sign == COB_PACKED_MINUS_ALTERNATE) && !u128_is_zero(value);
}

void cob_decimal_set_field(cob_decimal *d, const cob_field *field)
{
    const cob_attr *attr = field->attr;
    cob_decimal_set_zero(d);
    switch (attr->type) {
    case COB_TYPE_NUMERIC_DISPLAY:
        get_display(d, field);
        break;
    case COB_TYPE_NUMERIC_BINARY:
        get_binary(d, field, false);
        break;
    case COB_TYPE_NUMERIC_COMP5:
        get_binary(d, field, true);
        break;
    case COB_TYPE_NUMERIC_PACKED:
        get_packed(d, field);
        break;
    case COB_TYPE_NUMERIC_FLOAT: {
        float v;
        cob_copy(&v, field->data, sizeof v);
        cob_decimal_set_double(d, v, COB_DECIMAL_PRECISION, false);
        return;
    }
    case COB_TYPE_NUMERIC_DOUBLE: {
        double v;
        cob_copy(&v, field->data, sizeof v);
        cob_decimal_set_double(d, v, COB_DECIMAL_PRECISION, false);
        return;
    }
    case COB_TYPE_NUMERIC_DECIMAL:
        cob_copy(d, field->data, sizeof *d);
        return;
    case COB_TYPE_NUMERIC_EDITED:
        cob_de_edit(field, d);
        return;
    case COB_TYPE_ALL:
        if (attr->flags & COB_FLAG_ZERO)
            return;
        cob_decimal_from_text(d, field->data, field->size, (attr->flags & COB_FLAG_DECIMAL_COMMA) != 0);
        return;
    default:
        cob_decimal_from_text(d, field->data, field->size, (attr->flags & COB_FLAG_DECIMAL_COMMA) != 0);
        return;
    }
    d->scale = attr->scale;
}

bool cob_field_is_numeric(const cob_field *field)
{
    return cob_type_is_numeric(field->attr->type);
}

bool cob_field_is_float(const cob_field *field)
{
    return field->attr->type == COB_TYPE_NUMERIC_FLOAT || field->attr->type == COB_TYPE_NUMERIC_DOUBLE;
}

/* Digits a fraction of numeric text keeps; the integer part keeps the
 * low-order digits that remain of COB_DECIMAL_PRECISION. */
enum { TEXT_FRACTION_MAX = COB_DECIMAL_PRECISION };

void cob_decimal_from_text(cob_decimal *d, const unsigned char *text, int32_t length, int32_t decimal_comma)
{
    cob_decimal_set_zero(d);
    unsigned char point = decimal_comma ? ',' : '.';
    char integer[COB_DECIMAL_DIGITS_MAX];
    char fraction[TEXT_FRACTION_MAX];
    int32_t integer_count = 0, fraction_count = 0;
    bool seen_point = false, negative = false;
    for (int32_t i = 0; i < length; i++) {
        unsigned char c = text[i];
        if (cob_is_digit(c)) {
            if (seen_point) {
                if (fraction_count < TEXT_FRACTION_MAX)
                    fraction[fraction_count++] = (char)c;
            } else if (integer_count > 0 || c != '0') {
                if (integer_count == COB_DECIMAL_PRECISION) {
                    for (int32_t j = 1; j < integer_count; j++)
                        integer[j - 1] = integer[j];
                    integer_count--;
                }
                integer[integer_count++] = (char)c;
            }
        } else if (c == point && !seen_point)
            seen_point = true;
        else if (c == '-')
            negative = true;
        else if (i + 1 < length && ((cob_to_upper(c) == 'C' && cob_to_upper(text[i + 1]) == 'R') ||
                                    (cob_to_upper(c) == 'D' && cob_to_upper(text[i + 1]) == 'B'))) {
            negative = true;
            i++;
        }
    }
    while (integer_count + fraction_count > COB_DECIMAL_PRECISION)
        fraction_count--;
    u128 value = u128_of(0);
    for (int32_t i = 0; i < integer_count; i++)
        accumulate_digit(&value, integer[i] - '0');
    for (int32_t i = 0; i < fraction_count; i++)
        accumulate_digit(&value, fraction[i] - '0');
    set_magnitude(d, value);
    d->scale = fraction_count;
    d->negative = negative && !u128_is_zero(value);
}

/* The magnitude as `width` digits at least (COB_DECIMAL_DIGITS_MAX - 1 at
 * most), leading zeros added. */
static int32_t padded_digits(const cob_decimal *d, int32_t width, char *out)
{
    char digits[COB_DECIMAL_DIGITS_MAX];
    if (width > COB_DECIMAL_DIGITS_MAX - 1)
        width = COB_DECIMAL_DIGITS_MAX - 1;
    int32_t count = cob_decimal_digits(d, digits);
    if (count == 1 && digits[0] == '0')
        count = 0;
    int32_t total = count > width ? count : width;
    for (int32_t i = 0; i < total - count; i++)
        out[i] = '0';
    for (int32_t i = 0; i < count; i++)
        out[total - count + i] = digits[i];
    return total;
}

static void put_display(cob_field *field, const cob_decimal *d)
{
    const cob_attr *attr = field->attr;
    bool is_signed = attr->flags & COB_FLAG_SIGNED;
    bool leading = attr->flags & COB_FLAG_SIGN_LEADING;
    bool separate = is_signed && (attr->flags & COB_FLAG_SIGN_SEPARATE);
    int32_t count = separate ? field->size - 1 : field->size;
    unsigned char *digits = separate && leading ? field->data + 1 : field->data;
    char text[COB_DECIMAL_DIGITS_MAX];
    int32_t offset = padded_digits(d, count, text) - count;
    for (int32_t i = 0; i < count; i++)
        digits[i] = (unsigned char)(offset + i >= 0 ? text[offset + i] : '0');
    bool negative = is_signed && d->negative;
    if (separate)
        field->data[leading ? 0 : field->size - 1] = negative ? '-' : '+';
    else if (negative && count > 0)
        digits[leading ? 0 : count - 1] += COB_OVERPUNCH_NEGATIVE;
}

static void put_packed(cob_field *field, const cob_decimal *d)
{
    int32_t count = field->size * 2 - 1;
    char text[COB_DECIMAL_DIGITS_MAX];
    int32_t offset = padded_digits(d, count, text) - count;
    int sign = !(field->attr->flags & COB_FLAG_SIGNED) ? COB_PACKED_UNSIGNED : d->negative ? COB_PACKED_MINUS : COB_PACKED_PLUS;
    for (int32_t i = 0; i < field->size; i++) {
        int high = offset + 2 * i >= 0 ? text[offset + 2 * i] - '0' : 0;
        int low = i + 1 < field->size ? (offset + 2 * i + 1 >= 0 ? text[offset + 2 * i + 1] - '0' : 0) : sign;
        field->data[i] = (unsigned char)(high << 4 | low);
    }
}

static void put_binary(cob_field *field, int64_t value, bool native)
{
    int32_t size = field->size > 8 ? 8 : field->size;
    uint64_t bits = (uint64_t)value;
    if (native) {
        if (size == 1) {
            uint8_t v = (uint8_t)bits;
            cob_copy(field->data, &v, 1);
        } else if (size == 2) {
            uint16_t v = (uint16_t)bits;
            cob_copy(field->data, &v, 2);
        } else if (size == 4) {
            uint32_t v = (uint32_t)bits;
            cob_copy(field->data, &v, 4);
        } else
            cob_copy(field->data, &bits, 8);
        return;
    }
    for (int32_t i = size - 1; i >= 0; i--) {
        field->data[i] = (unsigned char)bits;
        bits >>= 8;
    }
}

/* Whether a COMP-5 item of `size` bytes holds the value, and the value
 * wrapped to its size. */
static bool fits_binary(const cob_decimal *d, int32_t size, bool is_signed, int64_t *wrapped)
{
    unsigned bits = (unsigned)(size >= 8 ? 64 : size * 8);
    u128 value = magnitude(d);
    uint64_t low = value.low;
    bool fits;
    if (is_signed) {
        uint64_t limit = (uint64_t)1 << (bits - 1);
        fits = value.high == 0 && (d->negative ? low <= limit : low < limit);
    } else
        fits = value.high == 0 && (bits == 64 || low < ((uint64_t)1 << bits));
    uint64_t pattern = d->negative && is_signed ? 0 - low : low;
    if (bits < 64) {
        pattern &= ((uint64_t)1 << bits) - 1;
        if (is_signed && (pattern >> (bits - 1)) & 1)
            pattern |= ~(uint64_t)0 << bits;
    }
    *wrapped = (int64_t)pattern;
    return fits;
}

/* `d` at a receiver's scale, for a receiver of `digits` digit positions:
 * when it has more decimals than `d` and scaling `d` up passes 128 bits, the
 * high-order digits the receiver cannot hold are dropped first (*dropped).
 * False when `d` is no value. */
static bool receiver_scale(cob_decimal *d, int32_t scale, int32_t digits, int32_t rounded, bool *dropped)
{
    *dropped = false;
    cob_decimal attempt = *d;
    cob_decimal_rescale(&attempt, scale, rounded);
    if (attempt.state == COB_DECIMAL_OK || d->state != COB_DECIMAL_OK || scale <= d->scale) {
        *d = attempt;
        return d->state == COB_DECIMAL_OK;
    }
    int32_t kept = d->scale + digits - scale;
    if (kept < 0)
        kept = 0;
    if (kept < POWERS) {
        u128 rest;
        u128_divide(magnitude(d), power_of_ten(kept), &rest);
        set_magnitude(d, rest);
    }
    *dropped = true;
    cob_decimal_rescale(d, scale, rounded);
    return d->state == COB_DECIMAL_OK;
}

static int32_t store_fixed(const cob_decimal *source, cob_field *field, int32_t options)
{
    const cob_attr *attr = field->attr;
    cob_decimal d = *source;
    int32_t digits = attr->digits > COB_DIGITS_MAX ? COB_DIGITS_MAX : attr->digits;
    bool dropped;
    if (!receiver_scale(&d, attr->scale, digits, options & COB_STORE_ROUNDED, &dropped) || (dropped && (options & COB_STORE_SIZE_ERROR)))
        return 1;
    bool is_signed = attr->flags & COB_FLAG_SIGNED;
    if (!is_signed)
        d.negative = 0;
    if (attr->type == COB_TYPE_NUMERIC_COMP5) {
        int64_t wrapped;
        bool fits = fits_binary(&d, field->size, is_signed, &wrapped);
        if (!fits && (options & COB_STORE_SIZE_ERROR))
            return 1;
        put_binary(field, wrapped, true);
        return !fits;
    }
    bool size_error = dropped || u128_compare(magnitude(&d), power_of_ten(digits)) >= 0;
    if (size_error) {
        if (options & COB_STORE_SIZE_ERROR)
            return 1;
        u128 rest;
        u128_divide(magnitude(&d), power_of_ten(digits), &rest);
        set_magnitude(&d, rest);
    }
    switch (attr->type) {
    case COB_TYPE_NUMERIC_DISPLAY:
        put_display(field, &d);
        break;
    case COB_TYPE_NUMERIC_PACKED:
        put_packed(field, &d);
        break;
    default: {
        int64_t value = (int64_t)d.low;
        put_binary(field, d.negative ? -value : value, false);
        break;
    }
    }
    return size_error;
}

static int32_t store_edited(const cob_decimal *source, cob_field *field, int32_t options)
{
    cob_picture_digits positions = cob_picture_scan(field->attr->picture);
    cob_decimal d = *source;
    int32_t digits = positions.digits > COB_DECIMAL_PRECISION ? COB_DECIMAL_PRECISION : positions.digits;
    bool dropped;
    if (!receiver_scale(&d, positions.scale, digits, options & COB_STORE_ROUNDED, &dropped) || (dropped && (options & COB_STORE_SIZE_ERROR)))
        return 1;
    bool size_error = dropped || u128_compare(magnitude(&d), power_of_ten(digits)) >= 0;
    if (size_error) {
        if (options & COB_STORE_SIZE_ERROR)
            return 1;
        u128 rest;
        u128_divide(magnitude(&d), power_of_ten(digits), &rest);
        set_magnitude(&d, rest);
    }
    char text[COB_DECIMAL_DIGITS_MAX];
    int32_t count = cob_decimal_digits(&d, text);
    cob_edit_number(field, text, count, d.negative && !cob_decimal_is_zero(&d));
    return size_error;
}

int32_t cob_decimal_get_field(const cob_decimal *d, cob_field *field, int32_t options)
{
    if (d->state != COB_DECIMAL_OK)
        return 1;
    switch (field->attr->type) {
    case COB_TYPE_NUMERIC_DISPLAY:
    case COB_TYPE_NUMERIC_BINARY:
    case COB_TYPE_NUMERIC_COMP5:
    case COB_TYPE_NUMERIC_PACKED:
        return store_fixed(d, field, options);
    case COB_TYPE_NUMERIC_FLOAT: {
        float v = (float)cob_decimal_get_double(d);
        cob_copy(field->data, &v, sizeof v);
        return 0;
    }
    case COB_TYPE_NUMERIC_DOUBLE: {
        double v = cob_decimal_get_double(d);
        cob_copy(field->data, &v, sizeof v);
        return 0;
    }
    case COB_TYPE_NUMERIC_DECIMAL:
        cob_copy(field->data, d, sizeof *d);
        return 0;
    case COB_TYPE_NUMERIC_EDITED:
        return store_edited(d, field, options);
    default: {
        cob_decimal whole = *d;
        cob_decimal_rescale(&whole, 0, 0);
        char text[COB_DECIMAL_DIGITS_MAX];
        int32_t count = cob_decimal_digits(&whole, text);
        if (field->attr->type == COB_TYPE_ALPHANUMERIC_EDITED)
            cob_edit_alphanumeric(field, (const unsigned char *)text, count);
        else
            cob_move_bytes(field, (const unsigned char *)text, count);
        return 0;
    }
    }
}

int64_t cob_get_integer(const cob_field *field)
{
    cob_decimal d;
    cob_decimal_set_field(&d, field);
    cob_decimal_rescale(&d, 0, 0);
    int64_t value;
    return d.state == COB_DECIMAL_OK && cob_decimal_to_int64(&d, &value) ? value : 0;
}

int64_t cob_get_int(const cob_field *field)
{
    cob_decimal d;
    cob_decimal_set_field(&d, field);
    int32_t scale = field->attr->scale;
    if (field->attr->type == COB_TYPE_NUMERIC_EDITED && field->attr->picture)
        scale = cob_picture_scan(field->attr->picture).scale;
    cob_decimal_rescale(&d, scale, 0);
    if (d.state != COB_DECIMAL_OK)
        return 0;
    u128 rest;
    u128_divide(magnitude(&d), power_of_ten(COB_DIGITS_MAX), &rest);
    int64_t value = (int64_t)rest.low;
    return d.negative ? -value : value;
}

int32_t cob_set_int(cob_field *field, int64_t value, int32_t scale, int32_t options)
{
    cob_decimal d;
    cob_decimal_set_int(&d, value, scale);
    return cob_decimal_get_field(&d, field, options);
}

double cob_get_double(const cob_field *field)
{
    if (field->attr->type == COB_TYPE_NUMERIC_FLOAT) {
        float v;
        cob_copy(&v, field->data, sizeof v);
        return v;
    }
    if (field->attr->type == COB_TYPE_NUMERIC_DOUBLE) {
        double v;
        cob_copy(&v, field->data, sizeof v);
        return v;
    }
    cob_decimal d;
    cob_decimal_set_field(&d, field);
    return cob_decimal_get_double(&d);
}

int32_t cob_set_double(cob_field *field, double value, int32_t options)
{
    int type = field->attr->type;
    if (type == COB_TYPE_NUMERIC_FLOAT) {
        float v = (float)value;
        cob_copy(field->data, &v, sizeof v);
        return 0;
    }
    if (type == COB_TYPE_NUMERIC_DOUBLE) {
        cob_copy(field->data, &value, sizeof value);
        return 0;
    }
    int32_t scale = 0;
    if (type == COB_TYPE_NUMERIC_EDITED)
        scale = cob_picture_scan(field->attr->picture).scale;
    else if (cob_type_is_numeric(type))
        scale = field->attr->scale;
    if (type == COB_TYPE_NUMERIC_DECIMAL)
        scale = COB_DECIMAL_PRECISION;
    cob_decimal d;
    cob_decimal_set_double(&d, value, scale, (options & COB_STORE_ROUNDED) != 0);
    return cob_decimal_get_field(&d, field, options & ~COB_STORE_ROUNDED);
}

int32_t cob_numeric_digit_text(const cob_field *field, unsigned char *out)
{
    cob_decimal d;
    cob_decimal_set_field(&d, field);
    cob_decimal_require_value(&d);
    int type = field->attr->type;
    int32_t width = 1;
    if (type == COB_TYPE_NUMERIC_DECIMAL || type == COB_TYPE_NUMERIC_FLOAT || type == COB_TYPE_NUMERIC_DOUBLE)
        cob_decimal_rescale(&d, 0, 0);
    else if (field->attr->scale < 0) {
        /* The scaling positions P on the right count as zero digits. */
        cob_decimal_rescale(&d, 0, 0);
        width = field->attr->digits - field->attr->scale;
    } else
        width = field->attr->digits;
    if (d.state != COB_DECIMAL_OK)
        cob_decimal_set_zero(&d);
    char text[COB_DECIMAL_DIGITS_MAX];
    int32_t count = padded_digits(&d, width, text);
    for (int32_t i = 0; i < count; i++)
        out[i] = (unsigned char)text[i];
    return count;
}

/* Significant digits DISPLAY prints for a COMP-2 item (a double's DBL_DIG: 15 in IEEE and hexadecimal floating
 * point), and at most for a COMP-1 one: the fewest that read back as the same float, FLT_DECIMAL_DIG at most (9). */
enum { DISPLAY_DOUBLE_DIGITS = DBL_DIG, DISPLAY_FLOAT_DIGITS_MAX = FLT_DECIMAL_DIG };

static int32_t format_decimal(const cob_decimal *source, unsigned char *out);

/* The power of ten of a positive finite value's first digit. */
static int32_t decimal_exponent(double magnitude)
{
    int32_t exponent = 0;
    double scaled = magnitude;
    while (scaled >= 10) {
        scaled /= 10;
        exponent++;
    }
    while (scaled < 1) {
        scaled *= 10;
        exponent--;
    }
    return exponent;
}

/* The fewest significant digits that give a float back exactly. */
static int32_t float_digits(double value)
{
    double magnitude = value < 0 ? -value : value;
    if (magnitude == 0 || magnitude - magnitude != 0)
        return 1;
    int32_t exponent = decimal_exponent(magnitude);
    for (int32_t digits = 1; digits < DISPLAY_FLOAT_DIGITS_MAX; digits++) {
        cob_decimal d;
        cob_decimal_set_double(&d, magnitude, digits - 1 - exponent, true);
        if (d.state == COB_DECIMAL_OK && (float)cob_decimal_get_double(&d) == (float)magnitude)
            return digits;
    }
    return DISPLAY_FLOAT_DIGITS_MAX;
}

static int32_t format_double(double value, int32_t significant, unsigned char *out)
{
    int32_t length = 0;
    if (value != value) {
        cob_copy(out, "NaN", 3);
        return 3;
    }
    if (value < 0) {
        out[length++] = '-';
        value = -value;
    }
    if (value - value != 0) {
        cob_copy(out + length, "Inf", 3);
        return length + 3;
    }
    if (value == 0) {
        out[length++] = '0';
        return length;
    }
    int32_t exponent = decimal_exponent(value);
    double scaled = value;
    for (int32_t e = exponent; e > 0; e--)
        scaled /= 10;
    for (int32_t e = exponent; e < 0; e++)
        scaled *= 10;
    bool plain = exponent >= -6 && exponent < 18;
    cob_decimal d;
    if (plain)
        cob_decimal_set_double(&d, value, significant - 1 - exponent, true);
    else {
        cob_decimal ten;
        cob_decimal_set_int(&ten, 10, 0);
        cob_decimal_set_double(&d, scaled, significant - 1, true);
        if (cob_decimal_compare(&d, &ten) >= 0) {
            cob_decimal_set_int(&d, 1, 0);
            exponent++;
        }
    }
    cob_decimal_normalize(&d);
    length += format_decimal(&d, out + length);
    if (!plain) {
        out[length++] = 'E';
        out[length++] = exponent < 0 ? '-' : '+';
        int32_t magnitude_exponent = exponent < 0 ? -exponent : exponent;
        if (magnitude_exponent >= 100)
            out[length++] = (unsigned char)('0' + magnitude_exponent / 100);
        out[length++] = (unsigned char)('0' + magnitude_exponent / 10 % 10);
        out[length++] = (unsigned char)('0' + magnitude_exponent % 10);
    }
    return length;
}

static int32_t format_decimal(const cob_decimal *source, unsigned char *out)
{
    cob_decimal_require_value(source);
    cob_decimal d = *source;
    if (d.scale < 0)
        cob_decimal_rescale(&d, 0, 0);
    char digits[COB_DECIMAL_DIGITS_MAX];
    int32_t count = cob_decimal_digits(&d, digits);
    int32_t length = 0;
    if (d.negative)
        out[length++] = '-';
    int32_t integer_count = count - d.scale;
    if (integer_count <= 0)
        out[length++] = '0';
    for (int32_t i = 0; i < integer_count; i++)
        out[length++] = (unsigned char)digits[i];
    if (d.scale > 0) {
        out[length++] = '.';
        for (int32_t i = 0; i < -integer_count; i++)
            out[length++] = '0';
        for (int32_t i = integer_count < 0 ? 0 : integer_count; i < count; i++)
            out[length++] = (unsigned char)digits[i];
    }
    return length;
}

int32_t cob_display_text(const cob_field *field, unsigned char *out)
{
    const cob_attr *attr = field->attr;
    switch (attr->type) {
    case COB_TYPE_NUMERIC_BINARY:
    case COB_TYPE_NUMERIC_COMP5:
    case COB_TYPE_NUMERIC_PACKED: {
        cob_decimal d;
        cob_decimal_set_field(&d, field);
        char text[COB_DECIMAL_DIGITS_MAX];
        int32_t count = padded_digits(&d, attr->digits ? attr->digits : 1, text);
        for (int32_t i = 0; i < count; i++)
            out[i] = (unsigned char)text[i];
        if (d.negative && (attr->flags & COB_FLAG_SIGNED))
            out[count - 1] += COB_OVERPUNCH_NEGATIVE;
        return count;
    }
    case COB_TYPE_NUMERIC_DECIMAL: {
        cob_decimal d;
        cob_copy(&d, field->data, sizeof d);
        return format_decimal(&d, out);
    }
    case COB_TYPE_NUMERIC_FLOAT: {
        double value = cob_get_double(field);
        return format_double(value, float_digits(value), out);
    }
    case COB_TYPE_NUMERIC_DOUBLE:
        return format_double(cob_get_double(field), DISPLAY_DOUBLE_DIGITS, out);
    case COB_TYPE_POINTER: {
        uint64_t bits = 0;
        if (field->size == 4) {
            uint32_t v;
            cob_copy(&v, field->data, 4);
            bits = v;
        } else
            cob_copy(&bits, field->data, 8);
        int32_t digits = field->size * 2;
        out[0] = '0';
        out[1] = 'x';
        for (int32_t i = 0; i < digits; i++)
            out[2 + i] = (unsigned char)"0123456789abcdef"[(bits >> (4 * (digits - 1 - i))) & 0x0f];
        return digits + 2;
    }
    default: {
        int32_t length = field->size < COB_DISPLAY_TEXT_MAX ? field->size : COB_DISPLAY_TEXT_MAX;
        cob_copy(out, field->data, (size_t)length);
        return length;
    }
    }
}
