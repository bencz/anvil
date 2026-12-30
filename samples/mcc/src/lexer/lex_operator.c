/*
 * MCC - Micro C Compiler
 * Lexer - Operator and punctuation processing
 */

#include "lex_internal.h"

/* A digraph (C11 6.4.6p3): its punctuator's token, keeping its own
 * spelling for stringizing, -E and a macro redefinition. */
static mcc_token_t *lex_digraph(mcc_lexer_t *lex, mcc_token_type_t type)
{
    mcc_token_t *tok = lex_make_token(lex, type);
    if (tok) {
        size_t length;
        tok->raw_text = lex_source_copy(lex, lex->token_pos, &length);
    }
    return tok;
}

/* The punctuator `c`, consumed, starting at `at`; a TOK_OTHER with its
 * error for an ASCII character that starts none. */
static mcc_token_t *lex_punctuator(mcc_lexer_t *lex, int c, mcc_location_t at)
{
    int start_col = at.column;
    mcc_token_t *tok;
    
    switch (c) {
        case '+':
            if (lex->current == '+') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_INC);
            } else if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_PLUS_ASSIGN);
            } else {
                tok = lex_make_token(lex, TOK_PLUS);
            }
            break;
            
        case '-':
            if (lex->current == '-') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_DEC);
            } else if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_MINUS_ASSIGN);
            } else if (lex->current == '>') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_ARROW);
            } else {
                tok = lex_make_token(lex, TOK_MINUS);
            }
            break;
            
        case '*':
            if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_STAR_ASSIGN);
            } else {
                tok = lex_make_token(lex, TOK_STAR);
            }
            break;
            
        case '/':
            if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_SLASH_ASSIGN);
            } else {
                tok = lex_make_token(lex, TOK_SLASH);
            }
            break;
            
        case '%':
            if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_PERCENT_ASSIGN);
            } else if (lex->current == ':') {
                /* Digraph %: for # (C95/C99) */
                if (lex_has_digraphs(lex)) {
                    lex_advance(lex);
                    if (lex->current == '%' && lex_peek_next(lex) == ':') {
                        /* %:%: is ## */
                        lex_advance(lex);
                        lex_advance(lex);
                        tok = lex_digraph(lex, TOK_HASH_HASH);
                    } else {
                        tok = lex_digraph(lex, TOK_HASH);
                    }
                } else {
                    tok = lex_make_token(lex, TOK_PERCENT);
                }
            } else if (lex->current == '>') {
                /* Digraph %> for } (C95/C99) */
                if (lex_has_digraphs(lex)) {
                    lex_advance(lex);
                    tok = lex_digraph(lex, TOK_RBRACE);
                } else {
                    tok = lex_make_token(lex, TOK_PERCENT);
                }
            } else {
                tok = lex_make_token(lex, TOK_PERCENT);
            }
            break;
            
        case '=':
            if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_EQ);
            } else {
                tok = lex_make_token(lex, TOK_ASSIGN);
            }
            break;
            
        case '!':
            if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_NE);
            } else {
                tok = lex_make_token(lex, TOK_NOT);
            }
            break;
            
        case '<':
            if (lex->current == '<') {
                lex_advance(lex);
                if (lex->current == '=') {
                    lex_advance(lex);
                    tok = lex_make_token(lex, TOK_LSHIFT_ASSIGN);
                } else {
                    tok = lex_make_token(lex, TOK_LSHIFT);
                }
            } else if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_LE);
            } else if (lex->current == ':') {
                /* Digraph <: for [ (C95/C99) */
                if (lex_has_digraphs(lex)) {
                    lex_advance(lex);
                    tok = lex_digraph(lex, TOK_LBRACKET);
                } else {
                    tok = lex_make_token(lex, TOK_LT);
                }
            } else if (lex->current == '%') {
                /* Digraph <% for { (C95/C99) */
                if (lex_has_digraphs(lex)) {
                    lex_advance(lex);
                    tok = lex_digraph(lex, TOK_LBRACE);
                } else {
                    tok = lex_make_token(lex, TOK_LT);
                }
            } else {
                tok = lex_make_token(lex, TOK_LT);
            }
            break;
            
        case '>':
            if (lex->current == '>') {
                lex_advance(lex);
                if (lex->current == '=') {
                    lex_advance(lex);
                    tok = lex_make_token(lex, TOK_RSHIFT_ASSIGN);
                } else {
                    tok = lex_make_token(lex, TOK_RSHIFT);
                }
            } else if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_GE);
            } else {
                tok = lex_make_token(lex, TOK_GT);
            }
            break;
            
        case '&':
            if (lex->current == '&') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_AND);
            } else if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_AMP_ASSIGN);
            } else {
                tok = lex_make_token(lex, TOK_AMP);
            }
            break;
            
        case '|':
            if (lex->current == '|') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_OR);
            } else if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_PIPE_ASSIGN);
            } else {
                tok = lex_make_token(lex, TOK_PIPE);
            }
            break;
            
        case '^':
            if (lex->current == '=') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_CARET_ASSIGN);
            } else {
                tok = lex_make_token(lex, TOK_CARET);
            }
            break;
            
        case '~':
            tok = lex_make_token(lex, TOK_TILDE);
            break;
            
        case '?':
            tok = lex_make_token(lex, TOK_QUESTION);
            break;
            
        case ':':
            if (lex->current == '>') {
                /* Digraph :> for ] (C95/C99) */
                if (lex_has_digraphs(lex)) {
                    lex_advance(lex);
                    tok = lex_digraph(lex, TOK_RBRACKET);
                } else {
                    tok = lex_make_token(lex, TOK_COLON);
                }
            } else {
                tok = lex_make_token(lex, TOK_COLON);
            }
            break;
            
        case ';':
            tok = lex_make_token(lex, TOK_SEMICOLON);
            break;
            
        case ',':
            tok = lex_make_token(lex, TOK_COMMA);
            break;
            
        case '(':
            tok = lex_make_token(lex, TOK_LPAREN);
            break;
            
        case ')':
            tok = lex_make_token(lex, TOK_RPAREN);
            break;
            
        case '[':
            if (lex->current == '[') {
                /* C23: [[ attribute syntax; two consecutive left brackets
                 * appear nowhere else (C23 6.7.12.1p2). */
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_LBRACKET2);
            } else {
                tok = lex_make_token(lex, TOK_LBRACKET);
            }
            break;
            
        case ']':
            /* Always one token: `]]` also closes nested subscripts
             * (t[s[0]]); an attribute ends with two (C23 6.7.12.1). */
            tok = lex_make_token(lex, TOK_RBRACKET);
            break;
            
        case '{':
            tok = lex_make_token(lex, TOK_LBRACE);
            break;
            
        case '}':
            tok = lex_make_token(lex, TOK_RBRACE);
            break;
            
        case '#':
            if (lex->current == '#') {
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_HASH_HASH);
            } else {
                tok = lex_make_token(lex, TOK_HASH);
            }
            break;
            
        case '.':
            if (lex->current == '.' && lex_peek_next(lex) == '.') {
                lex_advance(lex);
                lex_advance(lex);
                tok = lex_make_token(lex, TOK_ELLIPSIS);
            } else {
                tok = lex_make_token(lex, TOK_DOT);
            }
            break;
            
        default: {
            tok = lex_make_token(lex, TOK_OTHER);
            tok->location = at;
            char what[LEX_DESCRIPTION_MAX];
            lex_describe_char(what, (uint32_t)c);
            mcc_token_diagnostic_t *diagnostic = lex_defer_error(lex, tok, at, "unexpected character %s", what);
            bool ucn = (lex->current == 'u' || lex->current == 'U') && isxdigit(lex_peek_next(lex));
            if (diagnostic && c == '\\' && ucn && !lex_has_universal_char(lex))
                diagnostic->notes[0] = "universal character names are a C99 feature";
            tok->text = mcc_strdup(lex->ctx, (char[]){(char)c, '\0'});
            tok->text_len = 1;
            return tok;
        }
    }

    tok->location.column = start_col;
    return tok;
}

