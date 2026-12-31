/*
 * MCC - Micro C Compiler
 * Preprocessor - Directive Processing
 * 
 * This file handles processing of preprocessor directives
 * (#if, #ifdef, #ifndef, #elif, #else, #endif, #error, #warning, etc.)
 */

#include "pp_internal.h"

/* ============================================================
 * Utility Functions
 * ============================================================ */

void pp_skip_line(mcc_preprocessor_t *pp)
{
    mcc_token_t *tok;
    while ((tok = mcc_lexer_next(pp->lexer))->type != TOK_NEWLINE &&
           tok->type != TOK_EOF) {
        /* Skip */
    }
}

/* ============================================================
 * Conditional Stack Management
 * ============================================================ */

void pp_update_skip_mode(mcc_preprocessor_t *pp)
{
    pp->skip_mode = false;
    for (mcc_cond_stack_t *c = pp->cond_stack; c; c = c->next) {
        if (!c->condition) {
            pp->skip_mode = true;
            break;
        }
    }
}

void pp_push_cond(mcc_preprocessor_t *pp, bool condition, mcc_location_t loc)
{
    mcc_cond_stack_t *cond = mcc_alloc(pp->ctx, sizeof(mcc_cond_stack_t));
    cond->condition = condition;
    /* A group inside a skipped one takes none of its branches: its #elif
     * are neither evaluated nor taken (C11 6.10.1p6). */
    cond->any_true = condition || pp->skip_mode;
    cond->location = loc;
    cond->next = pp->cond_stack;
    pp->cond_stack = cond;
    
    /* Update skip mode */
    pp->skip_mode = !condition;
    for (mcc_cond_stack_t *c = cond->next; c; c = c->next) {
        if (!c->condition) {
            pp->skip_mode = true;
            break;
        }
    }
}

void pp_pop_cond(mcc_preprocessor_t *pp)
{
    if (!pp->cond_stack) {
        mcc_error(pp->ctx, "Unmatched #endif");
        return;
    }
    
    pp->cond_stack = pp->cond_stack->next;
    pp_update_skip_mode(pp);
}

/* ============================================================
 * Directive Handlers
 * ============================================================ */

/* Process #ifdef directive */
static void pp_process_ifdef(mcc_preprocessor_t *pp, mcc_location_t loc)
{
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    if (tok->type != TOK_IDENT) {
        mcc_error(pp->ctx, "Expected identifier after #ifdef");
        pp_skip_line(pp);
        return;
    }
    bool defined = mcc_preprocessor_is_defined(pp, tok->text);
    pp_push_cond(pp, pp->skip_mode ? false : defined, loc);
    pp_skip_line(pp);
}

/* Process #ifndef directive */
static void pp_process_ifndef(mcc_preprocessor_t *pp, mcc_location_t loc)
{
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    if (tok->type != TOK_IDENT) {
        mcc_error(pp->ctx, "Expected identifier after #ifndef");
        pp_skip_line(pp);
        return;
    }
    bool defined = mcc_preprocessor_is_defined(pp, tok->text);
    pp_push_cond(pp, pp->skip_mode ? false : !defined, loc);
    pp_skip_line(pp);
}

/* Process #if directive */
static void pp_process_if(mcc_preprocessor_t *pp, mcc_location_t loc)
{
    int64_t val = 0;
    if (!pp->skip_mode) {
        val = pp_eval_expr(pp);
    }
    pp_push_cond(pp, pp->skip_mode ? false : (val != 0), loc);
    pp_skip_line(pp);
}

/* Process #elif directive */
static void pp_process_elif(mcc_preprocessor_t *pp)
{
    if (!pp->cond_stack) {
        mcc_error(pp->ctx, "#elif without #if");
        pp_skip_line(pp);
        return;
    }
    if (pp->cond_stack->has_else) {
        mcc_error(pp->ctx, "#elif after #else");
        pp_skip_line(pp);
        return;
    }
    
    if (pp->cond_stack->any_true) {
        pp->cond_stack->condition = false;
    } else {
        int64_t val = pp_eval_expr(pp);
        pp->cond_stack->condition = (val != 0);
        if (pp->cond_stack->condition) {
            pp->cond_stack->any_true = true;
        }
    }
    
    pp_update_skip_mode(pp);
    pp_skip_line(pp);
}

