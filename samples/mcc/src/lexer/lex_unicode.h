/*
 * MCC - Micro C Compiler
 * Lexer - UTF-8 decoding and the Unicode tables (lex_unicode_data.c, generated
 * by tools/gen_unicode_tables.py)
 */

#ifndef MCC_LEX_UNICODE_H
#define MCC_LEX_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LEX_UNICODE_MAX 0x10FFFFu
/* The longest UTF-8 sequence, in bytes. */
#define LEX_UTF8_MAX 4

typedef struct {
    uint32_t first, last;
} lex_unicode_range_t;

typedef struct {
    uint32_t first, last;
    uint8_t value;
} lex_unicode_class_range_t;

/* A primary composite (Unicode 3.11, D114) and its canonical pair. */
typedef struct {
    uint32_t composite, first, second;
} lex_unicode_composite_t;

typedef enum {
    LEX_HOMOGLYPH_ASCII,     /* looks like the ASCII character `ascii` */
    LEX_HOMOGLYPH_SPACE,     /* looks like a space */
    LEX_HOMOGLYPH_INVISIBLE  /* a format character with no glyph */
} lex_homoglyph_kind_t;

typedef struct {
    uint32_t point;
    uint8_t kind;            /* lex_homoglyph_kind_t */
    uint8_t ascii;
    uint16_t name;           /* offset of its name in lex_unicode_names */
} lex_unicode_homoglyph_t;

extern const char lex_unicode_version[];
/* The characters C punctuators start with and the two quotes: a homoglyph
 * of one misleads. */
extern const char lex_unicode_punctuation[];
extern const lex_unicode_range_t lex_unicode_c99_allowed[], lex_unicode_c99_digits[];
extern const lex_unicode_range_t lex_unicode_c11_allowed[], lex_unicode_c11_not_initial[];
extern const lex_unicode_range_t lex_unicode_xid_start[], lex_unicode_xid_continue[];
extern const lex_unicode_range_t lex_unicode_nfc_no[], lex_unicode_nfc_maybe[];
extern const size_t lex_unicode_c99_allowed_count, lex_unicode_c99_digits_count;
extern const size_t lex_unicode_c11_allowed_count, lex_unicode_c11_not_initial_count;
extern const size_t lex_unicode_xid_start_count, lex_unicode_xid_continue_count;
extern const size_t lex_unicode_nfc_no_count, lex_unicode_nfc_maybe_count;
extern const lex_unicode_class_range_t lex_unicode_combining_classes[];
extern const size_t lex_unicode_combining_classes_count;
/* Sorted by composite; lex_unicode_composites_by_pair indexes them sorted by
 * (first, second). */
extern const lex_unicode_composite_t lex_unicode_composites[];
extern const size_t lex_unicode_composites_count;
extern const uint16_t lex_unicode_composites_by_pair[];
extern const char lex_unicode_names[];
extern const lex_unicode_homoglyph_t lex_unicode_homoglyphs[];
extern const size_t lex_unicode_homoglyphs_count;

typedef enum {
    LEX_UTF8_OK,
    LEX_UTF8_TRUNCATED,      /* a lead byte without all its continuation bytes */
    LEX_UTF8_STRAY,          /* a continuation byte without a lead byte */
    LEX_UTF8_OVERLONG,       /* a longer encoding than the code point needs */
    LEX_UTF8_SURROGATE,      /* U+D800 to U+DFFF */
    LEX_UTF8_TOO_LARGE,      /* past U+10FFFF */
    LEX_UTF8_INVALID_BYTE    /* F8 to FF, which no encoding holds */
} lex_utf8_status_t;

/* The character at `s` (`available` bytes) as UTF-8 (Unicode 3.9, D92):
 * on success its code point and its length; otherwise the length of the
 * ill-formed sequence (at least one byte: the lead byte and the continuation
 * bytes that follow it, up to the length the lead byte announces). */
lex_utf8_status_t lex_utf8_decode(const char *s, size_t available, uint32_t *point, size_t *length);
/* What is wrong with an ill-formed sequence, for a diagnostic. */
const char *lex_utf8_status_text(lex_utf8_status_t status);
/* The UTF-8 encoding of a code point at most LEX_UNICODE_MAX; its length. */
size_t lex_utf8_encode(uint32_t point, char out[LEX_UTF8_MAX]);

static inline bool lex_utf8_continuation(int byte)
{
    return (byte & 0xC0) == 0x80;
}

/* The characters an identifier may hold beyond the basic ones. */
typedef enum {
    LEX_IDENT_ASCII,         /* C89: none */
    LEX_IDENT_C99,           /* C99 Annex D; its digits not first (6.4.2.1p3) */
    LEX_IDENT_C11,           /* C11 Annex D.1; D.2 not first */
    LEX_IDENT_XID            /* C23: XID_Continue; XID_Start first (6.4.2.1p3) */
} lex_ident_rules_t;

/* Whether `point` (U+0080 or above) may stand in an identifier, `initial`:
 * as its first character. */
bool lex_unicode_ident_char(lex_ident_rules_t rules, uint32_t point, bool initial);

/* Whether the code points are in Normalization Form C (UAX #15). */
bool lex_unicode_is_nfc(const uint32_t *points, size_t count);

/* The homoglyph table's entry for `point`, NULL when it has none. */
const lex_unicode_homoglyph_t *lex_unicode_homoglyph(uint32_t point);

static inline const char *lex_unicode_homoglyph_name(const lex_unicode_homoglyph_t *glyph)
{
    return lex_unicode_names + glyph->name;
}

#endif /* MCC_LEX_UNICODE_H */
