/* The procedure division: sections, paragraphs, sentences and statements. */
#include "parser.h"

#include <stdlib.h>
#include <string.h>

/* The section being parsed: an unqualified paragraph name that several
 * sections define means the one in the referring section. */
static section *current_section;

static stmt *new_stmt(stmt_kind kind, location loc)
{
    stmt *s = xcalloc(1, sizeof *s);
    s->kind = kind;
    s->loc = loc;
    return s;
}

static void end_scope(const char *terminator)
{
    accept_word(terminator);
}

/* A conditional phrase: [lead] word [tail], and its NOT form. */
typedef struct phrase {
    const char *lead;
    const char *word;
    const char *tail;
} phrase;

static const phrase size_error_phrase = { "on", "size", "error" };
static const phrase at_end_phrase = { "at", "end", NULL };
static const phrase invalid_key_phrase = { NULL, "invalid", "key" };
static const phrase overflow_phrase = { "on", "overflow", NULL };
static const phrase exception_phrase = { "on", "exception", NULL };

static int phrase_length(const phrase *p, int i)
{
    int n = i;
    if (p->lead && at_word_n(n, p->lead))
        n++;
    if (!at_word_n(n, p->word))
        return 0;
    n++;
    if (p->tail) {
        if (strcmp(p->word, "size") == 0) {
            if (!at_word_n(n, p->tail))
                return 0;
        }
        if (at_word_n(n, p->tail))
            n++;
    }
    return n - i;
}

static void skip_tokens(int n)
{
    for (int i = 0; i < n; i++)
        next_token();
}

static bool parse_phrases(stmt *s, const phrase *p, const phrase *also)
{
    bool any = false;
    for (;;) {
        int n = phrase_length(p, 0);
        if (!n && also)
            n = phrase_length(also, 0);
        if (n) {
            skip_tokens(n);
            s->has_on = true;
            parse_statements(&s->on);
            any = true;
            continue;
        }
        if (at_word("not")) {
            n = phrase_length(p, 1);
            if (!n && also)
                n = phrase_length(also, 1);
            if (n) {
                skip_tokens(n + 1);
                s->has_not_on = true;
                parse_statements(&s->not_on);
                any = true;
                continue;
            }
        }
        return any;
    }
}

static arith_target *new_target(ref *r)
{
    arith_target *t = xcalloc(1, sizeof *t);
    t->target = r;
    t->rounded = accept_word("rounded");
    return t;
}

static bool is_literal_ref(const ref *r)
{
    return r && r->kind == REF_LITERAL;
}

static void parse_targets(vec *targets, bool allow_rounded)
{
    while (at_ref() && !P.recovering) {
        ref *r = parse_ref();
        if (!r)
            continue;
        if (allow_rounded)
            vec_push(targets, new_target(r));
        else {
            arith_target *t = xcalloc(1, sizeof *t);
            t->target = r;
            vec_push(targets, t);
        }
    }
}

static void check_targets(const stmt *s)
{
    for (size_t i = 0; i < s->u.arith.targets.count; i++) {
        arith_target *t = VEC_AT(s->u.arith.targets, i);
        if (is_literal_ref(t->target))
            error_at(t->target->loc, s->u.arith.giving ? "a literal cannot receive the result of GIVING"
                                                       : "a literal receives the result only with GIVING");
    }
}

/* GIVING: the one operand parsed before it (`before`) is the second operand, the items after it receive the result. */
static void parse_giving(stmt *s, vec *before)
{
    if (before->count != 1)
        error_at(s->loc, "GIVING stores one result: one operand goes before it");
    else
        s->u.arith.second = expr_of_ref(((arith_target *)VEC_AT(*before, 0))->target);
    s->u.arith.giving = true;
    parse_targets(&s->u.arith.targets, true);
}

static stmt *parse_add_subtract(bool add)
{
    stmt *s = new_stmt(ST_ARITHMETIC, next_token().loc);
    s->u.arith.op = add ? ARITH_ADD : ARITH_SUBTRACT;
    if (accept_word("corresponding") || accept_word("corr")) {
        s->u.arith.corresponding = true;
        ref *source = parse_item_ref();
        if (!source)
            return s;
        vec_push(&s->u.arith.operands, expr_of_ref(source));
        expect_word(add ? "to" : "from");
        parse_targets(&s->u.arith.targets, true);
    } else {
        while (at_ref() && !at_word("to") && !at_word("from") && !at_word("giving") && !P.recovering)
            vec_push(&s->u.arith.operands, parse_expr());
        if (accept_word(add ? "to" : "from")) {
            vec targets = { 0 };
            parse_targets(&targets, true);
            if (accept_word("giving"))
                parse_giving(s, &targets);
            else
                s->u.arith.targets = targets;
        } else if (add && accept_word("giving")) {
            s->u.arith.giving = true;
            parse_targets(&s->u.arith.targets, true);
        } else
            syntax_error();
    }
    check_targets(s);
    parse_phrases(s, &size_error_phrase, NULL);
    end_scope(add ? "end-add" : "end-subtract");
    return s;
}

static stmt *parse_multiply(void)
{
    stmt *s = new_stmt(ST_ARITHMETIC, next_token().loc);
    s->u.arith.op = ARITH_MULTIPLY;
    vec_push(&s->u.arith.operands, parse_expr());
    expect_word("by");
    vec targets = { 0 };
    parse_targets(&targets, true);
    if (accept_word("giving"))
        parse_giving(s, &targets);
    else
        s->u.arith.targets = targets;
    check_targets(s);
    parse_phrases(s, &size_error_phrase, NULL);
    end_scope("end-multiply");
    return s;
}

static stmt *parse_divide(void)
{
    stmt *s = new_stmt(ST_ARITHMETIC, next_token().loc);
    s->u.arith.op = ARITH_DIVIDE;
    vec_push(&s->u.arith.operands, parse_expr());
    if (accept_word("by"))
        s->u.arith.by = true;
    else
        expect_word("into");
    vec targets = { 0 };
    parse_targets(&targets, true);
    if (accept_word("giving")) {
        parse_giving(s, &targets);
        if (accept_word("remainder")) {
            s->u.arith.remainder = parse_item_ref();
            if (s->u.arith.targets.count != 1)
                error_at(s->loc, "DIVIDE ... REMAINDER has one quotient");
        }
    } else {
        if (s->u.arith.by)
            error_at(s->loc, "DIVIDE ... BY needs GIVING");
        s->u.arith.targets = targets;
    }
    check_targets(s);
    parse_phrases(s, &size_error_phrase, NULL);
    end_scope("end-divide");
    return s;
}

static stmt *parse_compute(void)
{
    stmt *s = new_stmt(ST_ARITHMETIC, next_token().loc);
    s->u.arith.op = ARITH_COMPUTE;
    while (at_ref() && !P.recovering) {
        ref *r = parse_item_ref();
        if (r)
            vec_push(&s->u.arith.targets, new_target(r));
    }
    if (!accept_kind(TOK_EQUAL))
        expect_word("equal");
    s->u.arith.expression = parse_expr();
    if (at_kind(TOK_RPAREN) && !P.recovering) {
        error_at(peek(0)->loc, "')' without '(' in COMPUTE expression");
        P.recovering = true;
    }
    parse_phrases(s, &size_error_phrase, NULL);
    end_scope("end-compute");
    return s;
}

