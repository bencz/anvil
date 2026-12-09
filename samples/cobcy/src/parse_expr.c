/* Literals, identifiers, arithmetic expressions and conditions. */
#include "parser.h"

#include <stdlib.h>
#include <string.h>

static const function_info functions[] = {
    { "abs", COB_FN_ABS, FUNCTION_NUMERIC, 1, 1 },
    { "acos", COB_FN_ACOS, FUNCTION_NUMERIC, 1, 1 },
    { "annuity", COB_FN_ANNUITY, FUNCTION_NUMERIC, 2, 2 },
    { "asin", COB_FN_ASIN, FUNCTION_NUMERIC, 1, 1 },
    { "atan", COB_FN_ATAN, FUNCTION_NUMERIC, 1, 1 },
    { "char", COB_FN_CHAR, FUNCTION_ALPHANUMERIC, 1, 1 },
    { "cos", COB_FN_COS, FUNCTION_NUMERIC, 1, 1 },
    { "current-date", COB_FN_CURRENT_DATE, FUNCTION_ALPHANUMERIC, 0, 0 },
    { "date-of-integer", COB_FN_DATE_OF_INTEGER, FUNCTION_NUMERIC, 1, 1 },
    { "date-to-yyyymmdd", COB_FN_DATE_TO_YYYYMMDD, FUNCTION_NUMERIC, 1, 3 },
    { "day-of-integer", COB_FN_DAY_OF_INTEGER, FUNCTION_NUMERIC, 1, 1 },
    { "day-to-yyyyddd", COB_FN_DAY_TO_YYYYDDD, FUNCTION_NUMERIC, 1, 3 },
    { "e", COB_FN_E, FUNCTION_NUMERIC, 0, 0 },
    { "exp", COB_FN_EXP, FUNCTION_NUMERIC, 1, 1 },
    { "exp10", COB_FN_EXP10, FUNCTION_NUMERIC, 1, 1 },
    { "factorial", COB_FN_FACTORIAL, FUNCTION_NUMERIC, 1, 1 },
    { "fraction-part", COB_FN_FRACTION_PART, FUNCTION_NUMERIC, 1, 1 },
    { "integer", COB_FN_INTEGER, FUNCTION_NUMERIC, 1, 1 },
    { "integer-of-date", COB_FN_INTEGER_OF_DATE, FUNCTION_NUMERIC, 1, 1 },
    { "integer-of-day", COB_FN_INTEGER_OF_DAY, FUNCTION_NUMERIC, 1, 1 },
    { "integer-part", COB_FN_INTEGER_PART, FUNCTION_NUMERIC, 1, 1 },
    { "length", COB_FN_LENGTH, FUNCTION_NUMERIC, 1, 1 },
    { "log", COB_FN_LOG, FUNCTION_NUMERIC, 1, 1 },
    { "log10", COB_FN_LOG10, FUNCTION_NUMERIC, 1, 1 },
    { "lower-case", COB_FN_LOWER_CASE, FUNCTION_ALPHANUMERIC, 1, 1 },
    { "max", COB_FN_MAX, FUNCTION_AS_ARGUMENTS, 1, -1 },
    { "mean", COB_FN_MEAN, FUNCTION_NUMERIC, 1, -1 },
    { "median", COB_FN_MEDIAN, FUNCTION_NUMERIC, 1, -1 },
    { "midrange", COB_FN_MIDRANGE, FUNCTION_NUMERIC, 1, -1 },
    { "min", COB_FN_MIN, FUNCTION_AS_ARGUMENTS, 1, -1 },
    { "mod", COB_FN_MOD, FUNCTION_NUMERIC, 2, 2 },
    { "numval", COB_FN_NUMVAL, FUNCTION_NUMERIC, 1, 1 },
    { "numval-c", COB_FN_NUMVAL_C, FUNCTION_NUMERIC, 1, 2 },
    { "ord", COB_FN_ORD, FUNCTION_NUMERIC, 1, 1 },
    { "ord-max", COB_FN_ORD_MAX, FUNCTION_NUMERIC, 1, -1 },
    { "ord-min", COB_FN_ORD_MIN, FUNCTION_NUMERIC, 1, -1 },
    { "pi", COB_FN_PI, FUNCTION_NUMERIC, 0, 0 },
    { "present-value", COB_FN_PRESENT_VALUE, FUNCTION_NUMERIC, 2, -1 },
    { "random", COB_FN_RANDOM, FUNCTION_NUMERIC, 0, 1 },
    { "range", COB_FN_RANGE, FUNCTION_NUMERIC, 1, -1 },
    { "rem", COB_FN_REM, FUNCTION_NUMERIC, 2, 2 },
    { "reverse", COB_FN_REVERSE, FUNCTION_ALPHANUMERIC, 1, 1 },
    { "sign", COB_FN_SIGN, FUNCTION_NUMERIC, 1, 1 },
    { "sin", COB_FN_SIN, FUNCTION_NUMERIC, 1, 1 },
    { "sqrt", COB_FN_SQRT, FUNCTION_NUMERIC, 1, 1 },
    { "standard-deviation", COB_FN_STANDARD_DEVIATION, FUNCTION_NUMERIC, 1, -1 },
    { "sum", COB_FN_SUM, FUNCTION_NUMERIC, 1, -1 },
    { "tan", COB_FN_TAN, FUNCTION_NUMERIC, 1, 1 },
    { "trim", COB_FN_TRIM, FUNCTION_ALPHANUMERIC, 1, 1 },
    { "upper-case", COB_FN_UPPER_CASE, FUNCTION_ALPHANUMERIC, 1, 1 },
    { "variance", COB_FN_VARIANCE, FUNCTION_NUMERIC, 1, -1 },
    { "when-compiled", COB_FN_WHEN_COMPILED, FUNCTION_ALPHANUMERIC, 0, 0 },
};

