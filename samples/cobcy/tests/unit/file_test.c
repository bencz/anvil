/* coblib unit checks of the file layer: sequential, line sequential and
 * print files written and read back byte for byte, relative and indexed
 * files through file.c (their tables are rdd_test.c's), their FILE STATUS
 * codes, and SORT and MERGE.
 * It reports through the operating-system layer only, so the same program
 * runs hosted and freestanding (under qemu-user), and on big-endian targets
 * checks that the files are the same bytes. */
#include "../../coblib/io.h"

static int failures;

static void say(const char *text)
{
    cob_os_write(COB_OS_STDOUT, text, cob_strlen(text));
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

static bool same_bytes(const void *a, const void *b, size_t size)
{
    return cob_memcmp(a, b, size) == 0;
}

/* The whole content of a file (at most `capacity` bytes); its size. */
static int64_t slurp(const char *name, unsigned char *out, size_t capacity)
{
    int fd = cob_os_open(name, COB_OS_READ);
    if (fd < 0)
        return -1;
    int64_t size = cob_os_read(fd, out, capacity);
    cob_os_close(fd);
    return size;
}

static bool file_is(const char *name, const char *bytes, size_t size)
{
    unsigned char content[512];
    int64_t got = slurp(name, content, sizeof content);
    return got == (int64_t)size && same_bytes(content, bytes, size);
}

static void spit(const char *name, const char *bytes, size_t size)
{
    int fd = cob_os_open(name, COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    cob_os_write(fd, bytes, size);
    cob_os_close(fd);
}

static const cob_attr alnum = { COB_TYPE_ALPHANUMERIC, 0, 0, 0, '$', NULL };
static const cob_attr number3 = { COB_TYPE_NUMERIC_DISPLAY, 3, 0, 0, '$', NULL };
static const cob_attr number4 = { COB_TYPE_NUMERIC_DISPLAY, 4, 0, 0, '$', NULL };
static const cob_attr number2 = { COB_TYPE_NUMERIC_DISPLAY, 2, 0, 0, '$', NULL };

static unsigned char status_bytes[2];
static cob_field status = { status_bytes, &alnum, 2 };

static bool status_is(const char *text)
{
    return status_bytes[0] == (unsigned char)text[0] && status_bytes[1] == (unsigned char)text[1];
}

static unsigned char record10[10];
static cob_field record10_field = { record10, &alnum, 10 };

static void test_sequential(void)
{
    cob_file_desc desc = { "seq", "unit-seq.dat", NULL, &record10_field, &status, NULL, NULL, NULL, NULL, COB_ORG_SEQUENTIAL, COB_ACCESS_SEQUENTIAL, 10, 0 };
    cob_file *file = NULL;
    check(cob_open(&file, &desc, COB_OPEN_OUTPUT, 0) == 0 && status_is("00"), "open output");
    check(cob_open(&file, &desc, COB_OPEN_OUTPUT, 0) == 41 && status_is("41"), "open twice");
    cob_copy(record10, "first rec\001", 10);
    check(cob_write(&file, &desc, 10, COB_ADVANCE_NONE, 0, 0) == 0, "write first");
    cob_copy(record10, "second\0\377xy", 10);
    check(cob_write(&file, &desc, 10, COB_ADVANCE_NONE, 0, 0) == 0, "write second");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 47 && status_is("47"), "read an output file");
    check(cob_close(&file, &desc, 0, 0) == 0 && !file, "close");
    check(cob_close(&file, &desc, 0, 0) == 42, "close a closed file");
    check(file_is("unit-seq.dat", "first rec\001second\0\377xy", 20), "fixed records are raw bytes");

    check(cob_open(&file, &desc, COB_OPEN_INPUT, 0) == 0, "open input");
    check(cob_write(&file, &desc, 10, COB_ADVANCE_NONE, 0, 0) == 48, "write an input file");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(record10, "first rec\001", 10), "read first");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(record10, "second\0\377xy", 10), "read second");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10 && same_bytes(record10, "second\0\377xy", 10), "at end");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 46, "read after the end");
    cob_close(&file, &desc, 0, 0);

    check(cob_open(&file, &desc, COB_OPEN_IO, 0) == 0, "open i-o");
    check(cob_rewrite(&file, &desc, 10, 0) == 43, "rewrite before read");
    cob_read(&file, &desc, COB_READ_NEXT, 0, 0);
    cob_copy(record10, "FIRST REC!", 10);
    check(cob_rewrite(&file, &desc, 9, 0) == 44, "rewrite of another size");
    cob_read(&file, &desc, COB_READ_NEXT, 0, 0);
    cob_copy(record10, "SECOND....", 10);
    check(cob_rewrite(&file, &desc, 10, 0) == 0, "rewrite");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10, "at end after rewrite");
    cob_close(&file, &desc, 0, 0);
    check(file_is("unit-seq.dat", "first rec\001SECOND....", 20), "rewritten bytes");

    desc.record_min = 1;
    check(cob_open(&file, &desc, COB_OPEN_EXTEND, 0) == 0, "open extend");
    cob_copy(record10, "third     ", 10);
    cob_write(&file, &desc, 4, COB_ADVANCE_NONE, 0, 0);
    cob_close(&file, &desc, 0, 0);
    check(file_is("unit-seq.dat", "first rec\001SECOND....thir      ", 30), "extend pads a short record");

    spit("unit-seq.dat", "0123456789abcde", 15);
    cob_open(&file, &desc, COB_OPEN_INPUT, 0);
    cob_read(&file, &desc, COB_READ_NEXT, 0, 0);
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 4 && same_bytes(record10, "abcde     ", 10), "short last record");
    cob_close(&file, &desc, 0, 0);
    cob_os_remove("unit-seq.dat");

    check(cob_open(&file, &desc, COB_OPEN_INPUT, 0) == 35 && status_is("35") && !file, "missing file");
    desc.flags = COB_FILE_OPTIONAL;
    check(cob_open(&file, &desc, COB_OPEN_INPUT, 0) == 5 && status_is("05") && file, "missing optional file");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10, "optional file is empty");
    cob_close(&file, &desc, 0, 0);
    check(!cob_os_exists("unit-seq.dat"), "optional input creates nothing");

    unsigned char length_bytes[3];
    cob_field length = { length_bytes, &number3, 3 };
    cob_file_desc variable = { "var", "unit-var.dat", NULL, &record10_field, &status, &length, NULL, NULL, NULL, COB_ORG_SEQUENTIAL, COB_ACCESS_SEQUENTIAL, 2,
                               COB_FILE_VARIABLE };
    cob_open(&file, &variable, COB_OPEN_OUTPUT, 0);
    cob_copy(record10, "abc", 3);
    check(cob_write(&file, &variable, 3, COB_ADVANCE_NONE, 0, 0) == 0, "write variable");
    cob_copy(record10, "defgh", 5);
    cob_write(&file, &variable, 5, COB_ADVANCE_NONE, 0, 0);
    check(cob_write(&file, &variable, 1, COB_ADVANCE_NONE, 0, 0) == 44, "record below the minimum");
    cob_close(&file, &variable, 0, 0);
    check(file_is("unit-var.dat", "\0\0\0\003abc\0\0\0\005defgh", 16), "variable records");
    cob_open(&file, &variable, COB_OPEN_INPUT, 0);
    check(cob_read(&file, &variable, COB_READ_NEXT, 0, 0) == 0 && same_bytes(record10, "abc       ", 10) && same_bytes(length_bytes, "003", 3),
          "read variable");
    check(cob_read(&file, &variable, COB_READ_NEXT, 0, 0) == 0 && same_bytes(length_bytes, "005", 3), "read variable length");
    cob_close(&file, &variable, 0, 0);
    cob_os_remove("unit-var.dat");
}

