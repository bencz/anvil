/* The procedure division.  Each paragraph is an internal function returning
 * where control goes when it ends: FALL_THROUGH when it runs off its end,
 * or the number of the paragraph a GO TO names.  The statements before the
 * first paragraph name are paragraph 0.  The dispatcher, dispatch(first,
 * last), runs paragraphs from `first`, following GO TOs and falling through
 * to the next paragraph in source order, until paragraph `last` falls
 * through (or the last paragraph does).  main sets the VALUE clauses, opens
 * the special names and runs dispatch(0, NONE); PERFORM p is a call of
 * dispatch(p, p).  STOP RUN calls cob_stop_run, which closes the open files
 * and ends the program.  A GO TO to the running paragraph itself branches
 * to its start. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

enum { FALL_THROUGH = -1, NO_LAST_PARAGRAPH = -1 };

typedef struct paragraph {
    symbol *symbol;
    int32_t id;
    bool defined;
    anvil_func_t *function;
} paragraph;

typedef struct if_context {
    anvil_block_t *merge;
    anvil_block_t *otherwise;
    bool elsif_pending;
} if_context;

typedef struct loop_context {
    symbol *variable;
    stack_entry step;
    bool until;
    anvil_block_t *header;
    anvil_block_t *exit;
} loop_context;

/* A condition being combined: the OR of the AND groups seen so far, the
 * current AND group, and whether an OR comes next.  A parenthesis opens a
 * new one, combined as one operand of the enclosing one when it closes. */
typedef struct condition {
    anvil_value_t *any;
    anvil_value_t *all;
    bool next_or;
} condition;

/* Paragraphs by number (the order of first mention) and in source order. */
static paragraph **paragraphs;
static size_t paragraph_count;
static int32_t *source_order;
static size_t defined_count;
static paragraph *current;
static anvil_func_t *dispatcher;
static anvil_type_t *paragraph_type;

static if_context *ifs;
static size_t if_count;
static loop_context *loops;
static size_t loop_count;
static condition *conditions;
static size_t condition_depth;
static bool call_by_content;

static void reset_conditions(void)
{
    if (!conditions)
        conditions = xcalloc(1, sizeof *conditions);
    memset(conditions, 0, sizeof *conditions);
    condition_depth = 1;
}

static paragraph *new_paragraph(const char *name, const char *function_name)
{
    paragraph *p = xcalloc(1, sizeof *p);
    p->id = (int32_t)paragraph_count;
    p->function = anvil_func_create(cg.module, function_name, paragraph_type, ANVIL_LINK_INTERNAL);
    if (name) {
        p->symbol = symbol_add(name, SYM_LABEL);
        if (p->symbol)
            p->symbol->paragraph = p;
    }
    paragraphs = xrealloc(paragraphs, (paragraph_count + 1) * sizeof *paragraphs);
    paragraphs[paragraph_count++] = p;
    return p;
}

static void call_dispatch(int32_t first, int32_t last)
{
    anvil_value_t *args[] = { cg_i32(first), cg_i32(last) };
    anvil_build_call_checked(cg.ctx, anvil_func_get_value(dispatcher), args, 2, NULL, NULL);
}

static void begin_paragraph(paragraph *p)
{
    p->defined = true;
    source_order = xrealloc(source_order, (defined_count + 1) * sizeof *source_order);
    source_order[defined_count++] = p->id;
    cg_begin_function(p->function);
    current = p;
}

static void end_paragraph(void)
{
    anvil_build_ret(cg.ctx, cg_i32(FALL_THROUGH));
    cg_end_function();
}

void sem_start_code(void)
{
    size_t parameters;
    stack_entry *using = pop_list(&parameters);
    if (parameters)
        cob_error("PROCEDURE DIVISION USING is not supported");
    free_list(using, parameters);
    clear_stack();
    reset_conditions();
    close_records(0);
    files_finish_declarations();
    paragraph_type = anvil_type_func(cg.ctx, cg.i32, NULL, 0, false);
    anvil_type_t *dispatch_params[] = { cg.i32, cg.i32 };
    anvil_type_t *dispatch_type = anvil_type_func(cg.ctx, anvil_type_void(cg.ctx), dispatch_params, 2, false);
    dispatcher = anvil_func_create(cg.module, "cobol_dispatch", dispatch_type, ANVIL_LINK_INTERNAL);

    initialize_values();
    open_special_files();
    call_dispatch(0, NO_LAST_PARAGRAPH);
    rt_call(RT_FINISH, NULL, 0);
    anvil_build_ret(cg.ctx, cg_i32(0));
    cg_end_function();
    begin_paragraph(new_paragraph(NULL, "cobol_start"));
}

