/* coblib unit checks: numeric editing, number formatting and parsing, the
 * little-endian file encodings, the calendar, and a relative and an indexed
 * file written and read back.  It reports through coblib's own console, so
 * the same program runs hosted and freestanding (under qemu-user), and on
 * big-endian targets checks that the files are byte-for-byte the same. */
#include "../../coblib/cob_internal.h"

static int failures;

static void say(const char *text)
{
    cob_write_text(cob_console(), text, (int32_t)cob_strlen(text));
}

static void check(bool condition, const char *what)
{
    if (!condition) {
        say("FAIL: ");
        say(what);
        say("\n");
        failures++;
    }
}

static bool same_text(const char *a, int32_t a_length, const char *b)
{
    return a_length == (int32_t)cob_strlen(b) && cob_compare_alnum(a, a_length, b, a_length) == 0;
}

static bool same_bytes(const unsigned char *a, const unsigned char *b, size_t size)
{
    for (size_t i = 0; i < size; i++)
        if (a[i] != b[i])
            return false;
    return true;
}

static void test_format_fixed(void)
{
    static const struct {
        double value;
        unsigned width;
        unsigned precision;
        const char *text;
    } cases[] = {
        { 0.0, 0, 2, "0.00" },
        { -0.0, 0, 2, "-0.00" },
        { 12.3, 0, 2, "12.30" },
        { 2.675, 0, 2, "2.67" },
        { 0.125, 0, 2, "0.12" },
        { 0.375, 0, 2, "0.38" },
        { 1e22, 0, 0, "10000000000000000000000" },
        { 123456789.987654321, 0, 5, "123456789.98765" },
        { 1e-7, 0, 3, "0.000" },
        { 5e-324, 0, 0, "0" },
        { -1234.5, 0, 0, "-1234" },
        { 2.5, 0, 0, "2" },
        { 3.5, 0, 0, "4" },
        { 1.5, 5, 2, " 1.50" },
        { 0.5, 3, 0, "  0" },
        { 12345.0, 4, 2, "12345.00" },
        { -5.55, 2, 1, "-5.5" },
        { 0.1, 0, 20, "0.10000000000000000555" },
        { 1.7976931348623157e308, 0, 0,
          "17976931348623157081452742373170435679807056752584499659891747680315726078002853876058955863276687817154045"
          "89535143824642343213268894641827684675467035375169860499105765512820762454900903893289440758685084551339423"
          "04583236903222948165808559332123348274797826204144723168738177180919299881250404026184124858368" },
        { 5e-324, 0, 30, "0.000000000000000000000000000000" },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char out[400];
        int32_t length = cob_format_fixed(out, sizeof out, cases[i].value, cases[i].width, cases[i].precision);
        check(same_text(out, length, cases[i].text), cases[i].text);
    }
}

/* COBOL numeric editing (ISO 1989 13.18.38.5): digits, zero suppression
 * with blanks or asterisks, insertion, fixed and floating signs and
 * currency, CR and DB, the printed and the implied decimal point. */
