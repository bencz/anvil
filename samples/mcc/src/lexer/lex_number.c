/*
 * MCC - Micro C Compiler
 * Lexer - Number literal processing with C standard checks
 */

#include "lex_internal.h"

/* The rest of a preprocessing number past the constant MCC read
 * (C11 6.4.8: digits, identifier characters, periods, a sign after `e`,
 * `E`, `p` or `P`, and in C23 a digit separator before a digit or a
 * nondigit), which no constant then matches: consumed into the
 * number's text (`spelling`, which the constant's text starts; `*ucn` set
 * when a universal character name is among it), which carries the error
 * to phase 7 (none when it is stringized, pasted into a valid token or
 * skipped).  A homoglyph of punctuation ends the number instead; right
 * after the constant, its own token takes the error
 * (mcc_lexer_t.stray_constant): it reads as the mistake it is.  Whether a
 * rest was consumed. */
static bool lex_pp_number_rest(mcc_lexer_t *lex, const char *constant, size_t start, lex_spelling_t *spelling, bool *ucn)
{
    bool consumed = false;
    size_t constant_len = strlen(constant);
    int previous = constant_len ? (unsigned char)constant[constant_len - 1] : 0;
    while (1) {
        int c = lex->current;
        bool exponent = previous == 'e' || previous == 'E' || ((previous == 'p' || previous == 'P') && lex_has_hex_floats(lex));
        int next = lex_peek_next(lex);
        /* C23 6.4.8: ' digit and ' nondigit. */
        bool separator = c == '\'' && lex_has_digit_separators(lex) && (isalnum(next) || next == '_');
        bool single = c == '.' || ((c == '+' || c == '-') && exponent) || separator;
        uint32_t point;
        size_t bytes;
        bool escaped = !single && lex_ucn_follows(lex);
        bool extended = !single && !escaped && lex_extended_ident_char(lex, false, &point, &bytes);
        if (!single && !escaped && !extended && !isalnum(c) && c != '_')
            break;
        if (extended && lex_homoglyph_misleads(lex_unicode_homoglyph(point))) {
            if (!consumed)
                lex->stray_constant = constant;
            break;
        }
        if (!consumed)
            lex_spelling_append_source(lex, spelling, start);
        consumed = true;
        if (single) {
            char taken = (char)lex_advance(lex);
            lex_spelling_append(lex, spelling, &taken, 1);
        } else {
            lex_take_ident_char(lex, false, spelling, ucn);
        }
        previous = extended || escaped ? 0 : c;
    }
    return consumed;
}

/* The digits of a constant of `base`; an octal one reads decimal digits,
 * which make a decimal floating constant (`09.5`). */
static bool lex_digit_of(int c, int base)
{
    if (base == 16)
        return isxdigit(c);
    if (base == 2)
        return c == '0' || c == '1';
    return isdigit(c);
}

/* Reads a digit sequence of `base` (`after_digit`: a digit of it was read
 * already), with its C23 digit separators (6.4.4.1, 6.4.4.2: one between
 * two digits; a warning before C23); how many digits it read. */
static size_t lex_digit_sequence(mcc_lexer_t *lex, int base, bool after_digit)
{
    size_t count = 0;
    while (1) {
        if (lex_digit_of(lex->current, base)) {
            lex_advance(lex);
            count++;
        } else if ((count || after_digit) && lex->current == '\'' && lex_digit_of(lex_peek_next(lex), base)) {
            if (!lex_has_digit_separators(lex))
                lex_warning_at(lex, lex_here(lex), "digit separators are a C23 feature");
            lex_advance(lex);
        } else {
            return count;
        }
    }
}

/* Whether the exponent part at the current `e` or `p` has its digits
 * (C11 6.4.4.2: a sign, then a digit sequence); otherwise the letter is a
 * suffix. */
static bool lex_exponent_follows(mcc_lexer_t *lex)
{
    int next = lex_peek_next(lex);
    if (next == '+' || next == '-')
        return isdigit(lex_peek_ahead(lex, 2));
    return isdigit(next);
}

/* Whether the exponent of a base-`base` floating constant starts at the
 * current character: `e` or `E` in base 10, `p` or `P` in base 16 (C11
 * 6.4.4.2), its digits after it.  No other base has one. */
static bool lex_exponent_at(mcc_lexer_t *lex, int base)
{
    int marker = tolower(lex->current);
    bool starts = (base == 10 && marker == 'e') || (base == 16 && marker == 'p');
    return starts && lex_exponent_follows(lex);
}

const char *mcc_lexer_without_digit_separators(mcc_context_t *ctx, const char *spelling)
{
    if (!strchr(spelling, '\''))
        return spelling;
    char *digits = mcc_strdup(ctx, spelling);
    if (!digits)
        return spelling;
    size_t kept = 0;
    for (size_t i = 0; digits[i]; i++) {
        if (digits[i] != '\'')
            digits[kept++] = digits[i];
    }
    digits[kept] = '\0';
    return digits;
}