static paragraph *find_paragraph(const char *name)
{
    symbol *sym = symbol_find(name);
    if (!sym) {
        char *function_name = c_name("cobol_paragraph_", name);
        paragraph *p = new_paragraph(name, function_name);
        free(function_name);
        return p;
    }
    if (sym->kind != SYM_LABEL) {
        cob_error("'%s' is not a paragraph name", name);
        return NULL;
    }
    return sym->paragraph;
}

static paragraph *pop_paragraph(void)
{
    stack_entry name = pop_token();
    paragraph *p = name.kind == SE_IDENTIFIER ? find_paragraph(name.text) : NULL;
    if (name.kind != SE_IDENTIFIER)
        cob_error("paragraph name expected");
    free_token(&name);
    return p;
}

void sem_paragraph(void)
{
    paragraph *p = pop_paragraph();
    if (!p)
        return;
    if (p->defined) {
        cob_error("paragraph '%s' is defined twice", p->symbol->name);
        return;
    }
    end_paragraph();
    begin_paragraph(p);
}

void sem_goto(void)
{
    paragraph *p = pop_paragraph();
    if (!p)
        return;
    if (p == current)
        cg_branch(cg.body);
    else {
        anvil_build_ret(cg.ctx, cg_i32(p->id));
        cg_set_block(cg_block("unreachable"));
    }
}

void sem_stop_run(void)
{
    rt_call(RT_STOP_RUN, NULL, 0);
    anvil_build_ret(cg.ctx, cg_i32(FALL_THROUGH));
    cg_set_block(cg_block("unreachable"));
}

/* dispatch(first, last): a loop over a switch that calls the paragraph
 * numbered `next`; the paragraph after each one in source order comes from
 * a constant table (paragraph_count: none). */
static void build_dispatcher(void)
{
    anvil_value_t **following = xcalloc(paragraph_count, sizeof *following);
    for (size_t i = 0; i < paragraph_count; i++)
        following[i] = cg_i32((int32_t)paragraph_count);
    for (size_t i = 0; i + 1 < defined_count; i++)
        following[source_order[i]] = cg_i32(source_order[i + 1]);
    anvil_type_t *table_type = anvil_type_array(cg.ctx, cg.i32, paragraph_count);
    anvil_value_t *table = cg_global("cobol_dispatch_next", table_type);
    anvil_global_set_initializer(table, anvil_const_array(cg.ctx, cg.i32, following, paragraph_count));
    anvil_global_set_constant(table, true);
    free(following);

    cg_begin_function(dispatcher);
    anvil_value_t *next = cg_alloca(cg.i32, "next");
    anvil_value_t *result = cg_alloca(cg.i32, "result");
    anvil_build_store(cg.ctx, anvil_func_get_param(dispatcher, 0), next);
    anvil_block_t *loop = cg_block("dispatch");
    anvil_block_t *done = cg_block("done");
    anvil_block_t *ended = cg_block("paragraph_ended");
    anvil_build_br(cg.ctx, loop);

    cg_set_block(loop);
    anvil_value_t *number = anvil_build_load(cg.ctx, cg.i32, next, "paragraph");
    anvil_instr_t *dispatch = anvil_build_switch(cg.ctx, number, done);
    for (size_t i = 0; i < paragraph_count; i++) {
        anvil_block_t *call = cg_block("call");
        anvil_switch_add_case(dispatch, cg_i32((int32_t)i), call);
        cg_set_block(call);
        anvil_value_t *returned = NULL;
        anvil_build_call_checked(cg.ctx, anvil_func_get_value(paragraphs[i]->function), NULL, 0, "returned", &returned);
        anvil_build_store(cg.ctx, returned, result);
        anvil_build_br(cg.ctx, ended);
    }

    cg_set_block(ended);
    anvil_value_t *went = anvil_build_load(cg.ctx, cg.i32, result, "went");
    anvil_block_t *jump = cg_block("go_to");
    anvil_block_t *fell = cg_block("fell_through");
    anvil_build_br_cond(cg.ctx, anvil_build_cmp_eq(cg.ctx, went, cg_i32(FALL_THROUGH), "fell"), fell, jump);
    cg_set_block(jump);
    anvil_build_store(cg.ctx, went, next);
    anvil_build_br(cg.ctx, loop);

    cg_set_block(fell);
    anvil_value_t *finished = anvil_build_load(cg.ctx, cg.i32, next, "finished");
    anvil_block_t *advance = cg_block("advance");
    anvil_build_br_cond(cg.ctx, anvil_build_cmp_eq(cg.ctx, finished, anvil_func_get_param(dispatcher, 1), "last"), done, advance);
    cg_set_block(advance);
    anvil_value_t *indices[] = { cg_i32(0), finished };
    anvil_value_t *slot = anvil_build_gep(cg.ctx, table_type, table, indices, 2, "following");
    anvil_build_store(cg.ctx, anvil_build_load(cg.ctx, cg.i32, slot, "following"), next);
    anvil_build_br(cg.ctx, loop);

    cg_set_block(done);
    anvil_build_ret_void(cg.ctx);
    cg_end_function();
}

