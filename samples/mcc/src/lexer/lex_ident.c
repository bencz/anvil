/*
 * MCC - Micro C Compiler
 * Lexer - Identifier and keyword processing with C standard checks
 */

#include "lex_internal.h"

/* Keyword table with C standard requirements */
static const lex_keyword_entry_t keywords[] = {
    /* ============================================================
     * C89 Keywords (always available)
     * ============================================================ */
    {"auto",     TOK_AUTO,     MCC_FEAT_COUNT},
    {"break",    TOK_BREAK,    MCC_FEAT_COUNT},
    {"case",     TOK_CASE,     MCC_FEAT_COUNT},
    {"char",     TOK_CHAR,     MCC_FEAT_COUNT},
    {"const",    TOK_CONST,    MCC_FEAT_COUNT},
    {"continue", TOK_CONTINUE, MCC_FEAT_COUNT},
    {"default",  TOK_DEFAULT,  MCC_FEAT_COUNT},
    {"do",       TOK_DO,       MCC_FEAT_COUNT},
    {"double",   TOK_DOUBLE,   MCC_FEAT_COUNT},
    {"else",     TOK_ELSE,     MCC_FEAT_COUNT},
    {"enum",     TOK_ENUM,     MCC_FEAT_COUNT},
    {"extern",   TOK_EXTERN,   MCC_FEAT_COUNT},
    {"float",    TOK_FLOAT,    MCC_FEAT_COUNT},
    {"for",      TOK_FOR,      MCC_FEAT_COUNT},
    {"goto",     TOK_GOTO,     MCC_FEAT_COUNT},
    {"if",       TOK_IF,       MCC_FEAT_COUNT},
    {"int",      TOK_INT,      MCC_FEAT_COUNT},
    {"long",     TOK_LONG,     MCC_FEAT_COUNT},
    {"register", TOK_REGISTER, MCC_FEAT_COUNT},
    {"return",   TOK_RETURN,   MCC_FEAT_COUNT},
    {"short",    TOK_SHORT,    MCC_FEAT_COUNT},
    {"signed",   TOK_SIGNED,   MCC_FEAT_COUNT},
    {"sizeof",   TOK_SIZEOF,   MCC_FEAT_COUNT},
    {"static",   TOK_STATIC,   MCC_FEAT_COUNT},
    {"struct",   TOK_STRUCT,   MCC_FEAT_COUNT},
    {"switch",   TOK_SWITCH,   MCC_FEAT_COUNT},
    {"typedef",  TOK_TYPEDEF,  MCC_FEAT_COUNT},
    {"union",    TOK_UNION,    MCC_FEAT_COUNT},
    {"unsigned", TOK_UNSIGNED, MCC_FEAT_COUNT},
    {"void",     TOK_VOID,     MCC_FEAT_COUNT},
    {"volatile", TOK_VOLATILE, MCC_FEAT_COUNT},
    {"while",    TOK_WHILE,    MCC_FEAT_COUNT},
    
    /* ============================================================
     * C99 Keywords
     * ============================================================ */
    {"inline",     TOK_INLINE,     MCC_FEAT_INLINE},
    {"restrict",   TOK_RESTRICT,   MCC_FEAT_RESTRICT},
    {"_Bool",      TOK__BOOL,      MCC_FEAT_BOOL},
    {"_Complex",   TOK__COMPLEX,   MCC_FEAT_COMPLEX},
    {"_Imaginary", TOK__IMAGINARY, MCC_FEAT_IMAGINARY},
    
    /* ============================================================
     * C11 Keywords
     * ============================================================ */
    {"_Alignas",       TOK__ALIGNAS,       MCC_FEAT_ALIGNAS},
    {"_Alignof",       TOK__ALIGNOF,       MCC_FEAT_ALIGNOF},
    {"_Atomic",        TOK__ATOMIC,        MCC_FEAT_ATOMIC},
    {"_Generic",       TOK__GENERIC,       MCC_FEAT_GENERIC},
    {"_Noreturn",      TOK__NORETURN,      MCC_FEAT_NORETURN},
    {"_Static_assert", TOK__STATIC_ASSERT, MCC_FEAT_STATIC_ASSERT},
    {"_Thread_local",  TOK__THREAD_LOCAL,  MCC_FEAT_THREAD_LOCAL},
    
    /* ============================================================
     * C23 Keywords
     * ============================================================ */
    {"true",          TOK_TRUE,          MCC_FEAT_TRUE_FALSE},
    {"false",         TOK_FALSE,         MCC_FEAT_TRUE_FALSE},
    {"nullptr",       TOK_NULLPTR,       MCC_FEAT_NULLPTR},
    {"constexpr",     TOK_CONSTEXPR,     MCC_FEAT_CONSTEXPR},
    {"typeof",        TOK_TYPEOF,        MCC_FEAT_TYPEOF},
    {"typeof_unqual", TOK_TYPEOF_UNQUAL, MCC_FEAT_TYPEOF_UNQUAL},
    /* GNU: __typeof__ is the same as typeof but available in all dialects
     * under the GNU extension guard. Map to the same TOK_TYPEOF the parser
     * already handles. */
    {"__typeof__",    TOK_TYPEOF,        MCC_FEAT_GNU_TYPEOF},
    {"__typeof",      TOK_TYPEOF,        MCC_FEAT_GNU_TYPEOF},
    {"__attribute__", TOK_ATTRIBUTE,     MCC_FEAT_GNU_ATTR},
    {"__attribute",   TOK_ATTRIBUTE,     MCC_FEAT_GNU_ATTR},
    {"__asm__",       TOK_ASM,           MCC_FEAT_GNU_ASM},
    {"__asm",         TOK_ASM,           MCC_FEAT_GNU_ASM},
    {"asm",           TOK_ASM,           MCC_FEAT_GNU_ASM},
    
    /* C23 keywords spelled without the underscore (C11 has them as macros
     * of <stdalign.h>, <assert.h> and <threads.h>) */
    {"alignas",       TOK_ALIGNAS,       MCC_FEAT_KEYWORD_SPELLINGS},
    {"alignof",       TOK_ALIGNOF,       MCC_FEAT_KEYWORD_SPELLINGS},
    {"bool",          TOK_BOOL,          MCC_FEAT_BOOL_KEYWORD},
    {"static_assert", TOK_STATIC_ASSERT, MCC_FEAT_KEYWORD_SPELLINGS},
    {"thread_local",  TOK_THREAD_LOCAL,  MCC_FEAT_KEYWORD_SPELLINGS},
    
    {NULL, 0, MCC_FEAT_COUNT}
};

