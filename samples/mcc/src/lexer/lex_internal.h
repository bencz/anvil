/*
 * MCC - Micro C Compiler
 * Lexer internal header
 */

#ifndef MCC_LEX_INTERNAL_H
#define MCC_LEX_INTERNAL_H

#include "mcc.h"
#include "lex_unicode.h"

/* ============================================================
 * Constants
 * ============================================================ */

/* The first buffer of a string literal's value, which grows past it. */
#define LEX_STRING_BUFFER_LEN 4096
/* The longest description of a character (lex_describe_char) or note. */
#define LEX_DESCRIPTION_MAX 160

/* The lexer's diagnostics, none in a skipped group (mcc_lexer_t.quiet),
 * at `at` or the place pinned for them (mcc_lexer_t.pinned). */
#define lex_report_at(lex, at) ((lex)->pinned ? *(lex)->pinned : (at))
#define lex_error_at(lex, at, ...)                                         \
    do {                                                                   \
        if (!(lex)->quiet)                                                 \
            mcc_error_at((lex)->ctx, lex_report_at(lex, at), __VA_ARGS__); \
        else                                                               \
            (lex)->quiet_error = true;                                     \
    } while (0)
#define lex_warning_at(lex, at, ...)                                         \
    do {                                                                     \
        if (!(lex)->quiet)                                                   \
            mcc_warning_at((lex)->ctx, lex_report_at(lex, at), __VA_ARGS__); \
    } while (0)
#define lex_note_at(lex, at, ...)                                         \
    do {                                                                  \
        if (!(lex)->quiet)                                                \
            mcc_note_at((lex)->ctx, lex_report_at(lex, at), __VA_ARGS__); \
    } while (0)

/* ============================================================
 * Keyword table entry
 * ============================================================ */

typedef struct {
    const char *name;
    mcc_token_type_t type;
    mcc_feature_id_t required_feature;  /* MCC_FEAT_COUNT means always available */
} lex_keyword_entry_t;

/* ============================================================
 * Character processing (lex_char.c)
 * ============================================================ */

/* The byte at the current position as an unsigned char value ('\0' past the end). */
int lex_peek(mcc_lexer_t *lex);
/* The character after the current one, past line splices: lex_peek_ahead(lex, 1). */
int lex_peek_next(mcc_lexer_t *lex);
/* The length of the line splice at `at` (a backslash, then LF or CR LF;
 * C11 5.1.1.2 phase 2), 0 when none stands there. */
size_t lex_splice_length(const mcc_lexer_t *lex, size_t at);
/* Passes the line splices at the current position.  lex_advance runs it
 * after each character, so only the start of the source needs its own. */
void lex_skip_splices(mcc_lexer_t *lex);
/* The `n`th character after the current one (1: the next), past line
 * splices; '\0' past the end. */
int lex_peek_ahead(mcc_lexer_t *lex, size_t n);
/* One byte; the column counts characters: a well-formed UTF-8 sequence, or
 * the ill-formed sequence lex_utf8_decode delimits, is one. */
int lex_advance(mcc_lexer_t *lex);
void lex_advance_bytes(mcc_lexer_t *lex, size_t count);
/* The value of a hexadecimal digit. */
int lex_hex_value(int c);
void lex_skip_whitespace(mcc_lexer_t *lex);

static inline mcc_location_t lex_here(const mcc_lexer_t *lex)
{
    return (mcc_location_t){lex->filename, lex->line, lex->column};
}

/* ============================================================
 * Extended characters (lex_char.c)
 * ============================================================ */

/* The source character at the current position as UTF-8. */
lex_utf8_status_t lex_decode_current(mcc_lexer_t *lex, uint32_t *point, size_t *length);
/* The extended identifier characters of the selected standard. */
lex_ident_rules_t lex_ident_rules(mcc_lexer_t *lex);
/* "U+037E GREEK QUESTION MARK" for a character of the homoglyph table,
 * "U+00E1" for another, "'@' (U+0040)" for a printable ASCII one. */