static void test_editing(void)
{
    static const struct {
        const char *picture;
        int64_t value;
        const char *text;
    } integers[] = {
        { "9999", 0, "0000" },
        { "9999", 60, "0060" },
        { "9,999", 5005, "5,005" },
        { "99999b9999", 837480985, "83748 0985" },
        { "s999", -42, "-042" },
        { "s999", 42, " 042" },
        { "99", INT64_MIN, "08" },
        { "zzz9", 42, "  42" },
        { "zzz9", 0, "   0" },
        { "zzzz", 0, "    " },
        { "***9", 42, "**42" },
        { "zz,zz9", 1234, " 1,234" },
        { "zz,zz9", 42, "    42" },
        { "**,**9", 42, "****42" },
        { "0999", 5, "0005" },
        { "+zzz", 0, "    " },
        { "$zz9", 0, "$  0" },
        { "9900", 12, "1200" },
        { "$$$,$$9", 42, "    $42" },
        { "$$$,$$9", 12345, "$12,345" },
        { "+zz9", -5, "-  5" },
        { "+zz9", 5, "+  5" },
        { "zz9-", -5, "  5-" },
        { "zz9-", 5, "  5 " },
        { "zz9cr", -5, "  5CR" },
        { "zz9cr", 5, "  5  " },
        { "zz9db", -5, "  5DB" },
        { "---9", -5, "  -5" },
        { "---9", 5, "   5" },
        { "+++9", 5, "  +5" },
        { "99/99/99", 123199, "12/31/99" },
        { "990099", 1234, "120034" },
    };
    for (size_t i = 0; i < sizeof integers / sizeof integers[0]; i++) {
        char out[COB_NUMERIC_PICTURE_MAX];
        check(same_text(out, cob_edit_int(out, integers[i].value, integers[i].picture), integers[i].text), integers[i].text);
    }
    static const struct {
        const char *picture;
        double value;
        const char *text;
    } floats[] = {
        { "9,999v99", 12345.0, "2,34500" },
        { "999.99", -0.0, "000.00" },
        { "9,999.99", 12345.0, "2,345.00" },
        { "9,999.99", 12.3, "0,012.30" },
        { "zz,zz9.99", 12.3, "    12.30" },
        { "zz,zzz.zz", 0.0, "         " },
        { "**,***.**", 0.0, "******.**" },
        { "$$,$$9.99", 1234.5, "$1,234.50" },
        { "$9,999,999.99", 239847.0, "$0,239,847.00" },
        { "999v99", 53.0, "05300" },
        { "99v9", -5.5, "055" },
        { "s99v9", -5.5, "-055" },
        { "zz9.99-", -1.5, "  1.50-" },
        { "9.99", 2.5, "2.50" },
    };
    for (size_t i = 0; i < sizeof floats / sizeof floats[0]; i++) {
        char out[COB_NUMERIC_PICTURE_MAX];
        check(same_text(out, cob_edit_float(out, floats[i].value, floats[i].picture), floats[i].text), floats[i].text);
    }
}

