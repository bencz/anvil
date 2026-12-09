/* Unit checks of relative and indexed files (coblib/rdd_*.c): the numbers of record items and their table and key
 * forms, the bytes of dBASE III tables and NTX indexes against the formats Clipper and xbase write, the B-tree under
 * thousands of insertions and deletions (its structure checked as it goes), and the COBOL operations with every FILE
 * STATUS they give.  It reports through coblib's console, so the same program runs hosted and freestanding (under
 * qemu-user), where big-endian targets check that the files are byte for byte the same. */
#include "../../coblib/rdd_internal.h"

static int failures;

/* The attributes of the items (cob.h): an item's storage, as the compiler describes it. */
#define ATTR(type, digits, scale, flags) { (type), (digits), (scale), (flags), '$', NULL }
static const cob_attr alphanumeric = ATTR(COB_TYPE_ALPHANUMERIC, 0, 0, 0);
static const cob_attr s9_5v99 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 7, 2, COB_FLAG_SIGNED);
static const cob_attr s9_4 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 4, 0, COB_FLAG_SIGNED);
static const cob_attr s9_4_leading = ATTR(COB_TYPE_NUMERIC_DISPLAY, 4, 0, COB_FLAG_SIGNED | COB_FLAG_SIGN_LEADING);
static const cob_attr s9_3_leading_separate = ATTR(COB_TYPE_NUMERIC_DISPLAY, 3, 0, COB_FLAG_SIGNED | COB_FLAG_SIGN_LEADING | COB_FLAG_SIGN_SEPARATE);
static const cob_attr s9_3_separate = ATTR(COB_TYPE_NUMERIC_DISPLAY, 3, 0, COB_FLAG_SIGNED | COB_FLAG_SIGN_SEPARATE);
static const cob_attr u9_2 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 2, 0, 0);
static const cob_attr u9_3 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 3, 0, 0);
static const cob_attr u9_4 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 4, 0, 0);
static const cob_attr u9_3v99 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 5, 2, 0);
static const cob_attr u9_5 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 5, 0, 0);
static const cob_attr s9_9_binary = ATTR(COB_TYPE_NUMERIC_BINARY, 9, 0, COB_FLAG_SIGNED);
static const cob_attr s9_4_binary = ATTR(COB_TYPE_NUMERIC_BINARY, 4, 0, COB_FLAG_SIGNED);
static const cob_attr u9_4_binary = ATTR(COB_TYPE_NUMERIC_BINARY, 4, 0, 0);
static const cob_attr s9_5v99_packed = ATTR(COB_TYPE_NUMERIC_PACKED, 7, 2, COB_FLAG_SIGNED);
static const cob_attr s9_5_packed = ATTR(COB_TYPE_NUMERIC_PACKED, 5, 0, COB_FLAG_SIGNED);
static const cob_attr u9_3_packed = ATTR(COB_TYPE_NUMERIC_PACKED, 3, 0, 0);

static void say(const char *text)
{
    cob_os_write(COB_OS_STDOUT, text, cob_strlen(text));
}