static const function_info trim_leading = { "trim", COB_FN_TRIM_LEADING, FUNCTION_ALPHANUMERIC, 1, 1 };
static const function_info trim_trailing = { "trim", COB_FN_TRIM_TRAILING, FUNCTION_ALPHANUMERIC, 1, 1 };

const function_info *function_lookup(const char *name)
{
    for (size_t i = 0; i < sizeof functions / sizeof functions[0]; i++)
        if (strcmp(functions[i].name, name) == 0)
            return &functions[i];
    return NULL;
}

const function_info *function_by_code(int function)
{
    if (function == COB_FN_TRIM_LEADING)
        return &trim_leading;
    if (function == COB_FN_TRIM_TRAILING)
        return &trim_trailing;
    for (size_t i = 0; i < sizeof functions / sizeof functions[0]; i++)
        if (functions[i].function == function)
            return &functions[i];
    return NULL;
}

int64_t literal_integer(const literal *lit)
{
    if (lit->kind == LIT_FIGURATIVE)
        return 0;
    int64_t value = 0;
    int integer_digits = lit->digits - lit->scale;
    for (int i = 0; i < integer_digits && i < COB_DIGITS_MAX; i++)
        value = value * 10 + (lit->bytes[i] - '0');
    return lit->negative ? -value : value;
}

literal figurative_literal(figurative fig, location loc)
{
    literal lit = { 0 };
    lit.kind = LIT_FIGURATIVE;
    lit.figurative = fig;
    lit.loc = loc;
    static const char *const patterns[] = { "", "0", " ", "\xff", "\0", "\"", "\0" };
    lit.bytes = xstrndup(patterns[fig], 1);
    lit.length = 1;
    return lit;
}

static figurative figurative_of(const char *word)
{
    if (!strcmp(word, "zero") || !strcmp(word, "zeros") || !strcmp(word, "zeroes"))
        return FIG_ZERO;
    if (!strcmp(word, "space") || !strcmp(word, "spaces"))
        return FIG_SPACE;
    if (!strcmp(word, "high-value") || !strcmp(word, "high-values"))
        return FIG_HIGH_VALUE;
    if (!strcmp(word, "low-value") || !strcmp(word, "low-values"))
        return FIG_LOW_VALUE;
    if (!strcmp(word, "quote") || !strcmp(word, "quotes"))
        return FIG_QUOTE;
    if (!strcmp(word, "null") || !strcmp(word, "nulls"))
        return FIG_NULL;
    return FIG_NONE;
}

