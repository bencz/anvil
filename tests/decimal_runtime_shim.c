/* Calls the decimal operations tests/decimal_runtime_codegen.c generated and
 * checks the bytes they store, their results and the decimal constants'
 * bytes; returns the number of the first check that fails, 0 when all
 * pass. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int32_t dec_add(void *d, const void *a, const void *b);
int32_t dec_sub(void *d, const void *a, const void *b);
int32_t dec_mul(void *d, const void *a, const void *b);
int32_t dec_div(void *d, const void *a, const void *b);
int32_t dec_move(void *d, const void *s);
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
    /* Constants: packed(5,2) -123.45, IBM zoned(4,1) 12.5, ASCII zoned(4,1) -12.5, unsigned packed(4,0) 42. */
    static const unsigned char packed_constant[] = { 0x12, 0x34, 0x5D };
    static const unsigned char zoned_constant[] = { 0xF0, 0xF1, 0xF2, 0xC5 };
    static const unsigned char ascii_constant[] = { 0x30, 0x31, 0x32, 0x75 };
    if (!same(dec_packed, packed_constant, 3) || !same(dec_zoned, zoned_constant, 4) || !same(dec_ascii, ascii_constant, 4) ||
        !same(dec_unsigned, unsigned_42, 3))
        return 11;
    return 0;
}

#ifdef DECIMAL_FREESTANDING
int test_main(void) { return decimal_check(); }
#else
int main(void) { return decimal_check(); }
#endif