static void say_number(int64_t value)
{
    char digits[24];
    int n = 0;
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    do {
        digits[n++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (value < 0)
        say("-");
    while (n > 0) {
        char c[2] = { digits[--n], '\0' };
        say(c);
    }
}

static bool check(bool condition, const char *what)
{
    if (!condition) {
        say("FAIL: ");
        say(what);
        say("\n");
        failures++;
    }
    return condition;
}

static void check_status(int32_t got, int32_t expected, const char *what)
{
    if (got != expected) {
        say("FAIL: ");
        say(what);
        say(": status ");
        say_number(got);
        say(", expected ");
        say_number(expected);
        say("\n");
        failures++;
    }
}

static bool same_bytes(const void *a, const void *b, size_t size)
{
    const unsigned char *x = a;
    const unsigned char *y = b;
    for (size_t i = 0; i < size; i++)
        if (x[i] != y[i])
            return false;
    return true;
}

static bool same_text(const void *data, const char *text)
{
    return same_bytes(data, text, cob_strlen(text));
}

static uint32_t random_state = 12345;

static uint32_t random_next(void)
{
    random_state = random_state * 1664525u + 1013904223u;
    return random_state >> 8;
}

/* The whole file, in `out` (capacity bytes): its size, or -1. */
static int64_t read_file(const char *name, unsigned char *out, size_t capacity)
{
    int fd = cob_os_open(name, COB_OS_READ);
    if (fd < 0)
        return -1;
    int64_t size = cob_os_read(fd, out, capacity);
    cob_os_close(fd);
    return size;
}

static void put_text(unsigned char *record, int32_t offset, int32_t length, const char *text)
{
    size_t n = cob_strlen(text);
    for (int32_t i = 0; i < length; i++)
        record[offset + i] = (size_t)i < n ? (unsigned char)text[i] : ' ';
}

/* Zoned decimal, the sign of a negative number in its last digit ('p' to 'y'). */
static void put_zoned(unsigned char *record, int32_t offset, int32_t length, int64_t value, bool sign)
{
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    for (int32_t i = length; i-- > 0;) {
        record[offset + i] = (unsigned char)('0' + magnitude % 10);
        magnitude /= 10;
    }
    if (sign && value < 0)
        record[offset + length - 1] += 0x40;
}

static void put_binary(unsigned char *record, int32_t offset, int32_t length, int64_t value)
{
    uint64_t bits = (uint64_t)value;
    for (int32_t i = length; i-- > 0;) {
        record[offset + i] = (unsigned char)bits;
        bits >>= 8;
    }
}

static void put_packed(unsigned char *record, int32_t offset, int32_t length, int64_t value)
{
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    record[offset + length - 1] = (unsigned char)((magnitude % 10) << 4 | (value < 0 ? 0x0D : 0x0C));
    magnitude /= 10;
    for (int32_t i = length - 1; i-- > 0;) {
        record[offset + i] = (unsigned char)((magnitude / 10 % 10) << 4 | magnitude % 10);
        magnitude /= 100;
    }
}

static void test_numbers(void)
{
    static const cob_rdd_item trailing = { "T", 0, 7, &s9_5v99 };
    unsigned char data[16];
    put_zoned(data, 0, 7, -12345, true);
    check(same_text(data, "001234u"), "zoned trailing sign (overpunch)");
    cob_rdd_number number;
    check(cob_rdd_item_get(&trailing, data, &number) && number.negative && number.count == 7 && number.scale == 2 &&
              same_bytes(number.digits, "0012345", 7),
          "zoned trailing read");
    char text[32];
    check(cob_rdd_number_width(&trailing) == 9, "Str()'s width of S9(5)V99 is 9");
    cob_rdd_number_text(&number, 9, 2, text);
    check(same_bytes(text, "  -123.45", 9), "Str() text of -123.45");
    unsigned char key[16];
    cob_copy(key, text, 9);
    cob_rdd_numeric_key(key, 9);
    static const unsigned char negative_key[9] = { ',', ',', ',', '+', '*', ')', '.', '(', '\'' };
    check(same_bytes(key, negative_key, 9), "Clipper's key of -123.45");
    unsigned char back[16];
    cob_rdd_item_put(&trailing, back, &number);
    check(same_bytes(back, data, 7), "zoned trailing write");
    check(cob_rdd_number_parse(text, 9, 2, &number) && number.negative, "Str() text read back");
    cob_rdd_item_put(&trailing, back, &number);
    check(same_bytes(back, data, 7), "zoned trailing from text");

    static const struct {
        const cob_attr *attr;
        const char *bytes;
        bool negative;
    } signs[] = {
        { &s9_4_leading, "u234", true },
        { &s9_4_leading, "5234", false },
        { &s9_4, "523}", true },
        { &s9_4, "523D", false },
        { &s9_3_leading_separate, "-523", true },
        { &s9_3_separate, "523+", false },
    };
    for (size_t i = 0; i < sizeof signs / sizeof signs[0]; i++) {
        cob_rdd_item item = { "S", 0, 4, signs[i].attr };
        check(cob_rdd_item_get(&item, (const unsigned char *)signs[i].bytes, &number) && number.negative == signs[i].negative,
              signs[i].bytes);
    }
    cob_rdd_item leading_separate = { "S", 0, 4, &s9_3_leading_separate };
    check(cob_rdd_number_width(&leading_separate) == 4, "a separate sign is no digit");
    cob_rdd_item_get(&leading_separate, (const unsigned char *)"-523", &number);
    cob_rdd_item_put(&leading_separate, back, &number);
    check(same_bytes(back, "-523", 4), "leading separate sign written");

    cob_rdd_item blank_item = { "B", 0, 5, &u9_5 };
    check(!cob_rdd_item_get(&blank_item, (const unsigned char *)"     ", &number), "a blank DISPLAY item");
    check(!cob_rdd_number_parse("     ", 5, 0, &number), "a blank numeric field");

    static const cob_rdd_item binary = { "B", 0, 4, &s9_9_binary };
    put_binary(data, 0, 4, -70000);
    check(cob_rdd_item_get(&binary, data, &number) && number.negative && number.count == 10 && same_bytes(number.digits + 5, "70000", 5),
          "binary big-endian read");
    check(cob_rdd_number_width(&binary) == 11, "Str()'s width of a 4-byte signed binary item is 11");
    cob_rdd_item_put(&binary, back, &number);
    check(same_bytes(back, data, 4), "binary big-endian write");
    static const cob_rdd_item unsigned_binary = { "U", 0, 2, &u9_4_binary };
    check(cob_rdd_item_get(&unsigned_binary, (const unsigned char *)"\xff\xfe", &number) && !number.negative &&
              same_bytes(number.digits, "65534", 5),
          "unsigned binary");

    static const cob_rdd_item packed = { "P", 0, 4, &s9_5v99_packed };
    put_packed(data, 0, 4, -1234567);
    check(data[0] == 0x12 && data[1] == 0x34 && data[2] == 0x56 && data[3] == 0x7D, "packed bytes");
    check(cob_rdd_item_get(&packed, data, &number) && number.negative && same_bytes(number.digits, "1234567", 7),
          "packed read");
    cob_rdd_item_put(&packed, back, &number);
    check(same_bytes(back, data, 4), "packed write");
    static const cob_rdd_item unsigned_packed = { "P", 0, 2, &u9_3_packed };
    cob_rdd_item_put(&unsigned_packed, back, &number);
    check(back[0] == 0x34 && back[1] == 0x5F, "packed fitted to the item, unsigned");

    cob_rdd_number zero = { true, 3, 0, { '0', '0', '0' } };
    cob_rdd_number_text(&zero, 4, 0, text);
    check(same_bytes(text, "   0", 4), "minus zero prints as zero");
    cob_rdd_number fraction = { false, 2, 2, { '5', '0' } };
    cob_rdd_number_text(&fraction, 4, 2, text);
    check(same_bytes(text, "0.50", 4), "a fraction prints its zero");
    cob_rdd_number wide = { false, 4, 0, { '1', '2', '3', '4' } };
    cob_rdd_number_text(&wide, 3, 0, text);
    check(same_bytes(text, "***", 3), "stars when the number does not fit");

    /* Clipper's numeric keys compare as their numbers. */
    bool ordered = true;
    for (int i = 0; i < 2000 && ordered; i++) {
        int64_t a = (int64_t)(random_next() % 200001) - 100000;
        int64_t b = (int64_t)(random_next() % 200001) - 100000;
        unsigned char key_a[16];
        unsigned char key_b[16];
        static const cob_rdd_item item = { "N", 0, 7, &s9_5v99 };
        unsigned char zoned[8];
        put_zoned(zoned, 0, 7, a, true);
        cob_rdd_item_get(&item, zoned, &number);
        cob_rdd_number_text(&number, 9, 2, (char *)key_a);
        cob_rdd_numeric_key(key_a, 9);
        put_zoned(zoned, 0, 7, b, true);
        cob_rdd_item_get(&item, zoned, &number);
        cob_rdd_number_text(&number, 9, 2, (char *)key_b);
        cob_rdd_numeric_key(key_b, 9);
        int c = cob_rdd_compare(key_a, key_b, 9);
        ordered = (a < b) == (c < 0) && (a == b) == (c == 0);
    }
    check(ordered, "numeric keys compare as their numbers");
}

static void test_dbf_bytes(void)
{
    static const cob_rdd_dbf_field fields[] = {
        { "NAME", 'C', 10, 0, 0 },
        { "AMOUNT", 'N', 9, 2, 0 },
        { "BORN", 'D', 8, 0, 0 },
        { "ACTIVE", 'L', 1, 0, 0 },
        { "NOTE", 'C', 300, 0, 0 },
    };
    cob_rdd_dbf dbf;
    check(cob_rdd_dbf_create(&dbf, "rdd-bytes.dbf", fields, 5), "create a table");
    unsigned char record[329];
    cob_fill(record, ' ', sizeof record);
    cob_copy(record + 1, "ALICE", 5);
    cob_copy(record + 11, "  -123.45", 9);
    cob_copy(record + 20, "19991231", 8);
    record[28] = 'T';
    cob_copy(record + 29, "first", 5);
    check(cob_rdd_dbf_append(&dbf, record), "append a record");
    record[0] = '*';
    record[28] = 'F';
    check(cob_rdd_dbf_append(&dbf, record), "append a deleted record");
    check(cob_rdd_dbf_close(&dbf), "close the table");

    static unsigned char image[1024];
    int64_t size = read_file("rdd-bytes.dbf", image, sizeof image);
    check(size == 194 + 2 * 329 + 1, "table size: header, two records, end mark");
    cob_os_time now;
    cob_os_local_time(&now);
    unsigned char header[32] = { 0x03, (unsigned char)(now.year % 100), (unsigned char)now.month, (unsigned char)now.day,
                                 2, 0, 0, 0, 0xC2, 0, 0x49, 0x01 };
    check(same_bytes(image, header, sizeof header), "table header: version, date (year % 100), count, lengths");
    unsigned char descriptor[32] = { 'A', 'M', 'O', 'U', 'N', 'T', 0, 0, 0, 0, 0, 'N', 0, 0, 0, 0, 9, 2 };
    check(same_bytes(image + 64, descriptor, sizeof descriptor), "numeric field descriptor");
    unsigned char note[32] = { 'N', 'O', 'T', 'E', 0, 0, 0, 0, 0, 0, 0, 'C', 0, 0, 0, 0, 0x2C, 0x01 };
    check(same_bytes(image + 160, note, sizeof note), "a character field of 300: its length in two bytes");
    check(image[192] == 0x0D && image[193] == 0x00, "descriptors end with 0x0D 0x00");
    check(same_bytes(image + 194, " ALICE       -123.4519991231Tfirst", 34), "record bytes");
    check(image[194 + 329] == '*' && image[194 + 2 * 329] == 0x1A, "deletion flag and end mark");

    check(cob_rdd_dbf_open(&dbf, "rdd-bytes.dbf", false) == COB_RDD_OPENED && dbf.records == 2 && dbf.field_count == 5,
          "open the table");
    cob_rdd_dbf_field field;
    check(cob_rdd_dbf_read_field(&dbf, 4, &field) && field.type == 'C' && field.length == 300 && field.offset == 29 &&
              same_text(field.name, "NOTE"),
          "read a field descriptor");
    check(cob_rdd_dbf_read(&dbf, 2, record) && record[0] == '*' && record[28] == 'F', "read a record");
    check(!cob_rdd_dbf_read(&dbf, 3, record), "no record past the count");
    cob_rdd_dbf_close(&dbf);

    /* dBASE ends the descriptors with 0x0D alone. */
    static const unsigned char dbase[] = { 0x03, 126, 1, 2, 0, 0, 0, 0, 65, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                           0, 0, 0, 0, 0, 0, 0, 0, 'X', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 'C', 0, 0, 0, 0,
                                           3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0D, 0x1A };
    int fd = cob_os_open("rdd-dbase.dbf", COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    check(fd >= 0 && cob_os_write(fd, dbase, sizeof dbase) == (int64_t)sizeof dbase, "write a dBASE table");
    cob_os_close(fd);
    check(cob_rdd_dbf_open(&dbf, "rdd-dbase.dbf", false) == COB_RDD_OPENED && dbf.field_count == 1 && dbf.header_length == 65,
          "open a dBASE table");
    cob_rdd_dbf_close(&dbf);
    check(cob_rdd_dbf_open(&dbf, "rdd-missing.dbf", false) == COB_RDD_ABSENT, "a missing table");
    fd = cob_os_open("rdd-dbase.dbf", COB_OS_WRITE | COB_OS_TRUNCATE);
    cob_os_write(fd, "not a table at all, really not", 30);
    cob_os_close(fd);
    check(cob_rdd_dbf_open(&dbf, "rdd-dbase.dbf", false) == COB_RDD_INVALID, "not a table");
    cob_os_remove("rdd-dbase.dbf");
    cob_os_remove("rdd-bytes.dbf");
}

static void test_ntx_bytes(void)
{
    static const cob_rdd_ntx_info info = { "NAME", 3, 0, true, false };
    static const uint32_t records[] = { 2, 1, 3 };
    check(cob_rdd_ntx_build("rdd-bytes.ntx", &info, (const unsigned char *)"BBBAAACCC", records, (const uint32_t[]){ 1, 0, 2 }, 3, NULL),
          "build an index");
    static unsigned char image[4096];
    int64_t size = read_file("rdd-bytes.ntx", image, sizeof image);
    check(size == 2048, "an index of one page: header and root");
    /* entry 3 + 8 = 11 bytes; max = 1022 / 13 - 1 = 77, made even: 76; half 38. */
    static const unsigned char header[24] = { 6, 0, 1, 0, 0, 4, 0, 0, 0, 0, 0, 0, 11, 0, 3, 0, 0, 0, 76, 0, 38, 0, 'N', 'A' };
    check(same_bytes(image, header, sizeof header), "index header");
    check(image[278] == 1 && image[280] == 0 && image[1016] == 0, "unique, ascending, counter");
    unsigned char *page = image + 1024;
    uint32_t base = 2 + 2 * 77;
    check(cob_get_le16(page) == 3 && cob_get_le16(page + 2) == base && cob_get_le16(page + 2 + 2 * 76) == base + 76 * 11,
          "page offsets in order");
    static const unsigned char entries[] = { 0, 0, 0, 0, 1, 0, 0, 0, 'A', 'A', 'A', 0, 0, 0, 0, 2, 0, 0, 0, 'B', 'B', 'B',
                                             0, 0, 0, 0, 3, 0, 0, 0, 'C', 'C', 'C', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    check(same_bytes(page + base, entries, sizeof entries), "page entries: page, record, key");

    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    check(cob_rdd_ntx_open(x, "rdd-bytes.ntx", true) == COB_RDD_OPENED && x->unique && same_text(x->expression, "NAME"),
          "open the index");
    uint32_t record = 0;
    check(cob_rdd_ntx_seek(x, (const unsigned char *)"BBB", 3, false, false, &record) == 1 && record == 2, "seek");
    check(cob_rdd_ntx_insert(x, (const unsigned char *)"ABC", 9) && cob_rdd_ntx_insert(x, (const unsigned char *)"AAA", 8),
          "insert (a unique index keeps the first of a key)");
    check(cob_rdd_ntx_close(x), "close the index");
    size = read_file("rdd-bytes.ntx", image, sizeof image);
    check(cob_get_le16(image + 2) == 2 && image[1016] == 1 && cob_get_le16(page) == 4, "the counters went up once");
    static const unsigned char after[] = { 0, 0, 0, 0, 9, 0, 0, 0, 'A', 'B', 'C' };
    check(same_bytes(page + cob_get_le16(page + 2 + 2), after, sizeof after), "the entry went in its place");
    cob_os_free(x);
    cob_os_remove("rdd-bytes.ntx");
}

/* The key of value v: its digits, then letters that follow from it. */
static void stress_key(uint32_t v, uint32_t length, unsigned char *key)
{
    static const uint32_t tens[6] = { 100000, 10000, 1000, 100, 10, 1 };
    for (uint32_t j = 0; j < length; j++)
        key[j] = j < 6 ? (unsigned char)('0' + v / tens[j] % 10) : (unsigned char)('A' + (v + j) % 26);
}

typedef struct model {
    uint32_t length;
    uint32_t count;
    unsigned char *keys;
    uint32_t *records;
} model;

/* The model's entries in the index's order: by key, equal keys in the order they came in (stable insertion sort). */
static void model_sort(model *m, uint32_t *order)
{
    for (uint32_t i = 0; i < m->count; i++) {
        uint32_t j = i;
        while (j > 0 && cob_rdd_compare(m->keys + (size_t)order[j - 1] * m->length, m->keys + (size_t)i * m->length, m->length) > 0) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
}

static bool same_as_model(cob_rdd_ntx *x, model *m, uint32_t *order)
{
    model_sort(m, order);
    uint32_t record = 0;
    int r = cob_rdd_ntx_first(x, &record);
    for (uint32_t i = 0; i < m->count; i++) {
        if (r != 1 || record != m->records[order[i]])
            return false;
        r = cob_rdd_ntx_next(x, &record);
    }
    if (r != 0)
        return false;
    r = cob_rdd_ntx_last(x, &record);
    for (uint32_t i = m->count; i-- > 0;) {
        if (r != 1 || record != m->records[order[i]])
            return false;
        r = cob_rdd_ntx_prev(x, &record);
    }
    return r == 0;
}

/* Seeks of every kind against the model, for keys present, absent and prefixes of them. */
static bool seeks_match(cob_rdd_ntx *x, model *m, uint32_t *order, uint32_t values)
{
    model_sort(m, order);
    unsigned char probe[COB_RDD_KEY_MAX];
    for (uint32_t t = 0; t < 40; t++) {
        uint32_t length = t % 3 == 0 ? 4 : m->length;
        stress_key(random_next() % (values + 2), m->length, probe);
        for (int kind = 0; kind < 4; kind++) {
            bool past = kind == 1 || kind == 3;
            bool backward = kind >= 2;
            uint32_t expected = 0;
            bool found = false;
            for (uint32_t i = 0; i < m->count; i++) {
                int c = cob_rdd_compare(m->keys + (size_t)order[i] * m->length, probe, length);
                bool after = past ? c > 0 : c >= 0;
                if (!backward && after) {
                    expected = m->records[order[i]];
                    found = true;
                    break;
                }
                if (backward && !after) {
                    expected = m->records[order[i]];
                    found = true;
                }
            }
            uint32_t record = 0;
            int r = cob_rdd_ntx_seek(x, probe, length, past, backward, &record);
            if (r != (found ? 1 : 0) || (found && record != expected))
                return false;
        }
    }
    return true;
}

/* `count` entries added in random, ascending or descending order (keys of `values` values: duplicates when fewer than
 * the entries), the tree checked as it goes and closed and opened again half way, then removed in random order. */
static void test_ntx_stress(const char *what, uint32_t length, uint32_t count, uint32_t values, int order_kind)
{
    static const char name[] = "rdd-stress.ntx";
    cob_rdd_ntx_info info = { "KEY", length, 0, values >= count, false };
    check(cob_rdd_ntx_build(name, &info, NULL, NULL, NULL, 0, NULL), "build an empty index");
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    model m = { length, 0, cob_alloc((size_t)count * length), cob_alloc((size_t)count * sizeof(uint32_t)) };
    uint32_t *order = cob_alloc((size_t)count * sizeof(uint32_t));
    uint32_t *sequence = cob_alloc((size_t)count * sizeof(uint32_t));
    for (uint32_t i = 0; i < count; i++)
        sequence[i] = order_kind == 2 ? count - 1 - i : i;
    for (uint32_t i = count; order_kind == 0 && i > 1; i--) {
        uint32_t j = random_next() % i;
        uint32_t t = sequence[i - 1];
        sequence[i - 1] = sequence[j];
        sequence[j] = t;
    }
    bool ok = cob_rdd_ntx_open(x, name, true) == COB_RDD_OPENED;
    for (uint32_t s = 0; ok && s < count; s++) {
        uint32_t v = sequence[s] % values;
        stress_key(v, length, m.keys + (size_t)m.count * length);
        m.records[m.count] = sequence[s] + 1;
        ok = cob_rdd_ntx_insert(x, m.keys + (size_t)m.count * length, sequence[s] + 1);
        m.count++;
        uint64_t entries = 0;
        if (ok)
            ok = cob_rdd_ntx_check(x, &entries) && entries == m.count;
        if (ok && s == count / 2) {
            ok = cob_rdd_ntx_close(x) && cob_rdd_ntx_open(x, name, true) == COB_RDD_OPENED;
            ok = ok && cob_rdd_ntx_check(x, &entries) && entries == m.count;
        }
    }
    check(ok, what);
    check(ok && same_as_model(x, &m, order), "the index in key order, equal keys in the order they came in");
    check(ok && seeks_match(x, &m, order, values), "seeks match the model");
    while (ok && m.count > 0) {
        uint32_t i = random_next() % m.count;
        ok = cob_rdd_ntx_delete(x, m.keys + (size_t)i * length, m.records[i]);
        m.count--;
        cob_copy(m.keys + (size_t)i * length, m.keys + (size_t)(i + 1) * length, (size_t)(m.count - i) * length);
        cob_copy(m.records + i, m.records + i + 1, (size_t)(m.count - i) * sizeof(uint32_t));
        uint64_t entries = 0;
        if (ok)
            ok = cob_rdd_ntx_check(x, &entries) && entries == m.count;
        if (ok && m.count == count / 2) {
            ok = same_as_model(x, &m, order) && seeks_match(x, &m, order, values);
            ok = ok && cob_rdd_ntx_close(x) && cob_rdd_ntx_open(x, name, true) == COB_RDD_OPENED;
        }
    }
    uint32_t record;
    check(ok && cob_rdd_ntx_first(x, &record) == 0, "every entry removed");
    uint64_t left = 1;
    check(ok && cob_rdd_ntx_check(x, &left) && left == 0 && cob_rdd_ntx_close(x), "an empty tree after the removals");
    cob_os_free(sequence);
    cob_os_free(order);
    cob_os_free(m.records);
    cob_os_free(m.keys);
    cob_os_free(x);
    cob_os_remove(name);
}

/* The bulk build of sorted entries is a valid tree of them. */
/* A page below the root with no entry is damage (only the root of an empty tree has none): reaching it is an error,
 * never a page read as empty or an entry before its first. */
static void test_ntx_empty_page(void)
{
    enum { LENGTH = 60, COUNT = 200 };
    unsigned char *keys = cob_alloc((size_t)COUNT * LENGTH);
    uint32_t *records = cob_alloc((size_t)COUNT * sizeof(uint32_t));
    for (uint32_t i = 0; i < COUNT; i++) {
        stress_key(i, LENGTH, keys + (size_t)i * LENGTH);
        records[i] = i + 1;
    }
    cob_rdd_ntx_info info = { "KEY", LENGTH, 0, false, false };
    check(cob_rdd_ntx_build("rdd-empty.ntx", &info, keys, records, NULL, COUNT, NULL), "an index of several levels");
    unsigned char header[8];
    int fd = cob_os_open("rdd-empty.ntx", COB_OS_READ | COB_OS_WRITE);
    check(cob_rdd_read_at(fd, 0, header, sizeof header) && cob_get_le32(header + 4) != COB_RDD_NTX_PAGE, "its root is not its first page");
    static const unsigned char none[2] = { 0, 0 };
    check(cob_rdd_write_at(fd, COB_RDD_NTX_PAGE, none, sizeof none), "its first page emptied");
    cob_os_close(fd);
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    check(cob_rdd_ntx_open(x, "rdd-empty.ntx", true) == COB_RDD_OPENED, "open it");
    uint32_t record = 0;
    int r = cob_rdd_ntx_first(x, &record);
    for (uint32_t i = 0; r == 1 && i < COUNT; i++)
        r = cob_rdd_ntx_next(x, &record);
    check(r < 0, "a walk through the index meets the empty page as an error");
    bool removed = true;
    for (uint32_t i = 0; removed && i < COUNT; i++)
        removed = cob_rdd_ntx_delete(x, keys + (size_t)i * LENGTH, i + 1);
    check(!removed, "a removal meets it as an error");
    cob_rdd_ntx_close(x);
    cob_os_free(x);
    cob_os_free(records);
    cob_os_free(keys);
    cob_os_remove("rdd-empty.ntx");
}

static void test_ntx_build(uint32_t length, uint32_t count)
{
    unsigned char *keys = cob_alloc((size_t)count * length);
    uint32_t *records = cob_alloc((size_t)count * sizeof(uint32_t));
    for (uint32_t i = 0; i < count; i++) {
        stress_key(i / 3, length, keys + (size_t)i * length);
        records[i] = i + 1;
    }
    cob_rdd_ntx_info info = { "KEY", length, 0, false, false };
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    uint64_t entries = 0;
    bool ok = cob_rdd_ntx_build("rdd-build.ntx", &info, keys, records, NULL, count, NULL) &&
              cob_rdd_ntx_open(x, "rdd-build.ntx", true) == COB_RDD_OPENED && cob_rdd_ntx_check(x, &entries) && entries == count;
    uint32_t record = 0;
    int r = cob_rdd_ntx_first(x, &record);
    for (uint32_t i = 0; ok && i < count; i++) {
        ok = r == 1 && record == i + 1;
        r = cob_rdd_ntx_next(x, &record);
    }
    for (uint32_t i = 0; ok && i < count; i += 7)
        ok = cob_rdd_ntx_delete(x, keys + (size_t)i * length, i + 1) && cob_rdd_ntx_check(x, &entries);
    check(ok && r == 0, "a built index holds its entries in order and takes changes");
    cob_rdd_ntx_close(x);
    cob_os_free(x);
    cob_os_free(records);
    cob_os_free(keys);
    cob_os_remove("rdd-build.ntx");
}

enum { CUSTOMER = 40 };

static const cob_rdd_item customer_fields[] = {
    { "CUST-ID", 0, 6, &alphanumeric },
    { "CUST-NAME", 6, 12, &alphanumeric },
    { "BALANCE", 18, 7, &s9_5v99 },
    { "REGION", 25, 3, &u9_3 },
    { "SCORE", 28, 2, &s9_4_binary },
    { "AMOUNT", 30, 3, &s9_5_packed },
    { "FILLER", 33, 7, &alphanumeric },
};

static const cob_rdd_key customer_keys[] = {
    { { "CUST-ID", 0, 6, &alphanumeric }, 0 },
    { { "REGION", 25, 3, &u9_3 }, 1 },
    { { "SCORE", 28, 2, &s9_4_binary }, 0 },
};

static const cob_rdd_desc customers = { "rdd-cust.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, CUSTOMER, CUSTOMER, 7,
                                        customer_fields, 3, customer_keys, 0 };
static const cob_rdd_desc customers_sequential = { "rdd-cust.dbf", COB_ORG_INDEXED, COB_ACCESS_SEQUENTIAL, 0, CUSTOMER,
                                                   CUSTOMER, 7, customer_fields, 3, customer_keys, 0 };

static void customer(unsigned char *record, const char *id, const char *name, int64_t balance, int64_t region,
                     int64_t score, int64_t amount)
{
    put_text(record, 0, 6, id);
    put_text(record, 6, 12, name);
    put_zoned(record, 18, 7, balance, true);
    put_zoned(record, 25, 3, region, false);
    put_binary(record, 28, 2, score);
    put_packed(record, 30, 3, amount);
    put_text(record, 33, 7, "");
}

static void expect_read(cob_rdd_file *file, int32_t direction, int32_t status, const char *id, const char *what)
{
    unsigned char record[CUSTOMER];
    put_text(record, 0, CUSTOMER, "");
    check_status(cob_rdd_read(file, record, direction, NULL), status, what);
    if (id)
        check(same_text(record, id), what);
}

static int32_t start_at(cob_rdd_file *file, int32_t key, int32_t relation, int32_t length, const char *id, int64_t region,
                        int64_t score)
{
    unsigned char record[CUSTOMER];
    customer(record, id, "", 0, region, score, 0);
    return cob_rdd_start(file, record, key, relation, length, 0);
}

static void test_indexed_write(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[CUSTOMER + 1];
    check_status(cob_rdd_open(&file, &customers, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT");
    check_status(cob_rdd_open(&file, &customers, COB_OPEN_OUTPUT), COB_STATUS_ALREADY_OPEN, "OPEN of an open file");
    customer(record, "C00005", "EVE", -12345, 10, 50, 77);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_OK, "WRITE");
    customer(record, "C00001", "ALICE", 1000, 20, -3, 1);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_OK, "WRITE");
    customer(record, "C00003", "CAROL", 0, 10, 7, -5);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_DUPLICATE, "WRITE of a duplicate alternate key");
    customer(record, "C00002", "BOB", -5, 30, 100, 0);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_OK, "WRITE");
    customer(record, "C00004", "DAN", 99999, 10, -200, 12345);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_DUPLICATE, "WRITE");
    customer(record, "C00003", "COPY", 0, 40, 1, 0);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_DUPLICATE_KEY, "WRITE of a duplicate RECORD KEY");
    customer(record, "C00009", "COPY", 0, 40, 7, 0);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_DUPLICATE_KEY, "WRITE of a duplicate unique key");
    check_status(cob_rdd_write(file, record, CUSTOMER + 1, NULL), COB_STATUS_RECORD_SIZE, "WRITE of a record too long");
    check_status(cob_rdd_write(file, record, CUSTOMER - 1, NULL), COB_STATUS_RECORD_SIZE, "WRITE of a record too short");
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_NOT_INPUT, "READ of a file open OUTPUT");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_close(&file), COB_STATUS_NOT_OPEN, "CLOSE of a closed file");
    check(file == NULL, "CLOSE clears the handle");

    static unsigned char image[1024];
    int64_t size = read_file("rdd-cust.dbf", image, sizeof image);
    uint32_t header = 32 + 7 * 32 + 2;
    /* A numeric field: its first column, then the number Str() writes. */
    uint32_t length = 1 + 6 + 12 + (1 + 9) + (1 + 3) + 2 + 3 + 7;
    check(size == header + 5 * length + 1 && cob_get_le32(image + 4) == 5 && cob_get_le16(image + 10) == length,
          "the table of five records");
    static const char *names[] = { "CUST_ID", "CUST_NAME", "BALANCE", "REGION", "SCORE", "AMOUNT", "FILLER" };
    static const char types[] = "CCNNCCC";
    static const uint8_t lengths[] = { 6, 12, 10, 4, 2, 3, 7 };
    for (int i = 0; i < 7; i++) {
        const unsigned char *d = image + 32 + 32 * i;
        check(same_text(d, names[i]) && d[cob_strlen(names[i])] == 0 && d[11] == (unsigned char)types[i] && d[16] == lengths[i] &&
                  d[17] == (i == 2 ? 2 : 0),
              names[i]);
    }
    static const unsigned char first[] = { ' ', 'C', '0', '0', '0', '0', '5', 'E', 'V', 'E', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ',
                                           ' ', ' ', ' ', ' ', '-', '1', '2', '3', '.', '4', '5', ' ', ' ', '1', '0', 0x00, 0x32,
                                           0x00, 0x07, 0x7C, ' ' };
    check(same_bytes(image + header, first, sizeof first), "a record as xBase reads it: Str() numbers, raw binary and packed");

    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    check(cob_rdd_ntx_open(x, "rdd-cust.dbf.ntx", false) == COB_RDD_OPENED && x->unique && x->key_length == 6 &&
              same_text(x->expression, "CUST_ID"),
          "the RECORD KEY's index");
    cob_rdd_ntx_close(x);
    check(cob_rdd_ntx_open(x, "rdd-cust.dbf.ntx1", false) == COB_RDD_OPENED && !x->unique && x->key_length == 4 &&
              same_text(x->expression, "REGION") && x->expression[6] == '\0',
          "an alternate key's index");
    uint32_t number = 0;
    check(cob_rdd_ntx_first(x, &number) == 1 && number == 1 && cob_rdd_ntx_next(x, &number) == 1 && number == 3 &&
              cob_rdd_ntx_next(x, &number) == 1 && number == 5,
          "equal keys in the order they were written");
    cob_rdd_ntx_close(x);
    check(cob_rdd_ntx_open(x, "rdd-cust.dbf.ntx2", false) == COB_RDD_OPENED && x->key_length == 7 && x->key_decimals == 0,
          "a binary key's index: numeric keys of 7, the width of a numeric field");
    unsigned char key[7];
    check(cob_rdd_ntx_first(x, &number) == 1 && number == 5 && cob_rdd_ntx_key(x, key) && same_bytes(key, ",,,,*,,", 7),
          "the first numeric key is -200 (Clipper's form)");
    cob_rdd_ntx_close(x);
    cob_os_free(x);
}