static symbolic_char *symbolic_named(const char *word)
{
    return special_name(offsetof(program, symbolics), word);
}

bool literal_from_token(const token *t, literal *out)
{
    memset(out, 0, sizeof *out);
    out->loc = t->loc;
    if (t->kind == TOK_STRING) {
        out->kind = LIT_ALPHANUMERIC;
        out->bytes = xmalloc(t->length + 1);
        memcpy(out->bytes, t->text, t->length);
        out->bytes[t->length] = '\0';
        out->length = t->length;
        out->text = out->bytes;
        return true;
    }
    if (t->kind == TOK_NUMBER) {
        out->kind = LIT_NUMERIC;
        out->text = t->text;
        const char *p = t->text;
        if (*p == '+' || *p == '-')
            out->negative = *p++ == '-';
        char *digits = xmalloc(strlen(p) + 1);
        size_t count = 0;
        bool point = false;
        for (; *p; p++) {
            if (*p == '.') {
                point = true;
                continue;
            }
            digits[count++] = *p;
            if (point)
                out->scale++;
        }
        /* Leading zeros count: as an alphanumeric operand the literal is
         * its digits as written. */
        digits[count] = '\0';
        out->bytes = digits;
        out->length = count;
        out->digits = (int)count;
        if (out->digits > COB_DIGITS_MAX)
            error_at(t->loc, "a numeric literal has at most %d digits", COB_DIGITS_MAX);
        return true;
    }
    if (t->kind == TOK_WORD) {
        figurative fig = figurative_of(t->text);
        if (fig != FIG_NONE) {
            *out = figurative_literal(fig, t->loc);
            return true;
        }
        symbolic_char *sc = symbolic_named(t->text);
        if (sc) {
            out->kind = LIT_ALPHANUMERIC;
            out->bytes = xstrndup((const char *)&sc->value, 1);
            out->length = 1;
            out->text = out->bytes;
            return true;
        }
    }
    return false;
}

bool at_literal(void)
{
    token *t = peek(0);
    if (t->kind == TOK_STRING || t->kind == TOK_NUMBER)
        return true;
    if (t->kind != TOK_WORD)
        return false;
    return strcmp(t->text, "all") == 0 || figurative_of(t->text) != FIG_NONE || symbolic_named(t->text) != NULL;
}

literal parse_literal(void)
{
    bool all = accept_word("all");
    token t = next_token();
    literal lit;
    if (!literal_from_token(&t, &lit)) {
        syntax_error_at(&t);
        lit = figurative_literal(FIG_SPACE, t.loc);
    }
    while (lit.kind == LIT_ALPHANUMERIC && at_kind(TOK_AMPERSAND) && peek(1)->kind == TOK_STRING) {
        next_token();
        token more = next_token();
        char *joined = xmalloc(lit.length + more.length + 1);
        memcpy(joined, lit.bytes, lit.length);
        memcpy(joined + lit.length, more.text, more.length);
        lit.length += more.length;
        joined[lit.length] = '\0';
        lit.bytes = joined;
        lit.text = joined;
    }
    if (all) {
        if (lit.kind == LIT_NUMERIC) {
            error_at(lit.loc, "ALL takes an alphanumeric literal");
        } else if (lit.kind == LIT_ALPHANUMERIC) {
            lit.kind = LIT_FIGURATIVE;
            lit.figurative = FIG_NONE;
        }
        lit.all = true;
    }
    return lit;
}

qualname parse_qualname(void)
{
    qualname q = { 0 };
    token t = next_token();
    q.loc = t.loc;
    if (t.kind != TOK_WORD) {
        syntax_error_at(&t);
        q.name = xstrdup("?");
        return q;
    }
    q.name = t.text;
    while ((at_word("of") || at_word("in")) && peek(1)->kind == TOK_WORD) {
        next_token();
        vec_push(&q.qualifiers, next_token().text);
    }
    return q;
}

data_item *lookup_item(const qualname *name)
{
    return find_item(P.prog, name, true);
}

expr *expr_of_ref(ref *r)
{
    expr *e = xcalloc(1, sizeof *e);
    e->kind = EXPR_OPERAND;
    e->operand = r;
    e->loc = r->loc;
    return e;
}