static void test_lines(void)
{
    unsigned char length_bytes[3];
    cob_field length = { length_bytes, &number3, 3 };
    unsigned char area[5];
    cob_field area_field = { area, &alnum, 5 };
    cob_file_desc desc = { "lines", "unit-lines.txt", NULL, &area_field, &status, &length, NULL, NULL, NULL, COB_ORG_LINE_SEQUENTIAL, COB_ACCESS_SEQUENTIAL, 1, 0 };
    cob_file *file = NULL;
    cob_open(&file, &desc, COB_OPEN_OUTPUT, 0);
    cob_copy(area, "ab", 2);
    cob_write(&file, &desc, 2, COB_ADVANCE_NONE, 0, 0);
    cob_copy(area, "cd   ", 5);
    cob_write(&file, &desc, 4, COB_ADVANCE_NONE, 0, 0);
    cob_close(&file, &desc, 0, 0);
    check(file_is("unit-lines.txt", "ab\ncd  \n", 8), "line records");

    spit("unit-lines.txt", "xy\r\nlonger line\nlast", 20);
    cob_open(&file, &desc, COB_OPEN_INPUT, 0);
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(area, "xy   ", 5) && same_bytes(length_bytes, "002", 3), "carriage return");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 4 && same_bytes(area, "longe", 5), "long line");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(area, "last ", 5), "last line without newline");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10, "line at end");
    cob_close(&file, &desc, 0, 0);

    cob_open(&file, &desc, COB_OPEN_IO, 0);
    cob_read(&file, &desc, COB_READ_NEXT, 0, 0);
    cob_copy(area, "XY", 2);
    check(cob_rewrite(&file, &desc, 2, 0) == 0, "line rewrite");
    cob_close(&file, &desc, 0, 0);
    check(file_is("unit-lines.txt", "XY\r\nlonger line\nlast", 20), "line rewritten");

    desc.flags = COB_FILE_PRINT;
    desc.organization = COB_ORG_SEQUENTIAL;
    cob_open(&file, &desc, COB_OPEN_OUTPUT, 0);
    area[0] = 'a';
    cob_write(&file, &desc, 1, COB_ADVANCE_AFTER, 1, 0);
    area[0] = 'b';
    cob_write(&file, &desc, 1, COB_ADVANCE_AFTER, 2, 0);
    area[0] = 'c';
    cob_write(&file, &desc, 1, COB_ADVANCE_BEFORE, 1, 0);
    area[0] = 'd';
    cob_write(&file, &desc, 1, COB_ADVANCE_NONE, 0, 0);
    area[0] = 'e';
    cob_write(&file, &desc, 1, COB_ADVANCE_AFTER_PAGE, 0, 0);
    cob_close(&file, &desc, 0, 0);
    check(file_is("unit-lines.txt", "a\n\nb\nc\nd\n\fe\n", 12), "print file lines");
    cob_os_remove("unit-lines.txt");
}