static void test_indexed_read(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[CUSTOMER];
    check_status(cob_rdd_open(&file, &customers, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN INPUT");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_AT_END, NULL, "READ PREVIOUS after OPEN");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &customers, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN INPUT again");
    static const char *ids[] = { "C00001", "C00002", "C00003", "C00004", "C00005" };
    for (int i = 0; i < 5; i++)
        expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, ids[i], "READ NEXT in RECORD KEY order");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_AT_END, NULL, "READ NEXT at the end");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_NO_NEXT, NULL, "READ NEXT after AT END");

    check_status(start_at(file, 0, COB_RDD_NOT_LESS, 0, "C00003", 0, 0), COB_STATUS_OK, "START >=");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00003", "READ after START >=");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "C00002", "READ PREVIOUS");
    check_status(start_at(file, 0, COB_RDD_GREATER, 0, "C00003", 0, 0), COB_STATUS_OK, "START >");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00004", "READ after START >");
    check_status(start_at(file, 0, COB_RDD_LESS, 0, "C00003", 0, 0), COB_STATUS_OK, "START <");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00002", "READ after START <");
    check_status(start_at(file, 0, COB_RDD_NOT_GREATER, 0, "C00003", 0, 0), COB_STATUS_OK, "START <=");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "C00003", "READ PREVIOUS after START <=");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "C00002", "READ PREVIOUS after that");
    check_status(start_at(file, 0, COB_RDD_EQUAL, 0, "C00004", 0, 0), COB_STATUS_OK, "START =");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00004", "READ after START =");
    check_status(start_at(file, 0, COB_RDD_EQUAL, 0, "C00009", 0, 0), COB_STATUS_NOT_FOUND, "START = of no record");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_NO_NEXT, NULL, "READ after a failed START");
    check_status(start_at(file, 0, COB_RDD_GREATER, 0, "C00005", 0, 0), COB_STATUS_NOT_FOUND, "START > the last");
    check_status(start_at(file, 0, COB_RDD_LESS, 0, "C00001", 0, 0), COB_STATUS_NOT_FOUND, "START < the first");
    check_status(start_at(file, 0, COB_RDD_EQUAL, 5, "C0000", 0, 0), COB_STATUS_OK, "START = of a leading part");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00001", "READ after START of a leading part");
    check_status(start_at(file, 0, COB_RDD_GREATER, 5, "C0000", 0, 0), COB_STATUS_NOT_FOUND, "START > of a leading part");
    check_status(start_at(file, 0, COB_RDD_NOT_GREATER, 5, "C0000", 0, 0), COB_STATUS_OK, "START <= of a leading part");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00005", "START <= of a leading part: the last of them");
    check_status(start_at(file, 0, COB_RDD_LAST, 0, "", 0, 0), COB_STATUS_OK, "START LAST");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00005", "READ after START LAST");
    check_status(start_at(file, 0, COB_RDD_FIRST, 0, "", 0, 0), COB_STATUS_OK, "START FIRST");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00001", "READ after START FIRST");

    check_status(start_at(file, 1, COB_RDD_NOT_LESS, 0, "", 5, 0), COB_STATUS_OK, "START on an alternate key");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "C00005", "duplicates in the order written (02)");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "C00003", "duplicates in the order written (02)");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00004", "the last duplicate (00)");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00001", "the next key");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00002", "the next key");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_AT_END, NULL, "the end of the alternate key");

    check_status(start_at(file, 2, COB_RDD_LESS, 0, "", 0, 0), COB_STATUS_OK, "START < 0 on a binary key");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "C00001", "the last key below 0 is -3");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "C00004", "then -200");
    expect_read(file, COB_RDD_PREVIOUS, COB_STATUS_AT_END, NULL, "then none");

    customer(record, "", "", 0, 0, 7, 0);
    check_status(cob_rdd_read_key(file, record, 2, 0), COB_STATUS_OK, "READ KEY IS a binary key");
    unsigned char expected[CUSTOMER];
    customer(expected, "C00003", "CAROL", 0, 10, 7, -5);
    check(same_bytes(record, expected, CUSTOMER), "the record read back byte for byte");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00005", "READ NEXT after a random READ goes on in its key");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00002", "then to its last key");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_AT_END, NULL, "then the end");
    customer(expected, "C00002", "BOB", -5, 30, 100, 0);
    put_text(record, 0, CUSTOMER, "");
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_NOT_FOUND, "READ KEY of blanks");
    customer(record, "C00002", "", 0, 0, 0, 0);
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_OK, "READ KEY IS the RECORD KEY");
    check(same_bytes(record, expected, CUSTOMER), "a small negative number read back");
    customer(record, "C00005", "", 0, 0, 0, 0);
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_OK, "READ KEY IS the RECORD KEY");
    customer(expected, "C00005", "EVE", -12345, 10, 50, 77);
    check(same_bytes(record, expected, CUSTOMER), "negative zoned and packed numbers read back");
    customer(record, "", "", 0, 10, 0, 0);
    check_status(cob_rdd_read_key(file, record, 1, 0), COB_STATUS_DUPLICATE, "a random READ of a duplicate key (02)");
    check(same_text(record, "C00005"), "the first record of the key");
    customer(record, "C00009", "", 0, 0, 0, 0);
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_NOT_FOUND, "READ of no record");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_NO_NEXT, NULL, "READ NEXT after a failed READ");
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_NOT_OUTPUT, "WRITE of a file open INPUT");
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_NOT_I_O, "REWRITE of a file open INPUT");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_NOT_I_O, "DELETE of a file open INPUT");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_NOT_INPUT, "READ of a closed file");
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_NOT_OUTPUT, "WRITE of a closed file");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_NOT_I_O, "DELETE of a closed file");
}