static bool refmod_follows(void)
{
    /* "(" expression ":" ... at depth 1. */
    int depth = 0;
    for (int i = 0; i < LOOKAHEAD_MAX - 1; i++) {
        token *t = peek(i);
        if (t->kind == TOK_EOF || t->kind == TOK_PERIOD)
            return false;
        if (t->kind == TOK_LPAREN)
            depth++;
        else if (t->kind == TOK_RPAREN) {
            if (--depth == 0)
                return false;
        } else if (t->kind == TOK_COLON && depth == 1)
            return true;
    }
    return false;
}

static void parse_refmod(ref *r)
{
    next_token();
    r->refmod_start = parse_expr();
    expect_kind(TOK_COLON, "':'");
    if (!at_kind(TOK_RPAREN))
        r->refmod_length = parse_expr();
    expect_kind(TOK_RPAREN, "')'");
}

/* In a subscript or argument list a signed number starts the next operand
 * ("A (+1 +2)"); elsewhere it continues an expression ("A -1"). */
static bool operand_list;
/* Inside a function's arguments, ALL may stand for a subscript. */
static bool function_arguments;

static void parse_subscripts(ref *r)
{
    bool saved = operand_list;
    operand_list = true;
    next_token();
    while (!at_kind(TOK_RPAREN) && !at_kind(TOK_EOF) && !at_kind(TOK_PERIOD) && !P.recovering) {
        if (accept_word("all")) {
            if (!function_arguments)
                error_at(P.last.loc, "subscript ALL is for function arguments");
            vec_push(&r->subscripts, NULL);
            continue;
        }
        vec_push(&r->subscripts, parse_expr());
    }
    operand_list = saved;
    expect_kind(TOK_RPAREN, "')'");
}

static ref *new_ref(ref_kind kind, location loc)
{
    ref *r = xcalloc(1, sizeof *r);
    r->kind = kind;
    r->loc = loc;
    return r;
}

/* SEARCH names its table without subscripts. */
static bool table_reference;

ref *parse_table_ref(void)
{
    table_reference = true;
    ref *r = parse_item_ref();
    table_reference = false;
    return r;
}

ref *parse_item_ref(void)
{
    token *t = peek(0);
    if (t->kind != TOK_WORD || is_reserved(t->text)) {
        if (t->kind == TOK_WORD && strcmp(t->text, "return-code") != 0) {
            syntax_error();
            return NULL;
        }
    }
    location loc = t->loc;
    qualname q = parse_qualname();
    ref *r = new_ref(REF_ITEM, loc);
    r->item = lookup_item(&q);
    if (at_kind(TOK_LPAREN) && !peek(0)->after_comma && !refmod_follows())
        parse_subscripts(r);
    if (at_kind(TOK_LPAREN) && !peek(0)->after_comma && refmod_follows())
        parse_refmod(r);
    if (!r->item)
        return NULL;
    int dimensions = item_dimensions(r->item);
    if ((int)r->subscripts.count != dimensions && !(r->subscripts.count == 0 && (r->item->is_index_name || table_reference))) {
        if (r->subscripts.count == 0)
            error_at(loc, "'%s' needs %d subscript%s", r->item->name, dimensions, dimensions == 1 ? "" : "s");
        else
            error_at(loc, "'%s' takes %d subscript%s, not %zu", r->item->name, dimensions, dimensions == 1 ? "" : "s",
                     r->subscripts.count);
    }
    return r;
}

