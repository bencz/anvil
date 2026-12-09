/* coblib unit checks of INSPECT, STRING, UNSTRING and the lookup of CALL
 * by an identifier, with cases from the standard's rules.  It reports
 * through the operating-system layer only, so it runs hosted and
 * freestanding (under qemu-user). */
#include "../../coblib/cob_internal.h"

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

static const cob_attr alnum = { COB_TYPE_ALPHANUMERIC, 0, 0, 0, '$', NULL };
static const cob_attr all_attr = { COB_TYPE_ALL, 0, 0, 0, '$', NULL };
static const cob_attr number = { COB_TYPE_NUMERIC_DISPLAY, 3, 0, 0, '$', NULL };

static unsigned char text_bytes[32];
static cob_field text = { text_bytes, &alnum, 0 };
static unsigned char counter_bytes[3];
static cob_field counter = { counter_bytes, &number, 3 };
static unsigned char counter2_bytes[3];
static cob_field counter2 = { counter2_bytes, &number, 3 };

static cob_field literal(const char *value)
{
    cob_field field = { (unsigned char *)value, &alnum, (int32_t)cob_strlen(value) };
    return field;
}

static void set_text(const char *value)
{
    text.size = (int32_t)cob_strlen(value);
    cob_copy(text_bytes, value, (size_t)text.size);
}

static bool text_is(const char *value)
{
    return text.size == (int32_t)cob_strlen(value) && cob_memcmp(text_bytes, value, (size_t)text.size) == 0;
}

static void zero_counters(void)
{
    cob_copy(counter_bytes, "000", 3);
    cob_copy(counter2_bytes, "000", 3);
}

static bool counter_is(const cob_field *field, const char *value)
{
    return cob_memcmp(field->data, value, 3) == 0;
}

static void tally(const char *subject, int32_t mode, const char *pattern, const char *before, const char *after, const char *expected, const char *what)
{
    set_text(subject);
    zero_counters();
    cob_inspect_init(&text);
    cob_inspect_tally_target(&counter);
    cob_field before_field = literal(before ? before : "");
    cob_field after_field = literal(after ? after : "");
    if (before)
        cob_inspect_before(&before_field);
    if (after)
        cob_inspect_after(&after_field);
    cob_field pattern_field = literal(pattern ? pattern : "");
    cob_inspect_tally(mode, pattern ? &pattern_field : NULL);
    cob_inspect_finish();
    check(counter_is(&counter, expected), what);
}