static void test_indexed_update(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[CUSTOMER];
    check_status(cob_rdd_open(&file, &customers, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O");
    customer(record, "C00003", "CAROL", 0, 20, 8, -5);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_DUPLICATE, "REWRITE to a duplicate alternate key");
    customer(record, "C00003", "CAROL", 0, 20, -3, -5);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_DUPLICATE_KEY, "REWRITE to a unique key taken");
    customer(record, "C00009", "NOBODY", 0, 20, 9, 0);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_NOT_FOUND, "REWRITE of no record");
    customer(record, "C00004", "", 0, 0, 0, 0);
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_OK, "DELETE");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_NOT_FOUND, "DELETE of a deleted record");
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_NOT_FOUND, "READ of a deleted record");

    check_status(start_at(file, 1, COB_RDD_NOT_LESS, 0, "", 10, 0), COB_STATUS_OK, "START on REGION");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00005", "the only record of region 10 left");
    customer(record, "C00005", "", 0, 0, 0, 0);
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_OK, "DELETE of the record read");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "C00001", "READ NEXT after the record read went");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00003", "a duplicate rewritten after it");
    customer(record, "C00003", "CAROL", 0, 40, 8, -5);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_OK, "REWRITE of the key of reference");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00002", "READ NEXT from where the record was");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00003", "the record at its new key");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_AT_END, NULL, "the end");
    customer(record, "C00006", "FRANK", 1, 20, 9, 1);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_DUPLICATE, "WRITE in I-O");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    check_status(cob_rdd_open(&file, &customers_sequential, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O, sequential access");
    customer(record, "C00001", "ALICE", 1000, 20, -3, 1);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_NO_READ, "REWRITE before a READ");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00001", "READ NEXT");
    customer(record, "C00007", "ALICE", 1000, 20, -3, 1);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_SEQUENCE, "REWRITE of another RECORD KEY");
    customer(record, "C00001", "ALICE", 1000, 20, -3, 1);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_NO_READ, "REWRITE after a failed REWRITE");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00002", "READ NEXT");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_OK, "DELETE of the record read");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_NO_READ, "DELETE again");
    expect_read(file, COB_RDD_NEXT, COB_STATUS_OK, "C00003", "READ NEXT after DELETE");
    customer(record, "C00003", "CAROLINE", 0, 40, 8, -5);
    check_status(cob_rdd_rewrite(file, record, CUSTOMER, 0), COB_STATUS_OK, "REWRITE of the record read");
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_NOT_OUTPUT, "WRITE in I-O, sequential access");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    check_status(cob_rdd_open(&file, &customers_sequential, COB_OPEN_EXTEND), COB_STATUS_OK, "OPEN EXTEND");
    customer(record, "C00002", "BOB", 0, 30, 100, 0);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_SEQUENCE, "WRITE below the last key");
    customer(record, "C00008", "GUS", 0, 30, 101, 0);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_OK, "WRITE after the last key");
    customer(record, "C00008", "GUS", 0, 30, 102, 0);
    check_status(cob_rdd_write(file, record, CUSTOMER, NULL), COB_STATUS_SEQUENCE, "WRITE of the same key");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    cob_os_remove("rdd-cust.dbf.ntx1");
    check_status(cob_rdd_open(&file, &customers, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN without an index: made anew");
    check_status(start_at(file, 1, COB_RDD_FIRST, 0, "", 0, 0), COB_STATUS_OK, "START on the index made anew");
    static const char *by_region[] = { "C00001", "C00006", "C00008", "C00003" };
    for (int i = 0; i < 4; i++)
        expect_read(file, COB_RDD_NEXT, i == 0 ? COB_STATUS_DUPLICATE : COB_STATUS_OK, by_region[i], "READ in REGION order");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    uint64_t entries = 0;
    check(cob_rdd_ntx_open(x, "rdd-cust.dbf.ntx1", false) == COB_RDD_OPENED && cob_rdd_ntx_check(x, &entries) && entries == 4,
          "the index made anew");
    cob_rdd_ntx_close(x);
    cob_os_free(x);

    static cob_rdd_item other_fields[7];
    for (int i = 0; i < 7; i++)
        other_fields[i] = customer_fields[i];
    static const cob_attr seven_digits = ATTR(COB_TYPE_NUMERIC_DISPLAY, 7, 0, 0);
    other_fields[6].attr = &seven_digits;
    static const cob_rdd_desc other = { "rdd-cust.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, CUSTOMER, CUSTOMER, 7,
                                        other_fields, 1, customer_keys, 0 };
    check_status(cob_rdd_open(&file, &other, COB_OPEN_INPUT), COB_STATUS_ATTRIBUTES, "OPEN of another record layout");
    check(file == NULL, "a failed OPEN leaves the file closed");

    /* Another description of the same bytes: the name in two items, the binary and packed items and the filler as one
     * of 12 bytes. */
    static const cob_rdd_item split_fields[] = {
        { "CUST-ID", 0, 6, &alphanumeric },  { "FIRST", 6, 5, &alphanumeric }, { "LAST", 11, 7, &alphanumeric },
        { "BALANCE", 18, 7, &s9_5v99 },      { "REGION", 25, 3, &u9_3 },       { "REST", 28, 12, &alphanumeric },
    };
    static const cob_rdd_desc split = { "rdd-cust.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, CUSTOMER, CUSTOMER, 6,
                                        split_fields, 1, customer_keys, 0 };
    check_status(cob_rdd_open(&file, &split, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN with the record's bytes split otherwise");
    unsigned char whole[CUSTOMER];
    check_status(cob_rdd_read(file, whole, COB_RDD_NEXT, NULL), COB_STATUS_OK, "READ through the other description");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    /* Indexes made anew for that description: their key expressions name the table's fields (its own names), so that
     * xBase reads them. */
    static const cob_rdd_key split_keys[] = { { { "FULL-NAME", 6, 12, &alphanumeric }, 1 }, { { "AREA", 25, 3, &u9_3 }, 1 } };
    static const cob_rdd_desc split_keyed = { "rdd-cust.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, CUSTOMER, CUSTOMER, 6,
                                              split_fields, 2, split_keys, 0 };
    cob_os_remove("rdd-cust.dbf.ntx");
    cob_os_remove("rdd-cust.dbf.ntx1");
    check_status(cob_rdd_open(&file, &split_keyed, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN with keys of other names: indexes made");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    static const char *const made[] = { "rdd-cust.dbf.ntx", "rdd-cust.dbf.ntx1" };
    static const char *const expressions[] = { "CUST_NAME", "REGION" };
    for (int k = 0; k < 2; k++) {
        cob_rdd_ntx *index = cob_alloc(sizeof *index);
        check(cob_rdd_ntx_open(index, made[k], false) == COB_RDD_OPENED && same_text(index->expression, expressions[k]) &&
                  index->expression[cob_strlen(expressions[k])] == '\0',
              "the key expression of an index made anew names the table's fields");
        cob_rdd_ntx_close(index);
        cob_os_free(index);
        cob_os_remove(made[k]);
    }
}

enum { ITEM = 12 };

static const cob_rdd_item item_fields[] = {
    { "ITEM-TEXT", 0, 8, &alphanumeric },
    { "ITEM-COUNT", 8, 4, &u9_4 },
};

static const cob_rdd_desc items_sequential = { "rdd-rel.dbf", COB_ORG_RELATIVE, COB_ACCESS_SEQUENTIAL, 0, ITEM, ITEM, 2,
                                               item_fields, 0, NULL, 4 };
static const cob_rdd_desc items = { "rdd-rel.dbf", COB_ORG_RELATIVE, COB_ACCESS_DYNAMIC, 0, ITEM, ITEM, 2, item_fields, 0,
                                    NULL, 4 };

static void item(unsigned char *record, const char *text, int64_t count)
{
    put_text(record, 0, 8, text);
    put_zoned(record, 8, 4, count, false);
}

static void expect_relative(cob_rdd_file *file, int32_t direction, int32_t status, int64_t number, const char *what)
{
    unsigned char record[ITEM];
    int64_t relative = -1;
    check_status(cob_rdd_read(file, record, direction, &relative), status, what);
    if (status == COB_STATUS_OK)
        check(relative == number, what);
}

static void test_relative(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[ITEM];
    int64_t relative = 0;
    check_status(cob_rdd_open(&file, &items_sequential, COB_OPEN_OUTPUT), COB_STATUS_OK, "relative OPEN OUTPUT");
    for (int i = 1; i <= 3; i++) {
        item(record, "SEQ", i);
        check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "relative sequential WRITE");
        check(relative == i, "sequential WRITE gives the record number");
    }
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    check_status(cob_rdd_open(&file, &items, COB_OPEN_IO), COB_STATUS_OK, "relative OPEN I-O");
    item(record, "SEVEN", 7);
    relative = 7;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE of record 7");
    relative = 2;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_DUPLICATE_KEY, "WRITE of a record there");
    relative = 0;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_BOUNDARY, "WRITE of record 0");
    relative = 10000;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_BOUNDARY, "WRITE past the RELATIVE KEY's digits");
    check_status(cob_rdd_read_key(file, record, 0, 5), COB_STATUS_NOT_FOUND, "READ of an empty slot");
    check_status(cob_rdd_read_key(file, record, 0, 7), COB_STATUS_OK, "READ of record 7");
    check(same_text(record, "SEVEN   0007"), "record 7 read");
    check_status(cob_rdd_delete(file, record, 2), COB_STATUS_OK, "DELETE of record 2");
    check_status(cob_rdd_delete(file, record, 2), COB_STATUS_NOT_FOUND, "DELETE of an empty slot");
    item(record, "THREE", 33);
    check_status(cob_rdd_rewrite(file, record, ITEM, 3), COB_STATUS_OK, "REWRITE of record 3");
    check_status(cob_rdd_rewrite(file, record, ITEM, 5), COB_STATUS_NOT_FOUND, "REWRITE of an empty slot");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_FIRST, 0, 0), COB_STATUS_OK, "relative START FIRST");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 1, "READ NEXT: 1");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 3, "READ NEXT: 3, past the deleted 2");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 7, "READ NEXT: 7, past the empty slots");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_AT_END, 0, "READ NEXT: the end");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_GREATER, 0, 3), COB_STATUS_OK, "relative START >");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 7, "START > 3: 7");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_LESS, 0, 3), COB_STATUS_OK, "relative START <");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 1, "START < 3: 1");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_NOT_GREATER, 0, 2), COB_STATUS_OK, "relative START <=");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 1, "START <= 2: 1");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_NOT_LESS, 0, 4), COB_STATUS_OK, "relative START >=");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 7, "START >= 4: 7");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_EQUAL, 0, 2), COB_STATUS_NOT_FOUND, "START = of an empty slot");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_LAST, 0, 0), COB_STATUS_OK, "relative START LAST");
    expect_relative(file, COB_RDD_PREVIOUS, COB_STATUS_OK, 7, "READ PREVIOUS: 7");
    expect_relative(file, COB_RDD_PREVIOUS, COB_STATUS_OK, 3, "READ PREVIOUS: 3");
    expect_relative(file, COB_RDD_PREVIOUS, COB_STATUS_OK, 1, "READ PREVIOUS: 1");
    expect_relative(file, COB_RDD_PREVIOUS, COB_STATUS_AT_END, 0, "READ PREVIOUS: the start");
    item(record, "TWO", 2);
    relative = 2;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE into a deleted record's slot");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    static unsigned char image[1024];
    int64_t size = read_file("rdd-rel.dbf", image, sizeof image);
    uint32_t header = 32 + 2 * 32 + 2;
    check(size == header + 7 * 14 + 1 && cob_get_le32(image + 4) == 7, "seven slots");
    check(same_bytes(image + header + 14, " TWO         2", 14) && same_bytes(image + header + 2 * 14, " THREE      33", 14) &&
              image[header + 3 * 14] == '*' && same_bytes(image + header + 6 * 14, " SEVEN       7", 14),
          "relative records and empty slots");

    check_status(cob_rdd_open(&file, &items_sequential, COB_OPEN_IO), COB_STATUS_OK, "relative OPEN I-O, sequential");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_NO_READ, "DELETE before a READ");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 1, "READ NEXT");
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_OK, "DELETE of the record read");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 2, "READ NEXT");
    item(record, "TWICE", 22);
    check_status(cob_rdd_rewrite(file, record, ITEM, 0), COB_STATUS_OK, "REWRITE of the record read");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    check_status(cob_rdd_open(&file, &items, COB_OPEN_IO), COB_STATUS_OK, "relative OPEN I-O");
    item(record, "TWELVE", 12);
    relative = 12;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE of record 12");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    static const cob_rdd_desc one_digit = { "rdd-rel.dbf", COB_ORG_RELATIVE, COB_ACCESS_SEQUENTIAL, 0, ITEM, ITEM, 2,
                                            item_fields, 0, NULL, 1 };
    check_status(cob_rdd_open(&file, &one_digit, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN with a RELATIVE KEY of one digit");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 2, "READ NEXT: 2");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 3, "READ NEXT: 3");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 7, "READ NEXT: 7");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_RELATIVE_TOO_LARGE, 0, "READ NEXT of record 12");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    /* Far past the end: the empty slots before the record are written in chunks. */
    static const cob_rdd_desc far_items = { "rdd-far.dbf", COB_ORG_RELATIVE, COB_ACCESS_DYNAMIC, 0, ITEM, ITEM, 2, item_fields, 0,
                                            NULL, 4 };
    check_status(cob_rdd_open(&file, &far_items, COB_OPEN_OUTPUT), COB_STATUS_OK, "relative OPEN OUTPUT");
    item(record, "LAST", 9999);
    relative = 9999;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE of record 9999 into an empty file");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_NOT_INPUT, 0, "READ of a file open OUTPUT");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &far_items, COB_OPEN_INPUT), COB_STATUS_OK, "relative OPEN INPUT");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_OK, 9999, "READ NEXT: 9999, past 9998 empty slots");
    expect_relative(file, COB_RDD_NEXT, COB_STATUS_AT_END, 0, "READ NEXT: the end");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    int64_t far = read_file("rdd-far.dbf", image, sizeof image);
    check(far == sizeof image && cob_get_le32(image + 4) == 9999 && image[header] == '*' && image[header + 14] == '*',
          "9999 slots, the first ones deleted");

    /* A numeric item holding bytes that are no number reading back as themselves (letters, spaces among digits, a
     * negative zero) is kept as its bytes, after the mark in the field's first column. */
    static const char *const raw[] = { "1A2B", "12 4", "000p", "0012" };
    check_status(cob_rdd_open(&file, &far_items, COB_OPEN_OUTPUT), COB_STATUS_OK, "relative OPEN OUTPUT");
    for (int i = 0; i < 4; i++) {
        put_text(record, 0, 8, "RAW");
        cob_copy(record + 8, raw[i], 4);
        relative = i + 1;
        check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE of a numeric item's bytes");
    }
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &far_items, COB_OPEN_INPUT), COB_STATUS_OK, "relative OPEN INPUT");
    for (int i = 0; i < 4; i++) {
        relative = 0;
        check(cob_rdd_read(file, record, COB_RDD_NEXT, &relative) == COB_STATUS_OK && same_bytes(record + 8, raw[i], 4),
              raw[i]);
    }
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    read_file("rdd-far.dbf", image, sizeof image);
    check(same_bytes(image + header + 9, "~1A2B", 5) && same_bytes(image + header + 3 * 14 + 9, "   12", 5),
          "the mark before the bytes, a number as Str() writes it");

    /* Records of varying length: a last field keeps each one's length, which READ gives back. */
    static const cob_rdd_desc varying_items = { "rdd-far.dbf", COB_ORG_RELATIVE, COB_ACCESS_DYNAMIC, 0, 4, ITEM, 2, item_fields,
                                                0, NULL, 4 };
    check_status(cob_rdd_open(&file, &varying_items, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT of varying records");
    item(record, "SHORT", 0);
    relative = 1;
    check_status(cob_rdd_write(file, record, 6, &relative), COB_STATUS_OK, "WRITE of 6 bytes");
    relative = 2;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE of 12 bytes");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &varying_items, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN INPUT of varying records");
    check(cob_rdd_read(file, record, COB_RDD_NEXT, &relative) == COB_STATUS_OK && cob_rdd_record_length(file) == 6 &&
              same_text(record, "SHORT       "),
          "a record of 6 bytes read back, spaces after it");
    check(cob_rdd_read(file, record, COB_RDD_NEXT, &relative) == COB_STATUS_OK && cob_rdd_record_length(file) == ITEM,
          "a record of 12 bytes");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &far_items, COB_OPEN_INPUT), COB_STATUS_ATTRIBUTES, "OPEN of it with fixed records");

    /* Two files open at once and memory taken between OPEN and CLOSE, freed in another order than taken: no memory
     * is kept (freestanding, the arena gives back blocks freed in any order). */
    bool kept = true;
    for (int i = 0; i < 400 && kept; i++) {
        cob_rdd_file *other = NULL;
        kept = cob_rdd_open(&file, &items, COB_OPEN_INPUT) == COB_STATUS_OK &&
               cob_rdd_open(&other, &varying_items, COB_OPEN_INPUT) == COB_STATUS_OK;
        void *between = cob_alloc(1000);
        kept = cob_rdd_close(&file) == COB_STATUS_OK && cob_rdd_close(&other) == COB_STATUS_OK && kept;
        cob_free(between);
    }
    check(kept, "400 OPEN and CLOSE of two files, memory taken between them");
    cob_os_remove("rdd-far.dbf");
}

