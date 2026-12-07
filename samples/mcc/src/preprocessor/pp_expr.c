/*
 * MCC - Micro C Compiler
 * Preprocessor - Expression Evaluation
 *
 * Evaluates the constant expression of #if and #elif (C11 6.10.1): the
 * directive's tokens, `defined`, `__has_include` and `__has_c_attribute`
 * resolved first, then macro-expanded like any text, every identifier left
 * standing for 0.
 */

#include "pp_internal.h"
#include "target.h"

/* The expanded directive being evaluated. */
typedef struct {
    mcc_preprocessor_t *pp;
    mcc_token_t *tok;    /* the next token, NULL at the end */
    mcc_token_t end;     /* what the end reads as */
    int skip_depth;      /* > 0: an operand not evaluated, its semantic errors silent */
} pp_cond_t;

static mcc_token_t *cond_peek(pp_cond_t *c)
{
    return c->tok ? c->tok : &c->end;
}

static mcc_token_t *cond_next(pp_cond_t *c)
{
    mcc_token_t *tok = cond_peek(c);
    if (c->tok)
        c->tok = c->tok->next;
    return tok;
}

static void cond_expect(pp_cond_t *c, mcc_token_type_t type, const char *what)
{
    mcc_token_t *tok = cond_next(c);
    if (tok->type != type)
        mcc_error_at(c->pp->ctx, tok->location, "Expected '%s' in preprocessor expression", what);
}

/* A value of #if's arithmetic (C11 6.10.1p4): intmax_t or uintmax_t, held
 * in 64 bits; the signed operations wrap rather than overflow inside the
 * compiler. */
typedef struct {
    uint64_t bits;
    bool is_unsigned;
} pp_value_t;

static pp_value_t pp_signed(int64_t value)
{
    return (pp_value_t){(uint64_t)value, false};
}

static bool pp_truth(pp_value_t value)
{
    return value.bits != 0;
}

static pp_value_t pp_eval_ternary(pp_cond_t *c);

static pp_value_t pp_eval_primary(pp_cond_t *c)
{
    mcc_token_t *tok = cond_next(c);

    if (tok->type == TOK_INT_LIT) {
        /* Unsigned when suffixed so, or beyond intmax_t's range. */
        mcc_int_suffix_t suffix = tok->literal.int_val.suffix;
        bool is_unsigned = suffix == INT_SUFFIX_U || suffix == INT_SUFFIX_UL || suffix == INT_SUFFIX_ULL || tok->literal.int_val.value > INT64_MAX;
        return (pp_value_t){tok->literal.int_val.value, is_unsigned};
    }
    if (tok->type == TOK_CHAR_LIT)
        return pp_signed(mcc_char_constant_value(tok, mcc_target_model(c->pp->ctx->options.arch)->char_is_unsigned));
    /* true in C23; any other identifier (a keyword included) the expansion
     * left is 0 (C11 6.10.1p4). */
    if (tok->type == TOK_TRUE)
        return pp_signed(1);
    if (tok->type == TOK_IDENT || mcc_token_is_keyword(tok->type))
        return pp_signed(0);
    if (tok->type == TOK_LPAREN) {
        pp_value_t val = pp_eval_ternary(c);
        cond_expect(c, TOK_RPAREN, ")");
        return val;
    }
    if (tok->type == TOK_NOT)
        return pp_signed(!pp_truth(pp_eval_primary(c)));
    if (tok->type == TOK_TILDE) {
        pp_value_t val = pp_eval_primary(c);
        val.bits = ~val.bits;
        return val;
    }
    if (tok->type == TOK_MINUS) {
        pp_value_t val = pp_eval_primary(c);
        val.bits = 0 - val.bits;
        return val;
    }
    if (tok->type == TOK_PLUS)
        return pp_eval_primary(c);

    mcc_error_at(c->pp->ctx, tok->location, "Unexpected token in preprocessor expression: %s", tok->type == TOK_EOF ? "end of line" : mcc_token_to_string(tok));
    return pp_signed(0);
}

/* The usual arithmetic conversions of two #if values: unsigned if either is. */
static bool pp_common_unsigned(pp_value_t left, pp_value_t right)
{
    return left.is_unsigned || right.is_unsigned;
}

static bool pp_less(pp_value_t left, pp_value_t right)
{
    return pp_common_unsigned(left, right) ? left.bits < right.bits : (int64_t)left.bits < (int64_t)right.bits;
}

