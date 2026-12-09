/* Programs and the procedure division.
 *
 * Each program is one function `i32 program(params...)` returning its
 * RETURN-CODE.  Paragraphs and sections are blocks of that function: a
 * paragraph falls through to the next, GO TO is a branch.  PERFORM pushes
 * a return point on a stack held in the function's frame (the end of the
 * range and the PERFORM's return number) and branches to the start of the
 * range; at the end of every paragraph and section that ends a range, the
 * current range end is compared with it, and when it is the one, the
 * return point is popped and a switch goes back after the PERFORM.  This is
 * the standard's PERFORM: a range reached by fall-through or GO TO runs on
 * past its end, a GO TO out of a range leaves its return point pending, and
 * nested and recursive PERFORMs return in order.  The control flow is not
 * reducible in general; ANVIL handles that. */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>

enum { PERFORM_DEPTH_MAX = 1024, NO_RANGE = -1 };

typedef struct return_point {
    int id;
    anvil_block_t *block;
} return_point;

static vec return_points;
static vec all_programs;
static vec external_calls;

typedef struct external_call {
    char *symbol;
    vec types;
    anvil_func_t *function;
} external_call;

typedef void (*stmt_visitor)(stmt *s, void *context);

static void walk(vec *statements, stmt_visitor visit, void *context);

static void walk_one(stmt *s, stmt_visitor visit, void *context)
{
    visit(s, context);
    walk(&s->on, visit, context);
    walk(&s->not_on, visit, context);
    switch (s->kind) {
    case ST_IF:
        walk(&s->u.if_.then_part, visit, context);
        walk(&s->u.if_.else_part, visit, context);
        break;
    case ST_EVALUATE:
        for (size_t i = 0; i < s->u.evaluate.whens.count; i++)
            walk(&((evaluate_when *)VEC_AT(s->u.evaluate.whens, i))->statements, visit, context);
        walk(&s->u.evaluate.other, visit, context);
        break;
    case ST_PERFORM:
        walk(&s->u.perform.body, visit, context);
        break;
    case ST_SEARCH:
        for (size_t i = 0; i < s->u.search.whens.count; i++)
            walk(&((search_when *)VEC_AT(s->u.search.whens, i))->statements, visit, context);
        break;
    default:
        break;
    }
}

static void walk(vec *statements, stmt_visitor visit, void *context)
{
    for (size_t i = 0; i < statements->count; i++)
        walk_one(VEC_AT(*statements, i), visit, context);
}

static void walk_program(program *prog, stmt_visitor visit, void *context)
{
    for (size_t s = 0; s < prog->sections.count; s++) {
        section *sec = VEC_AT(prog->sections, s);
        for (size_t p = 0; p < sec->paragraphs.count; p++) {
            paragraph *para = VEC_AT(sec->paragraphs, p);
            for (size_t i = 0; i < para->sentences.count; i++)
                walk(&((sentence *)VEC_AT(para->sentences, i))->statements, visit, context);
        }
    }
}

static void mark_end(const procref *from, const procref *thru)
{
    const procref *last = thru ? thru : from;
    if (!last)
        return;
    if (last->paragraph)
        last->paragraph->range_end = true;
    else if (last->section)
        last->section->range_end = true;
}

static void mark_ranges(stmt *s, void *context)
{
    (void)context;
    if (s->kind == ST_PERFORM && !s->u.perform.is_inline)
        mark_end(s->u.perform.from, s->u.perform.thru);
    if (s->kind == ST_SORT) {
        mark_end(s->u.sort.input_from, s->u.sort.input_thru);
        mark_end(s->u.sort.output_from, s->u.sort.output_thru);
    }
}

static void collect_alter(stmt *s, void *context)
{
    (void)context;
    if (s->kind != ST_ALTER)
        return;
    for (size_t i = 0; i < s->u.alter.from.count; i++) {
        procref *from = VEC_AT(s->u.alter.from, i);
        procref *to = VEC_AT(s->u.alter.to, i);
        paragraph *p = from->paragraph;
        stmt *go = NULL;
        if (p && p->sentences.count == 1) {
            sentence *only = VEC_AT(p->sentences, 0);
            if (only->statements.count == 1 && ((stmt *)VEC_AT(only->statements, 0))->kind == ST_GO_TO)
                go = VEC_AT(only->statements, 0);
        }
        if (!go || go->u.go_to.depending || go->u.go_to.targets.count > 1) {
            error_at(from->loc, "ALTER changes a paragraph that is one GO TO statement");
            continue;
        }
        if (!p->alter_state) {
            char *name = cg_symbol("altered");
            p->alter_state = anvil_module_add_global(cg.module, name, cg.i32, ANVIL_LINK_INTERNAL);
            anvil_global_set_initializer(p->alter_state, cg_i32(0));
            free(name);
            vec_push(&p->alter_targets, go->u.go_to.targets.count ? VEC_AT(go->u.go_to.targets, 0) : NULL);
        }
        vec_push(&p->alter_targets, to);
    }
}

static void collect_programs(program *prog)
{
    vec_push(&all_programs, prog);
    for (size_t i = 0; i < prog->children.count; i++)
        collect_programs(VEC_AT(prog->children, i));
}

static bool same_program_name(const char *a, const char *b)
{
    char *x = program_symbol(a);
    char *y = program_symbol(b);
    bool same = strcmp(x, y) == 0;
    free(x);
    free(y);
    return same;
}

/* The program of this source a CALL from `caller` names: one it contains,
 * a COMMON program contained in one of its ancestors, or a separately
 * compiled (outermost) program of the source. */
static program *callable_program(program *caller, const char *name)
{
    for (size_t i = 0; i < caller->children.count; i++) {
        program *child = VEC_AT(caller->children, i);
        if (same_program_name(child->name, name))
            return child;
    }
    for (program *up = caller->parent; up; up = up->parent)
        for (size_t i = 0; i < up->children.count; i++) {
            program *sibling = VEC_AT(up->children, i);
            if (sibling->common && sibling != caller && same_program_name(sibling->name, name))
                return sibling;
        }
    if (caller->recursive && same_program_name(caller->name, name))
        return caller;
    for (size_t i = 0; i < all_programs.count; i++) {
        program *p = VEC_AT(all_programs, i);
        if (!p->parent && same_program_name(p->name, name))
            return p;
    }
    return NULL;
}

/* An item passed or received BY VALUE: a 64-bit integer when it is longer than 4 bytes, else a 32-bit one. */
static anvil_type_t *by_value_type(const data_item *item)
{
    return item && item->size > (int)sizeof(int32_t) ? cg.i64 : cg.i32;
}

