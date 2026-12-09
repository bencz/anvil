/* Unit checks of coblib's numeric half: storage formats, decimal
 * arithmetic, editing, MOVE, comparison, class tests and the intrinsic
 * functions.  Reports through the os layer only, so the same program runs
 * hosted and freestanding. */
#include "../../coblib/numeric.h"

static int failures;

static void put(const char *text)
{
    cob_os_write(COB_OS_STDOUT, text, cob_strlen(text));
}

static void put_bytes(const unsigned char *data, int32_t size)
{
    cob_os_write(COB_OS_STDOUT, data, (size_t)size);
}

static bool equal_text(const unsigned char *data, int32_t size, const char *want)
{
    return (int32_t)cob_strlen(want) == size && cob_memcmp(data, want, (size_t)size) == 0;
}

static void check_text(const char *name, const unsigned char *data, int32_t size, const char *want)
{
    if (equal_text(data, size, want))
        return;
    failures++;
    put("FAIL ");
    put(name);
    put(": got [");
    put_bytes(data, size);
    put("] want [");
    put(want);
    put("]\n");
}

static void check_bytes(const char *name, const unsigned char *data, int32_t size, const unsigned char *want, int32_t want_size)
{
    if (size == want_size && cob_memcmp(data, want, (size_t)size) == 0)
        return;
    failures++;
    put("FAIL ");
    put(name);
    put(": bytes differ\n");
}

static void check(const char *name, bool ok)
{
    if (ok)
        return;
    failures++;
    put("FAIL ");
    put(name);
    put("\n");
}

static unsigned char storage[64][64];
static cob_attr attrs[64];
static cob_field fields[64];
static int next_field;

static cob_field *make(int type, int digits, int scale, int flags, const char *picture, int32_t size)
{
    int i = next_field;
    next_field = (next_field + 1) % 64;
    cob_attr attr = {(uint8_t)type, (uint8_t)digits, (int8_t)scale, (uint8_t)flags, 0, picture};
    attrs[i] = attr;
    cob_fill(storage[i], ' ', sizeof storage[i]);
    fields[i].data = storage[i];
    fields[i].attr = &attrs[i];
    fields[i].size = size;
    return &fields[i];
}

static cob_field *display(int digits, int scale, int flags)
{
    return make(COB_TYPE_NUMERIC_DISPLAY, digits, scale, flags, NULL, digits + ((flags & COB_FLAG_SIGN_SEPARATE) ? 1 : 0));
}

static cob_field *text(const char *value)
{
    int32_t length = (int32_t)cob_strlen(value);
    cob_field *field = make(COB_TYPE_ALPHANUMERIC, 0, 0, 0, NULL, length);
    cob_copy(field->data, value, (size_t)length);
    return field;
}

static cob_field *edited(const char *picture, int32_t size, int flags)
{
    return make(COB_TYPE_NUMERIC_EDITED, 0, 0, flags, picture, size);
}

static void check_display(const char *name, const cob_field *field, const char *want)
{
    unsigned char out[COB_DISPLAY_TEXT_MAX];
    int32_t length = cob_display_text(field, out);
    check_text(name, out, length, want);
}

static void check_decimal(const char *name, const cob_decimal *d, const char *want)
{
    cob_attr attr = {COB_TYPE_NUMERIC_DECIMAL, 38, 0, COB_FLAG_SIGNED, 0, NULL};
    cob_field field = {(unsigned char *)d, &attr, COB_DECIMAL_SIZE};
    check_display(name, &field, want);
}

static void decimal_of(cob_decimal *d, const char *value)
{
    cob_decimal_from_text(d, (const unsigned char *)value, (int32_t)cob_strlen(value), 0);
}

static void test_display_storage(void)
{
    const int S = COB_FLAG_SIGNED, L = COB_FLAG_SIGN_LEADING, SEP = COB_FLAG_SIGN_SEPARATE;
    cob_field *f = display(3, 0, S);
    cob_set_int(f, -123, 0, 0);
    check_text("trailing overpunch negative", f->data, 3, "12s");
    check("trailing overpunch reads back", cob_get_int(f) == -123);
    cob_set_int(f, 123, 0, 0);
    check_text("trailing overpunch positive", f->data, 3, "123");
    f = display(3, 0, S | L);
    cob_set_int(f, -123, 0, 0);
    check_text("leading overpunch", f->data, 3, "q23");
    check("leading overpunch reads back", cob_get_int(f) == -123);
    f = display(3, 0, S | SEP);
    cob_set_int(f, -123, 0, 0);
    check_text("trailing separate", f->data, 4, "123-");
    check("trailing separate reads back", cob_get_int(f) == -123);
    f = display(3, 0, S | SEP | L);
    cob_set_int(f, 45, 0, 0);
    check_text("leading separate", f->data, 4, "+045");
    f = display(3, 0, 0);
    cob_set_int(f, -5, 0, 0);
    check_text("unsigned keeps the magnitude", f->data, 3, "005");
    f = display(3, 0, S);
    cob_copy(f->data, "12L", 3);
    check("EBCDIC-style negative letter", cob_get_int(f) == -123);
    cob_copy(f->data, "12C", 3);
    check("EBCDIC-style positive letter", cob_get_int(f) == 123);
    cob_copy(f->data, "12}", 3);
    check("EBCDIC-style negative zero brace", cob_get_int(f) == -120);
    f = display(3, 2, 0);
    cob_set_int(f, 125, 2, 0);
    check_text("implied point", f->data, 3, "125");
    f = display(2, -3, 0);
    cob_set_int(f, 12345, 0, 0);
    check_text("scaling positions on the right", f->data, 2, "12");
    check("scaling positions read", cob_get_int(f) == 12);
    cob_decimal d;
    cob_decimal_set_field(&d, f);
    check_decimal("scaling positions as a decimal", &d, "12000");
    f = display(2, 4, 0);
    cob_set_int(f, 12, 4, 0);
    check_text("scaling positions on the left", f->data, 2, "12");
    check("left scaling: 0.01 does not fit", cob_set_int(f, 1, 2, COB_STORE_SIZE_ERROR) == 1);
}