void sem_end_code(void)
{
    end_paragraph();
    for (size_t i = 0; i < paragraph_count; i++)
        if (!paragraphs[i]->defined)
            cob_error("paragraph '%s' is not defined", paragraphs[i]->symbol->name);
    if (!cob_error_occurred())
        build_dispatcher();
    for (size_t i = 0; i < paragraph_count; i++)
        free(paragraphs[i]);
    free(paragraphs);
    paragraphs = NULL;
    paragraph_count = 0;
    free(source_order);
    source_order = NULL;
    defined_count = 0;
    free(ifs);
    ifs = NULL;
    free(loops);
    loops = NULL;
    free(conditions);
    conditions = NULL;
}

static void add_condition(anvil_value_t *value)
{
    condition *c = &conditions[condition_depth - 1];
    if (c->next_or && c->all) {
        c->any = c->any ? anvil_build_or(cg.ctx, c->any, c->all, "or") : c->all;
        c->all = NULL;
    }
    c->all = c->all ? anvil_build_and(cg.ctx, c->all, value, "and") : value;
    c->next_or = false;
}

/* AND binds tighter than OR. */
static anvil_value_t *finish_condition(condition *c)
{
    anvil_value_t *any = c->any;
    if (c->all)
        any = any ? anvil_build_or(cg.ctx, any, c->all, "or") : c->all;
    return any ? any : anvil_const_i1(cg.ctx, false);
}

void sem_condition_open(void)
{
    conditions = xrealloc(conditions, (condition_depth + 1) * sizeof *conditions);
    memset(&conditions[condition_depth++], 0, sizeof *conditions);
}

void sem_condition_close(void)
{
    if (condition_depth < 2) {
        cob_error("')' without '(' in a condition");
        return;
    }
    anvil_value_t *group = finish_condition(&conditions[--condition_depth]);
    add_condition(group);
}

/* The pending condition as one i1; the next one starts empty. */
static anvil_value_t *take_condition(void)
{
    if (condition_depth != 1)
        cob_error("unbalanced parentheses in a condition");
    anvil_value_t *value = finish_condition(&conditions[0]);
    reset_conditions();
    return value;
}

void sem_connect(void)
{
    stack_entry connector = pop_token();
    conditions[condition_depth - 1].next_or = connector.text && strcmp(connector.text, "or") == 0;
    free_token(&connector);
}

