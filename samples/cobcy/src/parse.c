/* The parser: tokens, reserved words, program structure, the
 * identification and environment divisions.  A hand-written recursive
 * descent over the lexer's tokens; the data division is in parse_data.c,
 * the procedure division in parse_proc.c, identifiers, expressions and
 * conditions in parse_expr.c. */
#include "parser.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

parser P;

static const char *const reserved_words[] = {
    "accept", "access", "add", "advancing", "after", "all", "alphabet", "alphabetic", "alphabetic-lower", "alphabetic-upper",
    "alphanumeric", "alphanumeric-edited", "also", "alter", "alternate", "and", "any", "are", "area", "areas", "ascending",
    "assign", "at", "author", "before", "binary", "blank", "block", "bottom", "by", "call", "cancel", "cd", "cf", "ch",
    "character", "characters", "class", "clock-units", "close", "cobol", "code", "code-set", "collating", "column", "comma",
    "common", "communication", "comp", "comp-1", "comp-2", "comp-3", "comp-4", "comp-5", "computational", "computational-1",
    "computational-2", "computational-3", "computational-4", "computational-5", "compute", "configuration", "contains", "content",
    "continue", "control", "controls", "converting", "copy", "corr", "corresponding", "count", "currency", "data", "date",
    "date-compiled", "date-written", "day", "day-of-week", "de", "debugging", "decimal-point", "declaratives", "delete",
    "delimited", "delimiter", "depending", "descending", "destination", "detail", "disable", "display", "divide", "division",
    "down", "duplicates", "dynamic", "egi", "else", "elsif", "emi", "enable", "end", "end-accept", "end-add", "end-call", "end-compute", "end-delete", "end-display",
    "end-divide", "end-evaluate", "end-if", "end-multiply", "end-of-page", "end-perform", "end-read", "end-receive",
    "end-return", "end-rewrite", "end-search", "end-start", "end-string", "end-subtract", "end-unstring", "end-write", "enter",
    "environment", "eop", "equal", "error", "esi", "evaluate", "every", "exception", "exit", "extend", "external", "false", "fd",
    "file", "file-control", "filler", "final", "first", "footing", "for", "from", "function", "generate", "giving", "global", "go",
    "goback", "greater", "group", "heading", "high-value", "high-values", "i-o", "i-o-control", "identification", "if", "in",
    "index", "indexed", "indicate", "initial", "initialize", "initiate", "input", "input-output", "inspect", "installation", "into",
    "invalid", "is", "just", "justified", "key", "label", "last", "leading", "left", "length", "less", "limit", "limits", "linage",
    "linage-counter", "line", "line-counter", "lines", "linkage", "local-storage", "lock", "low-value", "low-values", "memory",
    "merge", "message", "mode", "modules", "move", "multiple", "multiply", "native", "negative", "next", "no", "not", "null",
    "nulls", "number", "numeric", "numeric-edited", "object-computer", "occurs", "of", "off", "omitted", "on", "open",
    "optional", "or", "order", "organization", "other", "output", "overflow", "packed-decimal", "padding", "page",
    "page-counter", "perform", "pf", "ph", "pic", "picture", "plus", "pointer", "position", "positive", "printing", "procedure",
    "procedures", "proceed", "program", "program-id", "purge", "queue", "quote", "quotes", "random", "rd", "read", "receive",
    "record", "records", "redefines", "reel", "references", "relative", "release", "remainder", "removal", "renames", "replace",
    "replacing", "report", "reporting", "reports", "rerun", "reserve", "reset", "return", "returning", "rewind", "rewrite", "rf",
    "rh", "right", "rounded", "run", "same", "screen", "sd", "search", "section", "security", "segment", "segment-limit", "select",
    "send", "sentence", "separate", "sequence", "sequential", "set", "sign", "size", "sort", "sort-merge", "source",
    "source-computer", "space", "spaces", "special-names", "standard", "standard-1", "standard-2", "start", "status", "stop",
    "string", "sub-queue-1", "sub-queue-2", "sub-queue-3", "subtract", "sum", "suppress", "symbolic", "sync", "synchronized",
    "table", "tallying", "tape", "terminal", "terminate", "test", "text", "than", "then", "through", "thru", "time", "times", "to",
    "top", "trailing", "true", "type", "unit", "unstring", "until", "up", "upon", "usage", "use", "using", "value", "values",
    "varying", "when", "with", "words", "working-storage", "write", "zero", "zeroes", "zeros",
};