static pp_value_t pp_eval_multiplicative(pp_cond_t *c)
{
    pp_value_t left = pp_eval_primary(c);
    for (;;) {
        mcc_token_type_t op = cond_peek(c)->type;
        if (op != TOK_STAR && op != TOK_SLASH && op != TOK_PERCENT)
            return left;
        cond_next(c);
        pp_value_t right = pp_eval_primary(c);
        bool is_unsigned = pp_common_unsigned(left, right);
        if (op == TOK_STAR) {
            left = (pp_value_t){left.bits * right.bits, is_unsigned};
            continue;
        }
        if (right.bits == 0) {
            if (!c->skip_depth)
                mcc_error(c->pp->ctx, "Division by zero in preprocessor expression");
            left = (pp_value_t){0, is_unsigned};
            continue;
        }
        uint64_t result;
        if (is_unsigned)
            result = op == TOK_SLASH ? left.bits / right.bits : left.bits % right.bits;
        else if ((int64_t)right.bits == -1)
            result = op == TOK_SLASH ? 0 - left.bits : 0; /* INT64_MIN / -1 wraps */
        else
            result = (uint64_t)(op == TOK_SLASH ? (int64_t)left.bits / (int64_t)right.bits : (int64_t)left.bits % (int64_t)right.bits);
        left = (pp_value_t){result, is_unsigned};
    }
}

static pp_value_t pp_eval_additive(pp_cond_t *c)
{
    pp_value_t left = pp_eval_multiplicative(c);
    for (;;) {
        mcc_token_type_t op = cond_peek(c)->type;
        if (op != TOK_PLUS && op != TOK_MINUS)
            return left;
        cond_next(c);
        pp_value_t right = pp_eval_multiplicative(c);
        left = (pp_value_t){op == TOK_PLUS ? left.bits + right.bits : left.bits - right.bits, pp_common_unsigned(left, right)};
    }
}

/* A shift takes its left operand's type; a count beyond the width (or
 * negative) leaves no bits of it, the sign's for a negative signed value. */
static pp_value_t pp_eval_shift(pp_cond_t *c)
{
    pp_value_t left = pp_eval_additive(c);
    for (;;) {
        mcc_token_type_t op = cond_peek(c)->type;
        if (op != TOK_LSHIFT && op != TOK_RSHIFT)
            return left;
        cond_next(c);
        pp_value_t right = pp_eval_additive(c);
        bool in_range = right.is_unsigned ? right.bits < 64 : (int64_t)right.bits >= 0 && (int64_t)right.bits < 64;
        bool negative = !left.is_unsigned && (int64_t)left.bits < 0;
        if (!in_range)
            left.bits = op == TOK_RSHIFT && negative ? UINT64_MAX : 0;
        else if (op == TOK_LSHIFT)
            left.bits <<= right.bits;
        else
            left.bits = negative ? ~(~left.bits >> right.bits) : left.bits >> right.bits;
    }
}

static pp_value_t pp_eval_relational(pp_cond_t *c)
{
    pp_value_t left = pp_eval_shift(c);
    for (;;) {
        mcc_token_type_t op = cond_peek(c)->type;
        if (op != TOK_LT && op != TOK_GT && op != TOK_LE && op != TOK_GE)
            return left;
        cond_next(c);
        pp_value_t right = pp_eval_shift(c);
        bool result = op == TOK_LT ? pp_less(left, right) : op == TOK_GT ? pp_less(right, left) : op == TOK_LE ? !pp_less(right, left) : !pp_less(left, right);
        left = pp_signed(result);
    }
}

static pp_value_t pp_eval_equality(pp_cond_t *c)
{
    pp_value_t left = pp_eval_relational(c);
    for (;;) {
        mcc_token_type_t op = cond_peek(c)->type;
        if (op != TOK_EQ && op != TOK_NE)
            return left;
        cond_next(c);
        pp_value_t right = pp_eval_relational(c);
        left = pp_signed((left.bits == right.bits) == (op == TOK_EQ));
    }
}

static pp_value_t pp_eval_bitwise(pp_cond_t *c, mcc_token_type_t op)
{
    pp_value_t left = op == TOK_AMP ? pp_eval_equality(c) : pp_eval_bitwise(c, op == TOK_PIPE ? TOK_CARET : TOK_AMP);
    while (cond_peek(c)->type == op) {
        cond_next(c);
        pp_value_t right = op == TOK_AMP ? pp_eval_equality(c) : pp_eval_bitwise(c, op == TOK_PIPE ? TOK_CARET : TOK_AMP);
        uint64_t bits = op == TOK_AMP ? left.bits & right.bits : op == TOK_CARET ? left.bits ^ right.bits : left.bits | right.bits;
        left = (pp_value_t){bits, pp_common_unsigned(left, right)};
    }
    return left;
}