mcc_token_t *lex_number(mcc_lexer_t *lex)
{
    size_t start = lex->pos;
    int start_col = lex->column;
    mcc_location_t start_loc = lex_here(lex);
    bool is_float = false;
    int base = 10;
    
    /* Check for hex/octal/binary prefix */
    bool leading_zero = false;
    if (lex->current == '0') {
        lex_advance(lex);
        leading_zero = true;
        if (lex->current == 'x' || lex->current == 'X') {
            base = 16;
            leading_zero = false;
            lex_advance(lex);
        } else if (lex->current == 'b' || lex->current == 'B') {
            /* Binary literals (C23 or GNU extension) */
            if (!lex_has_binary_literals(lex))
                lex_warning_at(lex, start_loc, "Binary literals are a C23 feature");
            base = 2;
            leading_zero = false;
            lex_advance(lex);
        } else if (isdigit(lex->current) || (lex->current == '\'' && isdigit(lex_peek_next(lex)))) {
            base = 8;
        }
    }

    size_t digit_count = lex_digit_sequence(lex, base, leading_zero);

    /* A leading 0 then a period or an exponent is a decimal floating
     * constant (C11 6.4.4.2: 01.5, 09e1), not an octal one. */
    if (base == 8 && (lex->current == '.' || lex_exponent_at(lex, 10)))
        base = 10;

    if (lex->current == '.' && (base == 10 || base == 16)) {
        is_float = true;
        lex_advance(lex);
        digit_count += lex_digit_sequence(lex, base, false);
    }

    /* A hexadecimal exponent needs a digit before it (0xp1 is the constant
     * 0x and a suffix). */
    if ((base != 16 || digit_count) && lex_exponent_at(lex, base)) {
        is_float = true;
        lex_advance(lex);
        if (lex->current == '+' || lex->current == '-')
            lex_advance(lex);
        lex_digit_sequence(lex, 10, false);
    }
    bool is_hex_float = is_float && base == 16;
    if (is_hex_float && !lex_has_hex_floats(lex))
        lex_warning_at(lex, start_loc, "Hexadecimal floating constants require C99 or later");

    /* Read suffix */
    mcc_int_suffix_t int_suffix = INT_SUFFIX_NONE;
    mcc_float_suffix_t float_suffix = FLOAT_SUFFIX_NONE;
    
    if (is_float) {
        if (lex->current == 'f' || lex->current == 'F') {
            float_suffix = FLOAT_SUFFIX_F;
            lex_advance(lex);
        } else if (lex->current == 'l' || lex->current == 'L') {
            float_suffix = FLOAT_SUFFIX_L;
            lex_advance(lex);
        }
    } else {
        bool has_u = false, has_l = false, has_ll = false;
        while (1) {
            if ((lex->current == 'u' || lex->current == 'U') && !has_u) {
                has_u = true;
                lex_advance(lex);
            } else if ((lex->current == 'l' || lex->current == 'L') && !has_ll) {
                if (has_l) {
                    has_ll = true;
                    has_l = false;
                } else {
                    has_l = true;
                }
                lex_advance(lex);
            } else {
                break;
            }
        }
        if (has_u && has_ll) int_suffix = INT_SUFFIX_ULL;
        else if (has_ll) int_suffix = INT_SUFFIX_LL;
        else if (has_u && has_l) int_suffix = INT_SUFFIX_UL;
        else if (has_l) int_suffix = INT_SUFFIX_L;
        else if (has_u) int_suffix = INT_SUFFIX_U;
    }

    size_t constant_len;
    char *constant = lex_source_copy(lex, start, &constant_len);
    mcc_location_t suffix_at = lex_here(lex);
    lex_spelling_t spelling = {NULL, 0, 0};
    bool ucn = false;
    bool invalid = lex_pp_number_rest(lex, constant, start, &spelling, &ucn);

    mcc_token_t *tok = lex_make_token(lex, is_float ? TOK_FLOAT_LIT : TOK_INT_LIT);
    tok->location.column = start_col;
    tok->text = invalid ? spelling.data : constant;
    tok->text_len = invalid ? spelling.length : constant_len;
    lex_attach_pending(lex, tok);
    if (invalid) {
        /* The suffix as written; a universal character name's spelling stays for stringizing, as an identifier's. */
        size_t spelled_len;
        char *spelled = lex_source_copy(lex, start, &spelled_len);
        if (ucn)
            tok->raw_text = spelled;
        lex_defer_error(lex, tok, suffix_at, "invalid suffix '%s' on the constant '%s'", spelled + constant_len, constant);
    }

    /* strtoull takes no binary prefix. */
    const char *digits = mcc_lexer_without_digit_separators(lex->ctx, base == 2 ? constant + 2 : constant);
    if (is_float) {
        tok->literal.float_val.value = strtod(digits, NULL);
        tok->literal.float_val.suffix = float_suffix;
    } else {
        tok->literal.int_val.value = strtoull(digits, NULL, base);
        tok->literal.int_val.suffix = int_suffix;
        tok->literal.int_val.radix = (unsigned)base;
    }
    
    return tok;
}