static stmt *parse_move(void)
{
    stmt *s = new_stmt(ST_MOVE, next_token().loc);
    if (accept_word("corresponding") || accept_word("corr"))
        s->u.move.corresponding = true;
    s->u.move.source = parse_ref();
    expect_word("to");
    while (at_ref() && !P.recovering) {
        ref *r = parse_item_ref();
        if (r)
            vec_push(&s->u.move.targets, r);
    }
    if (!s->u.move.targets.count && !P.recovering)
        syntax_error();
    return s;
}

static mnemonic *mnemonic_named(const char *name)
{
    return special_name(offsetof(program, mnemonics), name);
}

static bool is_screen_item(const ref *r)
{
    return r && r->kind == REF_ITEM && r->item && r->item->section == SECTION_SCREEN;
}

/* Whether the next word names a data item in scope. */
static bool at_data_name(void)
{
    token *t = peek(0);
    if (t->kind != TOK_WORD)
        return false;
    qualname q = { t->text, { 0 }, t->loc };
    return find_item(P.prog, &q, false) != NULL;
}

/* The screen phrases after an operand of DISPLAY or ACCEPT (WITH NO
 * ADVANCING is not one); NULL when there are none.  The phrase words that
 * COBOL-85 does not reserve (FULL, AUTO, BELL, PROMPT, ...) may name data:
 * such a name is the next operand unless WITH came before it. */
static screen_info *operand_phrases(void)
{
    screen_info *info = NULL;
    bool with = false;
    while (!(at_word("with") && at_word_n(1, "no")) && !at_word("no")) {
        if (!with && at_data_name())
            break;
        bool was_with = at_word("with");
        screen_info *into = info ? info : new_screen_info();
        if (!parse_screen_phrase(into, true)) {
            if (!info)
                free(into);
            break;
        }
        with |= was_with;
        info = into;
    }
    return info;
}

static stmt *parse_display(void)
{
    stmt *s = new_stmt(ST_DISPLAY, next_token().loc);
    bool screen = false;
    while (at_ref() && !P.recovering) {
        ref *r = parse_ref();
        if (!r)
            continue;
        screen_info *info = operand_phrases();
        if (!info && is_screen_item(r))
            info = new_screen_info();
        screen |= info != NULL;
        vec_push(&s->u.display.operands, r);
        vec_push(&s->u.display.screens, info);
    }
    for (size_t i = 0; screen && i < s->u.display.screens.count; i++)
        if (!VEC_AT(s->u.display.screens, i))
            s->u.display.screens.items[i] = new_screen_info();
    if (!screen)
        s->u.display.screens.count = 0;
    for (;;) {
        if (accept_word("upon")) {
            token t = next_token();
            mnemonic *m = t.kind == TOK_WORD ? mnemonic_named(t.text) : NULL;
            const char *device = m ? m->device : t.text;
            if (m && m->file) {
                s->u.display.target = DISPLAY_FILE;
                s->u.display.file = m->file;
            } else if (!strcmp(device, "syserr"))
                s->u.display.target = DISPLAY_ERROR;
            else if (!strcmp(device, "console") || !strcmp(device, "sysout") || !strcmp(device, "printer") || !strcmp(device, "crt"))
                s->u.display.target = DISPLAY_CONSOLE;
            else
                error_at(t.loc, "'%s' is not a device DISPLAY can write to", t.text);
            continue;
        }
        if (at_word("with") && at_word_n(1, "no")) {
            next_token();
        }
        if (at_word("no") && at_word_n(1, "advancing")) {
            next_token();
            next_token();
            s->u.display.no_advancing = true;
            continue;
        }
        break;
    }
    if (screen && (s->u.display.target != DISPLAY_CONSOLE || s->u.display.no_advancing))
        error_at(s->loc, "a DISPLAY on the screen (AT, LINE, COLUMN, WITH, a screen) goes UPON CRT, with no NO ADVANCING");
    /* Only an extended DISPLAY has ON EXCEPTION: a plain one leaves the
     * phrase to the statement it is in. */
    if (screen)
        parse_phrases(s, &exception_phrase, NULL);
    end_scope("end-display");
    return s;
}

static stmt *parse_accept(void)
{
    stmt *s = new_stmt(ST_ACCEPT, next_token().loc);
    if (at_kind(TOK_LPAREN)) {
        error_at(s->loc, "ACCEPT (line, column) is not supported: write ACCEPT item AT LINE l COLUMN c");
        P.recovering = true;
        return s;
    }
    if (accept_word("omitted")) {
        s->u.accept.screen = operand_phrases();
        if (!s->u.accept.screen)
            s->u.accept.screen = new_screen_info();
    } else {
        s->u.accept.target = parse_item_ref();
        s->u.accept.screen = operand_phrases();
        if (!s->u.accept.screen && is_screen_item(s->u.accept.target))
            s->u.accept.screen = new_screen_info();
    }
    if (!s->u.accept.screen && accept_word("from")) {
        token t = next_token();
        if (!strcmp(t.text, "date"))
            s->u.accept.source = accept_word("yyyymmdd") ? ACCEPT_DATE_YYYYMMDD : ACCEPT_DATE;
        else if (!strcmp(t.text, "day"))
            s->u.accept.source = accept_word("yyyyddd") ? ACCEPT_DAY_YYYYDDD : ACCEPT_DAY;
        else if (!strcmp(t.text, "day-of-week"))
            s->u.accept.source = ACCEPT_DAY_OF_WEEK;
        else if (!strcmp(t.text, "time"))
            s->u.accept.source = ACCEPT_TIME;
        else if (!strcmp(t.text, "lines"))
            s->u.accept.source = ACCEPT_LINES;
        else if (!strcmp(t.text, "columns"))
            s->u.accept.source = ACCEPT_COLUMNS;
        else if (!strcmp(t.text, "escape") && accept_word("key"))
            s->u.accept.source = ACCEPT_ESCAPE_KEY;
        else if (!strcmp(t.text, "console") || !strcmp(t.text, "sysin") || mnemonic_named(t.text))
            s->u.accept.source = ACCEPT_CONSOLE;
        else
            error_at(t.loc, "ACCEPT FROM '%s' is not supported", t.text);
    }
    parse_phrases(s, &exception_phrase, NULL);
    end_scope("end-accept");
    return s;
}

static procref *parse_procref(void)
{
    token t = next_token();
    if ((t.kind != TOK_WORD && t.kind != TOK_NUMBER) || (t.kind == TOK_WORD && is_reserved(t.text))) {
        syntax_error_at(&t);
        return NULL;
    }
    procref *p = xcalloc(1, sizeof *p);
    p->name = t.text;
    p->loc = t.loc;
    p->from = current_section;
    if ((at_word("of") || at_word("in")) && (peek(1)->kind == TOK_WORD || peek(1)->kind == TOK_NUMBER)) {
        next_token();
        p->qualifier = next_token().text;
    }
    vec_push(&P.prog->procedure_refs, p);
    return p;
}

/* The position after an operand and its parenthesized subscripts. */
static int after_operand(void)
{
    int i = 1;
    /* Its qualifiers (OF or IN and a name), then its subscripts or reference modification. */
    while (peek(i)->kind == TOK_WORD && (!strcmp(peek(i)->text, "of") || !strcmp(peek(i)->text, "in")) && peek(i + 1)->kind == TOK_WORD)
        i += 2;
    if (peek(i)->kind != TOK_LPAREN)
        return i;
    int depth = 0;
    for (; i < LOOKAHEAD_MAX - 1; i++) {
        token *t = peek(i);
        if (t->kind == TOK_EOF || t->kind == TOK_PERIOD)
            return i;
        if (t->kind == TOK_LPAREN)
            depth++;
        else if (t->kind == TOK_RPAREN && --depth == 0)
            return i + 1;
    }
    return i;
}