static ref *parse_function(void)
{
    location loc = next_token().loc;
    token name = next_token();
    const function_info *info = name.kind == TOK_WORD ? function_lookup(name.text) : NULL;
    if (!info) {
        error_at(name.loc, "unknown function '%s'", name.text);
        P.recovering = true;
        return NULL;
    }
    ref *r = new_ref(REF_FUNCTION, loc);
    r->function = info->function;
    if (at_kind(TOK_LPAREN) && !(info->max_arguments == 0)) {
        next_token();
        while (!at_kind(TOK_RPAREN) && !at_kind(TOK_EOF) && !at_kind(TOK_PERIOD) && !P.recovering) {
            if (info->function == COB_FN_TRIM && r->arguments.count == 1 && (at_word("leading") || at_word("trailing"))) {
                r->function = next_token().text[0] == 'l' ? COB_FN_TRIM_LEADING : COB_FN_TRIM_TRAILING;
                continue;
            }
            bool saved = operand_list;
            bool saved_arguments = function_arguments;
            operand_list = true;
            function_arguments = true;
            vec_push(&r->arguments, parse_expr());
            operand_list = saved;
            function_arguments = saved_arguments;
        }
        expect_kind(TOK_RPAREN, "')'");
    }
    int count = (int)r->arguments.count;
    if (count < info->min_arguments || (info->max_arguments >= 0 && count > info->max_arguments))
        error_at(loc, "FUNCTION %s takes %d to %d arguments", info->name, info->min_arguments, info->max_arguments < 0 ? 999 : info->max_arguments);
    if (at_kind(TOK_LPAREN) && refmod_follows())
        parse_refmod(r);
    return r;
}

bool at_ref(void)
{
    token *t = peek(0);
    if (at_literal())
        return true;
    if (t->kind != TOK_WORD)
        return false;
    if (strcmp(t->text, "function") == 0 || strcmp(t->text, "return-code") == 0)
        return true;
    if ((strcmp(t->text, "length") == 0 || strcmp(t->text, "address") == 0) && at_word_n(1, "of"))
        return true;
    return !is_reserved(t->text);
}

ref *parse_ref(void)
{
    token *t = peek(0);
    if (at_literal()) {
        ref *r = new_ref(REF_LITERAL, t->loc);
        r->lit = parse_literal();
        return r;
    }
    if (at_word("function"))
        return parse_function();
    if ((at_word("length") || at_word("address")) && at_word_n(1, "of")) {
        bool length = at_word("length");
        location loc = next_token().loc;
        next_token();
        ref *inner = parse_item_ref();
        if (!inner)
            return NULL;
        ref *r = new_ref(length ? REF_LENGTH_OF : REF_ADDRESS_OF, loc);
        r->item = inner->item;
        r->subscripts = inner->subscripts;
        r->refmod_start = inner->refmod_start;
        r->refmod_length = inner->refmod_length;
        return r;
    }
    return parse_item_ref();
}

static expr *new_expr(expr_kind kind, expr *left, expr *right, location loc)
{
    expr *e = xcalloc(1, sizeof *e);
    e->kind = kind;
    e->left = left;
    e->right = right;
    e->loc = loc;
    return e;
}

static expr *parse_primary(void)
{
    token *t = peek(0);
    if (t->kind == TOK_LPAREN) {
        next_token();
        bool saved = operand_list;
        operand_list = false;
        expr *e = parse_expr();
        operand_list = saved;
        expect_kind(TOK_RPAREN, "')'");
        return e;
    }
    if (!at_ref()) {
        syntax_error();
        ref *r = new_ref(REF_LITERAL, t->loc);
        r->lit = figurative_literal(FIG_ZERO, t->loc);
        return expr_of_ref(r);
    }
    ref *r = parse_ref();
    if (!r) {
        r = new_ref(REF_LITERAL, t->loc);
        r->lit = figurative_literal(FIG_ZERO, t->loc);
    }
    return expr_of_ref(r);
}

/* A unary + or - binds tighter than ** (ISO 1989: the unary operators come
 * first, then exponentiation, which groups from left to right). */
static expr *parse_unary(void)
{
    if (at_kind(TOK_MINUS)) {
        location loc = next_token().loc;
        return new_expr(EXPR_NEGATE, parse_unary(), NULL, loc);
    }
    if (at_kind(TOK_PLUS)) {
        next_token();
        return parse_unary();
    }
    return parse_primary();
}

static expr *parse_power(void)
{
    expr *left = parse_unary();
    while (at_kind(TOK_POWER)) {
        location loc = next_token().loc;
        left = new_expr(EXPR_POWER, left, parse_unary(), loc);
    }
    return left;
}