static void test_inspect(void)
{
    tally("AABCAAB", COB_INSPECT_ALL, "A", NULL, NULL, "004", "tally all");
    tally("AABCAAB", COB_INSPECT_LEADING, "A", NULL, NULL, "002", "tally leading");
    tally("AABCAAB", COB_INSPECT_CHARACTERS, NULL, "C", NULL, "003", "tally characters before");
    tally("AABCAAB", COB_INSPECT_ALL, "AB", NULL, "C", "001", "tally all after");
    tally("AABCAAB", COB_INSPECT_ALL, "A", NULL, "X", "000", "after a missing delimiter");
    tally("AABCAAB", COB_INSPECT_ALL, "AAA", NULL, NULL, "000", "pattern longer than the matches");
    tally("XAAB", COB_INSPECT_LEADING, "A", NULL, NULL, "000", "leading needs the first position");

    const char *words[] = { "LARGE", "ANALYST" };
    const char *expected_l[] = { "001", "000" };
    const char *expected_a[] = { "000", "001" };
    for (int i = 0; i < 2; i++) {
        set_text(words[i]);
        zero_counters();
        cob_field l = literal("L");
        cob_field a = literal("A");
        cob_inspect_init(&text);
        cob_inspect_tally_target(&counter);
        cob_inspect_before(&a);
        cob_inspect_tally(COB_INSPECT_LEADING, &l);
        cob_inspect_tally_target(&counter2);
        cob_inspect_before(&l);
        cob_inspect_tally(COB_INSPECT_LEADING, &a);
        cob_inspect_finish();
        check(counter_is(&counter, expected_l[i]) && counter_is(&counter2, expected_a[i]), "standard LEADING example");
    }

    set_text("AABCAAB");
    cob_field a = literal("A");
    cob_field b = literal("B");
    cob_field x = literal("X");
    cob_field y = literal("Y");
    cob_inspect_init(&text);
    cob_inspect_replace(COB_INSPECT_ALL, &a, &x);
    cob_inspect_replace(COB_INSPECT_FIRST, &b, &y);
    cob_inspect_finish();
    check(text_is("XXYCXXB"), "replace all and first");

    set_text("00120");
    cob_field zero = literal("0");
    cob_field space_all = { (unsigned char *)" ", &all_attr, 1 };
    cob_inspect_init(&text);
    cob_inspect_replace(COB_INSPECT_LEADING, &zero, &space_all);
    cob_inspect_finish();
    check(text_is("  120"), "replace leading zeros");

    set_text("AB*CD*EF");
    cob_field star = literal("*");
    cob_field hash = literal("#");
    cob_inspect_init(&text);
    cob_inspect_after(&star);
    cob_inspect_replace(COB_INSPECT_CHARACTERS, NULL, &hash);
    cob_inspect_finish();
    check(text_is("AB*#####"), "replace characters after");

    set_text("aabbcd");
    cob_field from = literal("abc");
    cob_field to = literal("xyz");
    cob_inspect_init(&text);
    cob_inspect_converting(&from, &to);
    cob_inspect_finish();
    check(text_is("xxyyzd"), "converting");

    set_text("aabbcd");
    cob_field small_b = literal("b");
    cob_inspect_init(&text);
    cob_inspect_after(&small_b);
    cob_inspect_converting(&from, &to);
    cob_inspect_finish();
    check(text_is("aabyzd"), "converting after");

    set_text("A-B-C");
    zero_counters();
    cob_field dash = literal("-");
    cob_field slash = literal("/");
    cob_inspect_init(&text);
    cob_inspect_tally_target(&counter);
    cob_inspect_tally(COB_INSPECT_ALL, &dash);
    cob_inspect_replace(COB_INSPECT_ALL, &dash, &slash);
    cob_inspect_finish();
    check(text_is("A/B/C") && counter_is(&counter, "002"), "tallying and replacing");
}

static void test_string(void)
{
    set_text("..........");
    unsigned char pointer_bytes[3] = { '0', '0', '1' };
    cob_field pointer = { pointer_bytes, &number, 3 };
    cob_field ab = literal("AB");
    cob_field cdef = literal("CD,EF");
    cob_field comma = literal(",");
    cob_string_init(&text, &pointer);
    cob_string_delimited(NULL);
    cob_string_append(&ab);
    cob_string_delimited(&comma);
    cob_string_append(&cdef);
    check(cob_string_finish() == 0 && text_is("ABCD......") && cob_memcmp(pointer_bytes, "005", 3) == 0, "string");

    set_text("...");
    cob_field abcd = literal("ABCD");
    cob_string_init(&text, NULL);
    cob_string_delimited(NULL);
    cob_string_append(&abcd);
    check(cob_string_finish() == 1 && text_is("ABC"), "string overflow");

    set_text("...");
    cob_copy(pointer_bytes, "004", 3);
    cob_string_init(&text, &pointer);
    cob_string_append(&abcd);
    check(cob_string_finish() == 1 && text_is("..."), "string pointer out of range");
}

static unsigned char field_bytes[4][3];
static cob_field fields[4] = {
    { field_bytes[0], &alnum, 3 }, { field_bytes[1], &alnum, 3 }, { field_bytes[2], &alnum, 3 }, { field_bytes[3], &alnum, 3 },
};

static void clear_fields(void)
{
    for (int i = 0; i < 4; i++)
        cob_copy(field_bytes[i], "...", 3);
}

static bool field_is(int i, const char *value)
{
    return cob_memcmp(field_bytes[i], value, 3) == 0;
}