static anvil_value_t *compare_numbers(const char *relation, anvil_value_t *left, anvil_value_t *right)
{
    bool is_float = anvil_value_get_type(left) == cg.f64 || anvil_value_get_type(right) == cg.f64;
    if (is_float) {
        static const struct {
            const char *relation;
            anvil_fcmp_pred_t predicate;
        } predicates[] = {
            { "=", ANVIL_FCMP_OEQ }, { "<>", ANVIL_FCMP_UNE }, { "<", ANVIL_FCMP_OLT },
            { "<=", ANVIL_FCMP_OLE }, { ">", ANVIL_FCMP_OGT }, { ">=", ANVIL_FCMP_OGE },
        };
        left = convert_numeric(left, CLASS_FLOAT);
        right = convert_numeric(right, CLASS_FLOAT);
        for (size_t i = 0; i < sizeof predicates / sizeof predicates[0]; i++)
            if (strcmp(relation, predicates[i].relation) == 0)
                return anvil_build_fcmp(cg.ctx, predicates[i].predicate, left, right, "compare");
    }
    if (strcmp(relation, "=") == 0)
        return anvil_build_cmp_eq(cg.ctx, left, right, "compare");
    if (strcmp(relation, "<>") == 0)
        return anvil_build_cmp_ne(cg.ctx, left, right, "compare");
    if (strcmp(relation, "<") == 0)
        return anvil_build_cmp_lt(cg.ctx, left, right, "compare");
    if (strcmp(relation, "<=") == 0)
        return anvil_build_cmp_le(cg.ctx, left, right, "compare");
    if (strcmp(relation, ">") == 0)
        return anvil_build_cmp_gt(cg.ctx, left, right, "compare");
    return anvil_build_cmp_ge(cg.ctx, left, right, "compare");
}

static anvil_value_t *compare_operands(const operand *left, const char *relation, const operand *right)
{
    if ((left->cls == CLASS_ALNUM) != (right->cls == CLASS_ALNUM)) {
        cob_error("comparison of a numeric and an alphanumeric operand");
        return anvil_const_i1(cg.ctx, false);
    }
    if (left->cls != CLASS_ALNUM)
        return compare_numbers(relation, operand_value(left), operand_value(right));
    anvil_value_t *args[] = { alnum_pointer(left), alnum_length(left), alnum_pointer(right), alnum_length(right) };
    anvil_value_t *order = rt_call(RT_COMPARE_ALNUM, args, 4);
    return compare_numbers(relation, order, cg_i32(0));
}

void sem_condition(void)
{
    stack_entry last = pop_token();
    if (last.kind == SE_CLASS) {
        stack_entry subject = pop_token();
        operand op;
        if (operand_from_entry(&subject, &op)) {
            if (op.cls != CLASS_ALNUM)
                cob_error("an ALPHABETIC test needs an alphanumeric operand");
            int32_t which = strcmp(last.text, "alphabetic-upper") == 0   ? COB_ALPHABETIC_UPPER
                            : strcmp(last.text, "alphabetic-lower") == 0 ? COB_ALPHABETIC_LOWER
                                                                          : COB_ALPHABETIC;
            anvil_value_t *args[] = { alnum_pointer(&op), alnum_length(&op), cg_i32(which) };
            add_condition(anvil_build_cmp_ne(cg.ctx, rt_call(RT_IS_ALPHABETIC, args, 3), cg_i32(0), "alphabetic"));
        } else
            add_condition(anvil_const_i1(cg.ctx, false));
        free_token(&subject);
        free_token(&last);
        return;
    }
    stack_entry relation = pop_token();
    stack_entry first = pop_token();
    operand left;
    operand right;
    if (relation.kind == SE_RELATION && operand_from_entry(&first, &left) && operand_from_entry(&last, &right))
        add_condition(compare_operands(&left, relation.text, &right));
    else
        add_condition(anvil_const_i1(cg.ctx, false));
    free_token(&first);
    free_token(&relation);
    free_token(&last);
}

void sem_if_begin(void)
{
    reset_conditions();
}

void sem_if_condition(void)
{
    anvil_value_t *value = take_condition();
    if (!if_count || !ifs[if_count - 1].elsif_pending) {
        ifs = xrealloc(ifs, (if_count + 1) * sizeof *ifs);
        ifs[if_count].merge = cg_block("end_if");
        if_count++;
    }
    if_context *ctx = &ifs[if_count - 1];
    ctx->elsif_pending = false;
    anvil_block_t *then = cg_block("then");
    ctx->otherwise = cg_block("else");
    anvil_build_br_cond(cg.ctx, value, then, ctx->otherwise);
    cg_set_block(then);
}

