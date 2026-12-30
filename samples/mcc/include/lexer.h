/*
 * MCC - Micro C Compiler
 * Lexer interface
 */

#ifndef MCC_LEXER_H
#define MCC_LEXER_H

/* The largest line number (C11 6.10.4p3): `#line` takes none above it,
 * and the line count stays at it. */
#define MCC_LEXER_LINE_MAX 2147483647

/* Forward declaration */
typedef struct mcc_lexer mcc_lexer_t;

/* Lexer structure */
struct mcc_lexer {
    mcc_context_t *ctx;
    
    /* Input source */
    const char *source;         /* Source buffer */
    size_t source_len;          /* Source length */
    size_t pos;                 /* Current position */
    
    /* Location tracking */
    const char *filename;
    int line;
    int column;
    
    /* Current character */
    int current;
    
    /* Peek buffer (for lookahead) */
    mcc_token_t *peek_token;
    
    /* Token at beginning of line? */
    bool at_bol;
    
    /* Has whitespace before current token? */
    bool has_space;

    /* Continuation bytes still to come of the UTF-8 sequence (or the
     * ill-formed sequence lex_utf8_decode delimits) whose first byte counted
     * the column. */
    unsigned utf8_pending;

    /* The constant whose pp-number the character at `pos` (a homoglyph
     * the identifier rules would take into it) cuts short; NULL: none. */
    const char *stray_constant;

    /* In a skipped group (C11 6.10.1p6): the lexer reports nothing. */
    bool quiet;

    /* An error the lexer did not report because it was quiet. */
    bool quiet_error;

    /* Where every diagnostic goes when set (a text the preprocessor lexes
     * again, as a stringized argument's literal, whose characters have no
     * place of their own); NULL: at its character. */
    const mcc_location_t *pinned;

    /* Where the token being scanned starts. */
    size_t token_pos;

    /* The tokens that start before `quoted_until` stand in what a quotation
     * mark look-alike seems to open, whose error is `quoted_by`. */
    size_t quoted_until;
    const struct mcc_token_diagnostic *quoted_by;

    /* An error for the token being scanned, before it is made; NULL: none. */
    struct mcc_token_diagnostic *pending;
};

/* Lexer lifecycle */
mcc_lexer_t *mcc_lexer_create(mcc_context_t *ctx);
void mcc_lexer_destroy(mcc_lexer_t *lex);

/* Initialize with source */
void mcc_lexer_init_string(mcc_lexer_t *lex, const char *source, const char *filename);
void mcc_lexer_init_file(mcc_lexer_t *lex, const char *filename);

/* Token retrieval */
mcc_token_t *mcc_lexer_next(mcc_lexer_t *lex);
mcc_token_t *mcc_lexer_peek(mcc_lexer_t *lex);

/* Token matching */
bool mcc_lexer_match(mcc_lexer_t *lex, mcc_token_type_t type);
bool mcc_lexer_check(mcc_lexer_t *lex, mcc_token_type_t type);
mcc_token_t *mcc_lexer_expect(mcc_lexer_t *lex, mcc_token_type_t type, const char *msg);

/* Location */
mcc_location_t mcc_lexer_location(mcc_lexer_t *lex);

/* Reports the diagnostic a token carries (mcc_token_diagnostic_t); false
 * for a token with none. */
bool mcc_lexer_report_diagnostic(mcc_context_t *ctx, const mcc_token_t *tok);
/* A numeric constant's spelling without its digit separators (C23
 * 6.4.4), in the context's arena; the spelling itself when it holds none,
 * or when the copy cannot be made (after the arena's fatal out-of-memory
 * error, which ends the compilation). */
const char *mcc_lexer_without_digit_separators(mcc_context_t *ctx, const char *spelling);

/* Token allocation */
mcc_token_t *mcc_token_create(mcc_context_t *ctx);
/* A character constant's value (C11 6.4.4.4p10): a plain one is the int its
 * byte in `charset` makes as a char of the target's signedness ('\xff' is
 * -1 where char is signed); a prefixed one (L, u, U, u8) keeps its code.
 * #if evaluates them in the source's UTF-8 (6.10.1p4 leaves it to the
 * implementation). */
int mcc_char_constant_value(mcc_context_t *ctx, const mcc_token_t *tok, mcc_charset_t charset, bool char_is_unsigned);
mcc_token_t *mcc_token_copy(mcc_context_t *ctx, mcc_token_t *tok);
void mcc_token_list_free(mcc_token_t *list);

#endif /* MCC_LEXER_H */