/* A table xBase wrote (or cobcy before the first column of numeric fields): its numeric fields have Str()'s width.
 * It opens, reads and takes records, its index is made in that width, and a record whose number field holds no number
 * is not written (status 90, the table having no column for its bytes). */
static void test_natural_widths(void)
{
    enum { AMOUNT_RECORD = 10 };
    static const cob_rdd_item fields[] = { { "ID", 0, 3, &alphanumeric }, { "AMOUNT", 3, 7, &s9_5v99 } };
    static const cob_rdd_key keys[] = { { { "AMOUNT", 3, 7, &s9_5v99 }, 0 } };
    static const cob_rdd_desc desc = { "rdd-xbase.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, AMOUNT_RECORD, AMOUNT_RECORD, 2,
                                       fields, 1, keys, 0 };
    static const cob_rdd_dbf_field table_fields[] = { { "ID", 'C', 3, 0, 0 }, { "AMOUNT", 'N', 9, 2, 0 } };
    cob_rdd_dbf dbf;
    check(cob_rdd_dbf_create(&dbf, "rdd-xbase.dbf", table_fields, 2), "a table of xBase's widths");
    check(cob_rdd_dbf_append(&dbf, (const unsigned char *)" K01  -123.45"), "its record");
    check(cob_rdd_dbf_close(&dbf), "close it");

    cob_rdd_file *file = NULL;
    unsigned char record[AMOUNT_RECORD];
    check_status(cob_rdd_open(&file, &desc, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O of the xBase table");
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_OK, "READ its record");
    check(same_bytes(record, "K01001234u", AMOUNT_RECORD), "the record of Str()'s text");
    cob_copy(record, "K020000500", AMOUNT_RECORD);
    check_status(cob_rdd_write(file, record, AMOUNT_RECORD, NULL), COB_STATUS_OK, "WRITE a record into it");
    cob_copy(record, "K03ABCDEFG", AMOUNT_RECORD);
    check_status(cob_rdd_write(file, record, AMOUNT_RECORD, NULL), COB_STATUS_NOT_HELD, "WRITE of an item that holds no number");
    cob_copy(record, "XXX001234u", AMOUNT_RECORD);
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_OK, "READ by the numeric key of xBase's width");
    check(same_bytes(record, "K01001234u", AMOUNT_RECORD), "the record of the key");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    check(cob_rdd_dbf_open(&dbf, "rdd-xbase.dbf", false) == COB_RDD_OPENED, "the table again");
    unsigned char table[13];
    check(dbf.records == 2 && dbf.record_length == 13, "two records of Str()'s width");
    check(cob_rdd_dbf_read(&dbf, 2, table) && same_bytes(table, " K02     5.00", 13), "the record written, in Str()'s width");
    check(cob_rdd_dbf_close(&dbf), "close it");
    static unsigned char header[COB_RDD_NTX_PAGE];
    check(read_file("rdd-xbase.dbf.ntx", header, sizeof header) > 0 && header[14] == 9, "the index made in Str()'s width");
    cob_os_remove("rdd-xbase.dbf");
    cob_os_remove("rdd-xbase.dbf.ntx");
}