/* The types of the values BY VALUE passes: 32-bit and 64-bit integers. */
static bool is_value_type(const anvil_type_t *type)
{
    return type == cg.i32 || type == cg.i64;
}

static anvil_type_t *argument_type(const call_argument *a)
{
    if (a->mode != CALL_BY_VALUE || a->omitted || !a->value)
        return cg.ptr;
    if (a->value->kind == REF_ITEM)
        return by_value_type(a->value->item);
    if (a->value->kind == REF_LITERAL && a->value->lit.kind == LIT_NUMERIC && a->value->lit.digits > INT32_DIGITS)
        return cg.i64;
    return cg.i32;
}

static bool reserved_symbol(const char *symbol)
{
    return strncmp(symbol, "cob_", 4) == 0 || strncmp(symbol, "cobol_", 6) == 0 || strcmp(symbol, "main") == 0;
}

static external_call *external_named(const char *symbol)
{
    for (size_t i = 0; i < external_calls.count; i++) {
        external_call *e = VEC_AT(external_calls, i);
        if (strcmp(e->symbol, symbol) == 0)
            return e;
    }
    return NULL;
}

static void collect_call(stmt *s, void *context)
{
    program *caller = context;
    if (s->kind != ST_CALL || !s->u.call.target || s->u.call.target->kind != REF_LITERAL)
        return;
    const literal *lit = &s->u.call.target->lit;
    if (lit->kind != LIT_ALPHANUMERIC) {
        error_at(s->loc, "CALL names a program with an alphanumeric literal or item");
        return;
    }
    if (callable_program(caller, lit->bytes))
        return;
    char *symbol = program_symbol(lit->bytes);
    if (reserved_symbol(symbol)) {
        error_at(s->loc, "CALL \"%s\": names starting with cob_ or cobol_ (and main) are reserved", lit->bytes);
        free(symbol);
        return;
    }
    external_call *e = external_named(symbol);
    if (!e) {
        e = xcalloc(1, sizeof *e);
        e->symbol = symbol;
        vec_push(&external_calls, e);
    }
    for (size_t i = 0; i < s->u.call.arguments.count; i++) {
        anvil_type_t *type = argument_type(VEC_AT(s->u.call.arguments, i));
        if (i < e->types.count) {
            anvil_type_t *known = VEC_AT(e->types, i);
            if (is_value_type(known) && is_value_type(type)) {
                /* Values of either width: the program takes the wider, each CALL widens its own (call_function). */
                if (type == cg.i64)
                    e->types.items[i] = type;
            } else if (known != type)
                error_at(s->loc, "CALL \"%s\": argument %zu is passed BY VALUE in one CALL and not in another", lit->bytes, i + 1);
        } else
            vec_push(&e->types, type);
    }
}

static void collect_cancel(stmt *s, void *context)
{
    program *caller = context;
    if (s->kind != ST_CANCEL)
        return;
    for (size_t i = 0; i < s->u.cancel.targets.count; i++) {
        ref *r = VEC_AT(s->u.cancel.targets, i);
        if (r->kind == REF_LITERAL && r->lit.kind == LIT_ALPHANUMERIC) {
            program *p = callable_program(caller, r->lit.bytes);
            if (p)
                p->cancelled_used = true;
        } else
            for (size_t k = 0; k < all_programs.count; k++)
                ((program *)VEC_AT(all_programs, k))->cancelled_used = true;
    }
}

static vec program_params(program *prog)
{
    vec params = { 0 };
    for (size_t i = 0; i < prog->using_params.count; i++) {
        using_param *u = VEC_AT(prog->using_params, i);
        vec_push(&params, u->mode == CALL_BY_VALUE ? by_value_type(u->item) : cg.ptr);
    }
    return params;
}

static anvil_type_t *function_type(const vec *params)
{
    return anvil_type_func(cg.ctx, cg.i32, (anvil_type_t **)params->items, params->count, false);
}

static anvil_type_t *program_type(program *prog)
{
    vec params = program_params(prog);
    anvil_type_t *type = function_type(&params);
    free(params.items);
    return type;
}

/* Whether a program can be put back in its initial state: it is INITIAL or cancelled, or a program containing it is
 * (the programs a program contains start again with it). */
static bool resettable(const program *prog)
{
    for (const program *p = prog; p; p = p->parent)
        if (p->cancelled_used || p->initial)
            return true;
    return false;
}

static void declare_programs(void)
{
    for (size_t i = 0; i < all_programs.count; i++) {
        program *prog = VEC_AT(all_programs, i);
        if (reserved_symbol(prog->symbol)) {
            error_at(prog->loc, "program name '%s': names starting with cob_ or cobol_ (and main) are reserved", prog->name);
            continue;
        }
        /* Outermost programs are external symbols: two names that make one symbol cannot both be. */
        bool clash = false;
        for (size_t k = 0; !prog->parent && k < i; k++) {
            program *other = VEC_AT(all_programs, k);
            if (!other->parent && strcmp(other->symbol, prog->symbol) == 0) {
                error_at(prog->loc, "program name '%s' makes the symbol '%s', as '%s' does", prog->name, prog->symbol, other->name);
                clash = true;
            }
        }
        if (clash)
            continue;
        char *name = prog->parent ? cg_symbol(prog->symbol) : xstrdup(prog->symbol);
        prog->function = anvil_func_create(cg.module, name, program_type(prog), prog->parent ? ANVIL_LINK_INTERNAL : ANVIL_LINK_EXTERNAL);
        free(name);
        if (resettable(prog)) {
            char *flag = cg_symbol("cancelled");
            prog->cancel_flag = anvil_module_add_global(cg.module, flag, cg.i32, ANVIL_LINK_INTERNAL);
            anvil_global_set_initializer(prog->cancel_flag, cg_i32(0));
            free(flag);
        }
    }
    for (size_t i = 0; i < external_calls.count; i++) {
        external_call *e = VEC_AT(external_calls, i);
        anvil_type_t *type = function_type(&e->types);
        if (anvil_module_lookup_symbol(cg.module, e->symbol)) {
            error_at((location){ NULL, 0 }, "CALL \"%s\" names a program of this source with another interface", e->symbol);
            continue;
        }
        e->function = anvil_func_declare(cg.module, e->symbol, type);
    }
}

static anvil_value_t *return_code_value(void)
{
    return cg_load(cg.i32, cg_byte_pointer(cg.prog->return_code->storage), "return_code");
}

static void store_return_code(anvil_value_t *value)
{
    cg_store(value, cg_byte_pointer(cg.prog->return_code->storage));
}