static unsigned char relative_area[6];
static cob_field relative_record = { relative_area, &alnum, 6 };
static unsigned char key_bytes[4];
static cob_field relative_key = { key_bytes, &number4, 4 };

static void set_key(int number)
{
    cob_set_int(&relative_key, number, 0, 0);
}

/* As the compiler gives them: name, organization, access and OPTIONAL are the cob_file_desc's. */
static const cob_rdd_item relative_fields[] = { { "TEXT", 0, 6, &alnum } };
static const cob_rdd_desc relative_table = { NULL, 0, 0, 0, 6, 6, 1, relative_fields, 0, NULL, 4 };

static void test_relative(void)
{
    cob_file_desc desc = { "rel", "unit-rel.dbf", NULL, &relative_record, &status, NULL, &relative_key, &relative_table, NULL, COB_ORG_RELATIVE, COB_ACCESS_RANDOM, 6, 0 };
    cob_file *file = NULL;
    check(cob_open(&file, &desc, COB_OPEN_OUTPUT, 0) == 0, "relative open");
    set_key(1);
    cob_copy(relative_area, "one   ", 6);
    check(cob_write(&file, &desc, 6, COB_ADVANCE_NONE, 0, 0) == 0, "relative write 1");
    set_key(3);
    cob_copy(relative_area, "three ", 6);
    check(cob_write(&file, &desc, 6, COB_ADVANCE_NONE, 0, 0) == 0, "relative write 3");
    check(cob_write(&file, &desc, 6, COB_ADVANCE_NONE, 0, COB_HANDLES_INVALID_KEY) == 22, "relative duplicate");
    set_key(0);
    check(cob_write(&file, &desc, 6, COB_ADVANCE_NONE, 0, COB_HANDLES_INVALID_KEY) == 24, "relative boundary");
    cob_close(&file, &desc, 0, 0);

    unsigned char content[512];
    int64_t size = slurp("unit-rel.dbf", content, sizeof content);
    check(size == 32 + 32 + 2 + 3 * 7 + 1, "relative file size");
    check(same_bytes(content + 66, " one   " "*      " " three ", 21), "relative records, the empty slot deleted");

    desc.access = COB_ACCESS_DYNAMIC;
    cob_open(&file, &desc, COB_OPEN_IO, 0);
    set_key(2);
    check(cob_read(&file, &desc, COB_READ_KEY, 0, COB_HANDLES_INVALID_KEY) == 23, "relative missing record");
    set_key(3);
    check(cob_read(&file, &desc, COB_READ_KEY, 0, 0) == 0 && same_bytes(relative_area, "three ", 6), "relative read 3");
    cob_copy(relative_area, "THREE ", 6);
    check(cob_rewrite(&file, &desc, 6, 0) == 0, "relative rewrite");
    set_key(1);
    check(cob_delete(&file, &desc, 0) == 0, "relative delete");
    check(cob_delete(&file, &desc, COB_HANDLES_INVALID_KEY) == 23, "relative delete twice");
    set_key(2);
    check(cob_start(&file, &desc, COB_START_NOT_LESS, 0, 0, 0) == 0, "relative start");
    set_key(9);
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(relative_area, "THREE ", 6) && same_bytes(key_bytes, "0003", 4),
          "relative read next");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10, "relative at end");
    set_key(5);
    check(cob_start(&file, &desc, COB_START_LESS, 0, 0, 0) == 0, "relative start less");
    check(cob_read(&file, &desc, COB_READ_PREVIOUS, 0, 0) == 0 && same_bytes(key_bytes, "0003", 4), "relative read previous");
    check(cob_read(&file, &desc, COB_READ_PREVIOUS, 0, COB_HANDLES_AT_END) == 10, "relative previous at end");
    cob_close(&file, &desc, 0, 0);

    desc.access = COB_ACCESS_SEQUENTIAL;
    cob_open(&file, &desc, COB_OPEN_EXTEND, 0);
    cob_copy(relative_area, "four  ", 6);
    check(cob_write(&file, &desc, 6, COB_ADVANCE_NONE, 0, 0) == 0 && same_bytes(key_bytes, "0004", 4), "relative sequential write");
    cob_close(&file, &desc, 0, 0);
    cob_open(&file, &desc, COB_OPEN_INPUT, 0);
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(key_bytes, "0003", 4), "sequential skips deleted");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(relative_area, "four  ", 6), "sequential reads appended");
    cob_close(&file, &desc, 0, 0);
    cob_os_remove("unit-rel.dbf");
}

