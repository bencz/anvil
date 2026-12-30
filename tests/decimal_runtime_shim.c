/* Calls the decimal operations tests/decimal_runtime_codegen.c generated and
 * checks the bytes they store, their results and the decimal constants'
 * bytes; returns the number of the first check that fails, 0 when all
 * pass. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "decimal_shapes.h"

int32_t dec_add(void *d, const void *a, const void *b);
int32_t dec_sub(void *d, const void *a, const void *b);
int32_t dec_mul(void *d, const void *a, const void *b);
int32_t dec_div(void *d, const void *a, const void *b);
int32_t dec_move(void *d, const void *s);
int32_t dec_add_packed(void *d, const void *a, const void *b);
int32_t dec_sub_packed(void *d, const void *a, const void *b);
int32_t dec_add_wide(void *d, const void *a, const void *b);
int32_t dec_compare_packed(const void *a, const void *b);
int32_t dec_move_zoned(void *d, const void *s);
int32_t dec_add_shift_left(void *d, const void *a, const void *b);
int32_t dec_add_shift_right(void *d, const void *a, const void *b);
int32_t dec_add_truncate(void *d, const void *a, const void *b);
int32_t dec_move_from_zoned(void *d, const void *s);
int32_t dec_move_to_ascii(void *d, const void *s);
int32_t dec_move_to_zoned_unsigned(void *d, const void *s);
int32_t dec_move_to_ascii_signed(void *d, const void *s);
int32_t dec_move_packed_up(void *d, const void *s);
int32_t dec_move_packed_down(void *d, const void *s);
int32_t dec_move_packed_unsigned(void *d, const void *s);
int32_t dec_move_packed_wide(void *d, const void *s);
int32_t dec_compare(const void *a, const void *b);
int64_t dec_to_int(const void *s);
int32_t dec_from_int(void *d, int64_t value);
extern const unsigned char dec_packed[3], dec_zoned[4], dec_ascii[4], dec_unsigned[3];

static bool same(const unsigned char *got, const unsigned char *want, size_t size)
{
    for (size_t i = 0; i < size; i++)
        if (got[i] != want[i])
            return false;
    return true;
}

static int decimal_check(void)
{
    /* packed(7,2) = zoned ASCII(5,1) -123.4 + unsigned packed(4,0) 42: -81.40. */
    static const unsigned char ascii_minus_123_4[] = { 0x30, 0x31, 0x32, 0x33, 0x74 };
    static const unsigned char unsigned_42[] = { 0x00, 0x04, 0x2F };
    unsigned char sum[4];
    static const unsigned char minus_81_40[] = { 0x00, 0x08, 0x14, 0x0D };
    if (dec_add(sum, ascii_minus_123_4, unsigned_42) != 0 || !same(sum, minus_81_40, 4))
        return 1;
    /* zoned(9,3) = packed(7,2) 12345.67 - zoned ASCII(5,1) 1000.5: 11345.170 in IBM's zones. */
    static const unsigned char packed_12345_67[] = { 0x12, 0x34, 0x56, 0x7C };
    static const unsigned char ascii_1000_5[] = { 0x31, 0x30, 0x30, 0x30, 0x35 };
    unsigned char difference[9];
    static const unsigned char zoned_11345_170[] = { 0xF0, 0xF1, 0xF1, 0xF3, 0xF4, 0xF5, 0xF1, 0xF7, 0xC0 };
    if (dec_sub(difference, packed_12345_67, ascii_1000_5) != 0 || !same(difference, zoned_11345_170, 9))
        return 2;
    /* packed(15,3) = 12345.67 * 1000.5 = 12351842.835. */
    unsigned char product[8];
    static const unsigned char product_digits[] = { 0x00, 0x00, 0x12, 0x35, 0x18, 0x42, 0x83, 0x5C };
    if (dec_mul(product, packed_12345_67, ascii_1000_5) != 0 || !same(product, product_digits, 8))
        return 3;
    /* packed(9,4) = packed(7,2) 100.00 / packed(5,3) 3.000: 33.3333; a zero divisor reports and stores nothing. */
    static const unsigned char packed_100_00[] = { 0x00, 0x10, 0x00, 0x0C };
    static const unsigned char packed_3_000[] = { 0x03, 0x00, 0x0C };
    static const unsigned char packed_zero[] = { 0x00, 0x00, 0x0C };
    unsigned char quotient[5];
    static const unsigned char quotient_digits[] = { 0x00, 0x03, 0x33, 0x33, 0x3C };
    if (dec_div(quotient, packed_100_00, packed_3_000) != 0 || !same(quotient, quotient_digits, 5))
        return 4;
    if (dec_div(quotient, packed_100_00, packed_zero) == 0 || !same(quotient, quotient_digits, 5))
        return 5;
    /* unsigned packed(3,0) = zoned ASCII(6,2) -1234.56: the magnitude's last three integer digits, reported. */
    static const unsigned char ascii_minus_1234_56[] = { 0x31, 0x32, 0x33, 0x34, 0x35, 0x76 };
    unsigned char moved[2];
    static const unsigned char unsigned_234[] = { 0x23, 0x4F };
    if (dec_move(moved, ascii_minus_1234_56) == 0 || !same(moved, unsigned_234, 2))
        return 6;
    /* packed(7,2) against zoned ASCII(5,1), the scales aligned. */
    static const unsigned char packed_minus_1_00[] = { 0x00, 0x00, 0x10, 0x0D };
    static const unsigned char ascii_minus_1_0[] = { 0x30, 0x30, 0x30, 0x31, 0x70 };
    static const unsigned char packed_5_00[] = { 0x00, 0x00, 0x50, 0x0C };
    static const unsigned char ascii_minus_3_0[] = { 0x30, 0x30, 0x30, 0x33, 0x70 };
    if (dec_compare(packed_minus_1_00, ascii_minus_1_0) != 0 || dec_compare(packed_5_00, ascii_minus_3_0) != 1 ||
        dec_compare(packed_minus_1_00, ascii_minus_3_0) != 1)
        return 7;
    /* packed(18,2) -123456789012345.67 as the integer of its digits. */
    static const unsigned char packed_18[] = { 0x00, 0x12, 0x34, 0x56, 0x78, 0x90, 0x12, 0x34, 0x56, 0x7D };
    if (dec_to_int(packed_18) != -12345678901234567LL)
        return 8;
    /* packed(15,3) from -9876543210: -9876543.210; 10^15 does not fit. */
    unsigned char from[8];
    static const unsigned char from_digits[] = { 0x00, 0x00, 0x09, 0x87, 0x65, 0x43, 0x21, 0x0D };
    if (dec_from_int(from, -9876543210LL) != 0 || !same(from, from_digits, 8))
        return 9;
    if (dec_from_int(from, 1000000000000000LL) == 0)
        return 10;
    /* Packed operands only (POWER8's bcdadd. and bcdsub. on PowerPC): packed(9,4) = packed(7,2) + packed(5,3), the
     * scales aligned, and the sum past 9 digits reported with its low digits kept. */
    unsigned char sum4[5];
    static const unsigned char sum4_digits[] = { 0x12, 0x34, 0x86, 0x70, 0x0C };
    if (dec_add_packed(sum4, packed_12345_67, packed_3_000) != 0 || !same(sum4, sum4_digits, 5))
        return 12;
    static const unsigned char packed_99999_99[] = { 0x99, 0x99, 0x99, 0x9C };
    static const unsigned char packed_99_999[] = { 0x99, 0x99, 0x9C };
    static const unsigned char sum4_low[] = { 0x00, 0x09, 0x99, 0x89, 0x0C };
    if (dec_add_packed(sum4, packed_99999_99, packed_99_999) == 0 || !same(sum4, sum4_low, 5))
        return 13;
    /* unsigned packed(3,0) = packed(7,2) - packed(5,3): 12342.670 is 342 reported; -1.500 truncates to -1, stored 1. */
    unsigned char magnitude[2];
    static const unsigned char unsigned_342[] = { 0x34, 0x2F };
    static const unsigned char packed_0_500[] = { 0x00, 0x50, 0x0C };
    static const unsigned char unsigned_1[] = { 0x00, 0x1F };
    if (dec_sub_packed(magnitude, packed_12345_67, packed_3_000) == 0 || !same(magnitude, unsigned_342, 2))
        return 14;
    if (dec_sub_packed(magnitude, packed_minus_1_00, packed_0_500) != 0 || !same(magnitude, unsigned_1, 2))
        return 15;
    /* packed(18,2) = -123456789012345.67 + 12345.67: digits across both doublewords. */
    unsigned char wide[10];
    static const unsigned char wide_digits[] = { 0x00, 0x12, 0x34, 0x56, 0x78, 0x90, 0x00, 0x00, 0x00, 0x0D };
    if (dec_add_wide(wide, packed_18, packed_12345_67) != 0 || !same(wide, wide_digits, 10))
        return 16;
    static const unsigned char packed_3_00[] = { 0x00, 0x00, 0x30, 0x0C };
    if (dec_compare_packed(packed_minus_1_00, packed_0_500) != -1 || dec_compare_packed(packed_5_00, packed_3_000) != 1 ||
        dec_compare_packed(packed_3_00, packed_3_000) != 0)
        return 17;
    /* IBM zoned(9,3) from packed(7,2). */
    unsigned char zoned9[9];
    static const unsigned char zoned_12345_670[] = { 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xC0 };
    static const unsigned char zoned_minus_1_000[] = { 0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xF1, 0xF0, 0xF0, 0xD0 };
    if (dec_move_zoned(zoned9, packed_12345_67) != 0 || !same(zoned9, zoned_12345_670, 9))
        return 18;
    if (dec_move_zoned(zoned9, packed_minus_1_00) != 0 || !same(zoned9, zoned_minus_1_000, 9))
        return 19;
    /* Shifts of 20 digits, left and right (past a doubleword of digits): packed(25,20) = packed(3,0) 123 + -45 is
     * 78 followed by 20 zeros; packed(5,0) = packed(25,20) 1.5 + 2.75 truncated to 4. */
    static const unsigned char packed_123[] = { 0x12, 0x3C };
    static const unsigned char packed_minus_45[] = { 0x04, 0x5D };
    unsigned char shifted[13];
    static const unsigned char shifted_78[] = { 0x00, 0x07, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C };
    if (dec_add_shift_left(shifted, packed_123, packed_minus_45) != 0 || !same(shifted, shifted_78, 13))
        return 20;
    static const unsigned char packed_1_5[] = { 0x00, 0x00, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C };
    static const unsigned char packed_2_75[] = { 0x00, 0x00, 0x27, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C };
    unsigned char four[3];
    static const unsigned char packed_4[] = { 0x00, 0x00, 0x4C };
    if (dec_add_shift_right(four, packed_1_5, packed_2_75) != 0 || !same(four, packed_4, 3))
        return 21;
    /* -0.40 + 0.000 truncated to packed(3,0) is a zero, stored positive; -0 equals +0. */
    static const unsigned char packed_minus_0_40[] = { 0x00, 0x00, 0x04, 0x0D };
    static const unsigned char packed_zero_3[] = { 0x00, 0x00, 0x0C };
    unsigned char zero[2];
    static const unsigned char packed_plus_0[] = { 0x00, 0x0C };
    if (dec_add_truncate(zero, packed_minus_0_40, packed_zero_3) != 0 || !same(zero, packed_plus_0, 2))
        return 22;
    static const unsigned char packed_minus_0[] = { 0x00, 0x00, 0x00, 0x0D };
    if (dec_compare_packed(packed_minus_0, packed_zero_3) != 0)
        return 23;
    /* IBM zoned(6,1) into packed(7,2): a C and an F sign are both plus, stored C. */
    unsigned char from_zoned[4];
    static const unsigned char zoned_plus_c[] = { 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xC5 };
    static const unsigned char zoned_plus_f[] = { 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5 };
    static const unsigned char zoned_minus[] = { 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xD5 };
    static const unsigned char packed_1234_50[] = { 0x01, 0x23, 0x45, 0x0C };
    static const unsigned char packed_minus_1234_50[] = { 0x01, 0x23, 0x45, 0x0D };
    if (dec_move_from_zoned(from_zoned, zoned_plus_c) != 0 || !same(from_zoned, packed_1234_50, 4) ||
        dec_move_from_zoned(from_zoned, zoned_plus_f) != 0 || !same(from_zoned, packed_1234_50, 4) ||
        dec_move_from_zoned(from_zoned, zoned_minus) != 0 || !same(from_zoned, packed_minus_1234_50, 4))
        return 24;
    /* Unsigned zoned receivers of packed(7,2) -1234.56: the magnitude's digits, the last byte's zone the digit's. */
    static const unsigned char packed_minus_1234_56[] = { 0x01, 0x23, 0x45, 0x6D };
    unsigned char text[4];
    static const unsigned char ascii_1234[] = { 0x31, 0x32, 0x33, 0x34 };
    static const unsigned char ibm_1234[] = { 0xF1, 0xF2, 0xF3, 0xF4 };
    if (dec_move_to_ascii(text, packed_minus_1234_56) != 0 || !same(text, ascii_1234, 4) ||
        dec_move_to_zoned_unsigned(text, packed_minus_1234_56) != 0 || !same(text, ibm_1234, 4))
        return 25;
    /* A signed ASCII zoned(5,1) receiver: -1234.5, the last byte's zone 7. */
    unsigned char signed_text[5];
    static const unsigned char ascii_minus_1234_5[] = { 0x31, 0x32, 0x33, 0x34, 0x75 };
    if (dec_move_to_ascii_signed(signed_text, packed_minus_1234_56) != 0 || !same(signed_text, ascii_minus_1234_5, 5))
        return 26;
    /* Packed(7,2) into packed receivers: the sign made C or D (B is minus, A and F plus), digits dropped above
     * (overflow) and below (truncated), a negative zero made positive. */
    static const unsigned char packed_b[] = { 0x01, 0x23, 0x45, 0x6B };
    static const unsigned char packed_f[] = { 0x01, 0x23, 0x45, 0x6F };
    static const unsigned char packed_a[] = { 0x00, 0x00, 0x00, 0x7A };
    static const unsigned char packed_minus_0_01[] = { 0x00, 0x00, 0x00, 0x1D };
    static const unsigned char up_minus[] = { 0x01, 0x23, 0x45, 0x60, 0x0D };
    static const unsigned char up_plus[] = { 0x01, 0x23, 0x45, 0x60, 0x0C };
    static const unsigned char down_minus[] = { 0x02, 0x34, 0x5D };
    static const unsigned char down_zero[] = { 0x00, 0x00, 0x0C };
    static const unsigned char unsigned_up[] = { 0x23, 0x45, 0x6F };
    /* 0.07 at scale 20: a shift of 18 digits, past a doubleword. */
    static const unsigned char wide_plus[] = { 0x00, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C };
    unsigned char moved_packed[5];
    if (dec_move_packed_up(moved_packed, packed_b) != 0 || !same(moved_packed, up_minus, 5) || dec_move_packed_up(moved_packed, packed_f) != 0 ||
        !same(moved_packed, up_plus, 5))
        return 27;
    if (dec_move_packed_down(moved_packed, packed_b) == 0 || !same(moved_packed, down_minus, 3) ||
        dec_move_packed_down(moved_packed, packed_minus_0_01) != 0 || !same(moved_packed, down_zero, 3))
        return 28;
    if (dec_move_packed_unsigned(moved_packed, packed_b) == 0 || !same(moved_packed, unsigned_up, 3))
        return 29;
    unsigned char widened[13];
    if (dec_move_packed_wide(widened, packed_a) != 0 || !same(widened, wide_plus, 13))
        return 30;
    /* Constants: packed(5,2) -123.45, IBM zoned(4,1) 12.5, ASCII zoned(4,1) -12.5, unsigned packed(4,0) 42. */
    static const unsigned char packed_constant[] = { 0x12, 0x34, 0x5D };
    static const unsigned char zoned_constant[] = { 0xF0, 0xF1, 0xF2, 0xC5 };
    static const unsigned char ascii_constant[] = { 0x30, 0x31, 0x32, 0x75 };
    if (!same(dec_packed, packed_constant, 3) || !same(dec_zoned, zoned_constant, 4) || !same(dec_ascii, ascii_constant, 4) ||
        !same(dec_unsigned, unsigned_42, 3))
        return 11;
    return 0;
}