/* Process #elifdef directive (C23) */
static void pp_process_elifdef(mcc_preprocessor_t *pp)
{
    if (!pp_has_elifdef(pp)) {
        mcc_error(pp->ctx, "#elifdef requires C23 or later (-std=c23)");
        pp_skip_line(pp);
        return;
    }
    
    if (!pp->cond_stack) {
        mcc_error(pp->ctx, "#elifdef without #if");
        pp_skip_line(pp);
        return;
    }
    if (pp->cond_stack->has_else) {
        mcc_error(pp->ctx, "#elifdef after #else");
        pp_skip_line(pp);
        return;
    }
    
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    if (tok->type != TOK_IDENT) {
        mcc_error(pp->ctx, "Expected identifier after #elifdef");
        pp_skip_line(pp);
        return;
    }
    
    if (pp->cond_stack->any_true) {
        pp->cond_stack->condition = false;
    } else {
        bool defined = mcc_preprocessor_is_defined(pp, tok->text);
        pp->cond_stack->condition = defined;
        if (pp->cond_stack->condition) {
            pp->cond_stack->any_true = true;
        }
    }
    
    pp_update_skip_mode(pp);
    pp_skip_line(pp);
}

/* Process #elifndef directive (C23) */
static void pp_process_elifndef(mcc_preprocessor_t *pp)
{
    if (!pp_has_elifdef(pp)) {
        mcc_error(pp->ctx, "#elifndef requires C23 or later (-std=c23)");
        pp_skip_line(pp);
        return;
    }
    
    if (!pp->cond_stack) {
        mcc_error(pp->ctx, "#elifndef without #if");
        pp_skip_line(pp);
        return;
    }
    if (pp->cond_stack->has_else) {
        mcc_error(pp->ctx, "#elifndef after #else");
        pp_skip_line(pp);
        return;
    }
    
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    if (tok->type != TOK_IDENT) {
        mcc_error(pp->ctx, "Expected identifier after #elifndef");
        pp_skip_line(pp);
        return;
    }
    
    if (pp->cond_stack->any_true) {
        pp->cond_stack->condition = false;
    } else {
        bool defined = mcc_preprocessor_is_defined(pp, tok->text);
        pp->cond_stack->condition = !defined;
        if (pp->cond_stack->condition) {
            pp->cond_stack->any_true = true;
        }
    }
    
    pp_update_skip_mode(pp);
    pp_skip_line(pp);
}

/* Process #else directive */
static void pp_process_else(mcc_preprocessor_t *pp)
{
    if (!pp->cond_stack) {
        mcc_error(pp->ctx, "#else without #if");
        pp_skip_line(pp);
        return;
    }
    if (pp->cond_stack->has_else) {
        mcc_error(pp->ctx, "Duplicate #else");
        pp_skip_line(pp);
        return;
    }
    
    pp->cond_stack->has_else = true;
    pp->cond_stack->condition = !pp->cond_stack->any_true;
    
    pp_update_skip_mode(pp);
    pp_skip_line(pp);
}

/* Process #endif directive */
static void pp_process_endif(mcc_preprocessor_t *pp)
{
    pp_pop_cond(pp);
    pp_skip_line(pp);
}

/* Process #undef directive */
static void pp_process_undef(mcc_preprocessor_t *pp)
{
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    if (tok->type != TOK_IDENT) {
        mcc_error(pp->ctx, "Expected identifier after #undef");
    } else {
        mcc_preprocessor_undef(pp, tok->text);
    }
    pp_skip_line(pp);
}

/* Collect the rest of the current line into `buf` (space-separated tokens).
 * Shared by #error and #warning so the two directives stay in sync. */
static size_t pp_collect_line_message(mcc_preprocessor_t *pp, char *buf, size_t cap)
{
    size_t len = 0;
    mcc_token_t *tok;
    while ((tok = mcc_lexer_next(pp->lexer))->type != TOK_NEWLINE &&
           tok->type != TOK_EOF) {
        if (tok->has_space && len > 0 && len < cap - 1) {
            buf[len++] = ' ';
        }
        const char *text = mcc_token_to_string(tok);
        size_t tlen = strlen(text);
        if (len + tlen < cap - 1) {
            memcpy(buf + len, text, tlen);
            len += tlen;
        }
    }
    buf[len] = '\0';
    return len;
}

/* Process #error directive */
static void pp_process_error(mcc_preprocessor_t *pp, mcc_location_t loc)
{
    char buf[256];
    pp_collect_line_message(pp, buf, sizeof(buf));
    mcc_error_at(pp->ctx, loc, "#error %s", buf);
}

/* Process #warning directive (GNU extension) */
static void pp_process_warning(mcc_preprocessor_t *pp, mcc_location_t loc)
{
    if (!pp_has_warning_directive(pp)) {
        mcc_warning(pp->ctx, "#warning is a GNU extension");
    }
    char buf[256];
    pp_collect_line_message(pp, buf, sizeof(buf));
    mcc_warning_at(pp->ctx, loc, "#warning %s", buf);
}