static int compare_words(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool in_sorted(const char *const *table, size_t count, const char *word)
{
    return bsearch(&word, table, count, sizeof *table, compare_words) != NULL;
}

bool is_reserved(const char *word)
{
    return in_sorted(reserved_words, sizeof reserved_words / sizeof reserved_words[0], word);
}

static token fetch(void)
{
    for (;;) {
        token t = lexer_next(P.lex);
        if (t.debug && !lexer_debugging(P.lex))
            continue;
        return t;
    }
}

token *peek(int n)
{
    /* Past the lookahead the parser holds, nothing is known: the end of the source, which no scan goes past. */
    static token beyond = { TOK_EOF, "", 0, { NULL, 0 }, false, false };
    if (n >= LOOKAHEAD_MAX)
        return &beyond;
    while (P.ahead_count <= n)
        P.ahead[P.ahead_count++] = fetch();
    return &P.ahead[n];
}

token next_token(void)
{
    peek(0);
    token t = P.ahead[0];
    memmove(P.ahead, P.ahead + 1, (size_t)(P.ahead_count - 1) * sizeof P.ahead[0]);
    P.ahead_count--;
    P.last = t;
    return t;
}

bool at_word_n(int n, const char *word)
{
    token *t = peek(n);
    return t->kind == TOK_WORD && strcmp(t->text, word) == 0;
}

bool at_word(const char *word)
{
    return at_word_n(0, word);
}

bool at_kind(token_kind kind)
{
    return peek(0)->kind == kind;
}

bool accept_word(const char *word)
{
    if (!at_word(word))
        return false;
    next_token();
    return true;
}

int accept_one(const char *const *words)
{
    for (int i = 0; words[i]; i++)
        if (accept_word(words[i]))
            return i;
    return -1;
}

bool accept_kind(token_kind kind)
{
    if (!at_kind(kind))
        return false;
    next_token();
    return true;
}

static const char *token_text(const token *t)
{
    switch (t->kind) {
    case TOK_EOF:
        return "end of file";
    case TOK_STRING:
        return "literal";
    default:
        return t->text;
    }
}

void syntax_error_at(const token *t)
{
    if (P.recovering)
        return;
    if (t->kind == TOK_STRING)
        error_at(t->loc, "syntax error near \"%s\"", t->text);
    else
        error_at(t->loc, "syntax error near '%s'", token_text(t));
    P.recovering = true;
}

void syntax_error(void)
{
    syntax_error_at(peek(0));
}

bool expect_word(const char *word)
{
    if (accept_word(word))
        return true;
    if (!P.recovering) {
        token *t = peek(0);
        error_at(t->loc, "%s expected near '%s'", word, token_text(t));
        P.recovering = true;
    }
    return false;
}

bool expect_kind(token_kind kind, const char *what)
{
    if (accept_kind(kind))
        return true;
    if (!P.recovering) {
        token *t = peek(0);
        error_at(t->loc, "%s expected near '%s'", what, token_text(t));
        P.recovering = true;
    }
    return false;
}

void skip_to_period(void)
{
    while (!at_kind(TOK_EOF) && !at_kind(TOK_PERIOD))
        next_token();
    accept_kind(TOK_PERIOD);
    P.recovering = false;
}

void expect_period(void)
{
    if (P.recovering) {
        skip_to_period();
        return;
    }
    if (!accept_kind(TOK_PERIOD)) {
        token *t = peek(0);
        error_at(t->loc, "'.' expected near '%s'", token_text(t));
        skip_to_period();
    }
}

bool at_user_word(void)
{
    token *t = peek(0);
    return t->kind == TOK_WORD && !is_reserved(t->text);
}

char *expect_name(const char *what)
{
    token *t = peek(0);
    if (t->kind == TOK_WORD && !is_reserved(t->text))
        return next_token().text;
    if (!P.recovering) {
        error_at(t->loc, "%s expected near '%s'", what, token_text(t));
        P.recovering = true;
    }
    return NULL;
}

/* The symbol of a program name: lowercase, every character other than a
 * letter or digit '_' (so "sub-prog" is sub_prog), a leading digit after
 * an '_'. */
char *program_symbol(const char *name)
{
    size_t length = strlen(name);
    char *symbol = xmalloc(length + 2);
    size_t out = 0;
    if (name[0] >= '0' && name[0] <= '9')
        symbol[out++] = '_';
    for (size_t i = 0; i < length; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        symbol[out++] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '_';
    }
    symbol[out] = '\0';
    return symbol;
}

bool at_division(const char *name)
{
    return at_word(name) && at_word_n(1, "division");
}

bool at_identification(void)
{
    return (at_word("identification") || at_word("id")) && at_word_n(1, "division");
}

void *special_name(size_t list, const char *word)
{
    for (program *prog = P.prog; prog; prog = prog->parent) {
        const vec *names = (const vec *)(const void *)((const char *)prog + list);
        for (size_t i = 0; i < names->count; i++) {
            char *const *name = VEC_AT(*names, i);
            if (*name && strcmp(*name, word) == 0)
                return VEC_AT(*names, i);
        }
    }
    return NULL;
}

static void skip_comment_paragraphs(void)
{
    for (;;) {
        token *t = peek(0);
        bool found = t->kind == TOK_WORD && is_comment_paragraph(t->text, t->length) && peek(1)->kind == TOK_PERIOD;
        if (!found)
            return;
        next_token();
        next_token();
        lexer_skip_comment_entry(P.lex);
    }
}

static void parse_program_id(program *prog)
{
    expect_word("program-id");
    expect_kind(TOK_PERIOD, "'.'");
    token name = next_token();
    if (name.kind != TOK_WORD && name.kind != TOK_STRING) {
        syntax_error_at(&name);
        skip_to_period();
        return;
    }
    prog->name = name.text;
    prog->loc = name.loc;
    accept_word("is");
    for (;;) {
        if (accept_word("common"))
            prog->common = true;
        else if (accept_word("initial"))
            prog->initial = true;
        else if (accept_word("recursive"))
            prog->recursive = true;
        else
            break;
    }
    accept_word("program");
    expect_period();
}

/* An ordinal of SPECIAL-NAMES (CLASS, SYMBOLIC CHARACTERS): the position of a character of the native set, 1 to 256. */
static bool ordinal_in_range(const literal *lit, const char *clause)
{
    int64_t ordinal = literal_integer(lit);
    if (ordinal >= 1 && ordinal <= 256)
        return true;
    error_at(lit->loc, "%s: the ordinal %lld is not that of a character (1 to 256)", clause, (long long)ordinal);
    return false;
}

static user_class *parse_class_clause(void)
{
    user_class *uc = xcalloc(1, sizeof *uc);
    uc->name = expect_name("a class name");
    accept_word("is");
    bool any = false;
    while (at_literal()) {
        literal from = parse_literal();
        bool range = accept_word("thru") || accept_word("through");
        literal thru = range ? parse_literal() : from;
        if (from.kind == LIT_NUMERIC || thru.kind == LIT_NUMERIC) {
            if (!ordinal_in_range(&from, "CLASS") || !ordinal_in_range(&thru, "CLASS")) {
                any = true;
                continue;
            }
            /* Ordinal positions: 1 is the first character of the native set. */
            int64_t low = literal_integer(&from) - 1;
            int64_t high = literal_integer(&thru) - 1;
            for (int64_t c = low < 0 ? 0 : low; c <= high && c < 256; c++)
                uc->set[c] = 1;
        } else if (range && from.length && thru.length) {
            for (int c = (unsigned char)from.bytes[0]; c <= (unsigned char)thru.bytes[0]; c++)
                uc->set[c] = 1;
        } else {
            for (size_t i = 0; i < from.length; i++)
                uc->set[(unsigned char)from.bytes[i]] = 1;
        }
        any = true;
    }
    if (!any)
        syntax_error();
    return uc;
}

/* The start of the next paragraph, section or division of the ENVIRONMENT DIVISION or after it: a paragraph's entry
 * may be left out (SOURCE-COMPUTER. alone). */
static bool at_environment_heading(void)
{
    static const char *const paragraphs[] = { "source-computer", "object-computer", "special-names", "file-control", "i-o-control",
                                              NULL };
    for (int i = 0; paragraphs[i]; i++)
        if (at_word(paragraphs[i]))
            return true;
    return at_kind(TOK_EOF) || (at_word("configuration") && at_word_n(1, "section")) ||
           (at_word("input-output") && at_word_n(1, "section")) || at_division("data") || at_division("procedure") ||
           at_identification();
}

/* SOURCE-COMPUTER and OBJECT-COMPUTER: the paragraph's entry (when it has one) up to its period. */
static void parse_computer_entry(program *prog, bool source)
{
    expect_kind(TOK_PERIOD, "'.'");
    if (at_environment_heading())
        return;
    while (!at_kind(TOK_PERIOD) && !at_kind(TOK_EOF)) {
        if (source && accept_word("debugging")) {
            prog->debugging_mode = true;
            lexer_set_debugging(P.lex, true);
            continue;
        }
        if (!source && at_word("collating"))
            error_at(peek(0)->loc, "PROGRAM COLLATING SEQUENCE is not supported");
        next_token();
    }
    expect_period();
}

static void parse_special_names(program *prog)
{
    expect_kind(TOK_PERIOD, "'.'");
    if (at_environment_heading())
        return;
    static const char *const devices[] = { "console", "sysin", "sysout", "syserr", "printer", "sysipt", "syslst", "syslist",
                                           "syspunch", "syspch", "top", "c01", "c02", "c03", "c04", "c05", "c06", "c07",
                                           "c08", "c09", "c10", "c11", "c12", "csp", "s01", "s02", "s03", "s04", "s05", NULL };
    while (!at_kind(TOK_EOF) && !at_kind(TOK_PERIOD) && !P.recovering) {
        token *t = peek(0);
        if (t->kind != TOK_WORD) {
            syntax_error();
            break;
        }
        if (accept_word("decimal-point")) {
            accept_word("is");
            expect_word("comma");
            prog->decimal_comma = true;
            lexer_set_decimal_comma(P.lex, true);
            continue;
        }
        if (accept_word("currency")) {
            accept_word("sign");
            accept_word("is");
            literal lit = parse_literal();
            /* COBOL-85's characters a currency sign cannot be (digits, picture letters, the space and the
             * punctuation of pictures and the language), and N, a picture symbol of cobcy; letters in either case. */
            static const char forbidden[] = "0123456789ABCDLNPRSVXZabcdlnprsvxz *+-,.;()\"/=";
            if (lit.kind != LIT_ALPHANUMERIC || lit.length != 1)
                error_at(lit.loc, "CURRENCY SIGN is one character");
            else if (strchr(forbidden, lit.bytes[0]))
                error_at(lit.loc, "CURRENCY SIGN '%c': a digit, a letter of pictures, a space or punctuation is no currency sign",
                         lit.bytes[0]);
            else
                prog->currency = lit.bytes[0];
            continue;
        }
        if (accept_word("class")) {
            vec_push(&prog->classes, parse_class_clause());
            continue;
        }
        if (accept_word("symbolic")) {
            accept_word("characters");
            while (at_user_word()) {
                vec names = { 0 };
                while (at_user_word())
                    vec_push(&names, next_token().text);
                if (!accept_word("is"))
                    accept_word("are");
                for (size_t i = 0; i < names.count; i++) {
                    if (!at_kind(TOK_NUMBER)) {
                        syntax_error();
                        break;
                    }
                    literal lit = parse_literal();
                    if (!ordinal_in_range(&lit, "SYMBOLIC CHARACTERS"))
                        continue;
                    symbolic_char *sc = xcalloc(1, sizeof *sc);
                    sc->name = VEC_AT(names, i);
                    sc->value = (unsigned char)(literal_integer(&lit) - 1);
                    vec_push(&prog->symbolics, sc);
                }
            }
            continue;
        }
        if (accept_word("alphabet")) {
            expect_name("an alphabet name");
            accept_word("is");
            if (!accept_word("native") && !accept_word("standard-1") && !accept_word("standard-2"))
                error_at(peek(0)->loc, "only NATIVE, STANDARD-1 and STANDARD-2 alphabets are supported");
            continue;
        }
        if (accept_word("crt")) {
            accept_word("status");
            accept_word("is");
            prog->crt_status = xcalloc(1, sizeof *prog->crt_status);
            *prog->crt_status = parse_qualname();
            continue;
        }
        if (accept_word("cursor")) {
            accept_word("is");
            prog->cursor = xcalloc(1, sizeof *prog->cursor);
            *prog->cursor = parse_qualname();
            continue;
        }
        int device = accept_one(devices);
        bool is_switch = false;
        if (device < 0 && strncmp(t->text, "switch", 6) == 0) {
            next_token();
            is_switch = true;
        }
        if (device < 0 && !is_switch) {
            syntax_error();
            break;
        }
        const char *device_name = device >= 0 ? devices[device] : "switch";
        if (accept_word("is")) {
            mnemonic *m = xcalloc(1, sizeof *m);
            m->name = expect_name("a mnemonic name");
            m->device = xstrdup(device_name);
            if (m->name)
                vec_push(&prog->mnemonics, m);
        }
        while (at_word("on") || at_word("off")) {
            bool on = next_token().text[1] == 'n';
            accept_word("status");
            accept_word("is");
            char *name = expect_name("a condition name");
            if (name) {
                /* No switch is set when the program runs: ON is false. */
                switch_condition *sc = xcalloc(1, sizeof *sc);
                sc->name = name;
                sc->truth = !on;
                vec_push(&prog->switch_conditions, sc);
            }
        }
    }
    expect_period();
}

static void parse_environment_division(program *prog)
{
    expect_period();
    for (;;) {
        if (at_word("configuration") && at_word_n(1, "section")) {
            next_token();
            next_token();
            expect_period();
            continue;
        }
        if (at_word("input-output") && at_word_n(1, "section")) {
            next_token();
            next_token();
            expect_period();
            continue;
        }
        if (accept_word("source-computer")) {
            parse_computer_entry(prog, true);
            continue;
        }
        if (accept_word("object-computer")) {
            parse_computer_entry(prog, false);
            continue;
        }
        if (accept_word("special-names")) {
            parse_special_names(prog);
            continue;
        }
        if (accept_word("file-control")) {
            expect_kind(TOK_PERIOD, "'.'");
            while (at_word("select")) {
                parse_select();
                if (P.recovering)
                    skip_to_period();
            }
            continue;
        }
        if (accept_word("i-o-control")) {
            expect_kind(TOK_PERIOD, "'.'");
            while (!at_kind(TOK_EOF) && !at_division("data") && !at_division("procedure") && !at_identification()) {
                if (at_kind(TOK_PERIOD)) {
                    next_token();
                    break;
                }
                next_token();
            }
            continue;
        }
        break;
    }
}

static program *parse_program(program *parent);

static void finish_program(program *prog)
{
    if (!prog->return_code) {
        data_item *rc = xcalloc(1, sizeof *rc);
        rc->name = xstrdup("return-code");
        rc->level = 1;
        rc->loc = prog->loc;
        rc->program = prog;
        rc->section = SECTION_SPECIAL;
        picture_parse("s9(9)", false, '$', &rc->pic, NULL, 0);
        rc->picture_text = xstrdup("s9(9)");
        rc->usage = USAGE_COMP5;
        prog->return_code = rc;
    }
}

static program *parse_program(program *parent)
{
    program *prog = xcalloc(1, sizeof *prog);
    prog->parent = parent;
    prog->currency = '$';
    prog->symbols = symtab_create();
    if (parent) {
        prog->decimal_comma = parent->decimal_comma;
        prog->currency = parent->currency;
        prog->debugging_mode = parent->debugging_mode;
    }
    program *saved = P.prog;
    P.prog = prog;
    lexer_set_decimal_comma(P.lex, prog->decimal_comma);
    lexer_set_debugging(P.lex, prog->debugging_mode || cobcy_options.debugging_lines);
    next_token();
    next_token();
    expect_period();
    parse_program_id(prog);
    if (!prog->name)
        prog->name = xstrdup("program");
    prog->symbol = program_symbol(prog->name);
    finish_program(prog);
    symtab_add_item(prog, prog->return_code);
    skip_comment_paragraphs();
    if (at_division("environment")) {
        next_token();
        next_token();
        parse_environment_division(prog);
    }
    if (at_division("data")) {
        next_token();
        next_token();
        expect_period();
        parse_data_division();
    }
    resolve_file_names(prog);
    layout_program(prog);
    if (at_division("procedure")) {
        next_token();
        next_token();
        parse_procedure_division();
    }
    bool ended = false;
    for (;;) {
        if (at_identification()) {
            if (!lexer_has_end_program(P.lex, prog->name))
                break;
            program *child = parse_program(prog);
            vec_push(&prog->children, child);
            continue;
        }
        if (at_word("end") && at_word_n(1, "program")) {
            token *name = peek(2);
            bool named = name->kind == TOK_WORD || name->kind == TOK_STRING;
            bool mine = named && strcasecmp(name->text, prog->name) == 0;
            bool ancestor = false;
            for (program *p = prog->parent; named && !mine && p; p = p->parent)
                ancestor |= strcasecmp(name->text, p->name) == 0;
            if (ancestor) {
                error_at(name->loc, "END PROGRAM %s expected before END PROGRAM %s", prog->name, name->text);
                ended = true;
                break;
            }
            next_token();
            next_token();
            next_token();
            if (!mine)
                error_at(P.last.loc, "END PROGRAM names '%s'", prog->name);
            expect_period();
            ended = true;
            break;
        }
        if (!at_kind(TOK_EOF)) {
            syntax_error();
            skip_to_period();
            continue;
        }
        break;
    }
    P.prog = saved;
    if (saved) {
        lexer_set_decimal_comma(P.lex, saved->decimal_comma);
        lexer_set_debugging(P.lex, saved->debugging_mode || cobcy_options.debugging_lines);
    }
    if (!ended && parent) {
        /* Without END PROGRAM a program is not nested: its "children" follow it. */
        prog->parent = NULL;
    }
    return prog;
}

static void collect(program *prog, vec *out)
{
    vec_push(out, prog);
    if (prog->parent)
        return;
    vec children = prog->children;
    prog->children.count = 0;
    prog->children.items = NULL;
    prog->children.capacity = 0;
    for (size_t i = 0; i < children.count; i++) {
        program *child = VEC_AT(children, i);
        if (child->parent)
            vec_push(&prog->children, child);
        else
            collect(child, out);
    }
}

vec parse_source(const char *path)
{
    vec result = { 0 };
    memset(&P, 0, sizeof P);
    P.lex = lexer_open(path);
    if (!P.lex) {
        fprintf(stderr, "cobcy: cannot open '%s'\n", path);
        return result;
    }
    lexer_set_debugging(P.lex, cobcy_options.debugging_lines);
    while (!at_kind(TOK_EOF)) {
        if (!at_identification()) {
            syntax_error();
            break;
        }
        program *prog = parse_program(NULL);
        collect(prog, &result);
    }
    return result;
}