static void test_rounding_and_size(void)
{
    cob_field *f = display(4, 2, COB_FLAG_SIGNED);
    cob_set_int(f, 12345, 3, COB_STORE_ROUNDED);
    check_text("rounded half up", f->data, 4, "1235");
    cob_set_int(f, 12345, 3, 0);
    check_text("truncated", f->data, 4, "1234");
    cob_set_int(f, -12345, 3, COB_STORE_ROUNDED);
    check_text("rounded half away from zero", f->data, 4, "123u");
    cob_set_int(f, -12344, 3, COB_STORE_ROUNDED);
    check_text("rounded down", f->data, 4, "123t");
    f = display(2, 0, 0);
    cob_set_int(f, 42, 0, 0);
    check("size error reported", cob_set_int(f, 100, 0, COB_STORE_SIZE_ERROR) == 1);
    check_text("size error leaves the item", f->data, 2, "42");
    check("size error without the phrase stores", cob_set_int(f, 1234, 0, 0) == 1);
    check_text("high-order digits dropped", f->data, 2, "34");
    check("rounding into a size error", cob_set_int(f, 995, 1, COB_STORE_ROUNDED | COB_STORE_SIZE_ERROR) == 1);
    check("no size error at the limit", cob_set_int(f, 994, 1, COB_STORE_ROUNDED | COB_STORE_SIZE_ERROR) == 0);
    check_text("rounded at the limit", f->data, 2, "99");
}

static void test_binary_and_packed(void)
{
    cob_field *f = make(COB_TYPE_NUMERIC_BINARY, 4, 0, COB_FLAG_SIGNED, NULL, cob_binary_size(4));
    cob_set_int(f, -2, 0, 0);
    static const unsigned char minus_two[] = {0xff, 0xfe};
    check_bytes("binary big-endian negative", f->data, 2, minus_two, 2);
    check("binary reads back", cob_get_int(f) == -2);
    cob_set_int(f, 12345, 0, 0);
    check("binary truncated to its digits", cob_get_int(f) == 2345);
    f = make(COB_TYPE_NUMERIC_BINARY, 9, 0, 0, NULL, cob_binary_size(9));
    cob_set_int(f, 123456789, 0, 0);
    static const unsigned char four[] = {0x07, 0x5b, 0xcd, 0x15};
    check_bytes("binary four bytes", f->data, 4, four, 4);
    f = make(COB_TYPE_NUMERIC_BINARY, 18, 0, COB_FLAG_SIGNED, NULL, cob_binary_size(18));
    cob_set_int(f, -999999999999999999, 0, 0);
    check("binary eight bytes", cob_get_int(f) == -999999999999999999);
    check_display("binary displayed", f, "99999999999999999y");

    f = make(COB_TYPE_NUMERIC_COMP5, 4, 0, COB_FLAG_SIGNED, NULL, 2);
    check("comp-5 holds its binary range", cob_set_int(f, 30000, 0, COB_STORE_SIZE_ERROR) == 0 && cob_get_int(f) == 30000);
    check("comp-5 size error", cob_set_int(f, 40000, 0, COB_STORE_SIZE_ERROR) == 1);
    cob_set_int(f, 40000, 0, 0);
    check("comp-5 wraps", cob_get_int(f) == 40000 - 65536);
    int16_t native;
    cob_copy(&native, f->data, 2);
    check("comp-5 native order", native == 40000 - 65536);
    f = make(COB_TYPE_NUMERIC_COMP5, 9, 0, 0, NULL, 4);
    cob_set_int(f, 4000000000, 0, 0);
    check("comp-5 unsigned", cob_get_int(f) == 4000000000);

    f = make(COB_TYPE_NUMERIC_PACKED, 5, 0, COB_FLAG_SIGNED, NULL, 3);
    cob_set_int(f, 12345, 0, 0);
    static const unsigned char positive[] = {0x12, 0x34, 0x5c};
    check_bytes("packed positive", f->data, 3, positive, 3);
    cob_set_int(f, -12345, 0, 0);
    static const unsigned char negative[] = {0x12, 0x34, 0x5d};
    check_bytes("packed negative", f->data, 3, negative, 3);
    check("packed reads back", cob_get_int(f) == -12345);
    check_display("packed displayed", f, "1234u");
    f = make(COB_TYPE_NUMERIC_PACKED, 4, 2, 0, NULL, 3);
    cob_set_int(f, 1234, 2, 0);
    static const unsigned char unsigned_even[] = {0x01, 0x23, 0x4f};
    check_bytes("packed unsigned even digits", f->data, 3, unsigned_even, 3);
    check("packed scale", cob_get_int(f) == 1234);
    f = make(COB_TYPE_NUMERIC_PACKED, 18, 0, COB_FLAG_SIGNED, NULL, 10);
    cob_set_int(f, 123456789012345678, 0, 0);
    check("packed eighteen digits", cob_get_int(f) == 123456789012345678);

    f = make(COB_TYPE_NUMERIC_DOUBLE, 0, 0, COB_FLAG_SIGNED, NULL, 8);
    cob_set_double(f, 2.5, 0);
    check("double field", cob_get_double(f) == 2.5);
    check_display("double displayed", f, "2.5");
    f = make(COB_TYPE_NUMERIC_FLOAT, 0, 0, COB_FLAG_SIGNED, NULL, 4);
    cob_set_int(f, 15, 1, 0);
    check("float field", cob_get_double(f) == 1.5);
}

