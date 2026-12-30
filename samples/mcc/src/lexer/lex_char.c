/*
 * MCC - Micro C Compiler
 * Lexer - Character processing
 */

#include "lex_internal.h"

int lex_peek(mcc_lexer_t *lex)
{
    if (lex->pos >= lex->source_len) return '\0';
    return (unsigned char)lex->source[lex->pos];
}

int lex_peek_next(mcc_lexer_t *lex)
{
    return lex_peek_ahead(lex, 1);
}

size_t lex_splice_length(const mcc_lexer_t *lex, size_t at)
{
    if (at + 1 >= lex->source_len || lex->source[at] != '\\')
        return 0;
    if (lex->source[at + 1] == '\n')
        return 2;
    if (lex->source[at + 1] == '\r' && at + 2 < lex->source_len && lex->source[at + 2] == '\n')
        return 3;
    return 0;
}

void lex_skip_splices(mcc_lexer_t *lex)
{
    size_t length;
    while ((length = lex_splice_length(lex, lex->pos)) != 0) {
        lex->pos += length;
        lex_new_line(lex);
        lex->current = lex_peek(lex);
    }
}

int lex_peek_ahead(mcc_lexer_t *lex, size_t n)
{
    size_t i = lex->pos + 1;
    while (i < lex->source_len) {
        size_t splice = lex_splice_length(lex, i);
        if (splice)
            i += splice;
        else if (--n == 0)
            return (unsigned char)lex->source[i];
        else
            i++;
    }
    return '\0';
}

int lex_advance(mcc_lexer_t *lex)
{
    int c = lex->current;
    if (lex->pos < lex->source_len) {
        if (c < 0x80) {
            lex->column++;
        } else if (lex_utf8_continuation(c) && lex->utf8_pending) {
            lex->utf8_pending--;
        } else {
            uint32_t point;
            size_t length;
            lex_decode_current(lex, &point, &length);
            lex->utf8_pending = (unsigned)length - 1;
            lex->column++;
        }
        lex->pos++;
        if (c == '\n') {
            lex_new_line(lex);
            lex->at_bol = true;
        }
        lex->current = lex_peek(lex);
        /* A line splice continues the logical line (at_bol stays). */
        lex_skip_splices(lex);
    }
    return c;
}

void lex_advance_bytes(mcc_lexer_t *lex, size_t count)
{
    for (size_t i = 0; i < count; i++)
        lex_advance(lex);
}


void lex_skip_whitespace(mcc_lexer_t *lex)
{
    while (lex->current == ' ' || lex->current == '\t' ||
           lex->current == '\r' || lex->current == '\f' ||
           lex->current == '\v') {
        lex->has_space = true;
        lex_advance(lex);
    }
}

lex_utf8_status_t lex_decode_current(mcc_lexer_t *lex, uint32_t *point, size_t *length)
{
    size_t available = lex->pos < lex->source_len ? lex->source_len - lex->pos : 0;
    return lex_utf8_decode(lex->source + lex->pos, available, point, length);
}

lex_ident_rules_t lex_ident_rules(mcc_lexer_t *lex)
{
    if (lex_has_feature(lex, MCC_FEAT_IDENT_XID))
        return LEX_IDENT_XID;
    if (lex_has_feature(lex, MCC_FEAT_IDENT_C11))
        return LEX_IDENT_C11;
    if (lex_has_feature(lex, MCC_FEAT_IDENT_C99))
        return LEX_IDENT_C99;
    return LEX_IDENT_ASCII;
}

void lex_describe_char(char buffer[LEX_DESCRIPTION_MAX], uint32_t point)
{
    const lex_unicode_homoglyph_t *glyph = lex_unicode_homoglyph(point);
    if (point > 0x20 && point < 0x7F)
        snprintf(buffer, LEX_DESCRIPTION_MAX, "'%c' (U+%04X)", (char)point, (unsigned)point);
    else if (glyph)
        snprintf(buffer, LEX_DESCRIPTION_MAX, "U+%04X %s", (unsigned)point, lex_unicode_homoglyph_name(glyph));
    else
        snprintf(buffer, LEX_DESCRIPTION_MAX, "U+%04X", (unsigned)point);
}

const char *lex_later_standard_note(mcc_lexer_t *lex, uint32_t point, bool initial)
{
    static const struct {
        lex_ident_rules_t rules;
        const char *note;
    } later[] = {
        {LEX_IDENT_C99, "extended characters in identifiers are a C99 feature"},
        {LEX_IDENT_C11, "C11 identifiers take this character"},
        {LEX_IDENT_XID, "C23 identifiers take this character"},
    };
    lex_ident_rules_t rules = lex_ident_rules(lex);
    for (size_t i = 0; i < sizeof(later) / sizeof(later[0]); i++) {
        if (later[i].rules > rules && lex_unicode_ident_char(later[i].rules, point, initial))
            return later[i].note;
    }
    return NULL;
}