static expr *parse_term(void)
{
    expr *left = parse_power();
    for (;;) {
        if (at_kind(TOK_STAR)) {
            location loc = next_token().loc;
            left = new_expr(EXPR_MULTIPLY, left, parse_power(), loc);
        } else if (at_kind(TOK_SLASH)) {
            location loc = next_token().loc;
            left = new_expr(EXPR_DIVIDE, left, parse_power(), loc);
        } else
            return left;
    }
}

/* A signed number right after an operand ("a -1") is a binary operator
 * and an unsigned number. */
static bool signed_number_follows(void)
{
    if (operand_list)
        return false;
    token *t = peek(0);
    return t->kind == TOK_NUMBER && (t->text[0] == '+' || t->text[0] == '-');
}

expr *parse_expr(void)
{
    expr *left = parse_term();
    for (;;) {
        if (at_kind(TOK_PLUS) || at_kind(TOK_MINUS)) {
            token op = next_token();
            expr *right = parse_term();
            left = new_expr(op.kind == TOK_PLUS ? EXPR_ADD : EXPR_SUBTRACT, left, right, op.loc);
        } else if (signed_number_follows()) {
            token *t = peek(0);
            bool minus = t->text[0] == '-';
            t->text++;
            t->length--;
            location loc = t->loc;
            expr *right = parse_term();
            left = new_expr(minus ? EXPR_SUBTRACT : EXPR_ADD, left, right, loc);
        } else
            return left;
    }
}

/* Conditions.  The subject and relation of the last relation make the
 * abbreviated combined relations ("a = 1 OR 2", "a > b AND < c"). */
static expr *last_subject;
static relation last_relation;
static bool last_negated;

static cond *new_cond(cond_kind kind, location loc)
{
    cond *c = xcalloc(1, sizeof *c);
    c->kind = kind;
    c->loc = loc;
    return c;
}

static cond *combine(cond_kind kind, cond *left, cond *right)
{
    cond *c = new_cond(kind, left->loc);
    c->left = left;
    c->right = right;
    return c;
}

static cond *negate(cond *inner)
{
    cond *c = new_cond(COND_NOT, inner->loc);
    c->left = inner;
    return c;
}

static bool is_relation_symbol(const token *t)
{
    return t->kind == TOK_EQUAL || t->kind == TOK_LESS || t->kind == TOK_GREATER || t->kind == TOK_LESS_EQUAL || t->kind == TOK_GREATER_EQUAL ||
           t->kind == TOK_NOT_EQUAL;
}

/* The words of class and sign conditions: a class (NUMERIC, ALPHABETIC...) or a sign's relation to zero. ZERO is also
 * an operand ("a = zero"). */
static const struct {
    const char *word;
    cond_kind kind;
    int value;
} class_sign_words[] = {
    { "numeric", COND_CLASS, CLASS_NUMERIC },
    { "alphabetic", COND_CLASS, CLASS_ALPHABETIC },
    { "alphabetic-lower", COND_CLASS, CLASS_ALPHABETIC_LOWER },
    { "alphabetic-upper", COND_CLASS, CLASS_ALPHABETIC_UPPER },
    { "positive", COND_SIGN, REL_GREATER },
    { "negative", COND_SIGN, REL_LESS },
    { "zero", COND_SIGN, REL_EQUAL },
};

/* The entry of class_sign_words for a word, -1 for none. */
static int class_sign_word(const char *text)
{
    for (size_t w = 0; w < sizeof class_sign_words / sizeof class_sign_words[0]; w++)
        if (strcmp(text, class_sign_words[w].word) == 0)
            return (int)w;
    return -1;
}

bool is_condition_token(const token *t)
{
    static const char *const words[] = { "and", "or", "not", "greater", "less", "equal", "equals" };
    if (is_relation_symbol(t))
        return true;
    if (t->kind != TOK_WORD)
        return false;
    for (size_t w = 0; w < sizeof words / sizeof words[0]; w++)
        if (strcmp(t->text, words[w]) == 0)
            return true;
    return class_sign_word(t->text) >= 0 && strcmp(t->text, "zero") != 0;
}

