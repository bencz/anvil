/* The lexer's UTF-8 decoder and Unicode tables (src/lexer/lex_unicode.c and
 * the generated lex_unicode_data.c): every code point round-trips through
 * the encoder and decoder, each kind of ill-formed sequence is told apart,
 * the identifier rules of each standard hold at their edges, Normalization
 * Form C is checked on canonical and Hangul cases, and the homoglyph table
 * holds every class the diagnostics name. */
#include "lex_unicode.h"
#include <stdio.h>
#include <string.h>

static int failures;

static void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s\n", what);
        failures++;
    }
}

static lex_utf8_status_t decode(const char *bytes, size_t *length, uint32_t *point)
{
    return lex_utf8_decode(bytes, strlen(bytes), point, length);
}

static void test_round_trip(void)
{
    size_t bad = 0;
    for (uint32_t point = 0; point <= LEX_UNICODE_MAX; point++) {
        if (point >= 0xD800 && point <= 0xDFFF)
            continue;
        char bytes[LEX_UTF8_MAX];
        size_t length = lex_utf8_encode(point, bytes);
        uint32_t decoded = 0;
        size_t read = 0;
        size_t expected = point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
        if (length != expected || lex_utf8_decode(bytes, length, &decoded, &read) != LEX_UTF8_OK || decoded != point || read != length)
            bad++;
    }
    check(bad == 0, "every scalar value round-trips through UTF-8 in its shortest form");
}

static void test_ill_formed(void)
{
    static const struct {
        const char *bytes;
        lex_utf8_status_t status;
        size_t length;
    } cases[] = {
        {"\xC0\xAF", LEX_UTF8_OVERLONG, 2},     {"\xC1\xBF", LEX_UTF8_OVERLONG, 2},     {"\xE0\x9F\xBF", LEX_UTF8_OVERLONG, 3},
        {"\xF0\x8F\xBF\xBF", LEX_UTF8_OVERLONG, 4}, {"\xED\xA0\x80", LEX_UTF8_SURROGATE, 3}, {"\xED\xBF\xBF", LEX_UTF8_SURROGATE, 3},
        {"\xF4\x90\x80\x80", LEX_UTF8_TOO_LARGE, 4}, {"\xF5\x80", LEX_UTF8_TOO_LARGE, 2},     {"\xF7\xBF\xBF\xBF", LEX_UTF8_TOO_LARGE, 4},
        {"\xF8\x88\x80\x80\x80", LEX_UTF8_INVALID_BYTE, 1}, {"\xFF", LEX_UTF8_INVALID_BYTE, 1}, {"\x80", LEX_UTF8_STRAY, 1},
        {"\xBF\x80", LEX_UTF8_STRAY, 1},        {"\xC3", LEX_UTF8_TRUNCATED, 1},        {"\xC3x", LEX_UTF8_TRUNCATED, 1},
        {"\xE2\x82", LEX_UTF8_TRUNCATED, 2},    {"\xF0\x9F\x98", LEX_UTF8_TRUNCATED, 3}, {"\xE2\x82\xC3\xA9", LEX_UTF8_TRUNCATED, 2},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t length = 0;
        uint32_t point = 0;
        char what[96];
        snprintf(what, sizeof(what), "ill-formed case %zu: %s over %zu bytes", i, lex_utf8_status_text(cases[i].status), cases[i].length);
        check(decode(cases[i].bytes, &length, &point) == cases[i].status && length == cases[i].length, what);
    }
    size_t length = 0;
    uint32_t point = 0;
    check(decode("\xF4\x8F\xBF\xBF", &length, &point) == LEX_UTF8_OK && point == LEX_UNICODE_MAX && length == 4, "U+10FFFF decodes");
    check(decode("\xEE\x80\x80", &length, &point) == LEX_UTF8_OK && point == 0xE000, "U+E000, past the surrogates, decodes");
}