static void test_decimal(void)
{
    cob_decimal a, b;
    decimal_of(&a, "999999999999999999");
    decimal_of(&b, "999999999999999999");
    cob_decimal_multiply(&a, &b);
    check_decimal("36-digit product", &a, "999999999999999998000000000000000001");
    decimal_of(&a, "-1");
    decimal_of(&b, "3");
    cob_decimal_divide(&a, &b, 10);
    check_decimal("quotient truncated", &a, "-0.3333333333");
    decimal_of(&a, "1000000000000000000000000000000");
    decimal_of(&b, "7");
    cob_decimal_divide(&a, &b, 5);
    check_decimal("35-digit quotient", &a, "142857142857142857142857142857.14285");
    decimal_of(&a, "10000000000000000000000000000000000000");
    decimal_of(&b, "100000000000000000000");
    cob_decimal_divide(&a, &b, 2);
    check_decimal("quotient by digits past 128 bits", &a, "100000000000000000.00");
    decimal_of(&b, "0");
    cob_decimal_divide(&a, &b, 2);
    check("division by zero", a.state == COB_DECIMAL_DIVIDE_BY_ZERO);
    cob_field *f = display(3, 0, 0);
    cob_set_int(f, 7, 0, 0);
    check("division by zero is a size error", cob_decimal_get_field(&a, f, 0) == 1);
    check_text("division by zero leaves the receiver", f->data, 3, "007");
    decimal_of(&a, "1.5");
    decimal_of(&b, "-2.25");
    cob_decimal_add(&a, &b);
    check_decimal("sum of mixed scales", &a, "-0.75");
    cob_decimal_subtract(&a, &b);
    check_decimal("difference", &a, "1.50");
    decimal_of(&a, "2");
    decimal_of(&b, "10");
    cob_decimal_power(&a, &b);
    check_decimal("integer power", &a, "1024");
    decimal_of(&a, "1.5");
    decimal_of(&b, "2");
    cob_decimal_power(&a, &b);
    check_decimal("decimal power", &a, "2.25");
    decimal_of(&a, "2");
    decimal_of(&b, "-2");
    cob_decimal_power(&a, &b);
    check_decimal("negative power", &a, "0.25");
    decimal_of(&a, "4");
    decimal_of(&b, "0.5");
    cob_decimal_power(&a, &b);
    cob_decimal_normalize(&a);
    check_decimal("fractional power", &a, "2");
    decimal_of(&a, "0");
    decimal_of(&b, "0");
    cob_decimal_power(&a, &b);
    check("zero to the zero is a size error", a.state != COB_DECIMAL_OK);
    decimal_of(&a, "10");
    decimal_of(&b, "40");
    cob_decimal_power(&a, &b);
    check("power past 38 digits", a.state == COB_DECIMAL_OVERFLOW);
    decimal_of(&a, "1.50");
    decimal_of(&b, "1.5");
    check("compare across scales", cob_decimal_compare(&a, &b) == 0);
    decimal_of(&b, "-3");
    check("compare signs", cob_decimal_compare(&b, &a) < 0 && cob_decimal_compare(&a, &b) > 0);
    decimal_of(&a, "2.345");
    cob_decimal_rescale(&a, 2, 1);
    check_decimal("rescale rounded", &a, "2.35");
    decimal_of(&a, "-2.345");
    cob_decimal_rescale(&a, 2, 0);
    check_decimal("rescale truncated", &a, "-2.34");
    decimal_of(&a, "  -12.5");
    check_decimal("text with a leading sign", &a, "-12.5");
    decimal_of(&a, "12.5-");
    check_decimal("text with a trailing sign", &a, "-12.5");
    decimal_of(&a, "$1,234.50CR");
    check_decimal("text with CR", &a, "-1234.50");
    cob_decimal_from_text(&a, (const unsigned char *)"1.234,5", 7, 1);
    check_decimal("text with a decimal comma", &a, "1234.5");
    decimal_of(&a, "123456789012345678901234567890123456789012");
    check_decimal("long text keeps the low-order digits", &a, "56789012345678901234567890123456789012");
}

