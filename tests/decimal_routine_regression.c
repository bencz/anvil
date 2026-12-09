/* runtime/anvil_decimal.c against an independent reference: random operands
 * of 18 digits at most in every encoding, signed and unsigned, every scale,
 * and the receiver's bytes and overflow result of each operation computed
 * in 128-bit integers (exact for such operands: a product of two has 36
 * digits, a quotient's dividend 18 + 18 + 18 digits fits no 128 bits, so
 * quotients keep to scales that do). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int32_t __anvil_decimal_add(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_sub(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_mul(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_div(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_move(void *dst, uint32_t dst_desc, const void *src, uint32_t src_desc);
int32_t __anvil_decimal_compare(const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int64_t __anvil_decimal_to_int(const void *src, uint32_t desc);
int32_t __anvil_decimal_from_int(void *dst, uint32_t desc, int64_t value);

#ifdef __SIZEOF_INT128__
typedef __int128 i128;

enum { DIGITS = 18, CASES = 20000, MAX_BYTES = 32 };

typedef struct {
    unsigned precision, scale, encoding;
    bool is_signed;
} operand;

static uint64_t state = 88172645463325252u;

static uint64_t next(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static i128 power(unsigned n)
{
    i128 p = 1;
    while (n--)
        p *= 10;
    return p;
}

static uint32_t descriptor(operand o)
{
    return o.precision | o.scale << 8 | o.encoding << 16 | (o.is_signed ? 1u << 24 : 0u);
}

static unsigned bytes_of(operand o)
{
    return o.encoding == 0 ? (o.precision + 2) / 2 : o.precision;
}

static operand random_operand(void)
{
    operand o;
    o.precision = 1 + (unsigned)(next() % DIGITS);
    o.scale = (unsigned)(next() % (o.precision + 1));
    o.encoding = (unsigned)(next() % 3);
    o.is_signed = next() % 4 != 0;
    return o;
}

/* The bytes of `digits` (|digits| < 10^precision) in `o`'s encoding, a zero positive. */
static void encode(operand o, i128 digits, unsigned char *out)
{
    bool negative = o.is_signed && digits < 0;
    i128 magnitude = digits < 0 ? -digits : digits;
    unsigned char d[MAX_BYTES * 2];
    for (unsigned i = 0; i < o.precision; i++) {
        d[o.precision - 1 - i] = (unsigned char)(magnitude % 10);
        magnitude /= 10;
    }
    if (o.encoding == 0) {
        unsigned size = bytes_of(o);
        memset(out, 0, size);
        unsigned first = 2 * size - 1 - o.precision;
        for (unsigned i = 0; i < o.precision; i++) {
            unsigned nibble = first + i;
            out[nibble / 2] |= (unsigned char)(nibble % 2 ? d[i] : d[i] << 4);
        }
        out[size - 1] |= (unsigned char)(!o.is_signed ? 0xF : negative ? 0xD : 0xC);
    } else {
        unsigned zone = o.encoding == 1 ? 0xF : 0x3;
        for (unsigned i = 0; i < o.precision; i++)
            out[i] = (unsigned char)(zone << 4 | d[i]);
        if (o.is_signed) {
            unsigned last = o.encoding == 1 ? (negative ? 0xD : 0xC) : (negative ? 0x7 : 0x3);
            out[o.precision - 1] = (unsigned char)(last << 4 | d[o.precision - 1]);
        }
    }
}

static i128 random_digits(operand o)
{
    i128 limit = power(o.precision);
    i128 v = (i128)(next() % (uint64_t)limit);
    return o.is_signed && next() % 2 ? -v : v;
}

/* `exact` (at `scale`) at the receiver's scale truncated toward zero, then its precision's low digits, an unsigned
 * receiver taking the magnitude; whether high digits were lost.  Computed on the magnitude without forming the
 * shifted value, which a product of 36 digits moved left would take past 128 bits. */