mcc_token_t *pp_read_line(mcc_preprocessor_t *pp)
{
    mcc_token_t *head = NULL, *tail = NULL;
    while (mcc_lexer_peek(pp->lexer)->type != TOK_NEWLINE && mcc_lexer_peek(pp->lexer)->type != TOK_EOF) {
        mcc_token_t *tok = mcc_token_copy(pp->ctx, mcc_lexer_next(pp->lexer));
        if (!tok)
            break;
        tok->next = NULL;
        if (tail)
            tail->next = tok;
        else
            head = tok;
        tail = tok;
    }
    return head;
}

/* The digits of MCC_LEXER_LINE_MAX: a longer digit sequence is past it,
 * and may be past strtoull's range. */
static size_t pp_line_max_digits(void)
{
    size_t digits = 0;
    for (unsigned long long value = MCC_LEXER_LINE_MAX; value != 0; value /= 10)
        digits++;
    return digits;
}

/* `#line N` and `#line N "name"`: the line after the directive is line N
 * (C11 6.10.4p3), N a digit sequence read in decimal from 1 to
 * MCC_LEXER_LINE_MAX; other operands are macro-replaced first (6.10.4p5). */
static void pp_process_line(mcc_preprocessor_t *pp)
{
    int errors = mcc_reported_error_count(pp->ctx);
    mcc_location_t at = mcc_lexer_peek(pp->lexer)->location;
    mcc_token_t *operands = pp_read_line(pp);
    pp_skip_line(pp);
    pp->expansion_location = at;
    mcc_token_t *tok = operands ? pp_expand_tokens(pp, operands) : NULL;
    bool carried = false;
    for (mcc_token_t *t = tok; t; t = t->next)
        carried |= mcc_lexer_report_diagnostic(pp->ctx, t);
    if (carried || mcc_reported_error_count(pp->ctx) != errors)
        return;
    /* C23's digit sequence takes digit separators (6.4.4.2); leading zeros count for nothing. */
    const char *text = tok && tok->type == TOK_INT_LIT && tok->text ? tok->text : "";
    const char *digits = mcc_lexer_without_digit_separators(pp->ctx, text);
    while (digits[0] == '0' && digits[1] != '\0')
        digits++;
    size_t count = strlen(digits);
    unsigned long long line = count && count <= pp_line_max_digits() && strspn(digits, "0123456789") == count ? strtoull(digits, NULL, 10) : 0;
    if (line == 0 || line > MCC_LEXER_LINE_MAX) {
        /* At the operand as written: a macro's replacement has its definition's place. */
        if (tok)
            mcc_error_at(pp->ctx, at, "'#line' takes a digit sequence from 1 to %d, not '%s'", MCC_LEXER_LINE_MAX, mcc_token_to_string(tok));
        else
            mcc_error_at(pp->ctx, at, "'#line' takes a digit sequence from 1 to %d", MCC_LEXER_LINE_MAX);
        return;
    }
    tok = tok->next;
    const char *filename = NULL;
    /* A character string literal, with no encoding prefix. */
    const char *spelling = tok && tok->type == TOK_STRING_LIT ? (tok->raw_text ? tok->raw_text : tok->text) : NULL;
    if (spelling && spelling[0] == '"') {
        filename = tok->literal.string_val.value;
        tok = tok->next;
    }
    if (tok)
        mcc_warning_at(pp->ctx, tok->location, "extra tokens at the end of '#line'");
    /* Past the directive's line break: the lexer is on the line numbered N. */
    pp->lexer->line = (int)line;
    if (filename)
        pp->lexer->filename = filename;
}

/* #pragma pack(...), the forms GCC and Microsoft's C take: (), (n),
 * (push[, name][, n]) and (pop[, name][, n]), n a power of two up to 16.
 * The parser applies it where it stands among the tokens; -E prints it
 * back. */