/* && and || still read their right operand; when the left decides, its
 * semantic errors (a division by zero) are silent, as C's short circuit has
 * it, not its syntax errors. */
static pp_value_t pp_eval_logand(pp_cond_t *c)
{
    pp_value_t left = pp_eval_bitwise(c, TOK_PIPE);
    while (cond_peek(c)->type == TOK_AND) {
        cond_next(c);
        bool decided = !pp_truth(left);
        c->skip_depth += decided;
        pp_value_t right = pp_eval_bitwise(c, TOK_PIPE);
        c->skip_depth -= decided;
        left = pp_signed(pp_truth(left) && pp_truth(right));
    }
    return left;
}

static pp_value_t pp_eval_logor(pp_cond_t *c)
{
    pp_value_t left = pp_eval_logand(c);
    while (cond_peek(c)->type == TOK_OR) {
        cond_next(c);
        bool decided = pp_truth(left);
        c->skip_depth += decided;
        pp_value_t right = pp_eval_logand(c);
        c->skip_depth -= decided;
        left = pp_signed(pp_truth(left) || pp_truth(right));
    }
    return left;
}

/* The arm not taken is read silently; the result has the arms' common type. */
static pp_value_t pp_eval_ternary(pp_cond_t *c)
{
    pp_value_t cond = pp_eval_logor(c);
    if (cond_peek(c)->type != TOK_QUESTION)
        return cond;
    cond_next(c);
    bool taken = pp_truth(cond);
    c->skip_depth += !taken;
    pp_value_t then_val = pp_eval_ternary(c);
    c->skip_depth -= !taken;
    cond_expect(c, TOK_COLON, ":");
    c->skip_depth += taken;
    pp_value_t else_val = pp_eval_ternary(c);
    c->skip_depth -= taken;
    pp_value_t result = taken ? then_val : else_val;
    result.is_unsigned = pp_common_unsigned(then_val, else_val);
    return result;
}

static mcc_token_t *int_token(mcc_preprocessor_t *pp, int64_t value, mcc_location_t location)
{
    mcc_token_t *tok = mcc_token_create(pp->ctx);
    char text[32];
    snprintf(text, sizeof(text), "%lld", (long long)value);
    tok->type = TOK_INT_LIT;
    tok->text = mcc_strdup(pp->ctx, text);
    tok->literal.int_val.value = (uint64_t)value;
    tok->literal.int_val.suffix = INT_SUFFIX_NONE;
    tok->location = location;
    return tok;
}

static bool token_is(const mcc_token_t *tok, mcc_token_type_t type)
{
    return tok && tok->type == type;
}

/* `defined name`, `defined ( name )`: whether name is a macro.  `*at` is
 * the operator; it moves to the last token the operator takes. */
static int64_t resolve_defined(mcc_preprocessor_t *pp, mcc_token_t **at)
{
    mcc_token_t *tok = (*at)->next;
    bool paren = token_is(tok, TOK_LPAREN);
    if (paren)
        tok = tok->next;
    if (!token_is(tok, TOK_IDENT)) {
        mcc_error(pp->ctx, "Expected identifier after 'defined'");
        return 0;
    }
    int64_t result = mcc_preprocessor_is_defined(pp, tok->text) ? 1 : 0;
    if (paren) {
        if (!token_is(tok->next, TOK_RPAREN)) {
            mcc_error(pp->ctx, "Expected ')' after 'defined (%s'", tok->text);
            return 0;
        }
        tok = tok->next;
    }
    *at = tok;
    return result;
}

/* C23 / GNU: __has_include("hdr") or __has_include(<hdr>), 1 when the
 * header is on the include path. */
