/* ACCEPT, DISPLAY, MOVE, the arithmetic statements, COMPUTE and
 * INITIALIZE. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

static accept_source pending_accept_source = ACCEPT_CONSOLE;
static symbol *display_target;
static bool display_no_advancing;
static bool rounded;

typedef struct divide_context {
    anvil_block_t *merge;
} divide_context;

static divide_context *divides;
static size_t divide_count;

static anvil_value_t *console(void)
{
    return rt_call(RT_CONSOLE, NULL, 0);
}

void sem_accept_source(accept_source source)
{
    pending_accept_source = source;
}

void sem_accept(void)
{
    static const runtime_function clock_functions[] = {
        [ACCEPT_DATE] = RT_ACCEPT_DATE,
        [ACCEPT_DAY] = RT_ACCEPT_DAY,
        [ACCEPT_WEEKDAY] = RT_ACCEPT_WEEKDAY,
        [ACCEPT_TIME] = RT_ACCEPT_TIME,
    };
    size_t count;
    stack_entry *items = pop_list(&count);
    for (size_t i = 0; i < count; i++) {
        symbol *item = lookup_data(items[i].text);
        if (!item)
            continue;
        if (pending_accept_source == ACCEPT_CONSOLE && item->kind == SYM_VARIABLE && picture_is_numeric(&item->pic) &&
            item_is_writable(item)) {
            anvil_value_t *args[] = { data_address(item), picture_value(item) };
            rt_call(item->pic.kind == PIC_INTEGER ? RT_ACCEPT_INT : RT_ACCEPT_FLOAT, args, 2);
            continue;
        }
        if (pending_accept_source == ACCEPT_CONSOLE) {
            /* One line per item (cob_read_begin, cob_read_end), its
             * fields by position as in a record. */
            anvil_value_t *file = console();
            rt_call(RT_READ_BEGIN, &file, 1);
            read_item(file, item);
            rt_call(RT_READ_END, &file, 1);
            continue;
        }
        if (item->kind != SYM_VARIABLE || !picture_is_numeric(&item->pic)) {
            cob_error("ACCEPT ... FROM DATE, DAY, DAY-OF-WEEK or TIME needs a numeric item");
            continue;
        }
        store_numeric(item, rt_call(clock_functions[pending_accept_source], NULL, 0));
    }
    free_list(items, count);
    pending_accept_source = ACCEPT_CONSOLE;
}

void sem_display_upon(void)
{
    stack_entry name = pop_token();
    symbol *target = symbol_find(name.text ? name.text : "");
    if (!target || target->kind != SYM_FILE)
        cob_error("DISPLAY UPON needs a file or a special name");
    else if (file_is_keyed(target->file))
        cob_error("DISPLAY UPON a relative or indexed file");
    else
        display_target = target;
    free_token(&name);
}

void sem_display_upon_console(void)
{
    display_target = NULL;
}

void sem_display_no_advancing(void)
{
    display_no_advancing = true;
}

void sem_display(void)
{
    size_t count;
    stack_entry *args = pop_list(&count);
    anvil_value_t *file = display_target ? file_handle(display_target->file) : console();
    for (size_t i = 0; i < count; i++) {
        if (args[i].kind == SE_IDENTIFIER) {
            symbol *item = lookup_data(args[i].text);
            if (item)
                write_item(file, item);
            continue;
        }
        const char *text = constant_text(&args[i]);
        anvil_value_t *write_args[] = { file, cg_string(text), cg_i32((int32_t)strlen(text)) };
        rt_call(RT_WRITE_TEXT, write_args, 3);
    }
    if (!display_no_advancing) {
        anvil_value_t *write_args[] = { file, cg_string("\n"), cg_i32(1) };
        rt_call(RT_WRITE_TEXT, write_args, 3);
    }
    display_no_advancing = false;
    display_target = NULL;
    free_list(args, count);
}

void sem_move(void)
{
    size_t count;
    stack_entry *targets = pop_list(&count);
    stack_entry source_entry = pop_token();
    operand source;
    if (operand_from_entry(&source_entry, &source)) {
        for (size_t i = 0; i < count; i++) {
            symbol *target = lookup_variable(targets[i].text);
            if (target)
                move_operand(&source, target);
        }
    }
    free_token(&source_entry);
    free_list(targets, count);
}

void sem_rounded(void)
{
    rounded = true;
}

/* A quotient keeps its fraction, as COBOL's intermediate results do (17 / 5
 * is 3.4): the store into the target drops what its picture does not hold.
 * `integer_quotient`: the quotient goes straight into an integer item without
 * ROUNDED, so integer operands divide exactly in i64 (a double holds only
 * 15 digits exactly) to the same truncated value. */