/* A COMP-5 item is held little-endian in its table, whatever the host's order, so a table reads the same everywhere;
 * it reads back as the host's number. */
static void test_comp5_order(void)
{
    static const cob_attr comp5 = ATTR(COB_TYPE_NUMERIC_COMP5, 9, 0, COB_FLAG_SIGNED);
    static const cob_rdd_item fields[] = { { "VALUE", 0, 4, &comp5 } };
    static const cob_rdd_desc desc = { "rdd-comp5.dbf", COB_ORG_RELATIVE, COB_ACCESS_SEQUENTIAL, 0, 4, 4, 1, fields, 0, NULL, 0 };
    cob_rdd_file *file = NULL;
    int32_t value = 0x01020304;
    unsigned char record[4];
    cob_copy(record, &value, sizeof value);
    check_status(cob_rdd_open(&file, &desc, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT of a COMP-5 table");
    int64_t relative = 0;
    check_status(cob_rdd_write(file, record, 4, &relative), COB_STATUS_OK, "WRITE a COMP-5 item");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    cob_rdd_dbf dbf;
    unsigned char table[5];
    check(cob_rdd_dbf_open(&dbf, "rdd-comp5.dbf", false) == COB_RDD_OPENED && cob_rdd_dbf_read(&dbf, 1, table) &&
              same_bytes(table + 1, "\x04\x03\x02\x01", 4),
          "the COMP-5 item little-endian in the table");
    cob_rdd_dbf_close(&dbf);
    check_status(cob_rdd_open(&file, &desc, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN INPUT");
    cob_fill(record, 0, sizeof record);
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_OK, "READ it");
    int32_t back = 0;
    cob_copy(&back, record, sizeof back);
    check(back == value, "the COMP-5 item read back in the host's order");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    cob_os_remove("rdd-comp5.dbf");

    /* A group key holding a COMP-5 item: the index's key has the item little-endian too. */
    static const cob_rdd_item group_fields[] = { { "CODE", 0, 2, &alphanumeric }, { "VALUE", 2, 4, &comp5 } };
    static const cob_rdd_key group_key[] = { { { "KEY", 0, 6, &alphanumeric }, 0 } };
    static const cob_rdd_desc keyed = { "rdd-comp5k.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, 6, 6, 2, group_fields, 1, group_key, 0 };
    unsigned char keyed_record[6] = { 'A', 'B' };
    cob_copy(keyed_record + 2, &value, sizeof value);
    check_status(cob_rdd_open(&file, &keyed, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT of a table keyed by a group with a COMP-5 item");
    check_status(cob_rdd_write(file, keyed_record, 6, NULL), COB_STATUS_OK, "WRITE it");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    uint32_t number = 0;
    unsigned char stored[6];
    check(cob_rdd_ntx_open(x, "rdd-comp5k.dbf.ntx", false) == COB_RDD_OPENED && cob_rdd_ntx_first(x, &number) == 1 && cob_rdd_ntx_key(x, stored) &&
              same_bytes(stored, "AB\x04\x03\x02\x01", 6),
          "the group key's COMP-5 bytes little-endian in the index");
    cob_rdd_ntx_close(x);
    cob_free(x);
    cob_os_remove("rdd-comp5k.dbf");
    cob_os_remove("rdd-comp5k.dbf.ntx");
}

static void test_open_status(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[ITEM];
    static const cob_rdd_desc missing = { "rdd-none.dbf", COB_ORG_RELATIVE, COB_ACCESS_DYNAMIC, 0, ITEM, ITEM, 2,
                                          item_fields, 0, NULL, 0 };
    static const cob_rdd_desc optional = { "rdd-none.dbf", COB_ORG_RELATIVE, COB_ACCESS_DYNAMIC, 1, ITEM, ITEM, 2,
                                           item_fields, 0, NULL, 0 };
    check_status(cob_rdd_open(&file, &missing, COB_OPEN_INPUT), COB_STATUS_ABSENT, "OPEN INPUT of no file");

    /* An index of another key of the same length is no index of the key: status 39 (its entries hold other keys than
     * their records'). */
    static const cob_rdd_item two_fields[] = { { "FIRST", 0, 6, &alphanumeric }, { "SECOND", 6, 6, &alphanumeric } };
    static const cob_rdd_key by_first[] = { { { "FIRST", 0, 6, &alphanumeric }, 0 } };
    static const cob_rdd_key by_second[] = { { { "SECOND", 6, 6, &alphanumeric }, 0 } };
    static const cob_rdd_desc first_key = { "rdd-expr.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, ITEM, ITEM, 2, two_fields, 1,
                                            by_first, 0 };
    static const cob_rdd_desc second_key = { "rdd-expr.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, ITEM, ITEM, 2, two_fields, 1,
                                             by_second, 0 };
    check_status(cob_rdd_open(&file, &first_key, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT keyed by FIRST");
    put_text(record, 0, 6, "AAAAAA");
    put_text(record, 6, 6, "BBBBBB");
    check_status(cob_rdd_write(file, record, ITEM, NULL), COB_STATUS_OK, "WRITE");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &second_key, COB_OPEN_INPUT), COB_STATUS_ATTRIBUTES, "OPEN with the index of another key");
    check(file == NULL, "no file open after it");
    cob_os_remove("rdd-expr.dbf");
    cob_os_remove("rdd-expr.dbf.ntx");
    check_status(cob_rdd_open(&file, &missing, COB_OPEN_IO), COB_STATUS_ABSENT, "OPEN I-O of no file");
    check_status(cob_rdd_open(&file, &optional, COB_OPEN_INPUT), COB_STATUS_OPTIONAL_ABSENT, "OPEN INPUT of an OPTIONAL file");
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_AT_END, "READ of an absent OPTIONAL file");
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_NO_NEXT, "READ after its AT END");
    check_status(cob_rdd_start(file, record, 0, COB_RDD_FIRST, 0, 0), COB_STATUS_NOT_FOUND, "START of an absent file");
    check_status(cob_rdd_read_key(file, record, 0, 1), COB_STATUS_NOT_FOUND, "READ KEY of an absent file");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE of an absent OPTIONAL file");
    check(!cob_os_exists("rdd-none.dbf"), "OPEN INPUT makes no file");
    check_status(cob_rdd_open(&file, &optional, COB_OPEN_IO), COB_STATUS_OPTIONAL_ABSENT, "OPEN I-O of an OPTIONAL file");
    int64_t relative = 1;
    item(record, "ONE", 1);
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE into the OPTIONAL file made");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    cob_os_remove("rdd-none.dbf");

    static const cob_rdd_desc directory = { ".", COB_ORG_RELATIVE, COB_ACCESS_DYNAMIC, 0, ITEM, ITEM, 2, item_fields, 0,
                                            NULL, 0 };
    check_status(cob_rdd_open(&file, &directory, COB_OPEN_IO), COB_STATUS_MODE_DENIED, "OPEN I-O of what cannot be written");
    check_status(cob_rdd_open(&file, &directory, COB_OPEN_OUTPUT), COB_STATUS_MODE_DENIED, "OPEN OUTPUT of it");
    check_status(cob_rdd_open(&file, &directory, COB_OPEN_INPUT), COB_STATUS_MODE_DENIED, "OPEN INPUT of it");

    static const cob_rdd_dbf_field fields[] = { { "ITEM_TEXT", 'C', 8, 0, 0 }, { "ITEM_COUNT", 'N', 5, 0, 0 } };
    cob_rdd_dbf dbf;
    check(cob_rdd_dbf_create(&dbf, "rdd-short.dbf", fields, 2) && cob_rdd_dbf_close(&dbf), "a table");
    unsigned char count[4] = { 3, 0, 0, 0 };
    int fd = cob_os_open("rdd-short.dbf", COB_OS_WRITE);
    check(fd >= 0 && cob_os_seek(fd, 4, COB_OS_SEEK_SET) == 4 && cob_os_write(fd, count, 4) == 4, "a count past its records");
    cob_os_close(fd);
    static const cob_rdd_desc shorter = { "rdd-short.dbf", COB_ORG_RELATIVE, COB_ACCESS_SEQUENTIAL, 0, ITEM, ITEM, 2,
                                          item_fields, 0, NULL, 0 };
    check_status(cob_rdd_open(&file, &shorter, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN of a damaged table");
    check_status(cob_rdd_read(file, record, COB_RDD_NEXT, NULL), COB_STATUS_PERMANENT, "READ of a record not there");
    cob_rdd_finish();
    file = NULL;
    cob_os_remove("rdd-short.dbf");

    check_status(cob_rdd_open(&file, &missing, COB_OPEN_EXTEND), COB_STATUS_ABSENT, "OPEN EXTEND of no file");
    static const cob_rdd_desc extend = { "rdd-rel.dbf", COB_ORG_RELATIVE, COB_ACCESS_SEQUENTIAL, 0, ITEM, ITEM, 2, item_fields,
                                         0, NULL, 0 };
    check_status(cob_rdd_open(&file, &extend, COB_OPEN_EXTEND), COB_STATUS_OK, "relative OPEN EXTEND");
    item(record, "LAST", 13);
    relative = 0;
    check_status(cob_rdd_write(file, record, ITEM, &relative), COB_STATUS_OK, "WRITE after the last record");
    check(relative == 13, "EXTEND writes after the last record");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
}

static void test_item_limits(void)
{
    static const cob_attr p_scaled = ATTR(COB_TYPE_NUMERIC_DISPLAY, 5, -1, 0);
    static const cob_attr over_scaled = ATTR(COB_TYPE_NUMERIC_DISPLAY, 5, 6, 0);
    static const struct {
        cob_rdd_item item;
        bool valid;
    } items[] = {
        { { "A", 0, 5, &u9_3v99 }, true },
        { { "P", 0, 5, &p_scaled }, false },
        { { "S", 0, 5, &over_scaled }, false },
        { { "D", 0, 39, &u9_5 }, false },
        { { "E", 0, 39, &s9_3_leading_separate }, true },
        { { "F", 0, 1, &s9_3_separate }, false },
        { { "G", 0, 19, &s9_5_packed }, true },
        { { "H", 0, 20, &s9_5_packed }, false },
        { { "I", 0, 8, &u9_4_binary }, true },
        { { "J", 0, 9, &u9_4_binary }, false },
        { { "K", 0, 4, NULL }, true },
    };
    for (size_t i = 0; i < sizeof items / sizeof items[0]; i++)
        check(cob_rdd_item_valid(&items[i].item) == items[i].valid, items[i].item.name);
}

/* A descending index (xbase's DESCENDING): its entries, seeks and changes in its own order. */
static void test_ntx_descending(void)
{
    static const cob_rdd_ntx_info info = { "NAME", 3, 0, false, true };
    static const uint32_t records[] = { 3, 2, 1 };
    check(cob_rdd_ntx_build("rdd-desc.ntx", &info, (const unsigned char *)"CCCBBBAAA", records, NULL, 3, NULL),
          "build a descending index");
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    uint32_t record = 0;
    bool ok = cob_rdd_ntx_open(x, "rdd-desc.ntx", true) == COB_RDD_OPENED && x->descending &&
              cob_rdd_ntx_insert(x, (const unsigned char *)"BBC", 4);
    ok = ok && cob_rdd_ntx_first(x, &record) == 1 && record == 3 && cob_rdd_ntx_next(x, &record) == 1 && record == 4;
    ok = ok && cob_rdd_ntx_seek(x, (const unsigned char *)"BBB", 3, false, false, &record) == 1 && record == 2;
    ok = ok && cob_rdd_ntx_seek(x, (const unsigned char *)"BBB", 3, true, false, &record) == 1 && record == 1;
    ok = ok && cob_rdd_ntx_seek(x, (const unsigned char *)"BBB", 3, false, true, &record) == 1 && record == 4;
    unsigned char key[3];
    for (uint32_t i = 0; ok && i < 500; i++) {
        stress_key(random_next() % 1000, 3, key);
        uint64_t entries = 0;
        ok = cob_rdd_ntx_insert(x, key, 10 + i) && cob_rdd_ntx_check(x, &entries) && entries == 4 + i + 1;
    }
    check(ok, "a descending index in its order");
    cob_rdd_ntx_close(x);
    cob_os_free(x);
    cob_os_remove("rdd-desc.ntx");
}

/* Pages freed by removals are taken again before the file grows. */
static void test_ntx_reuse(void)
{
    static const cob_rdd_ntx_info info = { "KEY", 60, 0, false, false };
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    unsigned char key[60];
    uint64_t entries = 0;
    bool ok = cob_rdd_ntx_build("rdd-reuse.ntx", &info, NULL, NULL, NULL, 0, NULL) &&
              cob_rdd_ntx_open(x, "rdd-reuse.ntx", true) == COB_RDD_OPENED;
    for (uint32_t i = 0; ok && i < 600; i++) {
        stress_key(i * 7919 % 600, 60, key);
        ok = cob_rdd_ntx_insert(x, key, i + 1);
    }
    for (uint32_t i = 0; ok && i < 500; i++) {
        stress_key(i * 7919 % 600, 60, key);
        ok = cob_rdd_ntx_delete(x, key, i + 1) && cob_rdd_ntx_check(x, &entries) && entries == 600 - i - 1;
    }
    uint32_t end = x->end;
    check(ok && x->free_list != 0, "removals free pages");
    for (uint32_t i = 0; ok && i < 500; i++) {
        stress_key(i * 7919 % 600, 60, key);
        ok = cob_rdd_ntx_insert(x, key, i + 1) && cob_rdd_ntx_check(x, &entries) && entries == 100 + i + 1 &&
             (x->end == end || x->free_list == 0);
    }
    check(ok, "freed pages taken again before the file grows");
    cob_rdd_ntx_close(x);
    cob_os_free(x);
    cob_os_remove("rdd-reuse.ntx");
}

enum { POS = 10 };

static const cob_rdd_item pos_fields[] = {
    { "KEY", 0, 4, &alphanumeric },
    { "GRP", 4, 2, &u9_2 },
    { "PAD", 6, 4, &alphanumeric },
};
static const cob_rdd_key pos_keys[] = {
    { { "KEY", 0, 4, &alphanumeric }, 0 },
    { { "GRP", 4, 2, &u9_2 }, 1 },
};
static const cob_rdd_desc positions = { "rdd-pos.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, POS, POS, 3, pos_fields, 2,
                                        pos_keys, 0 };

static int32_t pos_write(cob_rdd_file *file, const char *key, int64_t group)
{
    unsigned char record[POS];
    put_text(record, 0, 4, key);
    put_zoned(record, 4, 2, group, false);
    put_text(record, 6, 4, "");
    return cob_rdd_write(file, record, POS, NULL);
}

static int32_t pos_delete(cob_rdd_file *file, const char *key)
{
    unsigned char record[POS];
    put_text(record, 0, POS, key);
    return cob_rdd_delete(file, record, 0);
}

static void expect_key(cob_rdd_file *file, int32_t direction, int32_t status, const char *key, const char *what)
{
    unsigned char record[POS];
    check_status(cob_rdd_read(file, record, direction, NULL), status, what);
    if (key)
        check(same_text(record, key), what);
}

/* The position after DELETE and REWRITE keeps the key it was on: records written after come in their place. */
static void test_positions(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[POS];
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT");
    check_status(pos_write(file, "A001", 1), COB_STATUS_OK, "WRITE");
    check_status(pos_write(file, "A002", 1), COB_STATUS_DUPLICATE, "WRITE");
    check_status(pos_write(file, "A004", 2), COB_STATUS_OK, "WRITE");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A001", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A002", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A004", "READ NEXT of the last record");
    check_status(pos_delete(file, "A004"), COB_STATUS_OK, "DELETE of the last record read");
    check_status(pos_write(file, "A005", 2), COB_STATUS_OK, "WRITE after it");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A005", "READ NEXT reads the record written after the last");
    put_text(record, 0, POS, "A002");
    check_status(cob_rdd_read_key(file, record, 0, 0), COB_STATUS_OK, "READ KEY");
    check_status(pos_delete(file, "A002"), COB_STATUS_OK, "DELETE of the record read");
    check_status(pos_write(file, "A003", 2), COB_STATUS_DUPLICATE, "WRITE of a key after it");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A003", "READ NEXT reads the record written in the gap");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A005", "then the next");
    check_status(pos_write(file, "B001", 1), COB_STATUS_DUPLICATE, "WRITE");
    check_status(pos_write(file, "B002", 1), COB_STATUS_DUPLICATE, "WRITE");
    put_text(record, 0, POS, "");
    put_zoned(record, 4, 2, 1, false);
    check_status(cob_rdd_start(file, record, 1, COB_RDD_EQUAL, 0, 0), COB_STATUS_OK, "START on GRP");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "A001", "the first of a duplicate key");
    check_status(pos_delete(file, "A001"), COB_STATUS_OK, "DELETE of it");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "B001", "READ NEXT reads the next duplicate");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "B002", "and the last");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    /* An entry of a deleted record, as an index another program kept holds them. */
    cob_rdd_ntx *x = cob_alloc(sizeof *x);
    check(cob_rdd_ntx_open(x, "rdd-pos.dbf.ntx1", true) == COB_RDD_OPENED && cob_rdd_ntx_insert(x, (const unsigned char *)"02", 3) &&
              cob_rdd_ntx_close(x),
          "an entry of a deleted record");
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN INPUT");
    put_zoned(record, 4, 2, 2, false);
    check_status(cob_rdd_start(file, record, 1, COB_RDD_NOT_LESS, 0, 0), COB_STATUS_OK, "START on GRP");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "A005", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "A003", "no duplicate in an entry of a deleted record");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_AT_END, NULL, "the deleted record is not read");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    static const cob_rdd_ntx_info unique = { "GRP", 2, 0, true, false };
    check(cob_rdd_ntx_build("rdd-pos.dbf.ntx1", &unique, NULL, NULL, NULL, 0, NULL), "a unique index of a key with duplicates");
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_IO), COB_STATUS_ATTRIBUTES, "OPEN with a unique index");
    static const cob_rdd_ntx_info condition = { "GRP", 2, 0, false, false };
    check(cob_rdd_ntx_build("rdd-pos.dbf.ntx1", &condition, NULL, NULL, NULL, 0, NULL), "an index");
    int fd = cob_os_open("rdd-pos.dbf.ntx1", COB_OS_WRITE);
    unsigned char signature = 7;
    check(fd >= 0 && cob_os_write(fd, &signature, 1) == 1, "an index with a FOR condition");
    cob_os_close(fd);
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_INPUT), COB_STATUS_ATTRIBUTES, "OPEN with a FOR condition");
    cob_os_remove("rdd-pos.dbf.ntx1");
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_INPUT), COB_STATUS_OK, "OPEN that makes the index anew");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");

    cob_os_free(x);

    /* Freestanding, memory is an arena that takes back only the block freed last: OPEN and CLOSE give back all. */
    bool ok = true;
    for (int i = 0; ok && i < 300; i++) {
        ok = cob_rdd_open(&file, &positions, i % 2 ? COB_OPEN_INPUT : COB_OPEN_OUTPUT) == COB_STATUS_OK &&
             (i % 2 || pos_write(file, "A001", 1) == COB_STATUS_OK) && cob_rdd_close(&file) == COB_STATUS_OK;
    }
    check(ok, "OPEN and CLOSE again and again");
    static const char *files[] = { "rdd-pos.dbf", "rdd-pos.dbf.ntx", "rdd-pos.dbf.ntx1" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
        cob_os_remove(files[i]);
}