static unsigned char indexed_area[8];
static cob_field indexed_record = { indexed_area, &alnum, 8 };

static int32_t write_indexed(cob_file **file, const cob_file_desc *desc, const char *bytes)
{
    cob_copy(indexed_area, bytes, 8);
    return cob_write(file, desc, 8, COB_ADVANCE_NONE, 0, COB_HANDLES_INVALID_KEY);
}

static const cob_rdd_item indexed_fields[] = { { "ID", 0, 4, &alnum }, { "GROUP", 4, 2, &alnum }, { "REST", 6, 2, &alnum } };
static const cob_rdd_key indexed_keys[] = { { { "ID", 0, 4, &alnum }, 0 }, { { "GROUP", 4, 2, &alnum }, 1 } };
static const cob_rdd_desc indexed_table = { NULL, 0, 0, 0, 8, 8, 3, indexed_fields, 2, indexed_keys, 0 };

static void test_indexed(void)
{
    cob_file_desc desc = { "idx", "unit-idx.dbf", NULL, &indexed_record, &status, NULL, NULL, &indexed_table, NULL, COB_ORG_INDEXED, COB_ACCESS_DYNAMIC, 8, 0 };
    cob_file *file = NULL;
    check(cob_open(&file, &desc, COB_OPEN_OUTPUT, 0) == 0, "indexed open");
    check(write_indexed(&file, &desc, "0002aa-2") == 0, "indexed write 2");
    check(write_indexed(&file, &desc, "0001bb-1") == 0, "indexed write 1");
    check(write_indexed(&file, &desc, "0003aa-3") == 2 && status_is("02"), "indexed write duplicate alternate");
    check(write_indexed(&file, &desc, "0003cc-x") == 22, "indexed duplicate primary");
    cob_close(&file, &desc, 0, 0);
    check(cob_os_exists("unit-idx.dbf.ntx") && cob_os_exists("unit-idx.dbf.ntx1"), "index files");

    cob_open(&file, &desc, COB_OPEN_IO, 0);
    cob_copy(indexed_area, "0003", 4);
    check(cob_read(&file, &desc, COB_READ_KEY, 0, 0) == 0 && same_bytes(indexed_area, "0003aa-3", 8), "indexed read by key");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10, "indexed next after the last");
    cob_copy(indexed_area, "0000", 4);
    check(cob_start(&file, &desc, COB_START_GREATER, 0, 0, 0) == 0, "indexed start");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0001bb-1", 8), "primary order 1");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0002aa-2", 8), "primary order 2");
    check(cob_read(&file, &desc, COB_READ_PREVIOUS, 0, 0) == 0 && same_bytes(indexed_area, "0001bb-1", 8), "primary previous");
    cob_copy(indexed_area + 4, "aa", 2);
    check(cob_start(&file, &desc, COB_START_EQUAL, 1, 0, 0) == 0, "alternate start");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 2 && same_bytes(indexed_area, "0002aa-2", 8), "alternate 1 with duplicate");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0003aa-3", 8), "alternate 2");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0001bb-1", 8), "alternate 3");
    cob_copy(indexed_area, "0002", 4);
    check(cob_delete(&file, &desc, 0) == 0, "indexed delete");
    cob_copy(indexed_area, "0002", 4);
    check(cob_read(&file, &desc, COB_READ_KEY, 0, COB_HANDLES_INVALID_KEY) == 23, "deleted record");
    cob_copy(indexed_area, "0003bb-3", 8);
    check(cob_rewrite(&file, &desc, 8, 0) == 2 && status_is("02"), "indexed rewrite to a duplicate alternate key");
    cob_copy(indexed_area, "cc", 2);
    cob_copy(indexed_area + 4, "bb", 2);
    check(cob_start(&file, &desc, COB_START_NOT_LESS, 1, 0, 0) == 0, "alternate start after rewrite");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 2 && same_bytes(indexed_area, "0001bb-1", 8), "rewritten alternate 1");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0003bb-3", 8), "rewritten alternate 2");
    cob_close(&file, &desc, 0, 0);

    desc.access = COB_ACCESS_SEQUENTIAL;
    cob_open(&file, &desc, COB_OPEN_INPUT, 0);
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0001bb-1", 8), "reopened 1");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, 0) == 0 && same_bytes(indexed_area, "0003bb-3", 8), "reopened 2");
    check(cob_read(&file, &desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END) == 10, "reopened end");
    cob_close(&file, &desc, 0, 0);

    cob_open(&file, &desc, COB_OPEN_EXTEND, 0);
    check(write_indexed(&file, &desc, "0002dd-2") == 21, "sequential write out of order");
    check(write_indexed(&file, &desc, "0005dd-5") == 0, "sequential write in order");
    cob_close(&file, &desc, 0, 0);
    cob_os_remove("unit-idx.dbf");
    cob_os_remove("unit-idx.dbf.ntx");
    cob_os_remove("unit-idx.dbf.ntx1");
}