static bool at_procedure_name(void)
{
    token *t = peek(0);
    if (t->kind == TOK_NUMBER)
        return !at_word_n(1, "times") && strchr(t->text, '.') == NULL && t->text[0] != '-' && t->text[0] != '+';
    if (t->kind != TOK_WORD || is_reserved(t->text))
        return false;
    /* A user word after PERFORM is a procedure name unless it is the count of an inline PERFORM ("PERFORM n
     * TIMES"): an item and a paragraph may share a name (they are of different name classes). */
    return !at_word_n(after_operand(), "times");
}

/* A relation of an item to a value, for cobcy's extensions of VARYING. */
static cond *item_relation(ref *item, relation rel, expr *value)
{
    cond *c = xcalloc(1, sizeof *c);
    c->kind = COND_RELATION;
    c->loc = value->loc;
    c->subject = expr_of_ref(item);
    c->relation = rel;
    c->object = value;
    return c;
}

/* VARYING x FROM a [BY b] UNTIL c; cobcy's extensions TO n (UNTIL x > n)
 * and WHILE c (UNTIL NOT c). */
static void parse_varying(vec *out)
{
    perform_varying *v = xcalloc(1, sizeof *v);
    v->variable = parse_item_ref();
    expect_word("from");
    v->from = parse_expr();
    expr *limit = NULL;
    if (accept_word("to"))
        limit = parse_expr();
    if (accept_word("by"))
        v->by = parse_expr();
    if (limit && v->variable)
        v->until = item_relation(v->variable, REL_GREATER, limit);
    else if (accept_word("while")) {
        cond *c = xcalloc(1, sizeof *c);
        c->kind = COND_NOT;
        c->left = parse_cond();
        c->loc = c->left->loc;
        v->until = c;
    } else {
        expect_word("until");
        v->until = parse_cond();
    }
    vec_push(out, v);
}

static void parse_perform_options(stmt *s)
{
    if (accept_word("with") || at_word("test")) {
        expect_word("test");
        if (accept_word("after"))
            s->u.perform.test_after = true;
        else
            expect_word("before");
    }
    if (accept_word("until")) {
        s->u.perform.kind = PERFORM_UNTIL;
        s->u.perform.until = parse_cond();
        return;
    }
    if (accept_word("varying")) {
        s->u.perform.kind = PERFORM_VARYING;
        parse_varying(&s->u.perform.varying);
        while (accept_word("after"))
            parse_varying(&s->u.perform.varying);
        return;
    }
    if (at_ref()) {
        s->u.perform.times = parse_expr();
        expect_word("times");
        s->u.perform.kind = PERFORM_TIMES;
    }
}


static stmt *parse_perform(void)
{
    stmt *s = new_stmt(ST_PERFORM, next_token().loc);
    if (at_procedure_name()) {
        s->u.perform.from = parse_procref();
        if (accept_word("thru") || accept_word("through"))
            s->u.perform.thru = parse_procref();
        bool times_follows = at_ref() && at_word_n(after_operand(), "times");
        if (at_word("with") || at_word("test") || at_word("until") || at_word("varying") || times_follows)
            parse_perform_options(s);
        return s;
    }
    s->u.perform.is_inline = true;
    parse_perform_options(s);
    parse_statements(&s->u.perform.body);
    if (!P.recovering)
        expect_word("end-perform");
    return s;
}

/* A branch of IF or ELSE, or a SEARCH WHEN: statements, or NEXT SENTENCE alone (COBOL-85 makes it the whole
 * branch). */
static void parse_branch(vec *out)
{
    parse_statements(out);
    for (size_t i = 0; out->count > 1 && i < out->count; i++) {
        stmt *n = VEC_AT(*out, i);
        if (n->kind == ST_NEXT_SENTENCE) {
            error_at(n->loc, "NEXT SENTENCE is a branch of its own: no statement goes with it");
            break;
        }
    }
}

/* IF, and ELSIF, cobcy's extension: ELSE IF without its own END-IF. */
static stmt *parse_if_rest(location loc, bool elsif)
{
    stmt *s = new_stmt(ST_IF, loc);
    s->u.if_.condition = parse_cond();
    accept_word("then");
    parse_branch(&s->u.if_.then_part);
    if (at_word("elsif")) {
        location at = next_token().loc;
        vec_push(&s->u.if_.else_part, parse_if_rest(at, true));
        if (!elsif)
            end_scope("end-if");
        return s;
    }
    if (accept_word("else"))
        parse_branch(&s->u.if_.else_part);
    if (!elsif)
        end_scope("end-if");
    return s;
}

static stmt *parse_if(void)
{
    return parse_if_rest(next_token().loc, false);
}

/* An EVALUATE subject: TRUE, FALSE, a condition or a value. */
static bool at_condition_start(void)
{
    /* A subject is a condition when, scanning to the next ALSO/WHEN, a
     * relational operator, a class or sign word, AND, OR or NOT appears. */
    for (int i = 0; i < LOOKAHEAD_MAX - 1; i++) {
        token *t = peek(i);
        if (t->kind == TOK_EOF || t->kind == TOK_PERIOD)
            return false;
        if (t->kind == TOK_WORD && (!strcmp(t->text, "also") || !strcmp(t->text, "when")))
            return false;
        if (is_condition_token(t) || (t->kind == TOK_WORD && !strcmp(t->text, "is")))
            return true;
    }
    return false;
}

static stmt *parse_evaluate(void)
{
    stmt *s = new_stmt(ST_EVALUATE, next_token().loc);
    do {
        evaluate_subject *subject = xcalloc(1, sizeof *subject);
        if (accept_word("true"))
            subject->kind = EVAL_TRUE;
        else if (accept_word("false"))
            subject->kind = EVAL_FALSE;
        else if (at_condition_start()) {
            subject->kind = EVAL_CONDITION;
            subject->condition = parse_cond();
        } else {
            subject->value = parse_expr();
            subject->kind = EVAL_VALUE;
            if (is_condition_name(subject->value)) {
                cond *c = xcalloc(1, sizeof *c);
                c->kind = COND_NAME;
                c->loc = subject->value->loc;
                c->name = subject->value->operand;
                subject->kind = EVAL_CONDITION;
                subject->condition = c;
            }
        }
        vec_push(&s->u.evaluate.subjects, subject);
    } while (accept_word("also") && !P.recovering);

    while (at_word("when") && !P.recovering) {
        next_token();
        if (accept_word("other")) {
            parse_statements(&s->u.evaluate.other);
            break;
        }
        evaluate_when *when = xcalloc(1, sizeof *when);
        for (;;) {
            vec *objects = xcalloc(1, sizeof *objects);
            for (size_t i = 0; i < s->u.evaluate.subjects.count && !P.recovering; i++) {
                evaluate_subject *subject = VEC_AT(s->u.evaluate.subjects, i);
                evaluate_object *object = xcalloc(1, sizeof *object);
                if (i > 0)
                    expect_word("also");
                if (accept_word("any"))
                    object->kind = EVAL_ANY;
                else if (accept_word("true"))
                    object->kind = EVAL_TRUE;
                else if (accept_word("false"))
                    object->kind = EVAL_FALSE;
                else if (subject->kind != EVAL_VALUE) {
                    object->kind = EVAL_CONDITION;
                    object->condition = parse_cond();
                } else {
                    object->kind = EVAL_VALUE;
                    object->negated = accept_word("not");
                    object->value = parse_expr();
                    if (accept_word("thru") || accept_word("through"))
                        object->thru = parse_expr();
                }
                vec_push(objects, object);
            }
            vec_push(&when->alternatives, objects);
            if (at_word("when") && !at_word_n(1, "other")) {
                /* Several WHEN lines share the statements that follow. */
                next_token();
                continue;
            }
            break;
        }
        parse_statements(&when->statements);
        vec_push(&s->u.evaluate.whens, when);
    }
    end_scope("end-evaluate");
    return s;
}