bool lex_homoglyph_misleads(const lex_unicode_homoglyph_t *glyph)
{
    if (!glyph)
        return false;
    if (glyph->kind != LEX_HOMOGLYPH_ASCII)
        return true;
    return strchr(lex_unicode_punctuation, glyph->ascii) != NULL;
}

bool lex_homoglyph_note(char buffer[LEX_DESCRIPTION_MAX], uint32_t point)
{
    const lex_unicode_homoglyph_t *glyph = lex_unicode_homoglyph(point);
    if (!glyph)
        return false;
    switch ((lex_homoglyph_kind_t)glyph->kind) {
    case LEX_HOMOGLYPH_ASCII:
        snprintf(buffer, LEX_DESCRIPTION_MAX, "U+%04X looks like '%c' (U+%04X)", (unsigned)point, glyph->ascii, glyph->ascii);
        break;
    case LEX_HOMOGLYPH_SPACE:
        snprintf(buffer, LEX_DESCRIPTION_MAX, "U+%04X looks like a space", (unsigned)point);
        break;
    case LEX_HOMOGLYPH_INVISIBLE:
        snprintf(buffer, LEX_DESCRIPTION_MAX, "U+%04X is invisible", (unsigned)point);
        break;
    }
    return true;
}

void lex_note_homoglyph(mcc_lexer_t *lex, mcc_location_t at, uint32_t point)
{
    char note[LEX_DESCRIPTION_MAX];
    if (lex_homoglyph_note(note, point))
        lex_note_at(lex, at, "%s", note);
}

void lex_add_homoglyph_note(mcc_lexer_t *lex, mcc_token_diagnostic_t *diagnostic, uint32_t point)
{
    char note[LEX_DESCRIPTION_MAX];
    if (diagnostic && lex_homoglyph_note(note, point))
        diagnostic->notes[diagnostic->notes[0] ? 1 : 0] = mcc_strdup(lex->ctx, note);
}

void lex_describe_ill_formed(char buffer[LEX_DESCRIPTION_MAX], lex_utf8_status_t status, const char *bytes, size_t length)
{
    char text[3 * LEX_UTF8_MAX + 1] = "";
    size_t used = 0;
    for (size_t i = 0; i < length && i < LEX_UTF8_MAX; i++)
        used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%02X", i ? " " : "", (unsigned)(unsigned char)bytes[i]);
    snprintf(buffer, LEX_DESCRIPTION_MAX, "%s (bytes %s)", lex_utf8_status_text(status), text);
}

void lex_new_line(mcc_lexer_t *lex)
{
    if (lex->line < MCC_LEXER_LINE_MAX)
        lex->line++;
    lex->column = 1;
}

bool lex_ucn_follows(mcc_lexer_t *lex)
{
    int next = lex_peek_next(lex);
    return lex->current == '\\' && (next == 'u' || next == 'U') && isxdigit(lex_peek_ahead(lex, 2)) && lex_has_universal_char(lex);
}

int lex_hex_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

bool lex_read_ucn(mcc_lexer_t *lex, mcc_location_t at, bool in_literal, uint32_t *point)
{
    int digits = lex->current == 'U' ? 8 : 4;
    lex_advance(lex);
    uint32_t value = 0;
    int read = 0;
    for (; read < digits && isxdigit(lex->current); read++) {
        value = value << 4 | (uint32_t)lex_hex_value(lex->current);
        lex_advance(lex);
    }
    *point = value;
    if (read < digits) {
        lex_error_at(lex, at, "incomplete universal character name (%d of its %d hexadecimal digits)", read, digits);
        return false;
    }
    if (value > LEX_UNICODE_MAX || (value >= 0xD800 && value <= 0xDFFF)) {
        lex_error_at(lex, at, "universal character name \\%c%0*X designates %s", digits == 8 ? 'U' : 'u', digits, (unsigned)value,
                     value > LEX_UNICODE_MAX ? "no code point (past U+10FFFF)" : "a surrogate");
        return false;
    }
    /* C11 6.4.3p2: nothing below U+00A0 but '$', '@' and '`'; C23 6.4.3p2
     * keeps the rule outside character constants and string literals,
     * where those three are basic characters too. */
    bool c23 = lex_ident_rules(lex) == LEX_IDENT_XID;
    bool exempt = value == '$' || value == '@' || value == '`';
    if (value < 0xA0 && !(c23 && in_literal) && !(exempt && !c23)) {
        char what[LEX_DESCRIPTION_MAX];
        lex_describe_char(what, value);
        lex_error_at(lex, at, "%s cannot be spelled as a universal character name%s", what, c23 ? " outside a literal" : "");
        return false;
    }
    return true;
}

bool lex_extended_ident_char(mcc_lexer_t *lex, bool initial, uint32_t *point, size_t *length)
{
    return lex->current >= 0x80 && !lex->stray_constant && lex_decode_current(lex, point, length) == LEX_UTF8_OK &&
           lex_unicode_ident_char(lex_ident_rules(lex), *point, initial);
}