enum { SORT_SIZE = 8 };
static unsigned char sort_area[SORT_SIZE];
static cob_field sort_record = { sort_area, &alnum, SORT_SIZE };
static cob_field sort_key1 = { sort_area, &alnum, 1 };
static cob_field sort_key2 = { sort_area + 1, &number2, 2 };

static void put_number(unsigned char *out, uint32_t value, int digits)
{
    for (int i = digits - 1; i >= 0; i--) {
        out[i] = (unsigned char)('0' + value % 10);
        value /= 10;
    }
}

static uint32_t get_number(const unsigned char *in, int digits)
{
    uint32_t value = 0;
    for (int i = 0; i < digits; i++)
        value = value * 10 + (uint32_t)(in[i] - '0');
    return value;
}

/* No temporary file of the first hundred names left. */
static bool temporaries_removed(void)
{
    bool removed = true;
    for (int i = 0; i < 100; i++) {
        char name[COB_TEMPORARY_NAME_MAX] = COB_TEMPORARY_PREFIX;
        size_t length = cob_strlen(name);
        if (i >= 10)
            name[length++] = (char)('0' + i / 10);
        name[length++] = (char)('0' + i % 10);
        cob_copy(name + length, ".tmp", 5);
        removed &= !cob_os_exists(name);
    }
    return removed;
}