void sem_elsif_begin(void)
{
    if_context *ctx = &ifs[if_count - 1];
    anvil_build_br(cg.ctx, ctx->merge);
    cg_set_block(ctx->otherwise);
    ctx->otherwise = NULL;
    ctx->elsif_pending = true;
    reset_conditions();
}

void sem_else(void)
{
    if_context *ctx = &ifs[if_count - 1];
    anvil_build_br(cg.ctx, ctx->merge);
    cg_set_block(ctx->otherwise);
    ctx->otherwise = NULL;
}

void sem_if_end(void)
{
    if_context *ctx = &ifs[--if_count];
    anvil_build_br(cg.ctx, ctx->merge);
    if (ctx->otherwise) {
        cg_set_block(ctx->otherwise);
        anvil_build_br(cg.ctx, ctx->merge);
    }
    cg_set_block(ctx->merge);
}

void sem_loop_begin(void)
{
    loops = xrealloc(loops, (loop_count + 1) * sizeof *loops);
    memset(&loops[loop_count], 0, sizeof loops[loop_count]);
    loop_count++;
    reset_conditions();
}

void sem_loop_init(void)
{
    loop_context *loop = &loops[loop_count - 1];
    stack_entry from = pop_token();
    stack_entry name = pop_token();
    operand initial;
    loop->variable = name.kind == SE_IDENTIFIER ? lookup_variable(name.text) : NULL;
    if (loop->variable && !picture_is_numeric(&loop->variable->pic))
        cob_error("the VARYING item '%s' is not numeric", loop->variable->name);
    if (loop->variable && operand_from_entry(&from, &initial))
        move_operand(&initial, loop->variable);
    loop->header = cg_block("loop");
    loop->exit = cg_block("loop_end");
    anvil_build_br(cg.ctx, loop->header);
    cg_set_block(loop->header);
    free_token(&from);
    free_token(&name);
}

void sem_loop_to(void)
{
    loop_context *loop = &loops[loop_count - 1];
    stack_entry last = pop_token();
    operand limit;
    if (loop->variable && operand_from_entry(&last, &limit)) {
        operand counter = item_operand(loop->variable);
        add_condition(compare_operands(&counter, "<=", &limit));
    }
    free_token(&last);
}

void sem_loop_until(void)
{
    loops[loop_count - 1].until = true;
}

void sem_loop_step(void)
{
    loop_context *loop = &loops[loop_count - 1];
    loop->step = pop_token();
    anvil_value_t *value = take_condition();
    if (loop->until)
        value = anvil_build_xor(cg.ctx, value, anvil_const_i1(cg.ctx, true), "until");
    anvil_block_t *body = cg_block("loop_body");
    anvil_build_br_cond(cg.ctx, value, body, loop->exit);
    cg_set_block(body);
}

static void close_loop(loop_context *loop)
{
    operand step;
    if (loop->variable && operand_from_entry(&loop->step, &step)) {
        operand counter = item_operand(loop->variable);
        anvil_value_t *current_value = operand_value(&counter);
        anvil_value_t *increment = operand_value(&step);
        if (anvil_value_get_type(current_value) == cg.f64 || anvil_value_get_type(increment) == cg.f64)
            store_numeric(loop->variable, anvil_build_fadd(cg.ctx, convert_numeric(current_value, CLASS_FLOAT),
                                                           convert_numeric(increment, CLASS_FLOAT), "next"));
        else
            store_numeric(loop->variable, anvil_build_add(cg.ctx, current_value, increment, "next"));
    }
    free_token(&loop->step);
    anvil_build_br(cg.ctx, loop->header);
    cg_set_block(loop->exit);
}