static file_def *parse_file_name(void)
{
    token t = next_token();
    if (t.kind != TOK_WORD) {
        syntax_error_at(&t);
        return NULL;
    }
    file_def *f = find_file(P.prog, t.text);
    if (!f)
        error_at(t.loc, "'%s' is not a file", t.text);
    return f;
}

static data_item *parse_record_name(file_def **file)
{
    location loc = peek(0)->loc;
    qualname q = parse_qualname();
    data_item *item = find_item(P.prog, &q, false);
    if (item && item->level == 1 && item->file) {
        *file = item->file;
        return item;
    }
    error_at(loc, "'%s' is not a record of a file", q.name);
    return NULL;
}

/* An open mode (INPUT, OUTPUT, EXTEND, I-O) as COB_OPEN_*; -1 when none is here. */
static int accept_open_mode(void)
{
    static const char *const modes[] = { "input", "output", "extend", "i-o", NULL };
    static const int mode_values[] = { COB_OPEN_INPUT, COB_OPEN_OUTPUT, COB_OPEN_EXTEND, COB_OPEN_IO };
    int mode = accept_one(modes);
    return mode < 0 ? -1 : mode_values[mode];
}

static stmt *parse_open(void)
{
    stmt *s = new_stmt(ST_OPEN, next_token().loc);
    int mode;
    bool any = false;
    while ((mode = accept_open_mode()) >= 0) {
        while (at_user_word()) {
            open_file *o = xcalloc(1, sizeof *o);
            o->mode = mode;
            o->file = parse_file_name();
            if (o->file)
                vec_push(&s->u.open.files, o);
            if (accept_word("with")) {
                expect_word("no");
                expect_word("rewind");
                o->no_rewind = true;
            } else
                accept_word("reversed");
        }
        any = true;
    }
    if (!any)
        syntax_error();
    return s;
}

static stmt *parse_close(void)
{
    stmt *s = new_stmt(ST_CLOSE, next_token().loc);
    while (at_user_word()) {
        file_def *f = parse_file_name();
        intptr_t option = COB_CLOSE_NORMAL;
        if (accept_word("reel") || accept_word("unit")) {
            option = COB_CLOSE_REEL;
            if (accept_word("for"))
                expect_word("removal");
            else if (accept_word("with")) {
                expect_word("no");
                expect_word("rewind");
            }
        } else if (accept_word("with") || at_word("lock") || at_word("no")) {
            if (accept_word("lock"))
                option = COB_CLOSE_LOCK;
            else {
                expect_word("no");
                expect_word("rewind");
                option = COB_CLOSE_NO_REWIND;
            }
        }
        if (f) {
            vec_push(&s->u.close.files, f);
            vec_push(&s->u.close.options, (void *)option);
        }
    }
    if (!s->u.close.files.count && !P.recovering)
        syntax_error();
    return s;
}

static stmt *parse_read(void)
{
    stmt *s = new_stmt(ST_READ, next_token().loc);
    token *t = peek(0);
    file_def *f = t->kind == TOK_WORD ? find_file(P.prog, t->text) : NULL;
    if (f)
        next_token();
    else
        parse_record_name(&f);
    s->u.read.file = f;
    s->u.read.how = -1;
    if (accept_word("next"))
        s->u.read.how = COB_READ_NEXT;
    else if (accept_word("previous"))
        s->u.read.how = COB_READ_PREVIOUS;
    accept_word("record");
    if (accept_word("into"))
        s->u.read.into = parse_item_ref();
    if (accept_word("with")) {
        if (!accept_word("lock")) {
            expect_word("no");
            expect_word("lock");
        }
    }
    if (accept_word("key")) {
        accept_word("is");
        qualname q = parse_qualname();
        s->u.read.key = lookup_item(&q);
    }
    parse_phrases(s, &at_end_phrase, &invalid_key_phrase);
    end_scope("end-read");
    return s;
}

/* WRITE ADVANCING a mnemonic name: of TOP or channel 1, the top of the next page; of CSP (suppress spacing), no
 * advance (0 lines); of channels 2 to 12, which a carriage-control tape would place, the top of the page too, with a
 * warning; of any other device, an error. */
static void advancing_mnemonic(stmt *s, const mnemonic *m, bool before, location at)
{
    const char *device = m->device;
    bool channel = device[0] == 'c' && device[1] >= '0' && device[1] <= '9';
    if (!strcmp(device, "csp")) {
        s->u.write.advancing = before ? COB_ADVANCE_BEFORE : COB_ADVANCE_AFTER;
        return;
    }
    if (channel && strcmp(device, "c01") != 0)
        warning_at(at, "'%s' is channel %s of the carriage-control tape: the top of the page is taken", m->name, device + 1);
    else if (!channel && strcmp(device, "top") != 0) {
        error_at(at, "ADVANCING '%s': its device is no printer channel (TOP, C01 to C12, CSP)", m->name);
        return;
    }
    s->u.write.advancing = before ? COB_ADVANCE_BEFORE_PAGE : COB_ADVANCE_AFTER_PAGE;
}

static stmt *parse_write(bool rewrite)
{
    stmt *s = new_stmt(rewrite ? ST_REWRITE : ST_WRITE, next_token().loc);
    s->u.write.record = parse_record_name(&s->u.write.file);
    if (accept_word("from"))
        s->u.write.from = parse_ref();
    if (!rewrite && (at_word("before") || at_word("after"))) {
        bool before = next_token().text[0] == 'b';
        accept_word("advancing");
        if (accept_word("page")) {
            s->u.write.advancing = before ? COB_ADVANCE_BEFORE_PAGE : COB_ADVANCE_AFTER_PAGE;
        } else {
            token *t = peek(0);
            mnemonic *m = t->kind == TOK_WORD ? mnemonic_named(t->text) : NULL;
            if (m) {
                location at = next_token().loc;
                advancing_mnemonic(s, m, before, at);
            } else {
                s->u.write.advancing = before ? COB_ADVANCE_BEFORE : COB_ADVANCE_AFTER;
                s->u.write.lines = parse_expr();
                if (!accept_word("lines"))
                    accept_word("line");
            }
        }
        if (s->u.write.file)
            s->u.write.file->print_file = true;
    }
    if (at_word("at") && (at_word_n(1, "end-of-page") || at_word_n(1, "eop")))
        error_at(peek(0)->loc, "END-OF-PAGE needs LINAGE, which is not supported");
    parse_phrases(s, &invalid_key_phrase, NULL);
    end_scope(rewrite ? "end-rewrite" : "end-write");
    return s;
}

static stmt *parse_delete(void)
{
    stmt *s = new_stmt(ST_DELETE, next_token().loc);
    s->u.del.file = parse_file_name();
    accept_word("record");
    parse_phrases(s, &invalid_key_phrase, NULL);
    end_scope("end-delete");
    return s;
}