/* What a called program returns: its RETURNING item, or RETURN-CODE. */
static anvil_value_t *returned_value(void)
{
    data_item *returning = cg.prog->returning;
    if (!returning)
        return return_code_value();
    ref r = { REF_ITEM, returning->loc, returning, { 0 }, NULL, NULL, { 0 }, 0, { 0 } };
    expr e = { EXPR_OPERAND, returning->loc, NULL, NULL, &r };
    return anvil_build_trunc(cg.ctx, cg_integer(&e), cg.i32, "returned");
}

/* The saved range ends of the PERFORM stack. */
static anvil_type_t *perform_stack_type(void)
{
    return anvil_type_array(cg.ctx, cg.i32, PERFORM_DEPTH_MAX);
}

/* The end of the program: STOP RUN when it runs as the main program, a
 * return to the caller otherwise. */
static void program_exit(bool stop)
{
    anvil_value_t *code = return_code_value();
    if (stop) {
        anvil_value_t *args[] = { code };
        rt_call(RT_STOP_RUN, args, 1);
        return;
    }
    anvil_block_t *as_main = cg_block("stop_main");
    anvil_block_t *called = cg_block("return_to_caller");
    cg_cond_branch(cg_load(cg.i1, cg.is_main, "is_main"), as_main, called);
    cg_set_block(as_main);
    anvil_value_t *args[] = { code };
    rt_call(RT_STOP_RUN, args, 1);
    anvil_build_ret(cg.ctx, code);
    cg_set_block(called);
    anvil_build_ret(cg.ctx, returned_value());
    cg_set_block(cg_block("after_exit"));
}

void cg_stop(stmt *s)
{
    if (s->u.stop.status) {
        operand rc = cg_item_operand(cg.prog->return_code);
        cg_compute_into(s->u.stop.status, &rc, 0);
    }
    program_exit(s->kind == ST_STOP_RUN);
}

void cg_exit(stmt *s)
{
    switch (s->u.exit.kind) {
    case EXIT_PLAIN:
        break;
    case EXIT_PROGRAM: {
        /* In a program that was not called, EXIT PROGRAM does nothing. */
        anvil_block_t *called = cg_block("exit_program");
        anvil_block_t *go_on = cg_block("exit_program_main");
        cg_cond_branch(cg_load(cg.i1, cg.is_main, "is_main"), go_on, called);
        cg_set_block(called);
        anvil_build_ret(cg.ctx, returned_value());
        cg_set_block(go_on);
        break;
    }
    case EXIT_PARAGRAPH:
        if (cg.paragraph)
            cg_branch(cg.paragraph->end_block);
        break;
    case EXIT_SECTION:
        /* To the end of the last paragraph, through its range check: a PERFORM of that paragraph returns there. */
        if (cg.section && cg.section->paragraphs.count)
            cg_branch(((paragraph *)VEC_AT(cg.section->paragraphs, cg.section->paragraphs.count - 1))->end_block);
        else if (cg.section)
            cg_branch(cg.section->end_block);
        break;
    case EXIT_PERFORM:
    case EXIT_PERFORM_CYCLE:
        if (!cg.inline_loops.count) {
            error_at(s->loc, "EXIT PERFORM outside an inline PERFORM");
            break;
        }
        {
            inline_loop *loop = VEC_AT(cg.inline_loops, cg.inline_loops.count - 1);
            cg_branch(s->u.exit.kind == EXIT_PERFORM ? loop->exit : loop->cycle);
        }
        break;
    }
}

anvil_block_t *procedure_start(const procref *p)
{
    if (p->paragraph)
        return p->paragraph->block;
    if (p->section)
        return p->section->block;
    return NULL;
}

int procedure_end_id(const procref *from, const procref *thru)
{
    const procref *last = thru ? thru : from;
    if (last->paragraph)
        return last->paragraph->id;
    if (last->section)
        return last->section->id;
    return NO_RANGE;
}

void cg_perform_range(anvil_block_t *start, int end_id)
{
    return_point *point = xcalloc(1, sizeof *point);
    point->id = cg.next_return_id++;
    point->block = cg_block("performed");
    vec_push(&return_points, point);
    anvil_value_t *depth = cg_load_i32(cg.perform_depth);
    anvil_block_t *push = cg_block("perform_push");
    anvil_block_t *overflow = cg_block("perform_overflow");
    cg_cond_branch(anvil_build_cmp_lt(cg.ctx, depth, cg_i32(PERFORM_DEPTH_MAX), "room"), push, overflow);
    cg_set_block(overflow);
    anvil_value_t *message[] = { cg_cstring("PERFORM nested too deeply") };
    rt_call(RT_FATAL, message, 1);
    anvil_build_br(cg.ctx, push);
    cg_set_block(push);
    anvil_type_t *stack_type = perform_stack_type();
    anvil_value_t *index[] = { cg_i32(0), depth };
    cg_store(cg_load_i32(cg.perform_end), anvil_build_gep(cg.ctx, stack_type, cg.perform_saved, index, 2, "saved"));
    cg_store(cg_i32(point->id), anvil_build_gep(cg.ctx, stack_type, cg.perform_return_ids, index, 2, "return_id"));
    cg_store(anvil_build_add(cg.ctx, depth, cg_i32(1), "depth"), cg.perform_depth);
    cg_store(cg_i32(end_id), cg.perform_end);
    anvil_build_br(cg.ctx, start);
    cg_set_block(point->block);
}

void cg_perform_section(section *sec)
{
    cg_perform_range(sec->block, sec->id);
}

/* At the end of a range: return to the PERFORM when this is the range the
 * innermost pending PERFORM runs. */
static void range_end_check(int id)
{
    anvil_block_t *go_on = cg_block("range_end_passed");
    anvil_value_t *end = cg_load_i32(cg.perform_end);
    cg_cond_branch(anvil_build_cmp_eq(cg.ctx, end, cg_i32(id), "range_ends"), cg.perform_return, go_on);
    cg_set_block(go_on);
}

static void build_perform_return(void)
{
    cg_set_block(cg.perform_return);
    anvil_value_t *depth = anvil_build_sub(cg.ctx, cg_load_i32(cg.perform_depth), cg_i32(1), "depth");
    cg_store(depth, cg.perform_depth);
    anvil_type_t *stack_type = perform_stack_type();
    anvil_value_t *index[] = { cg_i32(0), depth };
    cg_store(cg_load_i32(anvil_build_gep(cg.ctx, stack_type, cg.perform_saved, index, 2, "saved")), cg.perform_end);
    anvil_value_t *id = cg_load_i32(anvil_build_gep(cg.ctx, stack_type, cg.perform_return_ids, index, 2, "return_id"));
    anvil_block_t *lost = cg_block("perform_lost");
    anvil_instr_t *sw = anvil_build_switch(cg.ctx, id, lost);
    for (size_t i = 0; i < return_points.count; i++) {
        return_point *point = VEC_AT(return_points, i);
        anvil_switch_add_case(sw, cg_i32(point->id), point->block);
    }
    cg_set_block(lost);
    anvil_value_t *message[] = { cg_cstring("PERFORM return point lost") };
    rt_call(RT_FATAL, message, 1);
    anvil_build_ret(cg.ctx, cg_i32(0));
}