mcc_token_type_t lex_lookup_keyword(mcc_lexer_t *lex, const char *name, size_t len, mcc_location_t at)
{
    for (int i = 0; keywords[i].name; i++) {
        if (strlen(keywords[i].name) == len &&
            strncmp(keywords[i].name, name, len) == 0) {
            
            /* Check if keyword requires a specific C standard feature */
            mcc_feature_id_t feat = keywords[i].required_feature;
            if (feat != MCC_FEAT_COUNT && !lex_has_feature(lex, feat)) {
                /* Keywords starting with underscore followed by uppercase are reserved
                 * in all C standards, so we should recognize them and let the parser
                 * give a proper error message about the required C standard */
                if (name[0] == '_' && len > 1 && isupper((unsigned char)name[1])) {
                    /* Reserved identifier - return as keyword so parser can give
                     * a clear error message about C standard requirements */
                    return keywords[i].type;
                }
                /* bool, true, false, alignas, alignof, static_assert and
                 * thread_local are macros of the standard headers before
                 * C23 (<stdbool.h>, <stdalign.h>, <assert.h>, <threads.h>):
                 * ordinary identifiers there. */
                if (feat == MCC_FEAT_BOOL_KEYWORD || feat == MCC_FEAT_TRUE_FALSE || feat == MCC_FEAT_KEYWORD_SPELLINGS)
                    return TOK_IDENT;
                /* The other keywords of a newer standard or of GNU C
                 * (inline, restrict, nullptr, typeof, asm, ...) warn. */
                const char *std_name = "C99";
                if (feat == MCC_FEAT_NULLPTR || feat == MCC_FEAT_CONSTEXPR || feat == MCC_FEAT_TYPEOF || feat == MCC_FEAT_TYPEOF_UNQUAL)
                    std_name = "C23";
                else if (feat == MCC_FEAT_GNU_ASM || feat == MCC_FEAT_GNU_TYPEOF || feat == MCC_FEAT_GNU_ATTR)
                    std_name = "GNU C";
                lex_warning_at(lex, at,
                               "'%s' is a keyword in %s; treating as identifier",
                               keywords[i].name, std_name);
                return TOK_IDENT;
            }
            
            return keywords[i].type;
        }
    }
    return TOK_IDENT;
}