static void test_fitting(void)
{
    check(cob_fit_int(12345, 3, 0) == 345, "fit 12345 to 9(3)");
    check(cob_fit_int(-12345, 3, 1) == -345, "fit -12345 to s9(3)");
    check(cob_fit_int(-7, 3, 0) == 7, "fit -7 to 9(3)");
    check(cob_fit_int(INT64_MIN, 18, 1) == -223372036854775808LL, "fit INT64_MIN to s9(18)");
    check(cob_fit_float(45.67, 3, 1, 0) == 45.6, "fit 45.67 to 9(3)v9");
    check(cob_fit_float(0.29, 1, 2, 0) == 0.29, "fit 0.29 to 9v99");
    check(cob_fit_float(3.99, 1, 1, 0) == 3.9, "fit 3.99 to 9v9");
    check(cob_fit_float(-2.75, 1, 1, 1) == -2.7, "fit -2.75 to s9v9");
    check(cob_fit_float(-2.75, 1, 1, 0) == 2.7, "fit -2.75 to 9v9");
    check(cob_fit_float(12345.678, 3, 2, 1) == 345.67, "fit 12345.678 to s9(3)v99");
    check(cob_fit_float(1234567.13, 7, 2, 0) == 1234567.13, "fit 1234567.13 to 9(7)v99");
    check(cob_fit_float(1345.0004, 4, 4, 0) == 1345.0004, "fit 1345.0004 to 9(4)v9(4)");
    check(cob_fit_float(9.999999999999, 1, 2, 0) == 9.99, "fit 9.999999999999 to 9v99");
    check(cob_fit_float(1152921504606846976.0, 3, 0, 0) == 976, "fit 2^60 to 9(3)");
    volatile double hundredth = 0.29;
    check(cob_fit_float_int(hundredth * 100, 3, 0) == 29, "fit 0.29 * 100 to 9(3)");
    check(cob_fit_float_int(-hundredth * 100, 3, 1) == -29, "fit -0.29 * 100 to s9(3)");
    check(cob_fit_float_int(1e300 * 1e300, 3, 0) == 0, "fit an infinity to 9(3)");
    check(cob_fit_float_int(1152921504606846976.0, 30, 1) == 152921504606846976LL, "fit 2^60 to s9(30)");
    check(cob_fit_float_int(2e15, 16, 0) == 2000000000000000LL, "an exact integer from 2^50 up stays");
    check(cob_fit_float(2e14, 15, 1, 0) == 2e14, "an exact 2e14 to 9(15)v9 stays");
    check(cob_fit_float(12345678901234.0, 14, 2, 0) == 12345678901234.0, "an exact 12345678901234 to 9(14)v99 stays");
    check(cob_round(1.005, 2) == 1.01, "round 1.005 to 2 decimals");
    check(cob_round(0.285, 2) == 0.29, "round 0.285 to 2 decimals");
    check(cob_round(-2.5, 0) == -3, "round -2.5 half away from zero");
    check(cob_round(1.004, 2) == 1.0, "round 1.004 down");
    check(cob_fit_float(9992835889343.88, 13, 2, 0) == 9992835889343.88, "fit a 15-digit value to 9(13)v99 unchanged");
    check(cob_fit_float(99032817012.4591, 11, 4, 0) == 99032817012.4591, "fit a 15-digit value to 9(11)v9(4) unchanged");
    check(cob_round(8773753160371.75, 2) == 8773753160371.75, "round a 15-digit value with 2 decimals unchanged");
    check(cob_round(6967724872656.96, 2) == 6967724872656.96, "round 6967724872656.96 unchanged");
    check(cob_round(4503599627370497.0, 0) == 4503599627370497.0, "round an integer from 2^52 up unchanged");

    static const struct {
        const char *picture;
        uint32_t before, after;
        int is_signed;
    } scans[] = {
        { "$$$,$$9.99", 5, 2, 0 },
        { "---9", 3, 0, 1 },
        { "+zz9", 3, 0, 1 },
        { "zz9cr", 3, 0, 1 },
        { "999v99", 3, 2, 0 },
        { "s99", 2, 0, 1 },
        { "99/99/99", 6, 0, 0 },
        { "**,**9.99", 5, 2, 0 },
        { "9900", 2, 0, 0 },
    };
    for (size_t i = 0; i < sizeof scans / sizeof scans[0]; i++) {
        cob_picture_digits digits = cob_picture_scan(scans[i].picture);
        check(digits.before == scans[i].before && digits.after == scans[i].after && digits.is_signed == scans[i].is_signed,
              scans[i].picture);
    }
}

static void test_conversions(void)
{
    check(cob_parse_int("  -42xyz", 8) == -42, "parse -42");
    check(cob_parse_int("837480985", 9) == 837480985, "parse 837480985");
    check(cob_parse_int("12", 1) == 1, "parse stops at the length");
    check(cob_parse_int("12345678901234567890", 20) == 345678901234567890LL, "parse keeps the last 18 digits");
    check(cob_parse_int("-12345678901234567890", 21) == -345678901234567890LL, "parse keeps the last 18 digits, signed");
    check(cob_parse_float("12.5", 4) == 12.5, "parse 12.5");
    check(cob_parse_float(" 0.001", 6) == 0.001, "parse 0.001");
    check(cob_parse_float("-2345.00", 8) == -2345.0, "parse -2345.00");

    char item[5];
    cob_move_alnum(item, 5, "Hi", 2);
    check(same_text(item, 5, "Hi   "), "move pads with spaces");
    cob_move_alnum(item, 5, "abcdefg", 7);
    check(same_text(item, 5, "abcde"), "move truncates");
    cob_move_int_alnum(item, 5, 5005, "9,999");
    check(same_text(item, 5, "5,005"), "move of an edited integer keeps every position");
    cob_move_float_alnum(item, 5, 1.5, "9v9");
    check(same_text(item, 5, "15   "), "move of a float: the implied point prints nothing");
    cob_move_int_alnum(item, 5, -5, "s999");
    check(same_text(item, 5, "005  "), "move of a signed integer: its digits without the sign");
    cob_move_float_alnum(item, 5, -2.5, "s9v9");
    check(same_text(item, 5, "25   "), "move of a signed float: its digits without the sign");
    cob_move_int_alnum(item, 5, -5, "-999");
    check(same_text(item, 5, "-005 "), "move of an edited integer keeps its sign");

    check(cob_compare_alnum("abc", 3, "abc  ", 5) == 0, "compare pads with spaces");
    check(cob_compare_alnum("abd", 3, "abc ", 4) > 0, "compare orders bytes");
    check(cob_is_alphabetic("a cde", 5, COB_ALPHABETIC) == 1, "alphabetic");
    check(cob_is_alphabetic("a1", 2, COB_ALPHABETIC) == 0, "not alphabetic");
    check(cob_is_alphabetic("ABC", 3, COB_ALPHABETIC_UPPER) == 1, "alphabetic-upper");
    check(cob_is_alphabetic("AbC", 3, COB_ALPHABETIC_UPPER) == 0, "not alphabetic-upper");
    check(cob_is_alphabetic("abc", 3, COB_ALPHABETIC_LOWER) == 1, "alphabetic-lower");
}