typedef void (*loop_body)(stmt *s);

void cg_perform_procedures(const procref *from, const procref *thru)
{
    anvil_block_t *start = procedure_start(from);
    if (start)
        cg_perform_range(start, procedure_end_id(from, thru));
}

static void perform_body_range(stmt *s)
{
    cg_perform_procedures(s->u.perform.from, s->u.perform.thru);
}

static void perform_body_inline(stmt *s)
{
    cg_statements(&s->u.perform.body);
}

static void run_body(stmt *s, loop_body body, anvil_block_t *exit, anvil_block_t *cycle)
{
    inline_loop loop = { exit, cycle };
    if (s->u.perform.is_inline)
        vec_push(&cg.inline_loops, &loop);
    body(s);
    if (s->u.perform.is_inline)
        cg.inline_loops.count--;
    anvil_build_br(cg.ctx, cycle);
}

static void varying_set(perform_varying *v, const expr *value)
{
    cg_statement_start();
    if (v->variable->item && v->variable->item->is_index_name) {
        cg_index_store(v->variable->item, cg_integer(value));
        return;
    }
    if (value->kind == EXPR_OPERAND && value->operand->kind == REF_ITEM && value->operand->item && value->operand->item->is_index_name) {
        operand target = cg_operand(v->variable);
        cg_store_integer(&target, cg_integer(value));
        return;
    }
    operand target = cg_operand(v->variable);
    if (value->kind == EXPR_OPERAND) {
        operand source = cg_operand(value->operand);
        cg_move(&source, &target);
    } else
        cg_compute_into(value, &target, 0);
}

static void varying_step(perform_varying *v)
{
    cg_statement_start();
    literal one = { LIT_NUMERIC, false, FIG_NONE, "1", 1, false, 0, 1, "1", v->variable->loc };
    ref one_ref = { REF_LITERAL, v->variable->loc, NULL, { 0 }, NULL, NULL, one, 0, { 0 } };
    expr one_expr = { EXPR_OPERAND, v->variable->loc, NULL, NULL, &one_ref };
    const expr *by = v->by ? v->by : &one_expr;
    if (v->variable->item && v->variable->item->is_index_name) {
        anvil_value_t *now = cg_index_value(v->variable->item);
        cg_index_store(v->variable->item, anvil_build_add(cg.ctx, now, cg_integer(by), "index"));
        return;
    }
    operand target = cg_operand(v->variable);
    cg_add_to(&target, by);
}

static anvil_value_t *until(cond *c)
{
    cg_statement_start();
    return cg_condition(c);
}

void cg_perform(stmt *s)
{
    loop_body body = s->u.perform.is_inline ? perform_body_inline : perform_body_range;
    if (!s->u.perform.is_inline && (!s->u.perform.from || !procedure_start(s->u.perform.from)))
        return;
    anvil_block_t *done = cg_block("perform_done");
    switch (s->u.perform.kind) {
    case PERFORM_ONCE: {
        anvil_block_t *cycle = cg_block("perform_once_end");
        run_body(s, body, done, cycle);
        cg_set_block(cycle);
        anvil_build_br(cg.ctx, done);
        break;
    }
    case PERFORM_TIMES: {
        anvil_value_t *counter = cg_alloca(cg.i64, "times");
        cg_store(cg_integer(s->u.perform.times), counter);
        anvil_block_t *test = cg_block("times");
        anvil_block_t *iterate = cg_block("times_body");
        anvil_build_br(cg.ctx, test);
        cg_set_block(test);
        anvil_value_t *left = cg_load(cg.i64, counter, "left");
        cg_cond_branch(anvil_build_cmp_gt(cg.ctx, left, cg_i64(0), "more"), iterate, done);
        cg_set_block(iterate);
        cg_store(anvil_build_sub(cg.ctx, left, cg_i64(1), "left"), counter);
        run_body(s, body, done, test);
        break;
    }
    case PERFORM_UNTIL: {
        anvil_block_t *test = cg_block("until");
        anvil_block_t *iterate = cg_block("until_body");
        anvil_build_br(cg.ctx, s->u.perform.test_after ? iterate : test);
        cg_set_block(test);
        cg_cond_branch(until(s->u.perform.until), done, iterate);
        cg_set_block(iterate);
        run_body(s, body, done, test);
        break;
    }
    case PERFORM_VARYING: {
        vec *list = &s->u.perform.varying;
        size_t n = list->count;
        anvil_block_t **tests = xcalloc(n, sizeof *tests);
        for (size_t i = 0; i < n; i++)
            tests[i] = cg_block("varying");
        anvil_block_t *iterate = cg_block("varying_body");
        anvil_block_t *step = cg_block("varying_step");
        for (size_t i = 0; i < n; i++)
            varying_set(VEC_AT(*list, i), ((perform_varying *)VEC_AT(*list, i))->from);
        if (!s->u.perform.test_after) {
            /* Test before: the outer condition, then each inner one; an inner
             * one true augments the variable above it, sets its own back to
             * its FROM value, and tests from that level again. */
            anvil_build_br(cg.ctx, tests[0]);
            for (size_t i = 0; i < n; i++) {
                cg_set_block(tests[i]);
                perform_varying *v = VEC_AT(*list, i);
                anvil_block_t *exhausted = i == 0 ? done : cg_block("varying_exhausted");
                anvil_block_t *next = i + 1 < n ? tests[i + 1] : iterate;
                cg_cond_branch(until(v->until), exhausted, next);
                if (i > 0) {
                    cg_set_block(exhausted);
                    varying_step(VEC_AT(*list, i - 1));
                    varying_set(v, v->from);
                    anvil_build_br(cg.ctx, tests[i - 1]);
                }
            }
            cg_set_block(iterate);
            run_body(s, body, done, step);
            cg_set_block(step);
            varying_step(VEC_AT(*list, n - 1));
            anvil_build_br(cg.ctx, tests[n - 1]);
        } else {
            /* Test after: the body, then from the innermost variable out:
             * its condition true moves to the level above (setting it back
             * to its FROM value), false augments it and runs again. */
            anvil_build_br(cg.ctx, iterate);
            cg_set_block(iterate);
            run_body(s, body, done, step);
            cg_set_block(step);
            anvil_build_br(cg.ctx, tests[n - 1]);
            for (size_t k = n; k-- > 0;) {
                cg_set_block(tests[k]);
                perform_varying *v = VEC_AT(*list, k);
                anvil_block_t *again = cg_block("varying_again");
                anvil_block_t *outer = k == 0 ? done : cg_block("varying_outer");
                cg_cond_branch(until(v->until), outer, again);
                cg_set_block(again);
                varying_step(v);
                for (size_t j = k + 1; j < n; j++)
                    varying_set(VEC_AT(*list, j), ((perform_varying *)VEC_AT(*list, j))->from);
                anvil_build_br(cg.ctx, iterate);
                if (k > 0) {
                    cg_set_block(outer);
                    anvil_build_br(cg.ctx, tests[k - 1]);
                }
            }
        }
        free(tests);
        break;
    }
    }
    cg_set_block(done);
}