void lex_spelling_append(mcc_lexer_t *lex, lex_spelling_t *spelling, const char *bytes, size_t count)
{
    if (spelling->length + count + 1 > spelling->capacity) {
        size_t capacity = spelling->capacity ? spelling->capacity * 2 : 64;
        while (capacity < spelling->length + count + 1)
            capacity *= 2;
        char *data = mcc_realloc(lex->ctx, spelling->data, spelling->capacity, capacity);
        if (!data)
            return;
        spelling->data = data;
        spelling->capacity = capacity;
    }
    memcpy(spelling->data + spelling->length, bytes, count);
    spelling->length += count;
    spelling->data[spelling->length] = '\0';
}

/* An extended character spelled as a universal character name: an error
 * when the identifier rules exclude it. */
static void lex_check_ucn_ident_char(mcc_lexer_t *lex, mcc_location_t at, uint32_t point, bool initial)
{
    lex_ident_rules_t rules = lex_ident_rules(lex);
    if (lex_unicode_ident_char(rules, point, initial))
        return;
    char what[LEX_DESCRIPTION_MAX];
    lex_describe_char(what, point);
    mcc_token_diagnostic_t *diagnostic;
    if (initial && lex_unicode_ident_char(rules, point, false))
        diagnostic = lex_defer_error(lex, NULL, at, "%s cannot start an identifier", what);
    else
        diagnostic = lex_defer_error(lex, NULL, at, "%s is not allowed in an identifier", what);
    if (!diagnostic)
        return;
    diagnostic->notes[0] = lex_later_standard_note(lex, point, initial);
    lex_add_homoglyph_note(lex, diagnostic, point);
}

/* C23 6.4.2.1p3: an identifier is in Normalization Form C (a semantic rule,
 * no diagnostic required: MCC warns). */
static void lex_check_nfc(mcc_lexer_t *lex, mcc_location_t at, const char *text, size_t length)
{
    uint32_t *points = malloc(length * sizeof(*points));
    if (!points)
        return;
    size_t count = 0;
    for (size_t i = 0; i < length;) {
        size_t bytes;
        lex_utf8_decode(text + i, length - i, &points[count++], &bytes);
        i += bytes;
    }
    if (!lex_unicode_is_nfc(points, count))
        lex_warning_at(lex, at, "identifier '%s' is not in Normalization Form C", text);
    free(points);
}

void lex_spelling_append_source(mcc_lexer_t *lex, lex_spelling_t *spelling, size_t start)
{
    size_t length;
    char *text = lex_source_copy(lex, start, &length);
    if (text)
        lex_spelling_append(lex, spelling, text, length);
}