/* X1 in group 1, D1, D2, D3 in group 2, Y1 in group 3, the file open I-O. */
static cob_rdd_file *open_groups(void)
{
    cob_rdd_file *file = NULL;
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT");
    static const struct {
        const char *key;
        int64_t group;
    } records[] = { { "X1", 1 }, { "D1", 2 }, { "D2", 2 }, { "D3", 2 }, { "Y1", 3 } };
    for (size_t i = 0; i < sizeof records / sizeof records[0]; i++)
        pos_write(file, records[i].key, records[i].group);
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &positions, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O");
    return file;
}

static void start_group(cob_rdd_file *file, int64_t group, int32_t relation)
{
    unsigned char record[POS];
    put_text(record, 0, POS, "");
    put_zoned(record, 4, 2, group, false);
    check_status(cob_rdd_start(file, record, 1, relation, 0, 0), COB_STATUS_OK, "START on GRP");
}

static void close_groups(cob_rdd_file **file)
{
    check_status(cob_rdd_close(file), COB_STATUS_OK, "CLOSE");
}

/* The order of a key WITH DUPLICATES after DELETE: a record of the key written afterwards comes after those written
 * before it, so a sequential READ reads it whatever record of the key the position was on. */
static void test_duplicate_positions(void)
{
    cob_rdd_file *file = open_groups();
    start_group(file, 2, COB_RDD_EQUAL);
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D1", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D2", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "D3", "READ NEXT of the last duplicate");
    check_status(pos_delete(file, "D3"), COB_STATUS_OK, "DELETE of the last duplicate read");
    check_status(pos_write(file, "D4", 2), COB_STATUS_DUPLICATE, "WRITE of a duplicate after it");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "D4", "READ NEXT reads the duplicate written after the last");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "Y1", "then the next key");
    close_groups(&file);

    file = open_groups();
    start_group(file, 2, COB_RDD_EQUAL);
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D1", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D2", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "D3", "READ NEXT of the last duplicate");
    check_status(pos_delete(file, "D3"), COB_STATUS_OK, "DELETE of the last duplicate read");
    check_status(pos_write(file, "D4", 2), COB_STATUS_DUPLICATE, "WRITE of a duplicate after it");
    expect_key(file, COB_RDD_PREVIOUS, COB_STATUS_DUPLICATE, "D2", "READ PREVIOUS reads the duplicate before it");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "D4", "and READ NEXT the one written after");
    close_groups(&file);

    file = open_groups();
    start_group(file, 2, COB_RDD_EQUAL);
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D1", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D2", "READ NEXT of a middle duplicate");
    check_status(pos_delete(file, "D2"), COB_STATUS_OK, "DELETE of a middle duplicate read");
    check_status(pos_write(file, "D4", 2), COB_STATUS_DUPLICATE, "WRITE of a duplicate");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D3", "READ NEXT reads the duplicate after it");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "D4", "then the one written");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "Y1", "then the next key");
    close_groups(&file);

    file = open_groups();
    start_group(file, 2, COB_RDD_EQUAL);
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D1", "READ NEXT");
    expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D2", "READ NEXT of a middle duplicate");
    check_status(pos_delete(file, "D2"), COB_STATUS_OK, "DELETE of a middle duplicate read");
    expect_key(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "D1", "READ PREVIOUS reads the duplicate before it");
    close_groups(&file);

    /* Positioned on, at and before every duplicate of the key, all of them deleted, then two written. */
    for (int how = 0; how < 3; how++) {
        file = open_groups();
        if (how == 2) {
            start_group(file, 1, COB_RDD_EQUAL);
            expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "X1", "READ NEXT of the key before");
        } else {
            start_group(file, 2, COB_RDD_EQUAL);
            if (how == 0)
                expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D1", "READ NEXT");
        }
        check_status(pos_delete(file, "D1"), COB_STATUS_OK, "DELETE");
        check_status(pos_delete(file, "D2"), COB_STATUS_OK, "DELETE");
        check_status(pos_delete(file, "D3"), COB_STATUS_OK, "DELETE of every duplicate");
        check_status(pos_write(file, "E1", 2), COB_STATUS_OK, "WRITE of the key again");
        check_status(pos_write(file, "E2", 2), COB_STATUS_DUPLICATE, "WRITE of a duplicate of it");
        expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "E1", "READ NEXT reads the first written");
        expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "E2", "then the second");
        expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "Y1", "then the next key");
        close_groups(&file);
    }
    for (int how = 0; how < 2; how++) {
        file = open_groups();
        start_group(file, 2, COB_RDD_EQUAL);
        if (how == 0)
            expect_key(file, COB_RDD_NEXT, COB_STATUS_DUPLICATE, "D1", "READ NEXT");
        check_status(pos_delete(file, "D1"), COB_STATUS_OK, "DELETE");
        check_status(pos_delete(file, "D2"), COB_STATUS_OK, "DELETE");
        check_status(pos_delete(file, "D3"), COB_STATUS_OK, "DELETE of every duplicate");
        check_status(pos_write(file, "E1", 2), COB_STATUS_OK, "WRITE of the key again");
        check_status(pos_write(file, "E2", 2), COB_STATUS_DUPLICATE, "WRITE of a duplicate of it");
        expect_key(file, COB_RDD_PREVIOUS, COB_STATUS_OK, "X1", "READ PREVIOUS reads the key before");
        close_groups(&file);
    }

    /* Positioned after the key: READ PREVIOUS reads the duplicate written last. */
    file = open_groups();
    start_group(file, 3, COB_RDD_EQUAL);
    expect_key(file, COB_RDD_NEXT, COB_STATUS_OK, "Y1", "READ NEXT of the key after");
    check_status(pos_delete(file, "D3"), COB_STATUS_OK, "DELETE");
    check_status(pos_write(file, "D4", 2), COB_STATUS_DUPLICATE, "WRITE of a duplicate");
    expect_key(file, COB_RDD_PREVIOUS, COB_STATUS_DUPLICATE, "D4", "READ PREVIOUS reads the duplicate written last");
    expect_key(file, COB_RDD_PREVIOUS, COB_STATUS_DUPLICATE, "D2", "then the one before");
    close_groups(&file);
    static const char *files[] = { "rdd-pos.dbf", "rdd-pos.dbf.ntx", "rdd-pos.dbf.ntx1" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
        cob_os_remove(files[i]);
}