int32_t dec_shape(int32_t index, void *d, const void *a, const void *b);
int32_t __anvil_decimal_add(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_sub(void *dst, uint32_t dst_desc, const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);
int32_t __anvil_decimal_move(void *dst, uint32_t dst_desc, const void *src, uint32_t src_desc);
int32_t __anvil_decimal_compare(const void *a, uint32_t a_desc, const void *b, uint32_t b_desc);

enum { SHAPE_RUNS = 3000, SHAPE_FIELD = 16, SHAPE_FAILURE = 100 };

static uint64_t shape_state = 0x9E3779B97F4A7C15u;

static unsigned shape_random(unsigned bound)
{
    shape_state ^= shape_state << 13;
    shape_state ^= shape_state >> 7;
    shape_state ^= shape_state << 17;
    return (unsigned)(shape_state >> 32) % bound;
}

/* The descriptor an operation passes for an operand (doc/IR.md, "Decimal Arithmetic"): the precision in bits 0 to 7,
 * the scale in bits 8 to 15, bit 24 for a signed decimal (packed: encoding 0). */
enum { DESCRIPTOR_SCALE_SHIFT = 8, DESCRIPTOR_SIGNED_BIT = 24 };

static uint32_t shape_descriptor(shape_operand_t operand)
{
    return operand.precision | operand.scale << DESCRIPTOR_SCALE_SHIFT | (operand.is_signed ? 1u << DESCRIPTOR_SIGNED_BIT : 0u);
}

static unsigned shape_bytes(shape_operand_t operand)
{
    return (operand.precision + 2) / 2;
}

/* A random packed field of `operand` in `field`: a run of digits (often none, or all nines), any valid sign. */
static void shape_operand(unsigned char *field, shape_operand_t operand)
{
    static const unsigned char signs[] = { 0xC, 0xD, 0xF, 0xB, 0xA, 0xE };
    unsigned bytes = shape_bytes(operand);
    unsigned digits = shape_random(4) == 0 ? 0 : 1 + shape_random(operand.precision);
    unsigned kind = shape_random(4);
    for (unsigned i = 0; i < SHAPE_FIELD; i++)
        field[i] = 0;
    for (unsigned i = 0; i < digits; i++) {
        unsigned digit = kind == 0 ? 9 : kind == 1 && i + 1 < digits ? 0 : shape_random(10);
        unsigned nibble = bytes * 2 - 2 - i;
        field[nibble / 2] |= (unsigned char)(nibble % 2 ? digit : digit << 4);
    }
    field[bytes - 1] |= signs[shape_random(sizeof signs)];
}

static int32_t shape_reference(const decimal_shape_t *shape, void *d, const void *a, const void *b)
{
    switch (shape->operation) {
    case SHAPE_ADD:
        return __anvil_decimal_add(d, shape_descriptor(shape->d), a, shape_descriptor(shape->a), b, shape_descriptor(shape->b));
    case SHAPE_SUB:
        return __anvil_decimal_sub(d, shape_descriptor(shape->d), a, shape_descriptor(shape->a), b, shape_descriptor(shape->b));
    case SHAPE_COMPARE:
        return __anvil_decimal_compare(a, shape_descriptor(shape->a), b, shape_descriptor(shape->b));
    default:
        return __anvil_decimal_move(d, shape_descriptor(shape->d), a, shape_descriptor(shape->a));
    }
}

/* Where a run places the receiver: apart from the operands, at a, at b, or overlapping a from before or after. */
enum { PLACE_APART, PLACE_AT_A, PLACE_AT_B, PLACE_BEFORE_A, PLACE_AFTER_A, PLACES };
/* Each field's region of the buffer: a field and room for an offset of 0 to 7. */
enum { SHAPE_OFFSETS = 8, SHAPE_REGION = SHAPE_FIELD + SHAPE_OFFSETS, SHAPE_BUFFER = 4 * SHAPE_REGION };

/* Each shape's generated code against the routines on random operands at offsets 0 to 7, the receiver apart from
 * them, on either operand, or overlapping the first from either side; the whole buffer compared, so a store past the
 * receiver shows. SHAPE_FAILURE plus the shape's index on a difference. */
static int shape_check(void)
{
    for (unsigned index = 0; index < DECIMAL_SHAPES; index++) {
        const decimal_shape_t *shape = &decimal_shapes[index];
        shape_operand_t b_type = shape->b.precision ? shape->b : shape->a;
        for (unsigned run = 0; run < SHAPE_RUNS; run++) {
            unsigned char a[SHAPE_FIELD], b[SHAPE_FIELD], got[SHAPE_BUFFER], want[SHAPE_BUFFER];
            shape_operand(a, shape->a);
            shape_operand(b, b_type);
            for (unsigned i = 0; i < SHAPE_BUFFER; i++)
                got[i] = want[i] = (unsigned char)(0x5A + i);
            unsigned a_at = SHAPE_REGION + shape_random(SHAPE_OFFSETS);
            unsigned b_at = 2 * SHAPE_REGION + shape_random(SHAPE_OFFSETS);
            for (unsigned i = 0; i < shape_bytes(shape->a); i++)
                got[a_at + i] = want[a_at + i] = a[i];
            for (unsigned i = 0; i < shape_bytes(b_type); i++)
                got[b_at + i] = want[b_at + i] = b[i];
            unsigned d_bytes = shape_bytes(shape->d.precision ? shape->d : shape->a);
            unsigned shift = 1 + shape_random(d_bytes > 1 ? d_bytes - 1 : 1);
            unsigned place = shape->operation == SHAPE_COMPARE ? PLACE_APART : run % PLACES;
            unsigned d_at = place == PLACE_AT_A       ? a_at
                            : place == PLACE_AT_B     ? (shape->operation == SHAPE_MOVE ? a_at : b_at)
                            : place == PLACE_BEFORE_A ? a_at - shift
                            : place == PLACE_AFTER_A  ? a_at + shift
                                                      : 3 * SHAPE_REGION + shape_random(SHAPE_OFFSETS);
            int32_t generated = dec_shape((int32_t)index, got + d_at, got + a_at, got + b_at);
            int32_t reference = shape_reference(shape, want + d_at, want + a_at, want + b_at);
            if (generated != reference || !same(got, want, SHAPE_BUFFER))
                return SHAPE_FAILURE + (int)index;
        }
    }
    return 0;
}

static int all_checks(void)
{
    int failure = decimal_check();
    return failure ? failure : shape_check();
}

#ifdef DECIMAL_FREESTANDING
int test_main(void) { return all_checks(); }
#else
int main(void) { return all_checks(); }
#endif