static void pp_process_pragma_pack(mcc_preprocessor_t *pp, mcc_location_t location)
{
    mcc_token_t pack = {0};
    pack.type = TOK_PRAGMA_PACK;
    pack.location = location;
    pack.at_bol = true;
    pack.literal.pack.action = PACK_SET;
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    bool valid = tok->type == TOK_LPAREN;
    tok = valid ? mcc_lexer_next(pp->lexer) : tok;
    if (valid && tok->type == TOK_IDENT && (strcmp(tok->text, "push") == 0 || strcmp(tok->text, "pop") == 0)) {
        pack.literal.pack.action = tok->text[1] == 'u' ? PACK_PUSH : PACK_POP;
        tok = mcc_lexer_next(pp->lexer);
        if (tok->type == TOK_COMMA && mcc_lexer_peek(pp->lexer)->type == TOK_IDENT) {
            tok = mcc_lexer_next(pp->lexer);
            pack.literal.pack.name = mcc_strdup(pp->ctx, tok->text);
            valid = pack.literal.pack.name != NULL;
            tok = mcc_lexer_next(pp->lexer);
        }
        if (tok->type == TOK_COMMA) {
            tok = mcc_lexer_next(pp->lexer);
            valid = valid && tok->type == TOK_INT_LIT;
        } else if (tok->type != TOK_RPAREN) {
            valid = false;
        }
    }
    if (valid && tok->type == TOK_INT_LIT) {
        uint64_t value = tok->literal.int_val.value;
        valid = value && value <= 16 && (value & (value - 1)) == 0;
        pack.literal.pack.value = (size_t)value;
        pack.literal.pack.has_value = true;
        tok = mcc_lexer_next(pp->lexer);
    }
    valid = valid && tok->type == TOK_RPAREN;
    if (!valid) {
        mcc_error_at(pp->ctx, location, "malformed #pragma pack: pack(), pack(n), pack(push[, name][, n]) or pack(pop[, name][, n]), n 1, 2, 4, 8 or 16");
        if (tok->type == TOK_NEWLINE)
            return;
    } else {
        const char *action = pack.literal.pack.action == PACK_PUSH ? "push" : pack.literal.pack.action == PACK_POP ? "pop" : "";
        const char *name = pack.literal.pack.name ? pack.literal.pack.name : "";
        char value[24] = "";
        if (pack.literal.pack.has_value)
            snprintf(value, sizeof(value), "%s%zu", *action ? ", " : "", pack.literal.pack.value);
        int length = snprintf(NULL, 0, "#pragma pack(%s%s%s%s)", action, *name ? ", " : "", name, value);
        char *text = length >= 0 ? mcc_alloc(pp->ctx, (size_t)length + 1) : NULL;
        if (text) {
            snprintf(text, (size_t)length + 1, "#pragma pack(%s%s%s%s)", action, *name ? ", " : "", name, value);
            pack.text = text;
            pack.text_len = (size_t)length;
            pp_emit_token(pp, &pack);
        }
    }
    pp_skip_line(pp);
}

/* `#pragma STDC FENV_ACCESS ON|OFF|DEFAULT` goes to the parser as one
 * token, which keeps its place among the declarations and statements
 * (-E prints it back on a line of its own). */
static bool pp_process_fenv_access(mcc_preprocessor_t *pp)
{
    /* The line's end stays for pp_skip_line. */
    mcc_token_t *stdc = mcc_lexer_next(pp->lexer);
    if (mcc_lexer_peek(pp->lexer)->type != TOK_IDENT)
        return false;
    mcc_token_t *name = mcc_lexer_next(pp->lexer);
    if (strcmp(name->text, "FENV_ACCESS") != 0 || mcc_lexer_peek(pp->lexer)->type != TOK_IDENT)
        return false;
    mcc_token_t *state = mcc_lexer_next(pp->lexer);
    if (strcmp(state->text, "ON") != 0 && strcmp(state->text, "OFF") != 0 && strcmp(state->text, "DEFAULT") != 0)
        return false;
    mcc_token_type_t after = mcc_lexer_peek(pp->lexer)->type;
    if (after != TOK_NEWLINE && after != TOK_EOF) {
        mcc_error_at(pp->ctx, state->location, "extra tokens after #pragma STDC FENV_ACCESS %s", state->text);
        return true;
    }
    /* An allocation failure is reported fatally by the arena. */
    mcc_token_t *pragma = mcc_token_create(pp->ctx);
    char line[64];
    snprintf(line, sizeof(line), "\n#pragma STDC FENV_ACCESS %s\n", state->text);
    char *raw_text = pragma ? mcc_strdup(pp->ctx, line) : NULL;
    if (!raw_text)
        return true;
    pragma->type = TOK_PRAGMA_FENV_ACCESS;
    pragma->text = state->text;
    pragma->raw_text = raw_text;
    pragma->location = stdc->location;
    pp_emit_token(pp, pragma);
    return true;
}