static anvil_value_t *combine(operator_kind op, anvil_value_t *left, anvil_value_t *right, bool integer_quotient)
{
    bool is_float = anvil_value_get_type(left) == cg.f64 || anvil_value_get_type(right) == cg.f64;
    if (op == OP_DIVIDE && integer_quotient && !is_float)
        return divide_integers(left, right);
    is_float |= op == OP_DIVIDE;
    if (is_float) {
        left = convert_numeric(left, CLASS_FLOAT);
        right = convert_numeric(right, CLASS_FLOAT);
    }
    switch (op) {
    case OP_ADD:
        return is_float ? anvil_build_fadd(cg.ctx, left, right, "sum") : anvil_build_add(cg.ctx, left, right, "sum");
    case OP_SUBTRACT:
        return is_float ? anvil_build_fsub(cg.ctx, left, right, "difference") : anvil_build_sub(cg.ctx, left, right, "difference");
    case OP_MULTIPLY:
        return is_float ? anvil_build_fmul(cg.ctx, left, right, "product") : anvil_build_mul(cg.ctx, left, right, "product");
    default:
        return anvil_build_fdiv(cg.ctx, left, right, "quotient");
    }
}

/* The value stored into `target`: rounded to its decimals for ROUNDED. */
static void store_result(const symbol *target, anvil_value_t *value, bool round)
{
    if (round)
        value = round_value(convert_numeric(value, CLASS_FLOAT), target->pic.digits_after);
    store_numeric(target, value);
}

static anvil_value_t *numeric_operand(const stack_entry *entry, bool as_float)
{
    operand op;
    if (!operand_from_entry(entry, &op))
        return cg_i64(0);
    anvil_value_t *value = operand_value(&op);
    return as_float ? convert_numeric(value, CLASS_FLOAT) : value;
}

/* target OP= source for each target (or GIVING = target OP source).  The
 * operands come off the stack in the order of the statement's grammar: the
 * source first (`source_first`), or the targets first (a list, or after
 * DIVIDE ... BY the single dividend, `single_target`). */
static void arithmetic(bool source_first, bool single_target, operator_kind op, bool divide)
{
    stack_entry giving_entry = pop_token();
    stack_entry source_entry;
    stack_entry *targets;
    size_t count;
    if (source_first) {
        source_entry = pop_token();
        if (single_target) {
            targets = xcalloc(1, sizeof *targets);
            targets[0] = pop_token();
            count = 1;
        } else {
            targets = pop_list(&count);
        }
    } else {
        targets = pop_list(&count);
        source_entry = pop_token();
    }
    bool round = rounded;
    rounded = false;
    symbol *giving = NULL;
    if (giving_entry.kind == SE_IDENTIFIER)
        giving = lookup_variable(giving_entry.text);
    else if (single_target)
        cob_error("DIVIDE ... BY needs GIVING");
    else
        for (size_t i = 0; i < count; i++)
            if (targets[i].kind != SE_IDENTIFIER)
                cob_error("a literal receives the result only with GIVING");
    if (giving && count > 1)
        cob_error("GIVING stores one result: one operand goes before it");
    anvil_value_t *source = numeric_operand(&source_entry, round);

    anvil_block_t *size_error = NULL;
    if (divide) {
        anvil_block_t *ok = cg_block("divide");
        size_error = cg_block("size_error");
        anvil_build_br_cond(cg.ctx, is_zero(source), size_error, ok);
        cg_set_block(ok);
        divides = xrealloc(divides, (divide_count + 1) * sizeof *divides);
        divides[divide_count++].merge = cg_block("divided");
    }
    for (size_t i = 0; i < count; i++) {
        symbol *target = giving ? giving : targets[i].kind == SE_IDENTIFIER ? lookup_variable(targets[i].text) : NULL;
        if (target)
            store_result(target, combine(op, numeric_operand(&targets[i], round), source, !round && target->pic.kind == PIC_INTEGER), round);
    }
    if (divide) {
        anvil_build_br(cg.ctx, divides[divide_count - 1].merge);
        cg_set_block(size_error);
    }
    free_token(&giving_entry);
    free_token(&source_entry);
    free_list(targets, count);
}

void sem_arithmetic(bool source_first, operator_kind op)
{
    arithmetic(source_first, false, op, false);
}

/* DIVIDE a INTO b stores b / a in b (or the GIVING item); DIVIDE a BY b
 * GIVING c stores a / b in c (`divide_by`: the dividend comes first).  The
 * ON SIZE ERROR clause (taken for a zero divisor) is left the current
 * block; sem_divide_end joins it with the division. */
static bool divide_by;

void sem_divide_operands(bool by)
{
    divide_by = by;
}

void sem_divide(void)
{
    arithmetic(divide_by, divide_by, OP_DIVIDE, true);
}

void sem_divide_end(void)
{
    if (!divide_count)
        return;
    anvil_block_t *merge = divides[--divide_count].merge;
    anvil_build_br(cg.ctx, merge);
    cg_set_block(merge);
    if (!divide_count) {
        free(divides);
        divides = NULL;
    }
}