/* The GO TO of an altered paragraph goes where its state says. */
static void altered_go_to(void)
{
    paragraph *p = cg.paragraph;
    anvil_block_t *none = cg_block("go_to_unaltered");
    anvil_instr_t *sw = anvil_build_switch(cg.ctx, cg_load_i32(p->alter_state), none);
    for (size_t i = 0; i < p->alter_targets.count; i++) {
        procref *target = VEC_AT(p->alter_targets, i);
        anvil_block_t *block = target ? procedure_start(target) : NULL;
        if (block)
            anvil_switch_add_case(sw, cg_i32((int32_t)i), block);
    }
    cg_set_block(none);
    anvil_value_t *message[] = { cg_cstring("GO TO of a paragraph no ALTER has set") };
    rt_call(RT_FATAL, message, 1);
    anvil_build_ret(cg.ctx, cg_i32(0));
    cg_set_block(cg_block("after_go_to"));
}

void cg_alter(stmt *s)
{
    for (size_t i = 0; i < s->u.alter.from.count; i++) {
        procref *from = VEC_AT(s->u.alter.from, i);
        procref *to = VEC_AT(s->u.alter.to, i);
        paragraph *p = from->paragraph;
        if (!p || !p->alter_state)
            continue;
        for (size_t k = 0; k < p->alter_targets.count; k++) {
            procref *target = VEC_AT(p->alter_targets, k);
            if (target && procedure_start(target) == procedure_start(to)) {
                cg_store(cg_i32((int32_t)k), cg_byte_pointer(p->alter_state));
                break;
            }
        }
    }
}

void cg_go_to(stmt *s)
{
    if (cg.paragraph && cg.paragraph->alter_state && !s->u.go_to.depending) {
        altered_go_to();
        return;
    }
    if (!s->u.go_to.targets.count) {
        error_at(s->loc, "GO TO without a procedure is for a paragraph an ALTER changes");
        return;
    }
    if (!s->u.go_to.depending) {
        anvil_block_t *target = procedure_start(VEC_AT(s->u.go_to.targets, 0));
        if (target)
            cg_branch(target);
        return;
    }
    expr selector = { EXPR_OPERAND, s->loc, NULL, NULL, s->u.go_to.depending };
    anvil_value_t *wide = cg_integer(&selector);
    anvil_block_t *fall = cg_block("go_to_none");
    anvil_block_t *in_range = cg_block("go_to_select");
    anvil_value_t *low = anvil_build_cmp_lt(cg.ctx, wide, cg_i64(1), "below");
    anvil_value_t *high = anvil_build_cmp_gt(cg.ctx, wide, cg_i64((int64_t)s->u.go_to.targets.count), "above");
    cg_cond_branch(anvil_build_or(cg.ctx, low, high, "outside"), fall, in_range);
    cg_set_block(in_range);
    anvil_value_t *value = anvil_build_trunc(cg.ctx, wide, cg.i32, "selector");
    anvil_instr_t *sw = anvil_build_switch(cg.ctx, value, fall);
    for (size_t i = 0; i < s->u.go_to.targets.count; i++) {
        anvil_block_t *target = procedure_start(VEC_AT(s->u.go_to.targets, i));
        if (target)
            anvil_switch_add_case(sw, cg_i32((int32_t)i + 1), target);
    }
    cg_set_block(fall);
}

/* The arguments of a CALL: pointers (BY REFERENCE, BY CONTENT to a copy),
 * values (BY VALUE) or null (OMITTED). */
static anvil_value_t *call_argument_value(const call_argument *a)
{
    if (a->omitted || !a->value)
        return cg_null();
    operand op = cg_operand(a->value);
    if (a->mode == CALL_BY_VALUE) {
        if (!op.numeric) {
            if (op.static_size == 1) {
                anvil_value_t *byte = cg_load(cg.i8, op.data, "byte");
                return anvil_build_zext(cg.ctx, byte, cg.i32, "byte");
            }
            error_at(a->value->loc, "BY VALUE passes a numeric item or a one-character item");
            return cg_i32(0);
        }
        expr e = { EXPR_OPERAND, a->value->loc, NULL, NULL, a->value };
        anvil_value_t *value = cg_integer(&e);
        return argument_type(a) == cg.i64 ? value : anvil_build_trunc(cg.ctx, value, cg.i32, "value");
    }
    bool copy = a->mode == CALL_BY_CONTENT || a->value->kind != REF_ITEM;
    if (!copy)
        return op.data;
    int size = op.static_size >= 0 ? op.static_size : -1;
    if (size < 0) {
        error_at(a->value->loc, "BY CONTENT of an item of variable size is not supported");
        return op.data;
    }
    anvil_value_t *temp = cg_alloca_bytes(size, "content");
    /* A literal is stored as itself; an item's bytes are copied (a MOVE to a group copies bytes). */
    operand from = op;
    operand to = { 0 };
    to.attr = from.lit ? from.attr : group_attr();
    to.data = temp;
    to.size = cg_i32(size);
    to.static_size = -1;
    cg_move(&from, &to);
    return temp;
}

/* With strict set (a static CALL) the arguments must match the program; a CALL
 * of an identifier passes each candidate what fits it. */