bool lex_take_ident_char(mcc_lexer_t *lex, bool initial, lex_spelling_t *spelling, bool *ucn)
{
    mcc_location_t at = lex_here(lex);
    uint32_t point;
    size_t length;
    if (isalnum(lex->current) || lex->current == '_') {
        char c = (char)lex_advance(lex);
        lex_spelling_append(lex, spelling, &c, 1);
        return true;
    }
    if (lex_extended_ident_char(lex, initial, &point, &length)) {
        lex_spelling_append(lex, spelling, lex->source + lex->pos, length);
        lex_advance_bytes(lex, length);
        if (lex_homoglyph_misleads(lex_unicode_homoglyph(point))) {
            char what[LEX_DESCRIPTION_MAX];
            lex_describe_char(what, point);
            lex_warning_at(lex, at, "identifier contains %s", what);
            lex_note_homoglyph(lex, at, point);
        }
        return true;
    }
    if (!lex_ucn_follows(lex))
        return false;
    *ucn = true;
    lex_advance(lex);
    if (lex_read_ucn(lex, at, false, &point)) {
        char bytes[LEX_UTF8_MAX];
        lex_check_ucn_ident_char(lex, at, point, initial);
        lex_spelling_append(lex, spelling, bytes, lex_utf8_encode(point, bytes));
    }
    return true;
}

mcc_token_t *lex_identifier(mcc_lexer_t *lex)
{
    size_t start = lex->pos;
    mcc_location_t start_loc = lex_here(lex);
    lex_ident_rules_t rules = lex_ident_rules(lex);
    lex_spelling_t spelling = {NULL, 0, 0};
    bool extended = false;
    bool ucn = false;

    while (1) {
        bool initial = lex->pos == start;
        if (isalnum(lex->current) || lex->current == '_') {
            char c = (char)lex_advance(lex);
            if (extended)
                lex_spelling_append(lex, &spelling, &c, 1);
            continue;
        }
        uint32_t point;
        size_t length;
        if (!lex_extended_ident_char(lex, initial, &point, &length) && !lex_ucn_follows(lex))
            break;
        if (!extended)
            lex_spelling_append_source(lex, &spelling, start);
        extended = true;
        lex_take_ident_char(lex, initial, &spelling, &ucn);
    }

    size_t len = spelling.length;
    char *text = extended ? spelling.data : lex_source_copy(lex, start, &len);

    /* Check for string/char literal prefixes (C11/C23); the literal's
     * spelling holds its prefix. */
    if (!extended && (lex->current == '\'' || lex->current == '"')) {
        const char *prefix = text;
        bool is_char = (lex->current == '\'');
        mcc_token_t *tok = NULL;

        /* u8 prefix (C11 for strings, C23 for chars) */
        if (len == 2 && prefix[0] == 'u' && prefix[1] == '8') {
            if (is_char) {
                if (!lex_has_u8_char_literals(lex)) {
                    lex_warning_at(lex, start_loc, "u8 character literals are a C23 feature");
                }
                tok = lex_char_literal(lex, '8');
                tok->literal.char_val.prefixed = true;
            } else {
                /* u8 strings are C11 */
                tok = lex_string_literal(lex);
                tok->literal.string_val.utf8 = true;
            }
        }
        /* u, U, L prefixes (C11 for u/U, C89 for L) */
        if (len == 1 && (prefix[0] == 'u' || prefix[0] == 'U' || prefix[0] == 'L')) {
            if (is_char) {
                tok = lex_char_literal(lex, prefix[0]);
                tok->literal.char_val.prefixed = true;
            } else {
                tok = lex_string_literal(lex);
                tok->literal.string_val.wide = true;
            }
        }
        if (tok) {
            size_t raw_length;
            tok->location = start_loc;
            tok->raw_text = lex_source_copy(lex, start, &raw_length);
            return tok;
        }
    }

    if (extended && rules == LEX_IDENT_XID)
        lex_check_nfc(lex, start_loc, text, len);
    /* No keyword holds an extended character. */
    mcc_token_type_t type = extended ? TOK_IDENT : lex_lookup_keyword(lex, text, len, start_loc);

    mcc_token_t *tok = lex_make_token(lex, type);
    tok->location = start_loc;
    tok->text = text;
    tok->text_len = len;
    lex_attach_pending(lex, tok);
    /* Stringizing keeps a universal character name's spelling (C11
     * 6.10.3.2p2); the identifier is the character it names. */
    if (ucn) {
        size_t raw_length;
        tok->raw_text = lex_source_copy(lex, start, &raw_length);
    }

    return tok;
}