/* COMPUTE: precedence climbing over the expression's tokens.  A zero
 * divisor skips the store (a size error, as in DIVIDE). */
typedef struct expression {
    stack_entry *tokens;
    size_t count;
    size_t next;
    bool as_float;
    anvil_block_t *skip;
    bool failed;
} expression;

static anvil_value_t *parse_sum(expression *e);

static bool next_is(const expression *e, operator_kind op)
{
    return e->next < e->count && e->tokens[e->next].kind == SE_OPERATOR && e->tokens[e->next].op == op;
}

static anvil_value_t *parse_factor(expression *e)
{
    if (e->next >= e->count) {
        cob_error("incomplete COMPUTE expression");
        e->failed = true;
        return cg_i64(0);
    }
    if (next_is(e, OP_SUBTRACT) || next_is(e, OP_ADD)) {
        bool negate = next_is(e, OP_SUBTRACT);
        e->next++;
        anvil_value_t *value = parse_factor(e);
        if (!negate)
            return value;
        return anvil_value_get_type(value) == cg.f64 ? anvil_build_fneg(cg.ctx, value, "negated")
                                                     : anvil_build_sub(cg.ctx, cg_i64(0), value, "negated");
    }
    if (next_is(e, OP_LPAREN)) {
        e->next++;
        anvil_value_t *value = parse_sum(e);
        if (!next_is(e, OP_RPAREN)) {
            cob_error("')' expected in COMPUTE expression");
            e->failed = true;
        } else
            e->next++;
        return value;
    }
    const stack_entry *token = &e->tokens[e->next++];
    if (token->kind == SE_OPERATOR) {
        cob_error("operand expected in COMPUTE expression");
        e->failed = true;
        return cg_i64(0);
    }
    return numeric_operand(token, e->as_float);
}

static anvil_value_t *parse_product(expression *e)
{
    anvil_value_t *value = parse_factor(e);
    while (next_is(e, OP_MULTIPLY) || next_is(e, OP_DIVIDE)) {
        operator_kind op = e->tokens[e->next++].op;
        anvil_value_t *right = parse_factor(e);
        if (op == OP_DIVIDE) {
            if (!e->skip)
                e->skip = cg_block("size_error");
            anvil_block_t *ok = cg_block("divide");
            anvil_build_br_cond(cg.ctx, is_zero(right), e->skip, ok);
            cg_set_block(ok);
        }
        value = combine(op, value, right, false);
    }
    return value;
}

static anvil_value_t *parse_sum(expression *e)
{
    anvil_value_t *value = parse_product(e);
    while (next_is(e, OP_ADD) || next_is(e, OP_SUBTRACT)) {
        operator_kind op = e->tokens[e->next++].op;
        value = combine(op, value, parse_product(e), false);
    }
    return value;
}

void sem_compute(void)
{
    size_t count;
    stack_entry *tokens = pop_list(&count);
    bool round = rounded;
    rounded = false;
    symbol *target = NULL;
    if (count < 3 || tokens[0].kind != SE_IDENTIFIER || tokens[1].kind != SE_OPERATOR || tokens[1].op != OP_EQUAL)
        cob_error("malformed COMPUTE statement");
    else
        target = lookup_variable(tokens[0].text);
    if (target) {
        expression e = { tokens, count, 2, round, NULL, false };
        anvil_value_t *value = parse_sum(&e);
        if (e.next != e.count && !e.failed)
            cob_error("unexpected token in COMPUTE expression");
        store_result(target, value, round);
        if (e.skip) {
            anvil_block_t *done = cg_block("computed");
            anvil_build_br(cg.ctx, done);
            cg_set_block(e.skip);
            anvil_build_br(cg.ctx, done);
            cg_set_block(done);
        }
    }
    free_list(tokens, count);
}

static void initialize_item(symbol *item)
{
    if (item->kind == SYM_RECORD) {
        for (size_t i = 0; i < item->child_count; i++)
            initialize_item(item->children[i]);
        return;
    }
    if (picture_is_numeric(&item->pic)) {
        store_numeric(item, cg_i64(0));
        return;
    }
    if (!item_is_writable(item))
        return;
    anvil_value_t *args[] = { data_address(item), cg_i32((int32_t)item->pic.size), cg_string(" "), cg_i32(1) };
    rt_call(RT_MOVE_ALNUM, args, 4);
}

void sem_initialize(void)
{
    size_t count;
    stack_entry *items = pop_list(&count);
    for (size_t i = 0; i < count; i++) {
        if (items[i].kind != SE_IDENTIFIER)
            continue;
        symbol *item = lookup_data(items[i].text);
        if (item)
            initialize_item(item);
    }
    free_list(items, count);
}