/* `records` records sorted with chunks of `chunk` bytes: 17 * SORT_SIZE gives runs of 17 records (MERGE_WAY + 1), so
 * 5000 records make 295 runs, merged in three passes. */
static void test_sort(size_t chunk, uint32_t records)
{
    cob_sort_set_chunk_size(chunk);
    cob_file_desc desc = { "sd", NULL, NULL, &sort_record, NULL, NULL, NULL, NULL, NULL, COB_ORG_SORT, COB_ACCESS_SEQUENTIAL, SORT_SIZE, 0 };
    cob_field *keys[] = { &sort_key1, &sort_key2 };
    int32_t descending[] = { 0, 1 };
    cob_file *sort = NULL;
    cob_sort_init(&sort, &desc, 2, keys, descending);
    uint32_t seed = 12345;
    for (uint32_t i = 0; i < records; i++) {
        seed = seed * 1103515245u + 12345u;
        sort_area[0] = (unsigned char)('a' + (seed >> 16) % 3);
        put_number(sort_area + 1, (seed >> 8) % 7, 2);
        sort_area[3] = '-';
        put_number(sort_area + 4, i, 4);
        cob_sort_release(&sort);
    }
    bool ordered = true;
    uint32_t count = 0;
    unsigned char previous[SORT_SIZE];
    while (cob_sort_return(&sort, COB_HANDLES_AT_END) == 0) {
        if (count > 0) {
            int order = previous[0] != sort_area[0] ? (previous[0] < sort_area[0] ? -1 : 1) : 0;
            if (!order) {
                uint32_t a = get_number(previous + 1, 2);
                uint32_t b = get_number(sort_area + 1, 2);
                order = a > b ? -1 : a < b ? 1 : 0;
            }
            if (!order)
                order = get_number(previous + 4, 4) < get_number(sort_area + 4, 4) ? -1 : 1;
            ordered &= order < 0;
        }
        cob_copy(previous, sort_area, SORT_SIZE);
        count++;
    }
    check(count == records, "every record returned");
    check(ordered, "sorted and stable");
    cob_sort_close(&sort);
    check(temporaries_removed(), "temporary files removed");
}

/* A sort the run leaves open (STOP RUN in an OUTPUT PROCEDURE): its temporary files go at the end of the run. */
static void test_sort_abandoned(void)
{
    cob_sort_set_chunk_size(17 * SORT_SIZE);
    cob_file_desc desc = { "sd", NULL, NULL, &sort_record, NULL, NULL, NULL, NULL, NULL, COB_ORG_SORT, COB_ACCESS_SEQUENTIAL, SORT_SIZE, 0 };
    cob_field *keys[] = { &sort_key1 };
    int32_t descending[] = { 0 };
    cob_file *sort = NULL;
    cob_sort_init(&sort, &desc, 1, keys, descending);
    for (uint32_t i = 0; i < 200; i++) {
        put_number(sort_area, 9999 - i, 4);
        put_number(sort_area + 4, i, 4);
        cob_sort_release(&sort);
    }
    check(cob_sort_return(&sort, COB_HANDLES_AT_END) == 0, "a record returned");
    check(!temporaries_removed(), "the sort's runs in a temporary file");
    cob_sort_finish();
    check(temporaries_removed(), "the temporary files of a sort left open removed at the end of the run");
}