void lex_describe_char(char buffer[LEX_DESCRIPTION_MAX], uint32_t point);
/* Whether a homoglyph (NULL: none) hides what the text does: it looks like
 * punctuation, a quote or a space, or is invisible. */
bool lex_homoglyph_misleads(const lex_unicode_homoglyph_t *glyph);
/* The note naming the first standard after the current one whose
 * identifiers take `point` (`initial`: as the first character); NULL:
 * none does. */
const char *lex_later_standard_note(mcc_lexer_t *lex, uint32_t point, bool initial);
/* The note telling what a homoglyph looks like; false (no text) for a
 * character that is none. */
bool lex_homoglyph_note(char buffer[LEX_DESCRIPTION_MAX], uint32_t point);
void lex_note_homoglyph(mcc_lexer_t *lex, mcc_location_t at, uint32_t point);
/* The homoglyph note of `point`, if it has one, in a free note of
 * `diagnostic` (NULL: none). */
void lex_add_homoglyph_note(mcc_lexer_t *lex, mcc_token_diagnostic_t *diagnostic, uint32_t point);
/* What is wrong with an ill-formed UTF-8 sequence of `length` bytes, naming
 * them: "an overlong encoding (bytes C0 AF)". */
void lex_describe_ill_formed(char buffer[LEX_DESCRIPTION_MAX], lex_utf8_status_t status, const char *bytes, size_t length);
/* Past a line break: the next line (the count stays at
 * MCC_LEXER_LINE_MAX), column 1. */
void lex_new_line(mcc_lexer_t *lex);
/* Whether a universal character name starts at the current position: a
 * backslash, `u` or `U` and a hexadecimal digit (`\users` is a stray
 * backslash, then an identifier). */
bool lex_ucn_follows(mcc_lexer_t *lex);
/* The universal character name whose 'u' or 'U' is the current character
 * (its backslash at `at`, consumed): false with an error when it is
 * incomplete or designates a code point C 6.4.3p2 excludes (`in_literal`:
 * inside a character constant or string literal). */
bool lex_read_ucn(mcc_lexer_t *lex, mcc_location_t at, bool in_literal, uint32_t *point);
/* Whether the current character is an extended character an identifier
 * of this standard takes (`initial`: as its first), with its code point
 * and byte count; none where a constant's homoglyph waits for its error
 * (mcc_lexer_t.stray_constant). */
bool lex_extended_ident_char(mcc_lexer_t *lex, bool initial, uint32_t *point, size_t *length);

/* ============================================================
 * Token creation (lex_token.c)
 * ============================================================ */

mcc_token_t *lex_make_token(mcc_lexer_t *lex, mcc_token_type_t type);
/* The source text from `start` to the current position without its line
 * splices, in the context's arena (NULL when out of memory); `*length`
 * its byte count. */
char *lex_source_copy(mcc_lexer_t *lex, size_t start, size_t *length);
/* Gives `tok` the error at `at` (formatted) that the token carries to
 * phase 7 (mcc_token_diagnostic_t); NULL when out of memory, else the
 * diagnostic, whose notes the caller may set. */
mcc_token_diagnostic_t *lex_defer_error(mcc_lexer_t *lex, mcc_token_t *tok, mcc_location_t at, const char *fmt, ...);
/* With no token yet (`tok` NULL), lex_defer_error keeps the first error for
 * the token being scanned (mcc_lexer_t.pending): this gives it to `tok`,
 * unless it carries one of its own. */
void lex_attach_pending(mcc_lexer_t *lex, mcc_token_t *tok);

/* ============================================================
 * Comment processing (lex_comment.c)
 * ============================================================ */

typedef enum {
    LEX_COMMENT_NONE,       /* No comment found */
    LEX_COMMENT_LINE,       /* // comment processed */
    LEX_COMMENT_BLOCK       /* Block comment processed */
} lex_comment_result_t;

lex_comment_result_t lex_try_skip_comment(mcc_lexer_t *lex);

/* ============================================================
 * String and character literals (lex_string.c)
 * ============================================================ */