static void test_identifier_rules(void)
{
    check(!lex_unicode_ident_char(LEX_IDENT_ASCII, 0xE1, false), "C89 holds no extended character");
    check(lex_unicode_ident_char(LEX_IDENT_C99, 0xE1, true) && lex_unicode_ident_char(LEX_IDENT_C11, 0xE1, true) &&
              lex_unicode_ident_char(LEX_IDENT_XID, 0xE1, true),
          "a Latin letter starts an identifier from C99 on");
    check(lex_unicode_ident_char(LEX_IDENT_C99, 0x0660, false) && !lex_unicode_ident_char(LEX_IDENT_C99, 0x0660, true),
          "C99: an Annex D digit does not start an identifier");
    check(lex_unicode_ident_char(LEX_IDENT_C11, 0x0660, true), "C11: U+0660 lies in D.1 and not in D.2");
    check(!lex_unicode_ident_char(LEX_IDENT_C11, 0x0301, true) && lex_unicode_ident_char(LEX_IDENT_C11, 0x0301, false),
          "C11: a combining mark of D.2 does not start an identifier");
    check(!lex_unicode_ident_char(LEX_IDENT_C11, 0xD7, false) && lex_unicode_ident_char(LEX_IDENT_C11, 0xD8, true),
          "C11: U+00D7 lies between the ranges of D.1");
    check(lex_unicode_ident_char(LEX_IDENT_C11, 0x1F600, true) && !lex_unicode_ident_char(LEX_IDENT_XID, 0x1F600, false) &&
              !lex_unicode_ident_char(LEX_IDENT_C99, 0x1F600, false),
          "U+1F600 is an identifier character of C11 alone");
    check(lex_unicode_ident_char(LEX_IDENT_XID, 0x200D, false) && lex_unicode_ident_char(LEX_IDENT_XID, 0x200C, false) &&
              !lex_unicode_ident_char(LEX_IDENT_XID, 0x200D, true),
          "C23 6.4.2.1p3: ZWJ and ZWNJ continue an identifier (XID_Continue since Unicode 15.1)");
    check(lex_unicode_ident_char(LEX_IDENT_XID, 0xB7, false) && !lex_unicode_ident_char(LEX_IDENT_XID, 0xB7, true),
          "C23: U+00B7 continues an identifier but does not start one");
    check(!lex_unicode_ident_char(LEX_IDENT_XID, 0x037E, false), "C23: U+037E is no identifier character");
}

static void test_nfc(void)
{
    static const uint32_t composed[] = {'e', 0xE9};
    static const uint32_t decomposed[] = {'e', 0x0301};
    static const uint32_t angstrom[] = {0x212B};
    static const uint32_t ordered[] = {'a', 0x0323, 0x0302};
    static const uint32_t unordered[] = {'a', 0x0302, 0x0323};
    static const uint32_t hangul[] = {0xAC01};
    static const uint32_t jamo[] = {0x1100, 0x1161, 0x11A8};
    static const uint32_t excluded[] = {0x0915, 0x093C};
    static const uint32_t blocked[] = {'a', 0x0308, 0x0308};
    check(lex_unicode_is_nfc(composed, 2), "a precomposed letter is NFC");
    check(!lex_unicode_is_nfc(decomposed, 2), "a letter and its combining mark are not NFC");
    check(!lex_unicode_is_nfc(angstrom, 1), "a singleton decomposition is not NFC");
    check(!lex_unicode_is_nfc(unordered, 3) && !lex_unicode_is_nfc(ordered, 3), "marks a composite takes are not NFC in either order");
    check(lex_unicode_is_nfc(hangul, 1) && !lex_unicode_is_nfc(jamo, 3), "a Hangul syllable is NFC, its conjoining jamo are not");
    check(lex_unicode_is_nfc(excluded, 2), "a composition exclusion stays decomposed in NFC");
    check(!lex_unicode_is_nfc(blocked, 3), "a second diaeresis after one that composes keeps the text from NFC");
}