/* A relational operator, [IS] [NOT] first; false when none is here. */
static bool at_relation_from(int i)
{
    token *t = peek(i);
    if (is_relation_symbol(t))
        return true;
    if (t->kind != TOK_WORD)
        return false;
    if (strcmp(t->text, "is") == 0 || strcmp(t->text, "not") == 0)
        return at_relation_from(i + 1);
    return strcmp(t->text, "greater") == 0 || strcmp(t->text, "less") == 0 || strcmp(t->text, "equal") == 0 || strcmp(t->text, "equals") == 0;
}

bool parse_relation(relation *out, bool *negated)
{
    *negated = false;
    accept_word("is");
    if (accept_word("not"))
        *negated = true;
    token t = next_token();
    switch (t.kind) {
    case TOK_EQUAL:
        *out = REL_EQUAL;
        return true;
    case TOK_LESS:
        *out = REL_LESS;
        return true;
    case TOK_GREATER:
        *out = REL_GREATER;
        return true;
    case TOK_LESS_EQUAL:
        *out = REL_LESS_EQUAL;
        return true;
    case TOK_GREATER_EQUAL:
        *out = REL_GREATER_EQUAL;
        return true;
    case TOK_NOT_EQUAL:
        *out = REL_NOT_EQUAL;
        return true;
    default:
        break;
    }
    if (t.kind == TOK_WORD && (strcmp(t.text, "greater") == 0 || strcmp(t.text, "less") == 0)) {
        bool greater = t.text[0] == 'g';
        accept_word("than");
        if (at_word("or") && at_word_n(1, "equal")) {
            next_token();
            next_token();
            accept_word("to");
            *out = greater ? REL_GREATER_EQUAL : REL_LESS_EQUAL;
        } else
            *out = greater ? REL_GREATER : REL_LESS;
        return true;
    }
    if (t.kind == TOK_WORD && (strcmp(t.text, "equal") == 0 || strcmp(t.text, "equals") == 0)) {
        accept_word("to");
        *out = REL_EQUAL;
        return true;
    }
    syntax_error_at(&t);
    return false;
}

static relation reverse(relation r)
{
    switch (r) {
    case REL_EQUAL:
        return REL_NOT_EQUAL;
    case REL_NOT_EQUAL:
        return REL_EQUAL;
    case REL_LESS:
        return REL_GREATER_EQUAL;
    case REL_LESS_EQUAL:
        return REL_GREATER;
    case REL_GREATER:
        return REL_LESS_EQUAL;
    case REL_GREATER_EQUAL:
        return REL_LESS;
    }
    return r;
}

static cond *relation_cond(expr *subject, relation rel, bool negated, expr *object, location loc)
{
    cond *c = new_cond(COND_RELATION, loc);
    c->subject = subject;
    c->relation = negated ? reverse(rel) : rel;
    c->object = object;
    return c;
}

static switch_condition *switch_condition_named(const char *word);

static user_class *class_named(const char *word)
{
    return special_name(offsetof(program, classes), word);
}

/* [IS] [NOT] NUMERIC | ALPHABETIC... | class-name | POSITIVE | NEGATIVE | ZERO */
static bool at_class_or_sign(void)
{
    int i = 0;
    if (at_word_n(i, "is"))
        i++;
    if (at_word_n(i, "not"))
        i++;
    token *t = peek(i);
    if (t->kind != TOK_WORD)
        return false;
    /* "a = zero" is a relation; "a zero" or "a is zero" a sign condition. */
    return class_sign_word(t->text) >= 0 || class_named(t->text) != NULL;
}

static cond *parse_class_or_sign(expr *subject, location loc)
{
    accept_word("is");
    bool negated = accept_word("not");
    token t = next_token();
    int w = class_sign_word(t.text);
    cond *c = new_cond(w >= 0 ? class_sign_words[w].kind : COND_CLASS, loc);
    c->subject = subject;
    if (w >= 0 && class_sign_words[w].kind == COND_SIGN)
        c->relation = (relation)class_sign_words[w].value;
    else if (w >= 0)
        c->class_kind = class_sign_words[w].value;
    else {
        c->class_kind = CLASS_USER;
        c->user_class = class_named(t.text);
    }
    return negated ? negate(c) : c;
}

/* Whether the parenthesis at the current position opens a condition (it
 * holds a relational operator, AND, OR, NOT or a class or sign word, or
 * is a lone condition name). */