static void test_unstring(void)
{
    clear_fields();
    cob_field source = literal("ab,cd,,ef");
    cob_field comma = literal(",");
    unsigned char delimiter_bytes[2];
    cob_field delimiter = { delimiter_bytes, &alnum, 2 };
    unsigned char pointer_bytes[3] = { '0', '0', '1' };
    cob_field pointer = { pointer_bytes, &number, 3 };
    cob_copy(counter_bytes, "000", 3);
    cob_copy(counter2_bytes, "000", 3);
    cob_unstring_init(&source, &pointer);
    cob_unstring_delimiter(&comma, 0);
    cob_unstring_into(&fields[0], &delimiter, &counter);
    cob_unstring_into(&fields[1], NULL, NULL);
    cob_unstring_into(&fields[2], NULL, &counter2);
    cob_unstring_into(&fields[3], &delimiter, NULL);
    check(cob_unstring_finish(&counter) == 0, "unstring no overflow");
    check(field_is(0, "ab ") && field_is(1, "cd ") && field_is(2, "   ") && field_is(3, "ef "), "unstring receivers");
    check(cob_memcmp(delimiter_bytes, "  ", 2) == 0 && counter_is(&counter2, "000"), "unstring delimiter and count");
    check(counter_is(&counter, "006") && cob_memcmp(pointer_bytes, "010", 3) == 0, "unstring tallying and pointer");

    clear_fields();
    cob_field doubled = literal("ab,,cd");
    cob_unstring_init(&doubled, NULL);
    cob_unstring_delimiter(&comma, 1);
    cob_unstring_into(&fields[0], NULL, NULL);
    cob_unstring_into(&fields[1], NULL, NULL);
    check(cob_unstring_finish(NULL) == 0 && field_is(0, "ab ") && field_is(1, "cd "), "unstring delimited by all");

    clear_fields();
    cob_field mixed = literal("a;b,c");
    cob_field semicolon = literal(";");
    cob_unstring_init(&mixed, NULL);
    cob_unstring_delimiter(&semicolon, 0);
    cob_unstring_delimiter(&comma, 0);
    cob_unstring_into(&fields[0], &delimiter, NULL);
    check(cob_memcmp(delimiter_bytes, "; ", 2) == 0, "unstring delimiter in");
    cob_unstring_into(&fields[1], &delimiter, NULL);
    check(cob_memcmp(delimiter_bytes, ", ", 2) == 0, "unstring second delimiter");
    check(cob_unstring_finish(NULL) == 1 && field_is(0, "a  ") && field_is(1, "b  ") && field_is(2, "..."), "unstring overflow");

    clear_fields();
    cob_field plain = literal("abcdefg");
    cob_unstring_init(&plain, NULL);
    cob_unstring_into(&fields[0], NULL, NULL);
    cob_unstring_into(&fields[1], NULL, NULL);
    cob_unstring_into(&fields[2], NULL, NULL);
    check(cob_unstring_finish(NULL) == 0 && field_is(0, "abc") && field_is(1, "def") && field_is(2, "g  "), "unstring without delimiters");
}

static void test_lookup(void)
{
    static const char *const names[] = { "first_prog", "second" };
    cob_field name = literal("FIRST-PROG   ");
    check(cob_lookup_program(&name, names, 2) == 0, "lookup folds case and hyphens");
    name = literal("second");
    check(cob_lookup_program(&name, names, 2) == 1, "lookup second");
    name = literal("sec");
    check(cob_lookup_program(&name, names, 2) == -1, "lookup missing");
    static const char *const symbols[] = { "my_prog", "_1abc" };
    name = literal("MY.PROG");
    check(cob_lookup_program(&name, symbols, 2) == 0, "lookup of a name with a period, as its symbol has it");
    name = literal("1ABC");
    check(cob_lookup_program(&name, symbols, 2) == 1, "lookup of a name that starts with a digit");
    name = literal("_1ABC");
    check(cob_lookup_program(&name, symbols, 2) == 1, "the symbol written itself");
}

int main(void)
{
    test_inspect();
    test_string();
    test_unstring();
    test_lookup();
    say(failures ? "string checks failed\n" : "string checks passed\n");
    return failures ? 1 : 0;
}
