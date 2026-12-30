/*
 * MCC - Micro C Compiler
 * Lexer - String and character literal processing
 */

#include "lex_internal.h"
#include "charset.h"
#include "target.h"

int lex_escape_char(mcc_lexer_t *lex, bool *code_point, bool *numeric)
{
    mcc_location_t at = lex_here(lex);
    *code_point = false;
    *numeric = false;
    lex_advance(lex); /* Skip backslash */
    int c = lex->current;
    uint32_t point;
    if ((c == 'u' || c == 'U') && lex_has_universal_char(lex)) {
        *code_point = true;
        return lex_read_ucn(lex, at, true, &point) ? (int)point : -1;
    }
    size_t length;
    if (c >= 0x80 && lex_decode_current(lex, &point, &length) == LEX_UTF8_OK) {
        char what[LEX_DESCRIPTION_MAX];
        lex_describe_char(what, point);
        lex_warning_at(lex, at, "Unknown escape sequence: a backslash before %s", what);
        lex_advance_bytes(lex, length);
        *code_point = true;
        return (int)point;
    }
    lex_advance(lex);
    *numeric = (c >= '0' && c <= '7') || c == 'x';

    switch (c) {
        case 'a':  return '\a';
        case 'b':  return '\b';
        case 'f':  return '\f';
        case 'n':  return '\n';
        case 'r':  return '\r';
        case 't':  return '\t';
        case 'v':  return '\v';
        case '\\': return '\\';
        case '\'': return '\'';
        case '"':  return '"';
        case '?':  return '?';
        case '0': case '1': case '2': case '3':
        case '4': case '5': case '6': case '7': {
            /* Octal escape */
            int val = c - '0';
            for (int i = 0; i < 2 && lex->current >= '0' && lex->current <= '7'; i++) {
                val = val * 8 + (lex->current - '0');
                lex_advance(lex);
            }
            return val;
        }
        case 'x': {
            /* Hex escape */
            int val = 0;
            while (isxdigit(lex->current)) {
                val = val * 16 + lex_hex_value(lex->current);
                lex_advance(lex);
            }
            return val;
        }
        case 'u':
        case 'U':
            lex_warning_at(lex, at, "\\%c escape sequence requires C99 or later", c);
            return c;
        default:
            if (c > 0x20 && c < 0x7F)
                lex_warning_at(lex, at, "Unknown escape sequence '\\%c'", c);
            else
                lex_warning_at(lex, at, "Unknown escape sequence: a backslash before the byte %02X", (unsigned)c);
            return c;
    }
}

int mcc_char_constant_value(mcc_context_t *ctx, const mcc_token_t *tok, mcc_charset_t charset, bool char_is_unsigned)
{
    int code = tok->literal.char_val.value;
    if (tok->literal.char_val.prefixed)
        return code;
    /* As in a string literal: such a byte stays where the execution set is
     * the source's UTF-8, and has no character to convert elsewhere. */
    bool invalid = tok->literal.char_val.invalid;
    if (invalid && !mcc_charset_is_utf8(charset))
        mcc_error_at(ctx, tok->location, "a character constant holds bytes that are no UTF-8 character");
    code = mcc_charset_char(ctx, charset, code, tok->literal.char_val.numeric || invalid, tok->location);
    return char_is_unsigned ? (int)(unsigned char)code : (int)(signed char)code;
}

/* A character of U+0080 or above in a literal, consumed (`*length` its
 * bytes): true with its code point, or false after the warning naming the
 * bytes of an ill-formed sequence (kept as they are: `*point` is their
 * first byte). */
static bool lex_literal_extended_char(mcc_lexer_t *lex, uint32_t *point, size_t *length)
{
    mcc_location_t at = lex_here(lex);
    lex_utf8_status_t status = lex_decode_current(lex, point, length);
    if (status != LEX_UTF8_OK) {
        char what[LEX_DESCRIPTION_MAX];
        lex_describe_ill_formed(what, status, lex->source + lex->pos, *length);
        lex_warning_at(lex, at, "invalid UTF-8 in a literal: %s", what);
        *point = (unsigned char)lex->source[lex->pos];
    }
    lex_advance_bytes(lex, *length);
    return status == LEX_UTF8_OK;
}

/* The largest code point a character constant with `prefix` holds as one
 * code unit (C23 6.4.4.5): a u8 one, and a plain one where the execution
 * character set is UTF-8, one UTF-8 byte below U+0080, a u one a UTF-16
 * unit.  A plain one in another set is its character's code there, which
 * the conversion checks (mcc_charset_char). */
static uint32_t lex_char_constant_limit(const mcc_lexer_t *lex, int prefix)
{
    if (prefix == 0 && !mcc_charset_is_utf8(mcc_exec_charset(lex->ctx)))
        return LEX_UNICODE_MAX;
    if (prefix == 0 || prefix == '8')
        return 0x7F;
    if (prefix == 'u')
        return 0xFFFF;
    return LEX_UNICODE_MAX;
}