static void test_homoglyphs(void)
{
    static const struct {
        uint32_t point;
        lex_homoglyph_kind_t kind;
        char ascii;
    } cases[] = {
        {0x037E, LEX_HOMOGLYPH_ASCII, ';'}, {0xFF1B, LEX_HOMOGLYPH_ASCII, ';'}, {0x2212, LEX_HOMOGLYPH_ASCII, '-'},
        {0x2010, LEX_HOMOGLYPH_ASCII, '-'}, {0x2011, LEX_HOMOGLYPH_ASCII, '-'}, {0x2012, LEX_HOMOGLYPH_ASCII, '-'},
        {0x2013, LEX_HOMOGLYPH_ASCII, '-'}, {0x2014, LEX_HOMOGLYPH_ASCII, '-'}, {0x2015, LEX_HOMOGLYPH_ASCII, '-'},
        {0x201C, LEX_HOMOGLYPH_ASCII, '"'}, {0x201D, LEX_HOMOGLYPH_ASCII, '"'}, {0x201E, LEX_HOMOGLYPH_ASCII, '"'},
        {0xFF02, LEX_HOMOGLYPH_ASCII, '"'}, {0x2018, LEX_HOMOGLYPH_ASCII, '\''}, {0x2019, LEX_HOMOGLYPH_ASCII, '\''},
        {0xFF07, LEX_HOMOGLYPH_ASCII, '\''}, {0x00A0, LEX_HOMOGLYPH_SPACE, 0},  {0x2003, LEX_HOMOGLYPH_SPACE, 0},
        {0x3000, LEX_HOMOGLYPH_SPACE, 0},    {0x200B, LEX_HOMOGLYPH_INVISIBLE, 0}, {0x200C, LEX_HOMOGLYPH_INVISIBLE, 0},
        {0x200D, LEX_HOMOGLYPH_INVISIBLE, 0}, {0x2060, LEX_HOMOGLYPH_INVISIBLE, 0}, {0xFEFF, LEX_HOMOGLYPH_INVISIBLE, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const lex_unicode_homoglyph_t *glyph = lex_unicode_homoglyph(cases[i].point);
        char what[96];
        snprintf(what, sizeof(what), "U+%04X is in the homoglyph table, of its class", (unsigned)cases[i].point);
        check(glyph && glyph->kind == cases[i].kind && (cases[i].kind != LEX_HOMOGLYPH_ASCII || glyph->ascii == (uint8_t)cases[i].ascii) &&
                  lex_unicode_names[glyph->name] != '\0',
              what);
    }
    bool fullwidth = true;
    for (uint32_t point = 0xFF01; point <= 0xFF5E; point++) {
        const lex_unicode_homoglyph_t *glyph = lex_unicode_homoglyph(point);
        fullwidth &= glyph && glyph->kind == LEX_HOMOGLYPH_ASCII && glyph->ascii == point - 0xFEE0;
    }
    check(fullwidth, "every fullwidth form U+FF01 to U+FF5E looks like its ASCII character");
    check(!lex_unicode_homoglyph('a') && !lex_unicode_homoglyph(0xE1) && !lex_unicode_homoglyph(0x04CF), "letters are no homoglyphs of punctuation");
    bool sorted = true;
    for (size_t i = 1; i < lex_unicode_homoglyphs_count; i++)
        sorted &= lex_unicode_homoglyphs[i - 1].point < lex_unicode_homoglyphs[i].point;
    check(sorted, "the homoglyph table is sorted for its binary search");
}

int main(void)
{
    test_round_trip();
    test_ill_formed();
    test_identifier_rules();
    test_nfc();
    test_homoglyphs();
    if (failures) {
        fprintf(stderr, "%d Unicode table check(s) failed\n", failures);
        return 1;
    }
    printf("MCC Unicode %s table tests passed\n", lex_unicode_version);
    return 0;
}