static void test_sort_files(void)
{
    cob_sort_set_chunk_size(1 << 20);
    static unsigned char in_area[4];
    static cob_field in_record = { in_area, &alnum, 4 };
    cob_file_desc first = { "in1", "unit-in1.dat", NULL, &in_record, NULL, NULL, NULL, NULL, NULL, COB_ORG_SEQUENTIAL, COB_ACCESS_SEQUENTIAL, 4, 0 };
    cob_file_desc second = { "in2", "unit-in2.dat", NULL, &in_record, NULL, NULL, NULL, NULL, NULL, COB_ORG_SEQUENTIAL, COB_ACCESS_SEQUENTIAL, 4, 0 };
    cob_file_desc out = { "out", "unit-out.txt", NULL, &in_record, NULL, NULL, NULL, NULL, NULL, COB_ORG_LINE_SEQUENTIAL, COB_ACCESS_SEQUENTIAL, 4, 0 };
    spit("unit-in1.dat", "b1x1a1x2c1x3", 12);
    spit("unit-in2.dat", "a2y1b2y2", 8);
    static unsigned char area[4];
    static cob_field record = { area, &alnum, 4 };
    static cob_field key = { area, &alnum, 1 };
    cob_file_desc desc = { "sd", NULL, NULL, &record, NULL, NULL, NULL, NULL, NULL, COB_ORG_SORT, COB_ACCESS_SEQUENTIAL, 4, 0 };
    cob_field *keys[] = { &key };
    int32_t ascending[] = { 0 };
    cob_file *sort = NULL;
    cob_file *in1 = NULL;
    cob_file *in2 = NULL;
    cob_file *output = NULL;
    cob_sort_init(&sort, &desc, 1, keys, ascending);
    check(cob_sort_using(&sort, &in1, &first) == 0 && !in1, "sort using");
    cob_sort_using(&sort, &in2, &second);
    cob_file **outputs[] = { &output };
    const cob_file_desc *output_descs[] = { &out };
    check(cob_sort_giving(&sort, 1, outputs, output_descs) == 0 && !output, "sort giving");
    cob_sort_close(&sort);
    check(file_is("unit-out.txt", "a1x2\na2y1\nb1x1\nb2y2\nc1x3\n", 25), "sort output");
    cob_os_remove("unit-in1.dat");
    cob_os_remove("unit-in2.dat");
    cob_os_remove("unit-out.txt");
}

/* A temporary file is made under a name no file had: a file that holds the next name is skipped and kept. */
static void test_temporary_files(void)
{
    char first[COB_TEMPORARY_NAME_MAX];
    char second[COB_TEMPORARY_NAME_MAX];
    int fd = cob_temporary_create(first);
    check(fd >= 0 && cob_os_exists(first), "a temporary file");
    cob_os_close(fd);
    /* The next name: the number after the first one's. */
    char taken[COB_TEMPORARY_NAME_MAX];
    size_t digits_at = 0;
    while (first[digits_at] && !cob_is_digit(first[digits_at]))
        digits_at++;
    int64_t number = 0;
    for (size_t i = digits_at; cob_is_digit(first[i]); i++)
        number = number * 10 + (first[i] - '0');
    cob_copy(taken, first, digits_at);
    size_t length = digits_at + cob_integer_text(number + 1, taken + digits_at);
    cob_copy(taken + length, ".tmp", 5);
    int other = cob_os_open(taken, COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    check(other >= 0 && cob_os_write(other, "X", 1) == 1, "a file that holds the next name");
    cob_os_close(other);
    fd = cob_temporary_create(second);
    check(fd >= 0 && cob_memcmp(second, taken, cob_strlen(taken) + 1) != 0, "the taken name skipped");
    cob_os_close(fd);
    other = cob_os_open(taken, COB_OS_READ);
    char kept = 0;
    check(other >= 0 && cob_os_read(other, &kept, 1) == 1 && kept == 'X', "the file of the taken name kept");
    cob_os_close(other);
    cob_os_remove(first);
    cob_os_remove(second);
    cob_os_remove(taken);
}

int main(void)
{
    test_sequential();
    test_lines();
    test_relative();
    test_indexed();
    test_sort(1 << 20, 1200);
    test_sort(17 * SORT_SIZE, 1200);
    test_sort(17 * SORT_SIZE, 5000);
    test_sort_abandoned();
    test_sort_files();
    test_temporary_files();
    say(failures ? "file checks failed\n" : "file checks passed\n");
    return failures ? 1 : 0;
}