static stmt *parse_start(void)
{
    stmt *s = new_stmt(ST_START, next_token().loc);
    s->u.start.file = parse_file_name();
    s->u.start.relation = COB_START_EQUAL;
    if (accept_word("key")) {
        location loc = peek(0)->loc;
        relation rel;
        bool negated;
        if (parse_relation(&rel, &negated)) {
            /* The relations START has: =, >, <, >=, <=, NOT < and NOT >. */
            static const int positive[] = { [REL_EQUAL] = COB_START_EQUAL,       [REL_GREATER] = COB_START_GREATER,
                                             [REL_LESS] = COB_START_LESS,         [REL_GREATER_EQUAL] = COB_START_NOT_LESS,
                                             [REL_LESS_EQUAL] = COB_START_NOT_GREATER, [REL_NOT_EQUAL] = -1 };
            int start = positive[rel];
            if (negated)
                start = rel == REL_LESS ? COB_START_NOT_LESS : rel == REL_GREATER ? COB_START_NOT_GREATER : -1;
            if (start < 0)
                error_at(loc, "START KEY takes =, >, <, >=, <=, NOT < or NOT >");
            else
                s->u.start.relation = start;
        }
        qualname q = parse_qualname();
        s->u.start.key = lookup_item(&q);
    }
    parse_phrases(s, &invalid_key_phrase, NULL);
    end_scope("end-start");
    return s;
}

static stmt *parse_call(void)
{
    stmt *s = new_stmt(ST_CALL, next_token().loc);
    s->u.call.target = parse_ref();
    if (accept_word("using")) {
        int mode = CALL_BY_REFERENCE;
        while (!P.recovering) {
            if (accept_word("by")) {
                if (accept_word("reference"))
                    mode = CALL_BY_REFERENCE;
                else if (accept_word("content"))
                    mode = CALL_BY_CONTENT;
                else if (accept_word("value"))
                    mode = CALL_BY_VALUE;
                else
                    syntax_error();
                continue;
            }
            if (accept_word("reference")) {
                mode = CALL_BY_REFERENCE;
                continue;
            }
            if (accept_word("content")) {
                mode = CALL_BY_CONTENT;
                continue;
            }
            if (at_word("value") && !at_word_n(1, "of")) {
                next_token();
                mode = CALL_BY_VALUE;
                continue;
            }
            call_argument *a = xcalloc(1, sizeof *a);
            a->mode = mode;
            if (accept_word("omitted"))
                a->omitted = true;
            else if (at_ref()) {
                a->value = parse_ref();
                if (a->value && a->value->kind == REF_LITERAL && mode == CALL_BY_REFERENCE)
                    error_at(a->value->loc, "a literal is passed BY CONTENT or BY VALUE, not BY REFERENCE");
            }
            else {
                free(a);
                break;
            }
            vec_push(&s->u.call.arguments, a);
        }
    }
    if (accept_word("returning") || accept_word("giving"))
        s->u.call.returning = parse_item_ref();
    parse_phrases(s, &exception_phrase, &overflow_phrase);
    end_scope("end-call");
    return s;
}

static stmt *parse_cancel(void)
{
    stmt *s = new_stmt(ST_CANCEL, next_token().loc);
    while (at_ref() && !P.recovering)
        vec_push(&s->u.cancel.targets, parse_ref());
    return s;
}

static stmt *parse_go_to(void)
{
    stmt *s = new_stmt(ST_GO_TO, next_token().loc);
    accept_word("to");
    while ((peek(0)->kind == TOK_WORD && !is_reserved(peek(0)->text)) || peek(0)->kind == TOK_NUMBER) {
        procref *p = parse_procref();
        if (p)
            vec_push(&s->u.go_to.targets, p);
    }
    if (accept_word("depending")) {
        accept_word("on");
        s->u.go_to.depending = parse_item_ref();
    } else if (s->u.go_to.targets.count > 1)
        error_at(s->loc, "GO TO with several procedures needs DEPENDING ON");
    if (!s->u.go_to.targets.count && !at_kind(TOK_PERIOD))
        syntax_error();
    return s;
}

static stmt *parse_exit(void)
{
    stmt *s = new_stmt(ST_EXIT, next_token().loc);
    if (accept_word("program"))
        s->u.exit.kind = EXIT_PROGRAM;
    else if (accept_word("paragraph"))
        s->u.exit.kind = EXIT_PARAGRAPH;
    else if (accept_word("section"))
        s->u.exit.kind = EXIT_SECTION;
    else if (accept_word("perform"))
        s->u.exit.kind = accept_word("cycle") ? EXIT_PERFORM_CYCLE : EXIT_PERFORM;
    return s;
}

static stmt *parse_stop(void)
{
    stmt *s = new_stmt(ST_STOP_RUN, next_token().loc);
    if (accept_word("run")) {
        if (accept_word("returning") || accept_word("giving"))
            s->u.stop.status = parse_expr();
        return s;
    }
    if (at_literal()) {
        /* STOP literal (obsolete): the literal is shown, and the run goes on
         * (no operator to resume it). */
        stmt *display = new_stmt(ST_DISPLAY, s->loc);
        ref *r = xcalloc(1, sizeof *r);
        r->kind = REF_LITERAL;
        r->loc = s->loc;
        r->lit = parse_literal();
        vec_push(&display->u.display.operands, r);
        return display;
    }
    syntax_error();
    return s;
}

static stmt *parse_goback(void)
{
    stmt *s = new_stmt(ST_GOBACK, next_token().loc);
    if (accept_word("returning") || accept_word("giving"))
        s->u.stop.status = parse_expr();
    return s;
}

static stmt *parse_initialize(void)
{
    stmt *s = new_stmt(ST_INITIALIZE, next_token().loc);
    while (at_ref() && !at_word("replacing") && !P.recovering) {
        ref *r = parse_item_ref();
        if (r)
            vec_push(&s->u.initialize.targets, r);
    }
    if (accept_word("with")) {
        expect_word("filler");
        s->u.initialize.filler = true;
    }
    if (accept_word("replacing")) {
        static const char *const categories[] = { "alphabetic", "alphanumeric", "numeric", "alphanumeric-edited", "numeric-edited", NULL };
        static const category values[] = { CAT_ALPHABETIC, CAT_ALPHANUMERIC, CAT_NUMERIC, CAT_ALPHANUMERIC_EDITED, CAT_NUMERIC_EDITED };
        int c;
        while ((c = accept_one(categories)) >= 0) {
            accept_word("data");
            expect_word("by");
            initialize_replacing *r = xcalloc(1, sizeof *r);
            r->category = values[c];
            r->value = parse_ref();
            vec_push(&s->u.initialize.replacing, r);
        }
        if (!s->u.initialize.replacing.count)
            syntax_error();
    }
    return s;
}

static void parse_regions(vec *regions)
{
    while (at_word("before") || at_word("after")) {
        inspect_region *r = xcalloc(1, sizeof *r);
        r->after = next_token().text[0] == 'a';
        accept_word("initial");
        r->delimiter = parse_ref();
        vec_push(regions, r);
    }
}

/* A TALLYING counter: an identifier (its qualifiers, subscripts and
 * reference modification) followed by FOR. */
static bool at_counter(void)
{
    if (!at_ref() || peek(0)->kind != TOK_WORD)
        return false;
    int i = 1;
    while (i < LOOKAHEAD_MAX - 2 && peek(i)->kind == TOK_WORD && (!strcmp(peek(i)->text, "of") || !strcmp(peek(i)->text, "in")) &&
           peek(i + 1)->kind == TOK_WORD)
        i += 2;
    int depth = 0;
    for (; i < LOOKAHEAD_MAX - 1 && (depth > 0 || peek(i)->kind == TOK_LPAREN); i++) {
        token_kind kind = peek(i)->kind;
        if (kind == TOK_EOF || kind == TOK_PERIOD)
            return false;
        depth += kind == TOK_LPAREN ? 1 : kind == TOK_RPAREN ? -1 : 0;
    }
    return i < LOOKAHEAD_MAX && depth == 0 && peek(i)->kind == TOK_WORD && !strcmp(peek(i)->text, "for");
}