static i128 fit(operand o, i128 exact, unsigned scale, bool *lost)
{
    i128 magnitude = exact < 0 ? -exact : exact;
    i128 low;
    if (o.scale >= scale) {
        unsigned shift = o.scale - scale;
        if (shift >= o.precision) {
            low = 0;
            *lost = magnitude != 0;
        } else {
            i128 room = power(o.precision - shift);
            low = magnitude % room * power(shift);
            *lost = magnitude >= room;
        }
    } else {
        magnitude /= power(scale - o.scale);
        low = magnitude % power(o.precision);
        *lost = magnitude >= power(o.precision);
    }
    if (!o.is_signed)
        return low;
    return exact < 0 ? -low : low;
}

static int failures;

static void check(bool ok, const char *what, int index)
{
    if (!ok && failures++ < 10)
        fprintf(stderr, "[FAIL] %s (case %d)\n", what, index);
}

int main(void)
{
    for (int index = 0; index < CASES; index++) {
        operand a = random_operand(), b = random_operand(), d = random_operand();
        i128 x = random_digits(a), y = random_digits(b);
        unsigned char ab[MAX_BYTES], bb[MAX_BYTES], want[MAX_BYTES], got[MAX_BYTES];
        encode(a, x, ab);
        encode(b, y, bb);
        bool lost;
        i128 v;
        int operation = (int)(next() % 6);
        int32_t result = 0;
        unsigned scale = a.scale > b.scale ? a.scale : b.scale;
        i128 xs = x * power(scale - a.scale), ys = y * power(scale - b.scale);
        switch (operation) {
        case 0:
            v = fit(d, xs + ys, scale, &lost);
            result = __anvil_decimal_add(got, descriptor(d), ab, descriptor(a), bb, descriptor(b));
            break;
        case 1:
            v = fit(d, xs - ys, scale, &lost);
            result = __anvil_decimal_sub(got, descriptor(d), ab, descriptor(a), bb, descriptor(b));
            break;
        case 2:
            v = fit(d, x * y, a.scale + b.scale, &lost);
            result = __anvil_decimal_mul(got, descriptor(d), ab, descriptor(a), bb, descriptor(b));
            break;
        case 3: {
            /* q = x * 10^(d - a + b) / y, truncated: kept within 128 bits by the receiver's scale. */
            int shift = (int)d.scale - (int)a.scale + (int)b.scale;
            if (y == 0) {
                memcpy(got, "untouched", 9);
                check(__anvil_decimal_div(got, descriptor(d), ab, descriptor(a), bb, descriptor(b)) != 0 && memcmp(got, "untouched", 9) == 0,
                      "a zero divisor reports and stores nothing", index);
                continue;
            }
            if (shift > DIGITS)
                continue;
            i128 numerator = shift >= 0 ? x * power((unsigned)shift) : x / power((unsigned)-shift);
            v = fit(d, numerator / y, d.scale, &lost);
            result = __anvil_decimal_div(got, descriptor(d), ab, descriptor(a), bb, descriptor(b));
            break;
        }
        case 4:
            v = fit(d, x, a.scale, &lost);
            result = __anvil_decimal_move(got, descriptor(d), ab, descriptor(a));
            break;
        default: {
            int order = xs < ys ? -1 : xs > ys ? 1 : 0;
            check(__anvil_decimal_compare(ab, descriptor(a), bb, descriptor(b)) == order, "a comparison", index);
            check(__anvil_decimal_to_int(ab, descriptor(a)) == (int64_t)x, "to an integer", index);
            v = fit(d, x, d.scale, &lost);
            result = __anvil_decimal_from_int(got, descriptor(d), (int64_t)x);
            break;
        }
        }
        encode(d, v, want);
        check(memcmp(got, want, bytes_of(d)) == 0, "the receiver's bytes", index);
        check((result != 0) == lost, "the overflow result", index);
    }
    if (failures) {
        fprintf(stderr, "%d decimal routine check(s) failed\n", failures);
        return 1;
    }
    printf("decimal routine regression tests passed\n");
    return 0;
}
#else
/* The reference needs 128-bit integers, which this compiler has not. */
int main(void)
{
    printf("decimal routine regression tests skipped (no 128-bit integers)\n");
    return 0;
}
#endif