static anvil_value_t *call_function(anvil_value_t *callee, const vec *param_types, anvil_value_t **values, anvil_type_t **types, size_t count,
                                    const stmt *s, bool strict)
{
    size_t params = param_types->count;
    anvil_value_t **args = xcalloc(params ? params : 1, sizeof *args);
    for (size_t i = 0; i < params; i++) {
        anvil_type_t *want = VEC_AT(*param_types, i);
        if (i < count && types[i] == want)
            args[i] = values[i];
        else if (i < count && is_value_type(types[i]) && is_value_type(want)) {
            /* A value of another width (a literal of few digits to a parameter of 8 bytes): signed, as numbers are. */
            args[i] = want == cg.i64 ? anvil_build_sext(cg.ctx, values[i], want, "value") : anvil_build_trunc(cg.ctx, values[i], want, "value");
        } else if (i < count) {
            if (strict)
                error_at(s->loc, "CALL: argument %zu does not match the called program's USING", i + 1);
            args[i] = anvil_const_zero(cg.ctx, want);
        } else
            args[i] = anvil_const_zero(cg.ctx, want);
    }
    if (strict && count > params)
        error_at(s->loc, "CALL passes %zu arguments; the program takes %zu", count, params);
    anvil_value_t *result = NULL;
    if (!anvil_build_call_checked(cg.ctx, callee, args, params, "returned", &result))
        fatal_error("internal error: cannot build a CALL: %s", anvil_ctx_get_error(cg.ctx));
    free(args);
    return result;
}

/* The index (i32) among `names` (program symbols) of the program the
 * identifier names, -1 for none: coblib's rule (cob_lookup_program, the
 * name made a symbol as program_symbol makes it) for CALL and CANCEL alike. */
static anvil_value_t *program_lookup(const ref *target, vec *names)
{
    anvil_value_t **name_values = xcalloc(names->count ? names->count : 1, sizeof *name_values);
    for (size_t i = 0; i < names->count; i++)
        name_values[i] = cg_byte_pointer(cg_cstring(VEC_AT(*names, i)));
    anvil_type_t *table_type = anvil_type_array(cg.ctx, cg.ptr, names->count ? names->count : 1);
    char *table_name = cg_symbol("programs");
    anvil_value_t *table = anvil_module_add_global(cg.module, table_name, table_type, ANVIL_LINK_INTERNAL);
    free(table_name);
    if (names->count)
        anvil_global_set_initializer(table, anvil_const_array(cg.ctx, cg.ptr, name_values, names->count));
    else
        anvil_global_set_initializer(table, anvil_const_zero(cg.ctx, table_type));
    anvil_global_set_constant(table, true);
    free(name_values);
    anvil_value_t *lookup[] = { cg_ref_field(target), cg_byte_pointer(table), cg_i32((int32_t)names->count) };
    return rt_call(RT_LOOKUP_PROGRAM, lookup, 3);
}

static void store_call_result(stmt *s, anvil_value_t *result)
{
    if (s->u.call.returning) {
        operand target = cg_operand(s->u.call.returning);
        cg_store_integer(&target, anvil_build_sext(cg.ctx, result, cg.i64, "returned"));
    } else
        store_return_code(result);
}

void cg_call(stmt *s)
{
    size_t count = s->u.call.arguments.count;
    anvil_value_t **values = xcalloc(count ? count : 1, sizeof *values);
    anvil_type_t **types = xcalloc(count ? count : 1, sizeof *types);
    for (size_t i = 0; i < count; i++) {
        call_argument *a = VEC_AT(s->u.call.arguments, i);
        values[i] = call_argument_value(a);
        types[i] = argument_type(a);
    }
    const ref *target = s->u.call.target;
    if (target->kind == REF_LITERAL) {
        if (target->lit.kind != LIT_ALPHANUMERIC)
            return;
        program *callee = callable_program(cg.prog, target->lit.bytes);
        anvil_func_t *function = NULL;
        if (callee)
            function = callee->function;
        else {
            char *symbol = program_symbol(target->lit.bytes);
            external_call *e = external_named(symbol);
            free(symbol);
            function = e ? e->function : NULL;
        }
        if (!function)
            return;
        anvil_value_t *callee_value = anvil_func_get_value(function);
        vec params = { 0 };
        if (callee)
            params = program_params(callee);
        else {
            char *symbol = program_symbol(target->lit.bytes);
            params = external_named(symbol)->types;
            free(symbol);
        }
        store_call_result(s, call_function(callee_value, &params, values, types, count, s, true));
        cg_phrase(s, anvil_const_i1(cg.ctx, false), NULL);
        free(values);
        free(types);
        return;
    }
    /* CALL identifier: the programs of this source a CALL may name and the
     * programs other CALLs of the source name, chosen by the item's value. */
    vec candidates = { 0 };
    vec names = { 0 };
    for (size_t i = 0; i < all_programs.count; i++) {
        program *p = VEC_AT(all_programs, i);
        if (callable_program(cg.prog, p->name) == p) {
            vec_push(&candidates, p->function);
            vec_push(&names, p->symbol);
        }
    }
    for (size_t i = 0; i < external_calls.count; i++) {
        external_call *e = VEC_AT(external_calls, i);
        if (e->function) {
            vec_push(&candidates, e->function);
            vec_push(&names, e->symbol);
        }
    }
    anvil_value_t *index = program_lookup(target, &names);
    anvil_block_t *missing = cg_block("call_missing");
    anvil_block_t *called = cg_block("call_called");
    anvil_block_t *done = cg_block("call_done");
    anvil_instr_t *sw = anvil_build_switch(cg.ctx, index, missing);
    for (size_t i = 0; i < candidates.count; i++) {
        anvil_block_t *call = cg_block("call_candidate");
        anvil_switch_add_case(sw, cg_i32((int32_t)i), call);
        cg_set_block(call);
        anvil_func_t *function = VEC_AT(candidates, i);
        vec params = { 0 };
        bool own = false;
        for (size_t p = 0; p < all_programs.count; p++)
            if (((program *)VEC_AT(all_programs, p))->function == function) {
                params = program_params(VEC_AT(all_programs, p));
                own = true;
            }
        for (size_t e = 0; !own && e < external_calls.count; e++) {
            external_call *ext = VEC_AT(external_calls, e);
            if (ext->function == function)
                params = ext->types;
        }
        store_call_result(s, call_function(anvil_func_get_value(function), &params, values, types, count, s, false));
        if (own)
            free(params.items);
        anvil_build_br(cg.ctx, called);
    }
    /* NOT ON EXCEPTION once, after whichever program was called. */
    cg_set_block(called);
    cg_statements(&s->not_on);
    anvil_build_br(cg.ctx, done);
    cg_set_block(missing);
    if (s->has_on)
        cg_statements(&s->on);
    else {
        anvil_value_t *message[] = { cg_cstring("CALL: program not found") };
        rt_call(RT_FATAL, message, 1);
    }
    anvil_build_br(cg.ctx, done);
    cg_set_block(done);
    free(candidates.items);
    free(names.items);
    free(values);
    free(types);
}