/* Process #pragma directive */
static void pp_process_pragma(mcc_preprocessor_t *pp)
{
    /* Check for specific pragmas */
    mcc_token_t *tok = mcc_lexer_peek(pp->lexer);

    bool handled = false;
    if (tok->type == TOK_IDENT) {
        if (strcmp(tok->text, "once") == 0) {
            /* Remember the path so a subsequent #include of the same file
             * is suppressed (see pp_mark_pragma_once / pp_process_include). */
            pp_mark_pragma_once(pp);
            mcc_lexer_next(pp->lexer);
            handled = true;
        } else if (strcmp(tok->text, "pack") == 0) {
            mcc_location_t location = tok->location;
            mcc_lexer_next(pp->lexer);
            pp_process_pragma_pack(pp, location);
            return;
        } else if (strcmp(tok->text, "STDC") == 0) {
            handled = pp_process_fenv_access(pp);
        }
    }

    if (!handled) {
        /* Silently ignoring pragmas can change ABI and object layout.
         * Only `once`, `pack` and `STDC FENV_ACCESS` have implemented
         * semantics; every other pragma is therefore a hard capability
         * error. */
        mcc_error_at(pp->ctx, tok->location,
                     "unsupported #pragma (only #pragma once, #pragma pack and #pragma STDC FENV_ACCESS are implemented)");
    }
    pp_skip_line(pp);
}

/* ============================================================
 * Main Directive Processor
 * ============================================================ */

void pp_process_directive(mcc_preprocessor_t *pp)
{
    mcc_token_t *tok = mcc_lexer_next(pp->lexer);
    
    /* Empty directive */
    if (tok->type == TOK_NEWLINE) {
        return;
    }
    
    /* Get directive name - can be identifier or keyword (else, if) */
    const char *directive = NULL;
    if (tok->type == TOK_IDENT) {
        directive = tok->text;
    } else if (tok->type == TOK_ELSE) {
        directive = "else";
    } else if (tok->type == TOK_IF) {
        directive = "if";
    } else {
        mcc_error(pp->ctx, "Expected directive name after #");
        pp_skip_line(pp);
        return;
    }
    mcc_location_t loc = tok->location;
    
    /* Conditional directives are always processed */
    if (strcmp(directive, "ifdef") == 0) {
        pp_process_ifdef(pp, loc);
        return;
    }
    
    if (strcmp(directive, "ifndef") == 0) {
        pp_process_ifndef(pp, loc);
        return;
    }
    
    if (strcmp(directive, "if") == 0) {
        pp_process_if(pp, loc);
        return;
    }
    
    /* An #elif that decides reads its operands as code: the lexer, quiet
     * while the group before it was skipped, reports again. */
    bool elif = strcmp(directive, "elif") == 0 || strcmp(directive, "elifdef") == 0 || strcmp(directive, "elifndef") == 0;
    if (elif && pp->cond_stack && !pp->cond_stack->any_true && !pp->cond_stack->has_else)
        pp->lexer->quiet = false;

    if (strcmp(directive, "elif") == 0) {
        pp_process_elif(pp);
        return;
    }
    
    if (strcmp(directive, "elifdef") == 0) {
        pp_process_elifdef(pp);
        return;
    }
    
    if (strcmp(directive, "elifndef") == 0) {
        pp_process_elifndef(pp);
        return;
    }
    
    if (strcmp(directive, "else") == 0) {
        pp_process_else(pp);
        return;
    }
    
    if (strcmp(directive, "endif") == 0) {
        pp_process_endif(pp);
        return;
    }
    
    /* Other directives are skipped in skip mode */
    if (pp->skip_mode) {
        pp_skip_line(pp);
        return;
    }
    
    if (strcmp(directive, "define") == 0) {
        pp_process_define(pp);
        return;
    }
    
    if (strcmp(directive, "undef") == 0) {
        pp_process_undef(pp);
        return;
    }
    
    if (strcmp(directive, "include") == 0) {
        pp_process_include(pp);
        return;
    }
    
    if (strcmp(directive, "include_next") == 0) {
        mcc_error(pp->ctx, "#include_next is not supported");
        pp_skip_line(pp);
        return;
    }
    
    if (strcmp(directive, "error") == 0) {
        pp_process_error(pp, loc);
        return;
    }
    
    if (strcmp(directive, "warning") == 0) {
        pp_process_warning(pp, loc);
        return;
    }
    
    if (strcmp(directive, "line") == 0) {
        pp_process_line(pp);
        return;
    }
    
    if (strcmp(directive, "pragma") == 0) {
        pp_process_pragma(pp);
        return;
    }
    
    mcc_warning(pp->ctx, "Unknown preprocessor directive: #%s", directive);
    pp_skip_line(pp);
}