/* After a homoglyph of `quote` whose error is `opening`: the tokens up to
 * a homoglyph of `quote` that closes it on the same line stand in the
 * literal it seems to open, so that their errors give way to its
 * (mcc_lexer_t.quoted_until).  The tokens stay the standard's; a text
 * where an ASCII quote, a backslash or a comment would make tokens of
 * their own (with errors of their own) is no such literal. */
static void lex_mark_homoglyph_quoted(mcc_lexer_t *lex, int quote, const mcc_token_diagnostic_t *opening)
{
    size_t end = lex->pos;
    while (end < lex->source_len) {
        char c = lex->source[end];
        bool comment = c == '/' && end + 1 < lex->source_len && (lex->source[end + 1] == '*' || lex->source[end + 1] == '/');
        if (c == '\n' || c == '"' || c == '\'' || c == '\\' || comment)
            return;
        uint32_t point;
        size_t length;
        bool decoded = lex_utf8_decode(lex->source + end, lex->source_len - end, &point, &length) == LEX_UTF8_OK;
        const lex_unicode_homoglyph_t *glyph = decoded && point >= 0x80 ? lex_unicode_homoglyph(point) : NULL;
        end += length;
        if (glyph && glyph->kind == LEX_HOMOGLYPH_ASCII && glyph->ascii == quote) {
            lex->quoted_until = end;
            lex->quoted_by = opening;
            return;
        }
    }
}