static void test_calendar(void)
{
    check(cob_days_from_civil(1970, 1, 1) == 0, "epoch");
    check(cob_days_from_civil(2000, 3, 1) == 11017, "2000-03-01");
    check(cob_days_from_civil(1969, 12, 31) == -1, "1969-12-31");
    bool round_trip = true;
    for (int64_t days = -800000; days <= 800000; days += 997) {
        int year;
        int month;
        int day;
        cob_civil_from_days(days, &year, &month, &day);
        round_trip = round_trip && cob_days_from_civil(year, month, day) == days;
    }
    check(round_trip, "calendar round trip");
}

static void test_encodings(void)
{
    unsigned char header[COB_DBF_HEADER_SIZE];
    cob_dbf_encode_header(header, 10, 5, 80, 2026, 12, 7);
    static const unsigned char expected_header[COB_DBF_HEADER_SIZE] = { 0x03, 126, 12, 7, 10, 0, 0, 0, 0xc1, 0, 80, 0 };
    check(same_bytes(header, expected_header, sizeof header), "dBASE header bytes");

    uint32_t record_length;
    unsigned char fields[2 * COB_DBF_FIELD_SIZE];
    check(cob_dbf_encode_fields(NULL, "name C 25 0 zip N 10 0", &record_length) == 2, "field count");
    check(cob_dbf_encode_fields(fields, " name C 25 0 zip N 10 0", &record_length) == 2 && record_length == 36,
          "record length");
    static const unsigned char expected_zip[18] = { 'z', 'i', 'p', 0, 0, 0, 0, 0, 0, 0, 0, 'N', 0, 0, 0, 0, 10, 0 };
    check(same_bytes(fields + COB_DBF_FIELD_SIZE, expected_zip, sizeof expected_zip), "field descriptor bytes");
    check(cob_dbf_encode_fields(NULL, "name X 25 0", &record_length) == -1, "bad field type");
    check(cob_dbf_encode_fields(NULL, "name C 300 0", &record_length) == -1, "field too long");

    cob_index index;
    cob_index_create(&index, "unused");
    check(cob_index_insert(&index, (const unsigned char *)"0002", 4, 1), "insert 0002");
    check(cob_index_insert(&index, (const unsigned char *)"0001", 4, 0), "insert 0001");
    check(!cob_index_insert(&index, (const unsigned char *)"0001", 4, 5), "duplicate key");
    unsigned char image[64];
    size_t size = cob_index_encode(&index, image);
    static const unsigned char expected_index[] = { 'C', 'B', 'Y', 'X', 1, 0, 4, 0, 2, 0, 0, 0, 0, 0, 0, 0,
                                                    '0', '0', '0', '1', 0, 0, 0, 0, '0', '0', '0', '2', 1, 0, 0, 0 };
    check(size == sizeof expected_index && same_bytes(image, expected_index, size), "index bytes");
    cob_index decoded;
    cob_index_create(&decoded, "unused");
    check(cob_index_decode(&decoded, image, size), "index decode");
    check(cob_index_lookup(&decoded, (const unsigned char *)"0002", 4) == 1, "index lookup");
    check(cob_index_lookup(&decoded, (const unsigned char *)"0003", 4) == -1, "index miss");
    cob_index_free(&index);
    cob_index_free(&decoded);

    cob_index empty;
    cob_index_create(&empty, "unused");
    size = cob_index_encode(&empty, image);
    cob_index reopened;
    cob_index_create(&reopened, "unused");
    check(size == COB_INDEX_HEADER_SIZE && cob_index_decode(&reopened, image, size) && reopened.count == 0,
          "an empty index decodes");
    cob_index_free(&reopened);
}