static void test_doubles(void)
{
    cob_field *f = display(3, 0, 0);
    cob_set_double(f, 0.29 * 100, 0);
    check_text("binary error corrected", f->data, 3, "029");
    f = display(3, 2, 0);
    cob_set_double(f, 1.005, COB_STORE_ROUNDED);
    check_text("1.005 rounds up", f->data, 3, "101");
    cob_set_double(f, 2.675, COB_STORE_ROUNDED);
    check_text("2.675 rounds up", f->data, 3, "268");
    cob_set_double(f, 2.678, 0);
    check_text("double truncated", f->data, 3, "267");
    f = display(18, 0, COB_FLAG_SIGNED);
    cob_set_double(f, -123456789012.0, 0);
    check("large double", cob_get_int(f) == -123456789012);
    check("double from an item", cob_get_double(f) == -123456789012.0);
    f = make(COB_TYPE_NUMERIC_DOUBLE, 0, 0, COB_FLAG_SIGNED, NULL, 8);
    cob_set_double(f, 0.1, 0);
    check_display("0.1 displayed", f, "0.1");
    cob_set_double(f, 1e20, 0);
    check_display("1e20 displayed", f, "1E+20");
    cob_set_double(f, -123.456, 0);
    check_display("negative double displayed", f, "-123.456");
    cob_set_double(f, 0.000001234, 0);
    check_display("small double displayed", f, "0.000001234");
    /* A COMP-1 item shows the fewest digits that give its float back. */
    cob_field *single = make(COB_TYPE_NUMERIC_FLOAT, 0, 0, COB_FLAG_SIGNED, NULL, 4);
    cob_set_double(single, 0.1, 0);
    check_display("COMP-1 0.1 displayed", single, "0.1");
    cob_set_double(single, 1.0 / 3, 0);
    check_display("COMP-1 1/3 displayed", single, "0.33333334");
    cob_set_double(single, -16777216, 0);
    check_display("COMP-1 -2^24 displayed", single, "-16777216");
    /* Exponents and angles past int64_t's range (no conversion of them to an integer; UBSan checks that).  No
     * function makes an infinity or a NaN, which hexadecimal floating point does not have: a result past DBL_MAX is
     * false. */
    double power = -1;
    check("1.5 ** 10 ** 20 has no double", !cob_math_pow(1.5, 1e20, &power));
    check("0.5 ** 10 ** 20 is 0", cob_math_pow(0.5, 1e20, &power) && power == 0);
    check("2 ** 1024 has no double, by squaring", !cob_math_pow(2, 1024, &power));
    check("2 ** 1023 is one", cob_math_pow(2, 1023, &power) && power == 0x1p1023);
    check("2 ** -1024: the reciprocal of a power past DBL_MAX is 0", cob_math_pow(2, -1024, &power) && power == 0);
    check("2 ** -1022 by squaring and a reciprocal", cob_math_pow(2, -1022, &power) && power == 0x1p-1022);
    check("0.5 ** -1024 has no double", !cob_math_pow(0.5, -1024, &power));
    check("0 ** -1 has no value", !cob_math_pow(0, -1, &power));
    check("-8 ** 0.5 has no value", !cob_math_pow(-8, 0.5, &power));
    check("-2 ** 3.0 by its parity", cob_math_pow(-2, 3, &power) && power == -8);
    check("10 ** 1e300 has no double (its logarithm has none)", !cob_math_pow(10, 1e300, &power));
    check("10 ** -1e300 is 0", cob_math_pow(10, -1e300, &power) && power == 0);
    check("e ** 709 is one", cob_math_exp(709, &power) && power > 8.2e307 && power < 8.3e307);
    check("e ** 710 has no double", !cob_math_exp(710, &power));
    check("e ** -800 is 0", cob_math_exp(-800, &power) && power == 0);
    check("the log of 0 and of -1 is 0, no infinity", cob_math_log(0) == 0 && cob_math_log(-1) == 0);
    check("the root of -1 is 0, no NaN", cob_math_sqrt(-1) == 0);
    check("integers are exact to 2^53", cob_double_integers() == 0x1p53);
    /* Payne and Hanek's reduction from x's fraction and exponent (no bit layout), against the C library's sines. */
    static const struct {
        double x;
        double sine;
        double cosine;
    } large[] = {
        { 1e20, -0.6452512852657808, 0.7639704044417283 },
        { 1180591620717411303424.0, -0.9981794021933068, 0.060314849224819785 },
        { 1e300, -0.8178819121159085, -0.5753861119575491 },
        { 1e22, -0.8522008497671888, 0.523214785395139 },
        { -1e22, 0.8522008497671888, 0.523214785395139 },
    };
    for (size_t i = 0; i < sizeof large / sizeof large[0]; i++) {
        double sine = cob_math_sin(large[i].x) - large[i].sine;
        double cosine = cob_math_cos(large[i].x) - large[i].cosine;
        check("SIN and COS of a large angle", sine < 1e-15 && sine > -1e-15 && cosine < 1e-15 && cosine > -1e-15);
    }
}