mcc_token_t *lex_char_literal(mcc_lexer_t *lex, int prefix)
{
    int start_col = lex->column;
    size_t start_pos = lex->pos; /* Position of opening quote */

    lex_advance(lex); /* Skip opening quote */

    mcc_location_t at = lex_here(lex);
    int value;
    uint32_t point = 0;
    bool code_point = false;
    bool numeric = false;
    bool invalid = false;
    if (lex->current == '\\') {
        value = lex_escape_char(lex, &code_point, &numeric);
        if (value < 0) {
            value = 0;
            code_point = false;
        }
        point = (uint32_t)value;
    } else if (lex->current >= 0x80) {
        size_t length;
        code_point = lex_literal_extended_char(lex, &point, &length);
        invalid = !code_point;
        value = (int)point;
    } else {
        value = lex->current;
        lex_advance(lex);
    }
    if (code_point && point > lex_char_constant_limit(lex, prefix)) {
        char what[LEX_DESCRIPTION_MAX];
        lex_describe_char(what, point);
        lex_error_at(lex, at, "%s does not fit in one code unit of a %s character constant", what,
                     prefix == 0 ? "plain" : prefix == '8' ? "u8" : "u");
    }

    if (lex->current != '\'') {
        lex_error_at(lex, lex_here(lex), "Unterminated character literal");
    } else {
        lex_advance(lex);
    }

    mcc_token_t *tok = lex_make_token(lex, TOK_CHAR_LIT);
    tok->location.column = start_col;
    tok->literal.char_val.value = value;
    tok->literal.char_val.numeric = numeric;
    tok->literal.char_val.invalid = invalid;

    /* Store raw text with quotes for preprocessor output */
    size_t raw_len;
    tok->raw_text = lex_source_copy(lex, start_pos, &raw_len);

    return tok;
}

mcc_token_t *lex_string_literal(mcc_lexer_t *lex)
{
    int start_col = lex->column;
    size_t start_pos = lex->pos; /* Position of opening quote */

    lex_advance(lex); /* Skip opening quote */

    /* The value grows past the first buffer into the arena, where it stays:
     * a literal, a stringized macro argument's among them, has no length
     * limit. */
    char first[LEX_STRING_BUFFER_LEN];
    char *buf = first;
    size_t capacity = sizeof first;
    size_t len = 0;
    /* One flag per byte of the value, from the first octal or hexadecimal
     * escape on: its byte stays as written in the execution character set. */
    unsigned char *numeric = NULL;

    while (lex->current && lex->current != '"' && lex->current != '\n') {
        char bytes[LEX_UTF8_MAX];
        size_t count = 1;
        bool escape_numeric = false;
        if (lex->current == '\\') {
            bool code_point;
            int c = lex_escape_char(lex, &code_point, &escape_numeric);
            if (c < 0)
                count = 0;
            else if (code_point)
                count = lex_utf8_encode((uint32_t)c, bytes);
            else
                bytes[0] = (char)c;
        } else if (lex->current >= 0x80) {
            size_t source_pos = lex->pos;
            uint32_t point;
            lex_literal_extended_char(lex, &point, &count);
            memcpy(bytes, lex->source + source_pos, count);
        } else {
            bytes[0] = (char)lex_advance(lex);
        }
        if (len + count >= capacity) {
            char *larger = mcc_alloc(lex->ctx, capacity * 2);
            unsigned char *flags = numeric ? mcc_alloc(lex->ctx, capacity * 2) : NULL;
            if (larger && (!numeric || flags)) {
                memcpy(larger, buf, len);
                buf = larger;
                if (numeric) {
                    memcpy(flags, numeric, len);
                    numeric = flags;
                }
                capacity *= 2;
            }
        }
        if (escape_numeric && !numeric) {
            numeric = mcc_alloc(lex->ctx, capacity);
            if (numeric)
                memset(numeric, 0, capacity);
        }
        if (len + count < capacity) {
            memcpy(buf + len, bytes, count);
            if (numeric)
                memset(numeric + len, escape_numeric, count);
            len += count;
        }
    }
    buf[len] = '\0';

    if (lex->current != '"') {
        lex_error_at(lex, lex_here(lex), "Unterminated string literal");
    } else {
        lex_advance(lex);
    }

    mcc_token_t *tok = lex_make_token(lex, TOK_STRING_LIT);
    tok->location.column = start_col;
    char *value = buf;
    if (buf == first) {
        value = mcc_alloc(lex->ctx, len + 1);
        if (value)
            memcpy(value, buf, len + 1);
    }
    tok->literal.string_val.value = value;
    tok->literal.string_val.length = len;
    tok->literal.string_val.numeric = numeric;
    tok->text = tok->literal.string_val.value;
    tok->text_len = len;

    /* Store raw text with quotes for preprocessor output */
    size_t raw_len;
    tok->raw_text = lex_source_copy(lex, start_pos, &raw_len);

    return tok;
}