/* Whether the token being scanned directly follows (past line splices) an
 * identifier's or a number's character, which a later standard's
 * identifier could continue. */
static bool lex_follows_ident_char(mcc_lexer_t *lex)
{
    size_t end = lex->token_pos;
    while (1) {
        if (end >= 2 && lex_splice_length(lex, end - 2) == 2)
            end -= 2;
        else if (end >= 3 && lex_splice_length(lex, end - 3) == 3)
            end -= 3;
        else
            break;
    }
    if (end == 0)
        return false;
    size_t begin = end - 1;
    while (begin > 0 && end - begin < LEX_UTF8_MAX && lex_utf8_continuation((unsigned char)lex->source[begin]))
        begin--;
    uint32_t point;
    size_t length;
    if (lex_utf8_decode(lex->source + begin, end - begin, &point, &length) != LEX_UTF8_OK || begin + length != end)
        return false;
    if (point < 0x80)
        return isalnum((int)point) || point == '_';
    return lex_unicode_ident_char(lex_ident_rules(lex), point, false);
}

/* A character of U+0080 or above where a token starts that no identifier
 * takes, or an ill-formed UTF-8 sequence: a TOK_OTHER with its error.  A
 * homoglyph of a quote marks the literal it seems to open. */
static mcc_token_t *lex_extended_char(mcc_lexer_t *lex)
{
    mcc_location_t at = lex_here(lex);
    size_t begin = lex->pos;
    uint32_t point;
    size_t length;
    lex_utf8_status_t status = lex_decode_current(lex, &point, &length);
    char what[LEX_DESCRIPTION_MAX];
    mcc_token_t *tok = lex_make_token(lex, TOK_OTHER);
    if (!tok) {
        lex_advance_bytes(lex, length);
        return NULL;
    }
    if (status != LEX_UTF8_OK) {
        lex_describe_ill_formed(what, status, lex->source + lex->pos, length);
        lex_defer_error(lex, tok, at, "invalid UTF-8: %s", what);
        lex_advance_bytes(lex, length);
        tok->text = lex_source_copy(lex, begin, &tok->text_len);
        return tok;
    }
    lex_describe_char(what, point);
    lex_ident_rules_t rules = lex_ident_rules(lex);
    const lex_unicode_homoglyph_t *glyph = lex_unicode_homoglyph(point);
    mcc_token_diagnostic_t *diagnostic;
    if (lex->stray_constant) {
        diagnostic = lex_defer_error(lex, tok, at, "unexpected character %s after the constant '%s'", what, lex->stray_constant);
    } else if (rules != LEX_IDENT_ASCII && lex_unicode_ident_char(rules, point, false)) {
        diagnostic = lex_defer_error(lex, tok, at, "%s cannot start an identifier", what);
    } else {
        diagnostic = lex_defer_error(lex, tok, at, "unexpected character %s", what);
        if (diagnostic && !lex_homoglyph_misleads(glyph))
            diagnostic->notes[0] = lex_later_standard_note(lex, point, !lex_follows_ident_char(lex));
    }
    lex->stray_constant = NULL;
    lex_add_homoglyph_note(lex, diagnostic, point);
    lex_advance_bytes(lex, length);
    bool quoted = lex->token_pos < lex->quoted_until;
    if (!quoted && diagnostic && glyph && glyph->kind == LEX_HOMOGLYPH_ASCII && (glyph->ascii == '"' || glyph->ascii == '\''))
        lex_mark_homoglyph_quoted(lex, glyph->ascii, diagnostic);
    tok->text = lex_source_copy(lex, begin, &tok->text_len);
    return tok;
}

mcc_token_t *lex_operator(mcc_lexer_t *lex)
{
    if (lex->current >= 0x80)
        return lex_extended_char(lex);
    mcc_location_t at = lex_here(lex);
    int c = lex_advance(lex);
    return lex_punctuator(lex, c, at);
}