static void write_record(cob_file *file, int64_t number, const char *name)
{
    cob_set_key_int(file, number, "9999");
    cob_write_begin(file);
    cob_write_int(file, number, "9999");
    cob_write_alnum(file, name, (int32_t)cob_strlen(name), "xxxxxx");
    cob_write_end(file);
}

static void test_files(void)
{
    static const cob_file_desc indexed = { "unit-indexed.dbf", "unit-indexed.ndx", "number N 4 0 name C 6 0", NULL,
                                           COB_ORG_INDEXED, COB_ACCESS_RANDOM };
    cob_file *file = NULL;
    cob_open(&file, &indexed, COB_OPEN_OUTPUT);
    write_record(file, 7, "seven ");
    write_record(file, 3, "three ");
    cob_close(&file);
    check(file == NULL, "close clears the handle");

    unsigned char header[COB_DBF_HEADER_SIZE];
    int fd = cob_os_open("unit-indexed.dbf", COB_OS_READ);
    check(fd >= 0 && cob_os_read(fd, header, sizeof header) == (int64_t)sizeof header, "read the header");
    cob_os_close(fd);
    check(cob_get_le32(header + 4) == 2 && cob_get_le16(header + 8) == 97 && cob_get_le16(header + 10) == 11,
          "header written little-endian");

    cob_open(&file, &indexed, COB_OPEN_INPUT);
    cob_set_key_int(file, 3, "9999");
    cob_read_begin(file);
    int64_t number = 0;
    char name[6];
    cob_read_int(file, &number, "9999");
    cob_read_alnum(file, name, 6, "xxxxxx");
    cob_read_end(file);
    check(!cob_at_end(file) && number == 3 && same_text(name, 6, "three "), "keyed read");
    cob_set_key_int(file, 4, "9999");
    cob_read_begin(file);
    cob_read_end(file);
    check(cob_at_end(file) == 1, "missing key is at end");
    cob_close(&file);

    static const cob_file_desc relative = { "unit-indexed.dbf", NULL, "number N 4 0 name C 6 0", NULL,
                                            COB_ORG_RELATIVE, COB_ACCESS_SEQUENTIAL };
    cob_open(&file, &relative, COB_OPEN_INPUT);
    int records = 0;
    for (;;) {
        cob_read_begin(file);
        cob_read_int(file, &number, "9999");
        cob_read_alnum(file, name, 6, "xxxxxx");
        cob_read_end(file);
        if (cob_at_end(file))
            break;
        records++;
    }
    check(records == 2 && number == 3, "sequential read of every record; AT END leaves the record");
    cob_close(&file);
    cob_os_remove("unit-indexed.dbf");
    cob_os_remove("unit-indexed.ndx");
}

int main(void)
{
    test_format_fixed();
    test_editing();
    test_fitting();
    test_conversions();
    test_calendar();
    test_encodings();
    test_files();
    say(failures ? "coblib unit checks failed\n" : "coblib unit checks passed\n");
    cob_finish();
    return failures != 0;
}