/* Operations that fail part way (a write of the table or an index injected to fail, at every write they make in turn)
 * leave the table and its indexes as before them: the records in the order of each key, and the indexes whole. */
enum { UNDO_KEY = 60, UNDO_ALT = 4, UNDO_RECORD = UNDO_KEY + UNDO_ALT, UNDO_RECORDS = 250 };
static const cob_rdd_item undo_fields[] = { { "UNDO_KEY", 0, UNDO_KEY, &alphanumeric }, { "UNDO_ALT", UNDO_KEY, UNDO_ALT, &alphanumeric } };
static const cob_rdd_key undo_keys[] = { { { "UNDO_KEY", 0, UNDO_KEY, &alphanumeric }, 0 }, { { "UNDO_ALT", UNDO_KEY, UNDO_ALT, &alphanumeric }, 1 } };
static const cob_rdd_desc undo_table_desc = { "rdd-undo.dbf", COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 0, UNDO_RECORD, UNDO_RECORD, 2,
                                              undo_fields, 2, undo_keys, 0 };
static unsigned char undo_before[2][(UNDO_RECORDS + 2) * UNDO_RECORD];
static unsigned char undo_after[2][(UNDO_RECORDS + 2) * UNDO_RECORD];

static void undo_record(unsigned char *record, int number, int alt)
{
    char key[8] = { 'K', (char)('0' + number / 100), (char)('0' + number / 10 % 10), (char)('0' + number % 10), '\0' };
    char alternate[5] = { 'A', '0', '0', (char)('0' + alt), '\0' };
    put_text(record, 0, UNDO_KEY, key);
    put_text(record, UNDO_KEY, UNDO_ALT, alternate);
}

/* The records in the order of key k, one after the other: their count. */
static int undo_snapshot(cob_rdd_file *file, int32_t k, unsigned char *out)
{
    unsigned char record[UNDO_RECORD];
    put_text(record, 0, UNDO_RECORD, "");
    if (cob_rdd_start(file, record, k, COB_RDD_FIRST, 0, 0) != COB_STATUS_OK)
        return -1;
    int n = 0;
    for (;;) {
        int32_t status = cob_rdd_read(file, record, COB_RDD_NEXT, NULL);
        if (status == COB_STATUS_AT_END)
            return n;
        if ((status != COB_STATUS_OK && status != COB_STATUS_DUPLICATE) || n > UNDO_RECORDS + 1)
            return -1;
        cob_copy(out + (size_t)n * UNDO_RECORD, record, UNDO_RECORD);
        n++;
    }
}

static bool undo_whole(void)
{
    static const char *const names[] = { "rdd-undo.dbf.ntx", "rdd-undo.dbf.ntx1" };
    bool whole = true;
    for (int k = 0; k < 2; k++) {
        cob_rdd_ntx *x = cob_alloc(sizeof *x);
        uint64_t entries = 0;
        whole = whole && cob_rdd_ntx_open(x, names[k], false) == COB_RDD_OPENED && cob_rdd_ntx_check(x, &entries);
        cob_rdd_ntx_close(x);
        cob_os_free(x);
    }
    return whole;
}

/* Whether undo_before and undo_after hold the same `count` records in the order of each key. */
static bool same_snapshots(int count)
{
    return count >= 0 && same_bytes(undo_before[0], undo_after[0], (size_t)count * UNDO_RECORD) &&
           same_bytes(undo_before[1], undo_after[1], (size_t)count * UNDO_RECORD);
}

/* The file's records in the order of each key, into snapshot[k]: their count (the same for both keys), or -1. */
static int undo_state(unsigned char snapshot[2][(UNDO_RECORDS + 2) * UNDO_RECORD])
{
    cob_rdd_file *file = NULL;
    if (cob_rdd_open(&file, &undo_table_desc, COB_OPEN_INPUT) != COB_STATUS_OK)
        return -1;
    int first = undo_snapshot(file, 0, snapshot[0]);
    int second = undo_snapshot(file, 1, snapshot[1]);
    cob_rdd_close(&file);
    return first == second && undo_whole() ? first : -1;
}

static void test_rollback(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[UNDO_RECORD];
    check_status(cob_rdd_open(&file, &undo_table_desc, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT of the table to undo on");
    for (int i = 0; i < UNDO_RECORDS; i++) {
        undo_record(record, (i * 37) % UNDO_RECORDS, i % 7);
        check_status(cob_rdd_write(file, record, UNDO_RECORD, NULL), i % 7 == i ? COB_STATUS_OK : COB_STATUS_DUPLICATE, "WRITE");
    }
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    for (int operation = 0; operation < 3; operation++) {
        int count = undo_state(undo_before);
        check(count == UNDO_RECORDS + (operation > 0 ? 1 : 0), "the records before the operation");
        int32_t status = COB_STATUS_PERMANENT;
        uint32_t failing = 0;
        while (status == COB_STATUS_PERMANENT && failing < 400) {
            failing++;
            check_status(cob_rdd_open(&file, &undo_table_desc, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O");
            if (operation == 0)
                undo_record(record, 900, 5);
            else if (operation == 1)
                undo_record(record, 10, 3);
            else
                undo_record(record, 20, 0);
            cob_rdd_test_fail_write(failing);
            status = operation == 0 ? cob_rdd_write(file, record, UNDO_RECORD, NULL)
                     : operation == 1 ? cob_rdd_rewrite(file, record, UNDO_RECORD, 0)
                                      : cob_rdd_delete(file, record, 0);
            cob_rdd_test_fail_write(0);
            check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE after the operation");
            if (status == COB_STATUS_PERMANENT) {
                int after = undo_state(undo_after);
                if (!check(after == count && same_snapshots(count),
                           "a failed operation leaves the table and its indexes as they were")) {
                    say("    operation ");
                    say_number(operation);
                    say(", write ");
                    say_number(failing);
                    say(" failed\n");
                    return;
                }
            }
        }
        check(failing > 3 && (status == COB_STATUS_OK || status == COB_STATUS_DUPLICATE), "the operation done once no write fails");
        int after = undo_state(undo_after);
        check(after == (operation == 0 ? count + 1 : operation == 1 ? count : count - 1), "the operation's change");
    }
    cob_os_remove("rdd-undo.dbf");
    cob_os_remove("rdd-undo.dbf.ntx");
    cob_os_remove("rdd-undo.dbf.ntx1");
}

/* Indexes made anew without the memory to sort their keys (added one by one) hold what sorted ones hold. */
static void test_rebuild_unsorted(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[UNDO_RECORD];
    check_status(cob_rdd_open(&file, &undo_table_desc, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT");
    for (int i = 0; i < UNDO_RECORDS; i++) {
        undo_record(record, (i * 37) % UNDO_RECORDS, i % 7);
        cob_rdd_write(file, record, UNDO_RECORD, NULL);
    }
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    check_status(cob_rdd_open(&file, &undo_table_desc, COB_OPEN_IO), COB_STATUS_OK, "OPEN I-O");
    undo_record(record, 3, 0);
    check_status(cob_rdd_delete(file, record, 0), COB_STATUS_OK, "DELETE");
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    int sorted = undo_state(undo_before);
    cob_os_remove("rdd-undo.dbf.ntx");
    cob_os_remove("rdd-undo.dbf.ntx1");
    cob_rdd_test_deny_sort_memory(true);
    int unsorted = undo_state(undo_after);
    cob_rdd_test_deny_sort_memory(false);
    check(sorted == UNDO_RECORDS - 1 && unsorted == sorted && same_snapshots(sorted),
          "indexes made one entry at a time hold what sorted ones hold");
    cob_os_remove("rdd-undo.dbf");
    cob_os_remove("rdd-undo.dbf.ntx");
    cob_os_remove("rdd-undo.dbf.ntx1");
}

/* An index whose first entry is of a record past the table's end is no index of the table: status 39. */
static void test_index_past_end(void)
{
    cob_rdd_file *file = NULL;
    unsigned char record[UNDO_RECORD];
    check_status(cob_rdd_open(&file, &undo_table_desc, COB_OPEN_OUTPUT), COB_STATUS_OK, "OPEN OUTPUT");
    for (int i = 0; i < 3; i++) {
        undo_record(record, i, i);
        check_status(cob_rdd_write(file, record, UNDO_RECORD, NULL), COB_STATUS_OK, "WRITE");
    }
    check_status(cob_rdd_close(&file), COB_STATUS_OK, "CLOSE");
    cob_rdd_dbf dbf;
    check(cob_rdd_dbf_open(&dbf, "rdd-undo.dbf", true) == COB_RDD_OPENED && cob_rdd_dbf_truncate(&dbf, 0) && cob_rdd_dbf_close(&dbf),
          "the table emptied behind its indexes");
    check_status(cob_rdd_open(&file, &undo_table_desc, COB_OPEN_INPUT), COB_STATUS_ATTRIBUTES, "OPEN with an index of records past the end");
    check(file == NULL, "no file open after it");
    cob_os_remove("rdd-undo.dbf");
    cob_os_remove("rdd-undo.dbf.ntx");
    cob_os_remove("rdd-undo.dbf.ntx1");
}

int main(void)
{
    test_numbers();
    test_dbf_bytes();
    test_ntx_bytes();
    test_ntx_stress("random insertions and removals, unique keys of 60 bytes", 60, 2500, 2500, 0);
    test_ntx_stress("ascending insertions, keys of 8 bytes", 8, 3000, 3000, 1);
    test_ntx_stress("descending insertions with duplicates, keys of 100 bytes", 100, 1500, 300, 2);
    test_ntx_stress("random insertions with duplicates, keys of 250 bytes", 250, 600, 40, 0);
    test_ntx_build(60, 2000);
    test_ntx_build(6, 1);
    test_ntx_empty_page();
    test_ntx_descending();
    test_ntx_reuse();
    test_item_limits();
    test_indexed_write();
    test_indexed_read();
    test_indexed_update();
    test_relative();
    test_natural_widths();
    test_comp5_order();
    test_open_status();
    test_positions();
    test_duplicate_positions();
    test_rollback();
    test_rebuild_unsorted();
    test_index_past_end();
    static const char *files[] = { "rdd-cust.dbf", "rdd-cust.dbf.ntx", "rdd-cust.dbf.ntx1", "rdd-cust.dbf.ntx2", "rdd-rel.dbf" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
        cob_os_remove(files[i]);
    say(failures ? "rdd unit checks failed\n" : "rdd unit checks passed\n");
    cob_finish();
    return failures != 0;
}