/* The program's files that are open closed, as CANCEL and a new call of an INITIAL program leave them (an error is
 * the file's status, never fatal). */
static void close_program_files(const program *prog)
{
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        if (f->is_sort || !f->slot)
            continue;
        anvil_value_t *open = anvil_build_cmp_ne(cg.ctx, cg_load(cg.ptr, cg_byte_pointer(f->slot), "file"), cg_null(), "open");
        anvil_block_t *close = cg_block("implicit_close");
        anvil_block_t *closed = cg_block("closed");
        cg_cond_branch(open, close, closed);
        cg_set_block(close);
        anvil_value_t *args[] = { f->slot, f->desc, cg_i32(0), cg_i32(COB_HANDLES_ERROR) };
        rt_call(RT_CLOSE, args, 4);
        anvil_build_br(cg.ctx, closed);
        cg_set_block(closed);
    }
}

/* CANCEL of a program: its files closed now, its storage at its next call. */
static void cancel_program(const program *p)
{
    cg_store(cg_i32(1), cg_byte_pointer(p->cancel_flag));
    close_program_files(p);
}

/* The program back to its initial state (an INITIAL program on every
 * call, a cancelled one on the next): its files closed, its working
 * storage, its GO TO statements as they were written (ALTER undone), and
 * the programs it contains in their initial state at their next call. */
static void reinitialize(program *prog)
{
    close_program_files(prog);
    for (size_t i = 0; i < prog->children.count; i++) {
        program *child = VEC_AT(prog->children, i);
        if (child->cancel_flag)
            cg_store(cg_i32(1), cg_byte_pointer(child->cancel_flag));
    }
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->level == 1 && record->section == SECTION_WORKING && !record->redefines)
            cg_initial_image(record, record->storage);
    }
    for (size_t s = 0; s < prog->sections.count; s++) {
        section *sec = VEC_AT(prog->sections, s);
        for (size_t p = 0; p < sec->paragraphs.count; p++) {
            paragraph *para = VEC_AT(sec->paragraphs, p);
            if (para->alter_state)
                cg_store(cg_i32(0), cg_byte_pointer(para->alter_state));
        }
    }
}

void cg_cancel(stmt *s)
{
    for (size_t i = 0; i < s->u.cancel.targets.count; i++) {
        ref *r = VEC_AT(s->u.cancel.targets, i);
        if (r->kind == REF_LITERAL && r->lit.kind == LIT_ALPHANUMERIC) {
            program *p = callable_program(cg.prog, r->lit.bytes);
            if (p && p->cancel_flag)
                cancel_program(p);
            continue;
        }
        vec names = { 0 };
        vec cancelled = { 0 };
        for (size_t k = 0; k < all_programs.count; k++) {
            program *p = VEC_AT(all_programs, k);
            if (p->cancel_flag) {
                vec_push(&names, p->symbol);
                vec_push(&cancelled, p);
            }
        }
        anvil_value_t *index = program_lookup(r, &names);
        anvil_block_t *done = cg_block("cancel_done");
        anvil_instr_t *sw = anvil_build_switch(cg.ctx, index, done);
        for (size_t k = 0; k < cancelled.count; k++) {
            anvil_block_t *cancel = cg_block("cancel");
            anvil_switch_add_case(sw, cg_i32((int32_t)k), cancel);
            cg_set_block(cancel);
            cancel_program(VEC_AT(cancelled, k));
            anvil_build_br(cg.ctx, done);
        }
        cg_set_block(done);
        free(names.items);
        free(cancelled.items);
    }
}

static void number_procedures(program *prog)
{
    int id = 0;
    for (size_t s = 0; s < prog->sections.count; s++) {
        section *sec = VEC_AT(prog->sections, s);
        sec->id = id++;
        sec->end_block = cg_block(sec->name ? sec->name : "section_end");
        for (size_t p = 0; p < sec->paragraphs.count; p++) {
            paragraph *para = VEC_AT(sec->paragraphs, p);
            para->id = id++;
            para->block = cg_block(para->name ? para->name : "paragraph");
            para->end_block = cg_block("paragraph_end");
        }
        sec->block = sec->paragraphs.count ? ((paragraph *)VEC_AT(sec->paragraphs, 0))->block : sec->end_block;
        if (sec->declarative)
            sec->range_end = true;
    }
}