static int64_t resolve_has_include(mcc_preprocessor_t *pp, mcc_token_t **at)
{
    mcc_token_t *tok = (*at)->next;
    if (!token_is(tok, TOK_LPAREN)) {
        mcc_error(pp->ctx, "Expected '(' after __has_include");
        return 0;
    }
    tok = tok->next;
    const char *filename = NULL;
    bool is_system = false;
    char buf[256];
    if (token_is(tok, TOK_STRING_LIT)) {
        filename = tok->literal.string_val.value;
        tok = tok->next;
    } else if (token_is(tok, TOK_LT)) {
        is_system = true;
        size_t len = 0;
        for (tok = tok->next; tok && tok->type != TOK_GT; tok = tok->next) {
            const char *s = mcc_token_to_string(tok);
            size_t sl = strlen(s);
            if (len + sl < sizeof(buf) - 1) {
                memcpy(buf + len, s, sl);
                len += sl;
            }
        }
        buf[len] = '\0';
        filename = buf;
        tok = tok ? tok->next : NULL;
    } else {
        mcc_error(pp->ctx, "Expected header name in __has_include");
        return 0;
    }
    if (!token_is(tok, TOK_RPAREN)) {
        mcc_error(pp->ctx, "Expected ')' after __has_include's header name");
        return 0;
    }
    *at = tok;
    char path[1024];
    FILE *f = pp_find_include_file(pp, filename, is_system, path, sizeof(path));
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

/* C23: __has_c_attribute(attr) or (std::attr), the year and month the
 * attribute was standardised (gcc's and clang's values), 0 if unknown. */
static int64_t resolve_has_c_attribute(mcc_preprocessor_t *pp, mcc_token_t **at)
{
    static const struct {
        const char *name;
        int64_t date;
    } attributes[] = {{"deprecated", 201904}, {"fallthrough", 201904}, {"maybe_unused", 201904}, {"nodiscard", 202003},
                      {"noreturn", 202202},   {"_Noreturn", 202202},   {"reproducible", 202207}, {"unsequenced", 202207}};
    mcc_token_t *tok = (*at)->next;
    if (!token_is(tok, TOK_LPAREN)) {
        mcc_error(pp->ctx, "Expected '(' after __has_c_attribute");
        return 0;
    }
    tok = tok->next;
    if (token_is(tok, TOK_IDENT) && token_is(tok->next, TOK_COLON) && token_is(tok->next->next, TOK_COLON))
        tok = tok->next->next->next;
    if (!token_is(tok, TOK_IDENT) || !token_is(tok->next, TOK_RPAREN)) {
        mcc_error(pp->ctx, "Expected an attribute name in __has_c_attribute");
        return 0;
    }
    int64_t result = 0;
    for (size_t i = 0; i < sizeof(attributes) / sizeof(attributes[0]); i++)
        if (strcmp(tok->text, attributes[i].name) == 0)
            result = attributes[i].date;
    *at = tok->next;
    return result;
}

int64_t pp_eval_expr(mcc_preprocessor_t *pp)
{
    /* The directive's tokens, to the end of its line. */
    mcc_token_t *head = NULL, *tail = NULL;
    mcc_location_t location = mcc_lexer_peek(pp->lexer)->location;
    while (mcc_lexer_peek(pp->lexer)->type != TOK_NEWLINE && mcc_lexer_peek(pp->lexer)->type != TOK_EOF) {
        mcc_token_t *tok = mcc_token_copy(pp->ctx, mcc_lexer_next(pp->lexer));
        tok->next = NULL;
        if (tail)
            tail->next = tok;
        else
            head = tok;
        tail = tok;
    }

    /* The operators on macro names, resolved before expansion. */
    mcc_token_t *resolved = NULL, *last = NULL;
    for (mcc_token_t *tok = head; tok; tok = tok->next) {
        mcc_token_t *keep = tok;
        if (tok->type == TOK_IDENT) {
            mcc_location_t at = tok->location;
            if (strcmp(tok->text, "defined") == 0)
                keep = int_token(pp, resolve_defined(pp, &tok), at);
            else if (strcmp(tok->text, "__has_include") == 0)
                keep = int_token(pp, resolve_has_include(pp, &tok), at);
            else if (strcmp(tok->text, "__has_c_attribute") == 0)
                keep = int_token(pp, resolve_has_c_attribute(pp, &tok), at);
        }
        mcc_token_t *copy = keep == tok ? mcc_token_copy(pp->ctx, tok) : keep;
        copy->next = NULL;
        if (last)
            last->next = copy;
        else
            resolved = copy;
        last = copy;
    }

    pp_cond_t c = {.pp = pp, .skip_depth = 0};
    c.end.type = TOK_EOF;
    c.end.location = location;
    pp->expansion_location = location;
    c.tok = resolved ? pp_expand_tokens(pp, resolved) : NULL;
    if (!c.tok) {
        mcc_error(pp->ctx, "#if with no expression");
        return 0;
    }
    pp_value_t value = pp_eval_ternary(&c);
    if (c.tok)
        mcc_error_at(pp->ctx, c.tok->location, "Unexpected token in preprocessor expression: %s", mcc_token_to_string(c.tok));
    return pp_truth(value);
}