static bool at_inspect_keyword(void)
{
    return at_word("all") || at_word("leading") || at_word("first") || at_word("characters");
}

static stmt *parse_inspect(void)
{
    stmt *s = new_stmt(ST_INSPECT, next_token().loc);
    s->u.inspect.target = parse_item_ref();
    if (accept_word("tallying")) {
        while (at_counter() && !P.recovering) {
            ref *counter = parse_item_ref();
            expect_word("for");
            for (;;) {
                if (accept_word("characters")) {
                    inspect_phrase *p = xcalloc(1, sizeof *p);
                    p->mode = COB_INSPECT_CHARACTERS;
                    p->counter = counter;
                    parse_regions(&p->regions);
                    vec_push(&s->u.inspect.tallying, p);
                    continue;
                }
                if (at_word("all") || at_word("leading")) {
                    int mode = next_token().text[0] == 'a' ? COB_INSPECT_ALL : COB_INSPECT_LEADING;
                    while (at_ref() && !at_counter() && !at_inspect_keyword() && !P.recovering) {
                        inspect_phrase *p = xcalloc(1, sizeof *p);
                        p->mode = mode;
                        p->counter = counter;
                        p->pattern = parse_ref();
                        parse_regions(&p->regions);
                        vec_push(&s->u.inspect.tallying, p);
                    }
                    continue;
                }
                break;
            }
        }
        if (!s->u.inspect.tallying.count)
            syntax_error();
    }
    if (accept_word("replacing")) {
        for (;;) {
            if (accept_word("characters")) {
                expect_word("by");
                inspect_phrase *p = xcalloc(1, sizeof *p);
                p->mode = COB_INSPECT_CHARACTERS;
                p->by = parse_ref();
                parse_regions(&p->regions);
                vec_push(&s->u.inspect.replacing, p);
                continue;
            }
            if (at_word("all") || at_word("leading") || at_word("first")) {
                token t = next_token();
                int mode = t.text[0] == 'a' ? COB_INSPECT_ALL : t.text[0] == 'l' ? COB_INSPECT_LEADING : COB_INSPECT_FIRST;
                while (at_ref() && !at_inspect_keyword() && !P.recovering) {
                    inspect_phrase *p = xcalloc(1, sizeof *p);
                    p->mode = mode;
                    p->pattern = parse_ref();
                    expect_word("by");
                    p->by = parse_ref();
                    parse_regions(&p->regions);
                    vec_push(&s->u.inspect.replacing, p);
                }
                continue;
            }
            break;
        }
        if (!s->u.inspect.replacing.count)
            syntax_error();
    }
    if (accept_word("converting")) {
        s->u.inspect.converting = true;
        s->u.inspect.from = parse_ref();
        expect_word("to");
        s->u.inspect.to = parse_ref();
        parse_regions(&s->u.inspect.converting_regions);
    }
    if (!s->u.inspect.tallying.count && !s->u.inspect.replacing.count && !s->u.inspect.converting && !P.recovering)
        syntax_error();
    return s;
}

static stmt *parse_string(void)
{
    stmt *s = new_stmt(ST_STRING, next_token().loc);
    while (at_ref() && !at_word("into") && !P.recovering) {
        size_t first = s->u.string.sources.count;
        while (at_ref() && !at_word("delimited") && !at_word("into") && !P.recovering) {
            string_source *src = xcalloc(1, sizeof *src);
            src->source = parse_ref();
            vec_push(&s->u.string.sources, src);
        }
        ref *delimiter = NULL;
        if (accept_word("delimited")) {
            accept_word("by");
            if (!accept_word("size"))
                delimiter = parse_ref();
        }
        for (size_t i = first; i < s->u.string.sources.count; i++)
            ((string_source *)VEC_AT(s->u.string.sources, i))->delimiter = delimiter;
    }
    if (!s->u.string.sources.count)
        error_at(peek(0)->loc, "STRING takes at least one sending operand");
    expect_word("into");
    s->u.string.target = parse_item_ref();
    if (accept_word("with") || at_word("pointer")) {
        expect_word("pointer");
        s->u.string.pointer = parse_item_ref();
    }
    parse_phrases(s, &overflow_phrase, NULL);
    end_scope("end-string");
    return s;
}

static stmt *parse_unstring(void)
{
    stmt *s = new_stmt(ST_UNSTRING, next_token().loc);
    s->u.unstring.source = parse_item_ref();
    if (accept_word("delimited")) {
        accept_word("by");
        do {
            unstring_delimiter *d = xcalloc(1, sizeof *d);
            d->all = accept_word("all");
            d->delimiter = parse_ref();
            vec_push(&s->u.unstring.delimiters, d);
        } while (accept_word("or") && !P.recovering);
    }
    expect_word("into");
    while (at_ref() && !P.recovering && !at_word("with") && !at_word("pointer") && !at_word("tallying")) {
        unstring_target *t = xcalloc(1, sizeof *t);
        t->target = parse_item_ref();
        if (accept_word("delimiter")) {
            accept_word("in");
            t->delimiter = parse_item_ref();
        }
        if (accept_word("count")) {
            accept_word("in");
            t->count = parse_item_ref();
        }
        vec_push(&s->u.unstring.targets, t);
    }
    if (!s->u.unstring.targets.count)
        error_at(peek(0)->loc, "UNSTRING takes at least one receiving item");
    if (accept_word("with") || at_word("pointer")) {
        expect_word("pointer");
        s->u.unstring.pointer = parse_item_ref();
    }
    if (accept_word("tallying")) {
        accept_word("in");
        s->u.unstring.tallying = parse_item_ref();
    }
    parse_phrases(s, &overflow_phrase, NULL);
    end_scope("end-unstring");
    return s;
}

static stmt *parse_set(void)
{
    stmt *s = new_stmt(ST_SET, next_token().loc);
    if (at_word("address")) {
        error_at(s->loc, "SET ADDRESS OF is not supported");
        P.recovering = true;
        return s;
    }
    while (at_ref() && !at_word("to") && !at_word("up") && !at_word("down") && !P.recovering) {
        token *t = peek(0);
        if (t->kind == TOK_WORD && mnemonic_named(t->text)) {
            error_at(t->loc, "SET of a switch is not supported");
            P.recovering = true;
            return s;
        }
        ref *r = parse_item_ref();
        if (r)
            vec_push(&s->u.set.targets, r);
    }
    if (accept_word("to")) {
        if (accept_word("true"))
            s->u.set.kind = SET_TRUE;
        else if (accept_word("false"))
            s->u.set.kind = SET_FALSE;
        else {
            s->u.set.kind = SET_TO;
            s->u.set.value = parse_expr();
        }
    } else if (accept_word("up") || accept_word("down")) {
        s->u.set.kind = P.last.text[0] == 'u' ? SET_UP : SET_DOWN;
        expect_word("by");
        s->u.set.value = parse_expr();
    } else
        syntax_error();
    return s;
}

static stmt *parse_search(void)
{
    stmt *s = new_stmt(ST_SEARCH, next_token().loc);
    s->u.search.all = accept_word("all");
    s->u.search.table = parse_table_ref();
    if (accept_word("varying"))
        s->u.search.varying = parse_item_ref();
    parse_phrases(s, &at_end_phrase, NULL);
    while (accept_word("when") && !P.recovering) {
        search_when *w = xcalloc(1, sizeof *w);
        w->condition = parse_cond();
        parse_branch(&w->statements);
        vec_push(&s->u.search.whens, w);
    }
    if (!s->u.search.whens.count && !P.recovering)
        error_at(s->loc, "SEARCH needs WHEN");
    end_scope("end-search");
    return s;
}