static void generate_program(program *prog)
{
    cg.prog = prog;
    cg.function = prog->function;
    cg.allocas = anvil_func_get_entry(prog->function);
    cg.body = cg_block("start");
    cg_set_block(cg.body);
    cg.field_slots.count = 0;
    cg.decimal_slots.count = 0;
    cg.inline_loops.count = 0;
    cg.next_return_id = 0;
    for (size_t i = 0; i < return_points.count; i++)
        free(VEC_AT(return_points, i));
    return_points.count = 0;
    cg_statement_start();

    cg.is_main = cg_alloca(cg.i1, "is_main");
    anvil_value_t *flag = cg_load(cg.i32, cg_byte_pointer(cg.main_flag), "main_flag");
    cg_store(anvil_build_cmp_ne(cg.ctx, flag, cg_i32(0), "is_main"), cg.is_main);
    cg_store(cg_i32(0), cg_byte_pointer(cg.main_flag));
    anvil_value_t *reserve[] = { cg_load(cg.i32, cg_byte_pointer(cg.function_results), "function_results") };
    rt_call(RT_FUNCTION_RESERVE, reserve, 1);
    if (prog->cancel_flag) {
        anvil_block_t *fresh = cg_block("reinitialize");
        anvil_block_t *ready = cg_block("initialized");
        anvil_value_t *cancelled = cg_load(cg.i32, cg_byte_pointer(prog->cancel_flag), "cancelled");
        anvil_value_t *again = prog->initial ? anvil_const_i1(cg.ctx, true) : anvil_build_cmp_ne(cg.ctx, cancelled, cg_i32(0), "again");
        cg_cond_branch(again, fresh, ready);
        cg_set_block(fresh);
        reinitialize(prog);
        cg_store(cg_i32(0), cg_byte_pointer(prog->cancel_flag));
        anvil_build_br(cg.ctx, ready);
        cg_set_block(ready);
    }
    data_function_storage(prog);
    open_special_files(prog);

    anvil_type_t *stack_type = perform_stack_type();
    cg.perform_depth = cg_alloca(cg.i32, "perform_depth");
    cg.perform_end = cg_alloca(cg.i32, "perform_end");
    cg.perform_saved = cg_alloca(stack_type, "perform_saved");
    cg.perform_return_ids = cg_alloca(stack_type, "perform_return");
    cg_store(cg_i32(0), cg.perform_depth);
    cg_store(cg_i32(NO_RANGE), cg.perform_end);
    cg.perform_return = cg_block("perform_return");

    walk_program(prog, mark_ranges, NULL);
    number_procedures(prog);
    anvil_block_t *finish = cg_block("program_end");
    section *first = NULL;
    for (size_t s = 0; s < prog->sections.count && !first; s++) {
        section *sec = VEC_AT(prog->sections, s);
        if (!sec->declarative)
            first = sec;
    }
    anvil_build_br(cg.ctx, first ? first->block : finish);

    for (size_t s = 0; s < prog->sections.count; s++) {
        section *sec = VEC_AT(prog->sections, s);
        cg.section = sec;
        for (size_t p = 0; p < sec->paragraphs.count; p++) {
            paragraph *para = VEC_AT(sec->paragraphs, p);
            cg.paragraph = para;
            cg_set_block(para->block);
            for (size_t i = 0; i < para->sentences.count; i++) {
                sentence *sent = VEC_AT(para->sentences, i);
                cg.sentence_end = cg_block("sentence_end");
                cg_statements(&sent->statements);
                anvil_build_br(cg.ctx, cg.sentence_end);
                cg_set_block(cg.sentence_end);
            }
            anvil_build_br(cg.ctx, para->end_block);
            cg_set_block(para->end_block);
            if (para->range_end)
                range_end_check(para->id);
            if (p + 1 < sec->paragraphs.count)
                anvil_build_br(cg.ctx, ((paragraph *)VEC_AT(sec->paragraphs, p + 1))->block);
        }
        if (sec->paragraphs.count)
            anvil_build_br(cg.ctx, sec->end_block);
        cg_set_block(sec->end_block);
        if (sec->range_end)
            range_end_check(sec->id);
        section *next = s + 1 < prog->sections.count ? VEC_AT(prog->sections, s + 1) : NULL;
        if (sec->declarative && (!next || !next->declarative)) {
            anvil_value_t *message[] = { cg_cstring("control reached the end of the DECLARATIVES") };
            rt_call(RT_FATAL, message, 1);
            anvil_build_ret(cg.ctx, cg_i32(0));
        } else
            anvil_build_br(cg.ctx, next ? next->block : finish);
    }
    cg.paragraph = NULL;
    cg.section = NULL;
    cg_set_block(finish);
    program_exit(false);
    anvil_build_ret(cg.ctx, cg_i32(0));
    build_perform_return();
    cg_set_block(cg.allocas);
    anvil_build_br(cg.ctx, cg.body);
    anvil_func_remove_unreachable_blocks(cg.function);
}

static void generate_main(program *prog)
{
    anvil_type_t *type = anvil_type_func(cg.ctx, cg.i32, NULL, 0, false);
    anvil_func_t *main_function = anvil_func_create(cg.module, "main", type, ANVIL_LINK_EXTERNAL);
    cg.function = main_function;
    cg.allocas = anvil_func_get_entry(main_function);
    cg.body = cg_block("start");
    cg_set_block(cg.body);
    cg_store(cg_i32(1), cg_byte_pointer(cg.main_flag));
    if (cobcy_options.screen_driver != COB_SCREEN_DRIVER_AUTO) {
        anvil_value_t *driver[] = { cg_i32(cobcy_options.screen_driver) };
        rt_call(RT_SCREEN_DRIVER, driver, 1);
    }
    vec program_parameters = program_params(prog);
    size_t params = program_parameters.count;
    anvil_value_t **args = xcalloc(params ? params : 1, sizeof *args);
    for (size_t i = 0; i < params; i++) {
        anvil_type_t *want = VEC_AT(program_parameters, i);
        args[i] = anvil_const_zero(cg.ctx, want);
    }
    anvil_value_t *result = NULL;
    anvil_build_call_checked(cg.ctx, anvil_func_get_value(prog->function), args, params, "status", &result);
    free(args);
    rt_call(RT_FINISH, NULL, 0);
    anvil_build_ret(cg.ctx, result);
    cg_set_block(cg.allocas);
    anvil_build_br(cg.ctx, cg.body);
}

/* COMP-1 and COMP-2 items hold IEEE 754 numbers, as coblib reads and writes them: a target of hexadecimal floating
 * point only (S/370, S/390) has none. */
static void check_floating_items(const data_item *item)
{
    if (item->usage == USAGE_FLOAT || item->usage == USAGE_DOUBLE)
        error_at(item->loc, "'%s': COMP-1 and COMP-2 need IEEE 754 floating point, which this target does not have",
                 item->name ? item->name : "FILLER");
    for (const data_item *child = item->first_child; child; child = child->next_sibling)
        check_floating_items(child);
}

bool cg_programs(vec *programs)
{
    all_programs.count = 0;
    external_calls.count = 0;
    cg_data_reset();
    for (size_t i = 0; i < programs->count; i++)
        collect_programs(VEC_AT(*programs, i));
    for (size_t i = 0; i < all_programs.count; i++) {
        program *prog = VEC_AT(all_programs, i);
        if (anvil_ctx_get_fp_format(cg.ctx) == ANVIL_FP_HFP)
            for (size_t r = 0; r < prog->records.count; r++) {
                data_item *record = VEC_AT(prog->records, r);
                check_floating_items(record);
            }
        walk_program(prog, collect_call, prog);
        walk_program(prog, collect_cancel, prog);
        walk_program(prog, collect_alter, prog);
    }
    declare_programs();
    if (error_count())
        return false;
    char *flag = cg_symbol("main_flag");
    cg.main_flag = anvil_module_add_global(cg.module, flag, cg.i32, ANVIL_LINK_INTERNAL);
    anvil_global_set_initializer(cg.main_flag, cg_i32(0));
    free(flag);
    char *results = cg_symbol("function_results");
    cg.function_results = anvil_module_add_global(cg.module, results, cg.i32, ANVIL_LINK_INTERNAL);
    free(results);
    cg.function_results_max = 0;
    for (size_t i = 0; i < all_programs.count; i++) {
        program *prog = VEC_AT(all_programs, i);
        cg.prog = prog;
        file_program_storage(prog);
        data_program_storage(prog);
    }
    for (size_t i = 0; i < all_programs.count; i++) {
        cg.prog = VEC_AT(all_programs, i);
        file_program_descriptions(cg.prog);
    }
    for (size_t i = 0; i < all_programs.count; i++)
        generate_program(VEC_AT(all_programs, i));
    anvil_global_set_initializer(cg.function_results, cg_i32(cg.function_results_max));
    if (!cobcy_options.no_main && programs->count)
        generate_main(VEC_AT(*programs, 0));
    return !error_count();
}