static void test_editing(void)
{
    struct {
        const char *picture;
        int64_t value;
        int scale;
        const char *want;
        int flags;
    } cases[] = {
        {"9900", 12, 0, "1200", 0},
        {"zz9.99-", -4250, 2, " 42.50-", 0},
        {"$$,$$9.99cr", -123450, 2, "$1,234.50CR", 0},
        {"$$,$$9.99cr", 1250, 2, "   $12.50  ", 0},
        {"zzz,zz9.99", 0, 0, "      0.00", 0},
        {"zzz,zzz.zz", 0, 0, "          ", 0},
        {"zzz,zzz.zz", 5, 2, "       .05", 0},
        {"***,**9.99", 1234, 2, "*****12.34", 0},
        {"**,***.**", 0, 0, "******.**", 0},
        {"$$$.$$", 150, 2, " $1.50", 0},
        {"$$$.$$", 5, 2, "  $.05", 0},
        {"$$$.$$", 0, 0, "      ", 0},
        {"+++9", -5, 0, "  -5", 0},
        {"+++9", 5, 0, "  +5", 0},
        {"----", 0, 0, "    ", 0},
        {"-zz9", -7, 0, "-  7", 0},
        {"9999", 0, 0, "    ", COB_FLAG_BLANK_ZERO},
        {"99/99/99", 123199, 0, "12/31/99", 0},
        {"9b9", 12, 0, "1 2", 0},
        {"0999", 5, 0, "0005", 0},
        {"zzz,zz9.99", 123450, 2, "  1.234,50", COB_FLAG_DECIMAL_COMMA},
        {"$9.99db", -150, 2, "$1.50DB", 0},
        {"zz9pp", 12345, 0, "123", 0},
        {"zz9v99", 1234, 2, " 1234", 0},
        {"9.99+", 150, 2, "1.50+", 0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int32_t size = (int32_t)cob_strlen(cases[i].want);
        cob_field *f = edited(cases[i].picture, size, cases[i].flags);
        cob_set_int(f, cases[i].value, cases[i].scale, 0);
        check_text(cases[i].picture, f->data, size, cases[i].want);
    }
    cob_field *f = edited("zz9.99-", 7, 0);
    cob_copy(f->data, " 42.50-", 7);
    check("de-edit minus", cob_get_int(f) == -4250);
    f = edited("$$,$$9.99cr", 11, 0);
    cob_copy(f->data, "$1,234.50CR", 11);
    cob_field *target = display(7, 2, COB_FLAG_SIGNED);
    cob_move(f, target);
    check_text("de-edit by MOVE", target->data, 7, "012345p");
    f = edited("9900", 4, 0);
    cob_copy(f->data, "1200", 4);
    check("de-edit insertion zeros", cob_get_int(f) == 12);
    f = edited("$$$.$$", 6, 0);
    cob_set_int(f, 150, 2, 0);
    check("de-edit floating", cob_get_int(f) == 150);
    cob_field *a = make(COB_TYPE_ALPHANUMERIC_EDITED, 0, 0, 0, "xxbxx", 5);
    cob_move(text("abcd"), a);
    check_text("alphanumeric editing", a->data, 5, "ab cd");
    a = make(COB_TYPE_ALPHANUMERIC_EDITED, 0, 0, 0, "xx/xx/xxxx", 10);
    cob_move(text("12312024"), a);
    check_text("alphanumeric editing with slashes", a->data, 10, "12/31/2024");
    a = make(COB_TYPE_ALPHANUMERIC_EDITED, 0, 0, 0, "x0x", 3);
    cob_move(text("a"), a);
    check_text("alphanumeric editing pads", a->data, 3, "a0 ");
}

static void test_moves(void)
{
    cob_field *x = make(COB_TYPE_ALPHANUMERIC, 0, 0, 0, NULL, 5);
    cob_move(text("ab"), x);
    check_text("alphanumeric padded", x->data, 5, "ab   ");
    cob_move(text("abcdefg"), x);
    check_text("alphanumeric truncated", x->data, 5, "abcde");
    cob_field *j = make(COB_TYPE_ALPHANUMERIC, 0, 0, COB_FLAG_JUSTIFIED, NULL, 5);
    cob_move(text("ab"), j);
    check_text("justified right padded", j->data, 5, "   ab");
    cob_move(text("abcdefg"), j);
    check_text("justified right truncated", j->data, 5, "cdefg");
    cob_field *n = display(3, 0, COB_FLAG_SIGNED);
    cob_set_int(n, -5, 0, 0);
    cob_move(n, x);
    check_text("signed numeric to alphanumeric", x->data, 5, "005  ");
    n = display(4, 2, 0);
    cob_set_int(n, 1250, 2, 0);
    cob_move(n, x);
    check_text("implied point to alphanumeric", x->data, 5, "1250 ");
    n = display(3, 0, 0);
    cob_move(text("12.5"), n);
    check_text("numeric text truncated", n->data, 3, "012");
    cob_move(text("123456"), n);
    check_text("numeric text high digits dropped", n->data, 3, "456");
    cob_field *t = display(2, 1, 0);
    cob_move(text("1.25"), t);
    check_text("numeric text fraction truncated", t->data, 2, "12");
    cob_field *e = edited("zz9.99", 6, 0);
    cob_move(text("-3.5"), e);
    check_text("text to numeric edited", e->data, 6, "  3.50");
    cob_field *group = make(COB_TYPE_GROUP, 0, 0, 0, NULL, 6);
    cob_move(text("abc"), group);
    check_text("group receives bytes", group->data, 6, "abc   ");
    n = display(3, 0, 0);
    cob_set_int(n, 42, 0, 0);
    cob_move(n, group);
    check_text("numeric to group as bytes", group->data, 6, "042   ");
    cob_attr zero_attr = {COB_TYPE_ALL, 1, 0, COB_FLAG_ZERO, 0, NULL};
    cob_field zero = {(unsigned char *)"0", &zero_attr, 1};
    cob_field *p = make(COB_TYPE_NUMERIC_PACKED, 5, 0, COB_FLAG_SIGNED, NULL, 3);
    cob_set_int(p, 99, 0, 0);
    cob_move(&zero, p);
    check("ZERO to packed", cob_get_int(p) == 0);
    cob_move(&zero, x);
    check_text("ZERO to alphanumeric", x->data, 5, "00000");
    cob_attr all_attr = {COB_TYPE_ALL, 0, 0, 0, 0, NULL};
    cob_field all = {(unsigned char *)"ab", &all_attr, 2};
    cob_move(&all, x);
    check_text("ALL literal", x->data, 5, "ababa");
    cob_field *ne = edited("$$,$$9.99", 9, 0);
    n = display(5, 2, 0);
    cob_set_int(n, 1234, 2, 0);
    cob_move(n, ne);
    check_text("numeric to numeric edited", ne->data, 9, "   $12.34");
    cob_field *back = display(5, 2, 0);
    cob_move(ne, back);
    check_text("numeric edited to numeric", back->data, 5, "01234");
    cob_field *d = make(COB_TYPE_NUMERIC_DOUBLE, 0, 0, COB_FLAG_SIGNED, NULL, 8);
    cob_set_double(d, 0.29 * 100, 0);
    n = display(3, 0, 0);
    cob_move(d, n);
    check_text("double to display", n->data, 3, "029");
    n = display(4, 2, COB_FLAG_SIGNED);
    cob_set_int(n, -1234, 2, 0);
    cob_field *b = make(COB_TYPE_NUMERIC_BINARY, 3, 1, COB_FLAG_SIGNED, NULL, 2);
    cob_move(n, b);
    check("display to binary aligns the point", cob_get_int(b) == -123);
    unsigned char table[12] = "abc";
    cob_replicate(table, 3, 3);
    check_text("replicate", table, 12, "abcabcabcabc");
}

static void test_compare_and_class(void)
{
    check("padded comparison", cob_compare(text("abc"), text("abc  ")) == 0);
    check("comparison order", cob_compare(text("abc"), text("abd")) < 0);
    cob_attr space_attr = {COB_TYPE_ALL, 1, 0, 0, 0, NULL};
    cob_field spaces = {(unsigned char *)" ", &space_attr, 1};
    check("SPACES", cob_compare(text("   "), &spaces) == 0);
    check("not SPACES", cob_compare(text(" a "), &spaces) > 0);
    cob_field *n = display(3, 0, 0);
    cob_set_int(n, 5, 0, 0);
    check("numeric integer as characters", cob_compare(n, text("005")) == 0);
    cob_field *m = display(4, 1, COB_FLAG_SIGNED);
    cob_set_int(m, 50, 1, 0);
    check("numbers by value", cob_compare(n, m) == 0);
    cob_set_int(m, -50, 1, 0);
    check("negative number", cob_compare(m, n) < 0);
    cob_attr zero_attr = {COB_TYPE_ALL, 1, 0, COB_FLAG_ZERO, 0, NULL};
    cob_field zero = {(unsigned char *)"0", &zero_attr, 1};
    check("ZERO numeric", cob_compare(m, &zero) < 0);
    cob_set_int(m, 0, 0, 0);
    check("ZERO equal", cob_compare(m, &zero) == 0);
    check("ZERO alphanumeric", cob_compare(text("000"), &zero) == 0);

    check("numeric text", cob_is_numeric(text("0123")) == 1);
    check("not numeric text", cob_is_numeric(text("01 3")) == 0);
    cob_field *s = display(3, 0, COB_FLAG_SIGNED);
    cob_copy(s->data, "12s", 3);
    check("signed display numeric", cob_is_numeric(s) == 1);
    cob_copy(s->data, "1 3", 3);
    check("signed display not numeric", cob_is_numeric(s) == 0);
    cob_field *u = display(3, 0, 0);
    cob_copy(u->data, "12s", 3);
    check("unsigned display with a sign is not numeric", cob_is_numeric(u) == 0);
    cob_field *p = make(COB_TYPE_NUMERIC_PACKED, 3, 0, COB_FLAG_SIGNED, NULL, 2);
    cob_set_int(p, -123, 0, 0);
    check("packed numeric", cob_is_numeric(p) == 1);
    p->data[0] = 0xa1;
    check("packed not numeric", cob_is_numeric(p) == 0);
    check("alphabetic", cob_is_alphabetic(text("Ab c"), COB_ALPHABETIC) == 1);
    check("not alphabetic", cob_is_alphabetic(text("Ab1"), COB_ALPHABETIC) == 0);
    check("alphabetic lower", cob_is_alphabetic(text("ab c"), COB_ALPHABETIC_LOWER) == 1);
    check("not alphabetic upper", cob_is_alphabetic(text("aB"), COB_ALPHABETIC_UPPER) == 0);
    unsigned char vowels[256] = {0};
    vowels['a'] = vowels['e'] = vowels['i'] = vowels['o'] = vowels['u'] = 1;
    check("class", cob_is_class(text("aei"), vowels) == 1 && cob_is_class(text("abc"), vowels) == 0);
}

static cob_field *call(int32_t function, int32_t count, cob_field *a, cob_field *b, cob_field *c, cob_field *d)
{
    cob_field *arguments[] = {a, b, c, d};
    return cob_function(function, count, arguments);
}

static cob_field *number(const char *value)
{
    cob_field *field = make(COB_TYPE_NUMERIC_DECIMAL, 38, 0, COB_FLAG_SIGNED, NULL, COB_DECIMAL_SIZE);
    static cob_decimal decimals[64];
    static int next;
    cob_decimal *d = &decimals[next];
    next = (next + 1) % 64;
    decimal_of(d, value);
    field->data = (unsigned char *)d;
    return field;
}

static void check_result(const char *name, const cob_field *result, const char *want)
{
    if (result->attr->type == COB_TYPE_ALPHANUMERIC)
        check_text(name, result->data, result->size, want);
    else
        check_display(name, result, want);
}

static void test_functions(void)
{
    check_result("UPPER-CASE", call(COB_FN_UPPER_CASE, 1, text("ab1c"), 0, 0, 0), "AB1C");
    check_result("LOWER-CASE", call(COB_FN_LOWER_CASE, 1, text("AB1C"), 0, 0, 0), "ab1c");
    check_result("REVERSE", call(COB_FN_REVERSE, 1, text("abc"), 0, 0, 0), "cba");
    check_result("LENGTH", call(COB_FN_LENGTH, 1, text("abcde"), 0, 0, 0), "5");
    check_result("MOD", call(COB_FN_MOD, 2, number("-11"), number("5"), 0, 0), "4");
    check_result("REM", call(COB_FN_REM, 2, number("-11"), number("5"), 0, 0), "-1");
    check_result("MOD positive", call(COB_FN_MOD, 2, number("11"), number("5"), 0, 0), "1");
    check_result("INTEGER", call(COB_FN_INTEGER, 1, number("-1.5"), 0, 0, 0), "-2");
    check_result("INTEGER of an integer", call(COB_FN_INTEGER, 1, number("-2"), 0, 0, 0), "-2");
    check_result("INTEGER-PART", call(COB_FN_INTEGER_PART, 1, number("-1.5"), 0, 0, 0), "-1");
    check_result("FRACTION-PART", call(COB_FN_FRACTION_PART, 1, number("-1.25"), 0, 0, 0), "-0.25");
    check_result("ABS", call(COB_FN_ABS, 1, number("-3.5"), 0, 0, 0), "3.5");
    check_result("SIGN", call(COB_FN_SIGN, 1, number("-3.5"), 0, 0, 0), "-1");
    check_result("MAX", call(COB_FN_MAX, 3, number("3"), number("7.5"), number("-2"), 0), "7.5");
    check_result("MIN", call(COB_FN_MIN, 3, number("3"), number("7.5"), number("-2"), 0), "-2");
    check_result("MAX alphanumeric", call(COB_FN_MAX, 2, text("abc"), text("abd"), 0, 0), "abd");
    check_result("ORD-MAX", call(COB_FN_ORD_MAX, 3, number("3"), number("7.5"), number("7.5"), 0), "2");
    check_result("ORD-MIN", call(COB_FN_ORD_MIN, 3, number("3"), number("7.5"), number("-2"), 0), "3");
    check_result("SUM", call(COB_FN_SUM, 3, number("1.5"), number("2"), number("3.25"), 0), "6.75");
    check_result("MEAN", call(COB_FN_MEAN, 4, number("1"), number("2"), number("3"), number("4")), "2.5");
    check_result("MEAN of thirds", call(COB_FN_MEAN, 3, number("1"), number("1"), number("2"), 0), "1.333333333333333333333333333333333333");
    check_result("MEDIAN odd", call(COB_FN_MEDIAN, 3, number("9"), number("1"), number("4"), 0), "4");
    check_result("MEDIAN even", call(COB_FN_MEDIAN, 4, number("9"), number("1"), number("4"), number("2")), "3");
    check_result("RANGE", call(COB_FN_RANGE, 3, number("9"), number("1"), number("4"), 0), "8");
    check_result("MIDRANGE", call(COB_FN_MIDRANGE, 3, number("9"), number("1"), number("4"), 0), "5");
    check_result("VARIANCE", call(COB_FN_VARIANCE, 4, number("1"), number("2"), number("3"), number("4")), "1.25");
    cob_field *eight[] = {number("2"), number("4"), number("4"), number("4"), number("5"), number("5"), number("7"), number("9")};
    check_result("STANDARD-DEVIATION", cob_function(COB_FN_STANDARD_DEVIATION, 8, eight), "2");
    check_result("NUMVAL", call(COB_FN_NUMVAL, 1, text("  -12.50 "), 0, 0, 0), "-12.5");
    check_result("NUMVAL-C", call(COB_FN_NUMVAL_C, 1, text("$1,234.56CR"), 0, 0, 0), "-1234.56");
    check_result("NUMVAL-C currency", call(COB_FN_NUMVAL_C, 2, text("EUR12.5"), text("EUR"), 0, 0), "12.5");
    check_result("ORD", call(COB_FN_ORD, 1, text("A"), 0, 0, 0), "66");
    check_result("CHAR", call(COB_FN_CHAR, 1, number("66"), 0, 0, 0), "A");
    check_result("FACTORIAL", call(COB_FN_FACTORIAL, 1, number("10"), 0, 0, 0), "3628800");
    check_result("FACTORIAL 30", call(COB_FN_FACTORIAL, 1, number("30"), 0, 0, 0), "265252859812191058636308480000000");
    check_result("INTEGER-OF-DATE first", call(COB_FN_INTEGER_OF_DATE, 1, number("16010101"), 0, 0, 0), "1");
    check_result("INTEGER-OF-DATE", call(COB_FN_INTEGER_OF_DATE, 1, number("20000101"), 0, 0, 0), "145732");
    check_result("INTEGER-OF-DATE invalid", call(COB_FN_INTEGER_OF_DATE, 1, number("20000230"), 0, 0, 0), "0");
    check_result("DATE-OF-INTEGER", call(COB_FN_DATE_OF_INTEGER, 1, number("145732"), 0, 0, 0), "20000101");
    check_result("DAY-OF-INTEGER", call(COB_FN_DAY_OF_INTEGER, 1, number("145792"), 0, 0, 0), "2000061");
    check_result("INTEGER-OF-DAY", call(COB_FN_INTEGER_OF_DAY, 1, number("2000061"), 0, 0, 0), "145792");
    check_result("DATE-TO-YYYYMMDD", call(COB_FN_DATE_TO_YYYYMMDD, 3, number("991231"), number("50"), number("2010"), 0), "19991231");
    check_result("DATE-TO-YYYYMMDD next century", call(COB_FN_DATE_TO_YYYYMMDD, 3, number("101231"), number("50"), number("2010"), 0), "20101231");
    check_result("DAY-TO-YYYYDDD", call(COB_FN_DAY_TO_YYYYDDD, 3, number("61365"), number("50"), number("2010"), 0), "1961365");
    check_result("SQRT", call(COB_FN_SQRT, 1, number("16"), 0, 0, 0), "4");
    check_result("SQRT 2", call(COB_FN_SQRT, 1, number("2"), 0, 0, 0), "1.4142135623731");
    check_result("PI", call(COB_FN_PI, 0, 0, 0, 0, 0), "3.1415926535897932384626433832795029");
    check_result("E", call(COB_FN_E, 0, 0, 0, 0, 0), "2.7182818284590452353602874713526625");
    check_result("EXP", call(COB_FN_EXP, 1, number("1"), 0, 0, 0), "2.71828182845905");
    check_result("EXP10", call(COB_FN_EXP10, 1, number("3"), 0, 0, 0), "1000");
    check_result("LOG", call(COB_FN_LOG, 1, number("2.7182818284590452"), 0, 0, 0), "1");
    check_result("LOG10", call(COB_FN_LOG10, 1, number("1000"), 0, 0, 0), "3");
    check_result("SIN", call(COB_FN_SIN, 1, number("0.5235987755982988"), 0, 0, 0), "0.5");
    check_result("COS", call(COB_FN_COS, 1, number("0"), 0, 0, 0), "1");
    check_result("TAN", call(COB_FN_TAN, 1, number("0.7853981633974483"), 0, 0, 0), "1");
    check_result("ATAN", call(COB_FN_ATAN, 1, number("1"), 0, 0, 0), "0.785398163397448");
    check_result("ASIN", call(COB_FN_ASIN, 1, number("1"), 0, 0, 0), "1.5707963267949");
    check_result("ACOS", call(COB_FN_ACOS, 1, number("0.5"), 0, 0, 0), "1.0471975511966");
    check_result("ANNUITY", call(COB_FN_ANNUITY, 2, number("0"), number("4"), 0, 0), "0.25");
    check_result("PRESENT-VALUE", call(COB_FN_PRESENT_VALUE, 3, number("1"), number("2"), number("4"), 0), "2");
    check_result("TRIM", call(COB_FN_TRIM, 1, text("  ab  "), 0, 0, 0), "ab");
    check_result("TRIM LEADING", call(COB_FN_TRIM_LEADING, 1, text("  ab  "), 0, 0, 0), "ab  ");
    check_result("TRIM TRAILING", call(COB_FN_TRIM_TRAILING, 1, text("  ab  "), 0, 0, 0), "  ab");
    check_result("TRIM of blanks", call(COB_FN_TRIM, 1, text("   "), 0, 0, 0), "");
    check_result("WHEN-COMPILED", call(COB_FN_WHEN_COMPILED, 1, text("2026120712000000+0000"), 0, 0, 0), "2026120712000000+0000");
    cob_field *date = call(COB_FN_CURRENT_DATE, 0, 0, 0, 0, 0);
    check("CURRENT-DATE", date->size == 21 && cob_is_numeric(date) == 1);
    double first = cob_get_double(call(COB_FN_RANDOM, 1, number("7"), 0, 0, 0));
    double second = cob_get_double(call(COB_FN_RANDOM, 0, 0, 0, 0, 0));
    double again = cob_get_double(call(COB_FN_RANDOM, 1, number("7"), 0, 0, 0));
    check("RANDOM", first >= 0 && first < 1 && second >= 0 && second < 1 && first != second && again == first);
    cob_field *n = display(5, 2, COB_FLAG_SIGNED);
    cob_move(call(COB_FN_MEAN, 3, number("1"), number("1"), number("2"), 0), n);
    check_text("function result moved", n->data, 5, "00133");
}

static void test_accept_from(void)
{
    cob_field *date = display(8, 0, 0);
    cob_accept_from(date, COB_ACCEPT_DATE_YYYYMMDD);
    int64_t value = cob_get_int(date);
    check("ACCEPT FROM DATE YYYYMMDD", value / 10000 >= 1970 && value % 100 >= 1 && value % 100 <= 31 && cob_is_numeric(date));
    cob_field *weekday = display(1, 0, 0);
    cob_accept_from(weekday, COB_ACCEPT_DAY_OF_WEEK);
    check("ACCEPT FROM DAY-OF-WEEK", cob_get_int(weekday) >= 1 && cob_get_int(weekday) <= 7);
    cob_field *time = make(COB_TYPE_ALPHANUMERIC, 0, 0, 0, NULL, 8);
    cob_accept_from(time, COB_ACCEPT_TIME);
    check("ACCEPT FROM TIME", cob_is_numeric(time) == 1);
}

int main(void)
{
    test_display_storage();
    test_rounding_and_size();
    test_binary_and_packed();
    test_decimal();
    test_doubles();
    test_editing();
    test_moves();
    test_compare_and_class();
    test_functions();
    test_accept_from();
    put(failures ? "numeric checks failed\n" : "numeric checks passed\n");
    return failures != 0;
}