static void parse_file_list(vec *out)
{
    while (at_user_word()) {
        file_def *f = parse_file_name();
        if (f)
            vec_push(out, f);
    }
}

/* SORT and MERGE alike: a MERGE sorts its inputs, which are in order already, stably in the order USING names them
 * (records of equal keys come in that order, as the standard's MERGE gives them). */
static stmt *parse_sort(bool merge)
{
    stmt *s = new_stmt(ST_SORT, next_token().loc);
    s->u.sort.file = parse_file_name();
    while (accept_word("on") || at_word("ascending") || at_word("descending")) {
        bool descending = next_token().text[0] == 'd';
        accept_word("key");
        accept_word("is");
        while (at_user_word()) {
            sort_key *k = xcalloc(1, sizeof *k);
            k->descending = descending;
            k->key = parse_item_ref();
            vec_push(&s->u.sort.keys, k);
        }
    }
    if (accept_word("with") || at_word("duplicates")) {
        expect_word("duplicates");
        accept_word("in");
        accept_word("order");
    }
    if (accept_word("collating")) {
        expect_word("sequence");
        accept_word("is");
        next_token();
    }
    if (accept_word("input")) {
        expect_word("procedure");
        accept_word("is");
        s->u.sort.input_from = parse_procref();
        if (accept_word("thru") || accept_word("through"))
            s->u.sort.input_thru = parse_procref();
    } else if (accept_word("using"))
        parse_file_list(&s->u.sort.using_files);
    else
        syntax_error();
    if (accept_word("output")) {
        expect_word("procedure");
        accept_word("is");
        s->u.sort.output_from = parse_procref();
        if (accept_word("thru") || accept_word("through"))
            s->u.sort.output_thru = parse_procref();
    } else if (accept_word("giving"))
        parse_file_list(&s->u.sort.giving_files);
    else
        syntax_error();
    if (merge && s->u.sort.input_from)
        error_at(s->loc, "MERGE takes its input with USING");
    return s;
}

static stmt *parse_release(void)
{
    stmt *s = new_stmt(ST_RELEASE, next_token().loc);
    file_def *f = NULL;
    s->u.release.record = parse_record_name(&f);
    if (accept_word("from"))
        s->u.release.from = parse_ref();
    return s;
}

static stmt *parse_return(void)
{
    stmt *s = new_stmt(ST_RETURN, next_token().loc);
    s->u.ret.file = parse_file_name();
    accept_word("record");
    if (accept_word("into"))
        s->u.ret.into = parse_item_ref();
    parse_phrases(s, &at_end_phrase, NULL);
    end_scope("end-return");
    return s;
}

typedef stmt *(*statement_parser)(void);

static stmt *parse_add(void)
{
    return parse_add_subtract(true);
}

static stmt *parse_subtract(void)
{
    return parse_add_subtract(false);
}

static stmt *parse_write_statement(void)
{
    return parse_write(false);
}

static stmt *parse_rewrite(void)
{
    return parse_write(true);
}

static stmt *parse_sort_statement(void)
{
    return parse_sort(false);
}

static stmt *parse_merge(void)
{
    return parse_sort(true);
}

static stmt *parse_continue(void)
{
    return new_stmt(ST_CONTINUE, next_token().loc);
}

static stmt *parse_next_sentence(void)
{
    stmt *s = new_stmt(ST_NEXT_SENTENCE, next_token().loc);
    next_token();
    return s;
}

/* ALTER p TO [PROCEED TO] q ...: p is a paragraph of one GO TO. */
static stmt *parse_alter(void)
{
    stmt *s = new_stmt(ST_ALTER, next_token().loc);
    while ((peek(0)->kind == TOK_WORD && !is_reserved(peek(0)->text)) || peek(0)->kind == TOK_NUMBER) {
        procref *from = parse_procref();
        expect_word("to");
        if (accept_word("proceed"))
            expect_word("to");
        procref *to = parse_procref();
        if (!from || !to)
            break;
        vec_push(&s->u.alter.from, from);
        vec_push(&s->u.alter.to, to);
    }
    if (!s->u.alter.from.count)
        syntax_error();
    return s;
}

/* The verbs and their statements' parsers; ENTRY, a verb, has none (it is not supported). */
static const struct {
    const char *verb;
    statement_parser parse;
} parsers[] = {
        { "accept", parse_accept },     { "alter", parse_alter },     { "add", parse_add },         { "call", parse_call },
        { "cancel", parse_cancel },     { "close", parse_close },     { "compute", parse_compute },
        { "continue", parse_continue }, { "delete", parse_delete },   { "display", parse_display },
        { "divide", parse_divide },     { "evaluate", parse_evaluate }, { "exit", parse_exit },
        { "go", parse_go_to },          { "goback", parse_goback },   { "if", parse_if },
        { "initialize", parse_initialize }, { "inspect", parse_inspect }, { "merge", parse_merge },
        { "move", parse_move },         { "multiply", parse_multiply }, { "next", parse_next_sentence },
        { "open", parse_open },         { "perform", parse_perform }, { "read", parse_read },
        { "release", parse_release },   { "return", parse_return },   { "rewrite", parse_rewrite },
        { "search", parse_search },     { "set", parse_set },         { "sort", parse_sort_statement },
        { "start", parse_start },       { "stop", parse_stop },       { "string", parse_string },
        { "subtract", parse_subtract }, { "unstring", parse_unstring }, { "write", parse_write_statement },
        { "entry", NULL },
};

bool is_verb(const char *word)
{
    for (size_t i = 0; i < sizeof parsers / sizeof parsers[0]; i++)
        if (!strcmp(word, parsers[i].verb))
            return true;
    return false;
}

static stmt *parse_statement(void)
{
    token *t = peek(0);
    for (size_t i = 0; i < sizeof parsers / sizeof parsers[0]; i++)
        if (!strcmp(t->text, parsers[i].verb) && parsers[i].parse)
            return parsers[i].parse();
    error_at(t->loc, "%s is not supported", t->text);
    P.recovering = true;
    return NULL;
}

void parse_statements(vec *out)
{
    while (!P.recovering) {
        token *t = peek(0);
        if (t->kind != TOK_WORD || !is_verb(t->text))
            return;
        if (!strcmp(t->text, "next") && !at_word_n(1, "sentence"))
            return;
        stmt *s = parse_statement();
        if (!s)
            return;
        vec_push(out, s);
    }
}

static section *new_section(const char *name, location loc)
{
    section *s = xcalloc(1, sizeof *s);
    s->name = name ? xstrdup(name) : NULL;
    s->loc = loc;
    s->use_mode = -1;
    vec_push(&P.prog->sections, s);
    return s;
}

static paragraph *new_paragraph(section *sec, const char *name, location loc)
{
    paragraph *p = xcalloc(1, sizeof *p);
    p->name = name ? xstrdup(name) : NULL;
    p->loc = loc;
    p->section = sec;
    vec_push(&sec->paragraphs, p);
    return p;
}

static bool at_end_of_procedure(void)
{
    return at_kind(TOK_EOF) || (at_word("end") && (at_word_n(1, "program") || at_word_n(1, "declaratives"))) || at_identification();
}