void sem_perform(void)
{
    stack_entry times = pop_token();
    paragraph *p = pop_paragraph();
    if (p) {
        if (times.kind == SE_INTEGER) {
            anvil_value_t *counter = cg_alloca(cg.i64, "times");
            anvil_build_store(cg.ctx, cg_i64(0), counter);
            anvil_block_t *header = cg_block("times");
            anvil_block_t *body = cg_block("times_body");
            anvil_block_t *done = cg_block("times_end");
            anvil_build_br(cg.ctx, header);
            cg_set_block(header);
            anvil_value_t *count = anvil_build_load(cg.ctx, cg.i64, counter, "count");
            anvil_build_br_cond(cg.ctx, anvil_build_cmp_lt(cg.ctx, count, cg_i64(times.ival), "more"), body, done);
            cg_set_block(body);
            call_dispatch(p->id, p->id);
            anvil_value_t *again = anvil_build_load(cg.ctx, cg.i64, counter, "count");
            anvil_build_store(cg.ctx, anvil_build_add(cg.ctx, again, cg_i64(1), "count"), counter);
            anvil_build_br(cg.ctx, header);
            cg_set_block(done);
        } else
            call_dispatch(p->id, p->id);
    }
    while (loop_count)
        close_loop(&loops[--loop_count]);
    free_token(&times);
}

void sem_call_by_content(bool content)
{
    call_by_content = content;
}

/* A name CALL may use: a C identifier outside the names cobcy and its
 * run-time library define (cobol_..., cob_...). */
static bool call_name_valid(const char *name)
{
    bool valid = (*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') || *name == '_';
    for (const char *c = name; valid && *c; c++)
        valid = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_';
    return valid && strncmp(name, "cob_", 4) != 0 && strncmp(name, "cobol_", 6) != 0;
}

/* CALL "name" USING items: a call of the external function `name` with a
 * pointer to each item, or to a copy of it BY CONTENT (the only way to pass
 * ZERO or SPACE). */
void sem_call(void)
{
    size_t count;
    stack_entry *args = pop_list(&count);
    stack_entry name = pop_token();
    if (name.kind != SE_STRING) {
        cob_error("CALL needs the program name as a literal");
        goto done;
    }
    if (!call_name_valid(name.text)) {
        cob_error("CALL \"%s\": an external name is a C identifier, and names starting with cob_ or cobol_ are reserved", name.text);
        goto done;
    }
    anvil_value_t **values = xcalloc(count, sizeof *values);
    anvil_type_t **types = xcalloc(count, sizeof *types);
    for (size_t i = 0; i < count; i++) {
        types[i] = cg.pointer;
        operand op;
        symbol *item = lookup_data(args[i].text);
        if (!item)
            values[i] = anvil_const_null(cg.ctx, cg.pointer);
        else if (!call_by_content && item->figurative != FIG_NONE) {
            cob_error("ZERO and SPACE can only be passed BY CONTENT");
            values[i] = anvil_const_null(cg.ctx, cg.pointer);
        } else if (!call_by_content || item->kind == SYM_RECORD) {
            if (call_by_content)
                cob_error("a group item cannot be passed BY CONTENT");
            values[i] = cg_byte_pointer(data_address(item));
        } else if (operand_from_entry(&args[i], &op)) {
            anvil_value_t *copy;
            if (op.cls == CLASS_ALNUM) {
                int32_t length = (int32_t)op.item->pic.size;
                copy = cg_alloca(anvil_type_array(cg.ctx, cg.byte, (size_t)length), "content");
                anvil_value_t *move_args[] = { copy, cg_i32(length), alnum_pointer(&op), alnum_length(&op) };
                rt_call(RT_MOVE_ALNUM, move_args, 4);
            } else {
                anvil_value_t *value = operand_value(&op);
                copy = cg_alloca(anvil_value_get_type(value), "content");
                anvil_build_store(cg.ctx, value, copy);
            }
            values[i] = cg_byte_pointer(copy);
        } else
            values[i] = anvil_const_null(cg.ctx, cg.pointer);
    }
    anvil_value_t *callee = anvil_module_lookup_symbol(cg.module, name.text);
    if (!callee) {
        anvil_type_t *type = anvil_type_func(cg.ctx, anvil_type_void(cg.ctx), types, count, false);
        anvil_func_t *function = anvil_func_declare(cg.module, name.text, type);
        callee = function ? anvil_func_get_value(function) : NULL;
    }
    if (!callee || !anvil_build_call_checked(cg.ctx, callee, values, count, NULL, NULL))
        cob_error("CALL \"%s\" does not match its other calls or a name in the program", name.text);
    free(values);
    free(types);
done:
    free_token(&name);
    free_list(args, count);
    call_by_content = false;
}