/* An escape sequence at the current backslash: its value, with
 * `*code_point` set when the value is a code point (a universal character
 * name, or an extended character after a backslash, which warns) and
 * `*numeric` when it is an octal or hexadecimal escape's (a value, not a
 * character: the execution character set keeps it); -1 after the error of
 * an invalid universal character name. */
int lex_escape_char(mcc_lexer_t *lex, bool *code_point, bool *numeric);
/* A character constant after its prefix: 0 (none), 'L', 'u', 'U' or '8'
 * (u8). */
mcc_token_t *lex_char_literal(mcc_lexer_t *lex, int prefix);
mcc_token_t *lex_string_literal(mcc_lexer_t *lex);

/* ============================================================
 * Number literals (lex_number.c)
 * ============================================================ */

mcc_token_t *lex_number(mcc_lexer_t *lex);

/* ============================================================
 * Identifiers and keywords (lex_ident.c)
 * ============================================================ */

mcc_token_type_t lex_lookup_keyword(mcc_lexer_t *lex, const char *name, size_t len, mcc_location_t at);
mcc_token_t *lex_identifier(mcc_lexer_t *lex);
/* An identifier's (or a preprocessing number's) text as it is built once it
 * holds an extended character, in the context's arena: extended characters
 * in UTF-8 however the source spells them. */
typedef struct {
    char *data;
    size_t length, capacity;
} lex_spelling_t;
void lex_spelling_append(mcc_lexer_t *lex, lex_spelling_t *spelling, const char *bytes, size_t count);
/* Appends the source text from `start` to the current position. */
void lex_spelling_append_source(mcc_lexer_t *lex, lex_spelling_t *spelling, size_t start);
/* Consumes the identifier character at the current position (`initial`: as
 * an identifier's first), with its diagnostics, appending it to `spelling`
 * (`*ucn` set when it is a universal character name); false, consuming
 * nothing, when none stands there. */
bool lex_take_ident_char(mcc_lexer_t *lex, bool initial, lex_spelling_t *spelling, bool *ucn);

/* ============================================================
 * Operators and punctuation (lex_operator.c)
 * ============================================================ */

/* A punctuator, or a TOK_OTHER of a stray character whose error waits for
 * phase 7. */
mcc_token_t *lex_operator(mcc_lexer_t *lex);

/* ============================================================
 * C Standard feature helpers
 * ============================================================ */

static inline bool lex_has_feature(mcc_lexer_t *lex, mcc_feature_id_t feat)
{
    return mcc_ctx_has_feature(lex->ctx, feat);
}

static inline bool lex_has_line_comments(mcc_lexer_t *lex)
{
    return lex_has_feature(lex, MCC_FEAT_LINE_COMMENT);
}

static inline bool lex_has_hex_floats(mcc_lexer_t *lex)
{
    return lex_has_feature(lex, MCC_FEAT_HEX_FLOAT);
}

static inline bool lex_has_universal_char(mcc_lexer_t *lex)
{
    return lex_has_feature(lex, MCC_FEAT_UNIVERSAL_CHAR);
}

static inline bool lex_has_digraphs(mcc_lexer_t *lex)
{
    /* Digraphs are available in C95 (Amendment 1) and later, and GNU modes */
    /* For now, enable if C99+ or GNU mode (check via line comments as proxy) */
    return lex_has_feature(lex, MCC_FEAT_LINE_COMMENT);
}

static inline bool lex_has_binary_literals(mcc_lexer_t *lex)
{
    return lex_has_feature(lex, MCC_FEAT_BINARY_LIT);
}

static inline bool lex_has_digit_separators(mcc_lexer_t *lex)
{
    return lex_has_feature(lex, MCC_FEAT_DIGIT_SEP);
}

static inline bool lex_has_u8_char_literals(mcc_lexer_t *lex)
{
    return lex_has_feature(lex, MCC_FEAT_UTF8_CHAR_LIT);
}

#endif /* MCC_LEX_INTERNAL_H */