static bool at_section_header(void)
{
    token *t = peek(0);
    return (t->kind == TOK_WORD || t->kind == TOK_NUMBER) && at_word_n(1, "section") && !(t->kind == TOK_WORD && is_verb(t->text));
}

static bool at_paragraph_header(void)
{
    token *t = peek(0);
    if (peek(1)->kind != TOK_PERIOD)
        return false;
    if (t->kind == TOK_NUMBER)
        return strchr(t->text, '.') == NULL && t->text[0] != '-' && t->text[0] != '+';
    return t->kind == TOK_WORD && !is_reserved(t->text);
}

static void parse_use(section *sec)
{
    next_token();
    if (accept_word("global"))
        error_at(P.last.loc, "USE GLOBAL is not supported: a USE procedure serves only its own program");
    accept_word("after");
    accept_word("standard");
    if (!accept_word("exception"))
        expect_word("error");
    expect_word("procedure");
    accept_word("on");
    sec->use_error = true;
    int mode = accept_open_mode();
    if (mode >= 0)
        sec->use_mode = mode;
    else {
        while (at_user_word()) {
            file_def *f = parse_file_name();
            if (f) {
                vec_push(&sec->use_files, f);
                if (f->use_section)
                    error_at(P.last.loc, "file '%s' has two USE procedures", f->name);
                f->use_section = sec;
            }
        }
        if (!sec->use_files.count)
            syntax_error();
    }
    expect_period();
}

static void parse_sentences(bool declaratives)
{
    section *sec = NULL;
    paragraph *para = NULL;
    current_section = NULL;
    while (!at_end_of_procedure()) {
        if (P.recovering)
            skip_to_period();
        if (at_end_of_procedure())
            break;
        if (at_section_header()) {
            token name = next_token();
            next_token();
            if (at_kind(TOK_NUMBER))
                next_token();
            expect_period();
            sec = new_section(name.text, name.loc);
            sec->declarative = declaratives;
            current_section = sec;
            para = NULL;
            if (declaratives) {
                if (at_word("use"))
                    parse_use(sec);
                else
                    error_at(name.loc, "a declarative section starts with USE");
            }
            continue;
        }
        if (at_paragraph_header()) {
            token name = next_token();
            next_token();
            if (!sec) {
                if (declaratives)
                    error_at(name.loc, "the declaratives start with a section");
                sec = new_section(NULL, name.loc);
                current_section = sec;
            }
            para = new_paragraph(sec, name.text, name.loc);
            continue;
        }
        if (!sec) {
            sec = new_section(NULL, peek(0)->loc);
            current_section = sec;
        }
        if (!para)
            para = new_paragraph(sec, NULL, peek(0)->loc);
        sentence *sent = xcalloc(1, sizeof *sent);
        sent->loc = peek(0)->loc;
        parse_statements(&sent->statements);
        if (!P.recovering && !at_kind(TOK_PERIOD)) {
            token *t = peek(0);
            if (t->kind == TOK_WORD && (!strncmp(t->text, "end-", 4) || !strcmp(t->text, "else") || !strcmp(t->text, "when")))
                error_at(t->loc, "%s without a matching statement", t->text);
            else
                syntax_error();
            P.recovering = true;
        }
        if (P.recovering)
            skip_to_period();
        else
            next_token();
        vec_push(&para->sentences, sent);
    }
}

static void resolve_procedure_refs(program *prog)
{
    for (size_t i = 0; i < prog->procedure_refs.count; i++) {
        procref *r = VEC_AT(prog->procedure_refs, i);
        section *found_section = NULL;
        vec paragraphs = { 0 };
        for (size_t s = 0; s < prog->sections.count; s++) {
            section *sec = VEC_AT(prog->sections, s);
            if (!r->qualifier && sec->name && !strcmp(sec->name, r->name))
                found_section = sec;
            if (r->qualifier && !(sec->name && !strcmp(sec->name, r->qualifier)))
                continue;
            for (size_t p = 0; p < sec->paragraphs.count; p++) {
                paragraph *para = VEC_AT(sec->paragraphs, p);
                if (para->name && !strcmp(para->name, r->name))
                    vec_push(&paragraphs, para);
            }
        }
        if (found_section && paragraphs.count)
            error_at(r->loc, "'%s' is both a section and a paragraph", r->name);
        else if (found_section)
            r->section = found_section;
        else if (paragraphs.count == 1)
            r->paragraph = VEC_AT(paragraphs, 0);
        else if (paragraphs.count > 1) {
            /* Unqualified, a paragraph name of several sections means the one in
             * the referring section. */
            for (size_t p = 0; p < paragraphs.count; p++)
                if (((paragraph *)VEC_AT(paragraphs, p))->section == r->from)
                    r->paragraph = VEC_AT(paragraphs, p);
            if (!r->paragraph)
                error_at(r->loc, "procedure '%s' is ambiguous: qualify it with OF section", r->name);
        } else
            error_at(r->loc, "procedure '%s' is not defined", r->name);
        free(paragraphs.items);
    }
}

void parse_procedure_division(void)
{
    program *prog = P.prog;
    if (accept_word("using")) {
        int mode = CALL_BY_REFERENCE;
        while (!P.recovering) {
            if (accept_word("by")) {
                if (accept_word("value"))
                    mode = CALL_BY_VALUE;
                else {
                    expect_word("reference");
                    mode = CALL_BY_REFERENCE;
                }
                continue;
            }
            if (!at_user_word())
                break;
            using_param *u = xcalloc(1, sizeof *u);
            u->mode = mode;
            u->name = parse_qualname();
            u->item = resolve_item(prog, &u->name);
            if (u->item && (u->item->section != SECTION_LINKAGE || u->item->level != 1))
                error_at(u->name.loc, "'%s' in USING is not a level-01 or 77 LINKAGE SECTION item", u->name.name);
            vec_push(&prog->using_params, u);
        }
    }
    if (prog->crt_status) {
        prog->crt_status_item = resolve_item(prog, prog->crt_status);
        data_item *status = prog->crt_status_item;
        if (status && (status->category != CAT_NUMERIC || status->scale != 0 || status->digits < 4))
            error_at(prog->crt_status->loc, "the CRT STATUS item is an integer of 4 digits or more");
    }
    if (prog->cursor) {
        prog->cursor_item = resolve_item(prog, prog->cursor);
        data_item *cursor = prog->cursor_item;
        if (cursor && (cursor->category != CAT_NUMERIC || cursor->scale != 0 || (cursor->digits != 4 && cursor->digits != 6)))
            error_at(prog->cursor->loc, "the CURSOR item is an integer of 4 digits (LLCC) or 6 (LLLCCC)");
    }
    if (accept_word("returning") || accept_word("giving")) {
        prog->returning_name = xcalloc(1, sizeof *prog->returning_name);
        *prog->returning_name = parse_qualname();
        prog->returning = resolve_item(prog, prog->returning_name);
        data_item *r = prog->returning;
        if (r && (r->category != CAT_NUMERIC || r->scale != 0 || r->digits > INT32_DIGITS || r->usage == USAGE_FLOAT || r->usage == USAGE_DOUBLE))
            error_at(prog->returning_name->loc, "RETURNING takes an integer item of at most %d digits (the program returns a C int)",
                     INT32_DIGITS);
    }
    expect_period();
    if (accept_word("declaratives")) {
        expect_period();
        parse_sentences(true);
        if (at_word("end") && at_word_n(1, "declaratives")) {
            next_token();
            next_token();
            expect_period();
        } else
            error_at(peek(0)->loc, "END DECLARATIVES expected");
    }
    parse_sentences(false);
    resolve_procedure_refs(prog);
}