static bool parenthesized_condition(void)
{
    int depth = 0;
    for (int i = 0; i < LOOKAHEAD_MAX - 1; i++) {
        token *t = peek(i);
        if (t->kind == TOK_EOF || t->kind == TOK_PERIOD)
            return false;
        if (t->kind == TOK_LPAREN) {
            depth++;
            continue;
        }
        if (t->kind == TOK_RPAREN) {
            if (--depth == 0) {
                /* "(a + b) > c": the parenthesis is an operand. */
                return false;
            }
            continue;
        }
        if (is_condition_token(t))
            return true;
        if (t->kind == TOK_WORD) {
            if (class_named(t->text) || switch_condition_named(t->text))
                return true;
            if (!is_reserved(t->text)) {
                data_item *item = NULL;
                qualname q = { t->text, { 0 }, t->loc };
                item = find_item(P.prog, &q, false);
                if (item && item->level == 88 && i == 1 && peek(i + 1)->kind == TOK_RPAREN)
                    return true;
            }
        }
    }
    return false;
}

bool is_condition_name(const expr *e)
{
    return e->kind == EXPR_OPERAND && e->operand->kind == REF_ITEM && e->operand->item && e->operand->item->level == 88;
}

static cond *parse_or(void);

static switch_condition *switch_condition_named(const char *word)
{
    return special_name(offsetof(program, switch_conditions), word);
}

static cond *parse_primary_cond(void)
{
    location loc = peek(0)->loc;
    if (at_kind(TOK_WORD) && switch_condition_named(peek(0)->text)) {
        cond *c = new_cond(COND_CONSTANT, loc);
        c->constant = switch_condition_named(next_token().text)->truth;
        return c;
    }
    if (at_kind(TOK_LPAREN) && parenthesized_condition()) {
        next_token();
        expr *saved_subject = last_subject;
        cond *c = parse_or();
        expect_kind(TOK_RPAREN, "')'");
        if (!last_subject)
            last_subject = saved_subject;
        return c;
    }
    if (at_relation_from(0) && last_subject) {
        relation rel;
        bool negated;
        parse_relation(&rel, &negated);
        expr *object = parse_expr();
        last_relation = rel;
        last_negated = negated;
        return relation_cond(last_subject, rel, negated, object, loc);
    }
    expr *subject = parse_expr();
    if (at_relation_from(0)) {
        relation rel;
        bool negated;
        parse_relation(&rel, &negated);
        expr *object = parse_expr();
        last_subject = subject;
        last_relation = rel;
        last_negated = negated;
        return relation_cond(subject, rel, negated, object, loc);
    }
    if (at_class_or_sign())
        return parse_class_or_sign(subject, loc);
    if (is_condition_name(subject)) {
        cond *c = new_cond(COND_NAME, loc);
        c->name = subject->operand;
        return c;
    }
    if (last_subject)
        return relation_cond(last_subject, last_relation, last_negated, subject, loc);
    if (!P.recovering)
        error_at(loc, "a condition expected");
    P.recovering = true;
    return relation_cond(subject, REL_EQUAL, false, subject, loc);
}

static cond *parse_not(void)
{
    if (at_word("not")) {
        location loc = peek(0)->loc;
        if (last_subject && at_relation_from(1)) {
            next_token();
            relation rel;
            bool negated;
            parse_relation(&rel, &negated);
            expr *object = parse_expr();
            last_relation = rel;
            last_negated = !negated;
            return relation_cond(last_subject, rel, !negated, object, loc);
        }
        next_token();
        return negate(parse_not());
    }
    return parse_primary_cond();
}

static cond *parse_and(void)
{
    cond *c = parse_not();
    while (at_word("and")) {
        next_token();
        c = combine(COND_AND, c, parse_not());
    }
    return c;
}

static cond *parse_or(void)
{
    cond *c = parse_and();
    while (at_word("or")) {
        next_token();
        c = combine(COND_OR, c, parse_and());
    }
    return c;
}

cond *parse_cond(void)
{
    last_subject = NULL;
    cond *c = parse_or();
    last_subject = NULL;
    return c;
}
