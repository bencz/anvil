/* What both sides of a two-way branch begin with (pure operations, loads of
 * one address) moves before the branch, and the stores to one address both
 * end with move into the join as one store of a PHI (simplify_cfg's
 * merge_sides); if-conversion then folds the emptied sides where the CPU
 * selects without a branch (anvil_ctx_select_branchless), else the branch stays
 * around what differs.  Work that
 * differs, a volatile access, a side that stores first, a join with another
 * predecessor and a store on one side only stay.  Each shape on every
 * target, printed, and under allocation failures. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool condition, const char *message, anvil_arch_t arch, int shape)
{
    if (!condition) {
        fprintf(stderr, "FAIL (arch %d, shape %d): %s\n", (int)arch, shape, message);
        failures++;
    }
}

typedef enum {
    SHAPE_HOIST_LOAD,    /* x = c ? *p + 1 : *p * 3: one load, a select */
    SHAPE_SINK_STORE,    /* if (c) *p = n + 1; else *p = n * 3: one store of a select */
    SHAPE_SINK_TWO,      /* if (c) { *p = n; *q = 1; } else { *p = n + 2; *q = 2; }: two stores, *p first */
    SHAPE_SINK_SAME,     /* if (c) { x = n + 1; *p = n; } else { x = n * 3; *p = n; }: one store of n */
    SHAPE_SINK_CONSTANT, /* if (c) *p = 7; else *p = 7, two constants of one value: one store of 7, no PHI */
    SHAPE_OTHER_ADDRESS, /* if (c) *p = n; else *q = n: kept */
    SHAPE_VOLATILE,      /* volatile loads of p on both sides: kept */
    SHAPE_STORE_FIRST,   /* if (c) { *q = 1; x = *p; } else { x = *p; }: the load stays below the store */
    SHAPE_OTHER_ORDER,   /* if (c) { *p = n; *q = 1; } else { *q = 2; *p = n + 2; }: kept */
    SHAPE_THIRD_EDGE,    /* the stores' join has a third predecessor: kept */
    SHAPE_ONE_SIDE,      /* if (c) *p = n: kept */
    SHAPE_HOIST_INNER,   /* if (c) { g(); x = n + 7; } else { g(); x = n + 7; }: one add before the branch */
    SHAPE_INNER_SHIFT,   /* the same with x = n << n: g may not return and a count at the width is undefined, so both shifts stay */
    SHAPE_COUNT
} shape_t;

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_func_t *func;
} built_t;

typedef struct {
    size_t loads, stores, branches, selects, phis, adds, shifts;
} counts_t;

static void build(anvil_arch_t arch, shape_t shape, built_t *out)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "sides");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = { pointer, pointer, anvil_type_i1(ctx), anvil_type_i1(ctx), i32 };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 5, false), ANVIL_LINK_EXTERNAL);
    *out = (built_t){ .ctx = ctx, .module = module, .func = func };
    anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1);
    anvil_value_t *c = anvil_func_get_param(func, 2), *d = anvil_func_get_param(func, 3), *n = anvil_func_get_param(func, 4);
    anvil_block_t *entry = anvil_func_get_entry(func), *left = anvil_block_create(func, "left");
    anvil_block_t *right = shape == SHAPE_ONE_SIDE ? NULL : anvil_block_create(func, "right");
    anvil_block_t *join = anvil_block_create(func, "join"), *other = shape == SHAPE_THIRD_EDGE ? anvil_block_create(func, "other") : NULL;
    anvil_memory_access_t quiet = { .is_volatile = true };
    anvil_func_t *callee = anvil_func_declare(module, "g", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_set_insert_point(ctx, entry);
    if (other) {
        anvil_block_t *head = anvil_block_create(func, "head");
        anvil_build_br_cond(ctx, d, head, other);
        anvil_set_insert_point(ctx, other);
        anvil_build_store(ctx, n, p);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, head);
    }
    anvil_build_br_cond(ctx, c, left, shape == SHAPE_ONE_SIDE ? join : right);
    anvil_value_t *values[2] = { NULL, NULL };
    for (int side = 0; side < (right ? 2 : 1); side++) {
        anvil_set_insert_point(ctx, side ? right : left);
        switch (shape) {
        case SHAPE_HOIST_LOAD:
        case SHAPE_VOLATILE: {
            anvil_value_t *loaded = anvil_build_load_ex(ctx, i32, p, shape == SHAPE_VOLATILE ? &quiet : NULL, "loaded");
            values[side] = side ? anvil_build_mul(ctx, loaded, anvil_const_i32(ctx, 3), "x") : anvil_build_add(ctx, loaded, anvil_const_i32(ctx, 1), "x");
            break;
        }
        case SHAPE_SINK_STORE:
        case SHAPE_THIRD_EDGE:
            anvil_build_store(ctx, side ? anvil_build_mul(ctx, n, anvil_const_i32(ctx, 3), "x") : anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "x"), p);
            break;
        case SHAPE_SINK_TWO:
        case SHAPE_OTHER_ORDER: {
            anvil_value_t *stored = side ? anvil_build_add(ctx, n, anvil_const_i32(ctx, 2), "x") : n;
            if (side && shape == SHAPE_OTHER_ORDER) {
                anvil_build_store(ctx, anvil_const_i32(ctx, 2), q);
                anvil_build_store(ctx, stored, p);
            } else {
                anvil_build_store(ctx, stored, p);
                anvil_build_store(ctx, anvil_const_i32(ctx, side + 1), q);
            }
            break;
        }
        case SHAPE_SINK_SAME:
            values[side] = side ? anvil_build_mul(ctx, n, anvil_const_i32(ctx, 3), "x") : anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "x");
            anvil_build_store(ctx, n, p);
            break;
        case SHAPE_SINK_CONSTANT:
            anvil_build_store(ctx, anvil_const_i32(ctx, 7), p);
            break;
        case SHAPE_OTHER_ADDRESS:
            anvil_build_store(ctx, n, side ? q : p);
            break;
        case SHAPE_STORE_FIRST:
            if (!side)
                anvil_build_store(ctx, anvil_const_i32(ctx, 1), q);
            values[side] = anvil_build_load(ctx, i32, p, "x");
            break;
        case SHAPE_ONE_SIDE:
            if (!side)
                anvil_build_store(ctx, n, p);
            break;
        case SHAPE_HOIST_INNER:
        case SHAPE_INNER_SHIFT:
            anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, NULL, NULL);
            values[side] = shape == SHAPE_HOIST_INNER ? anvil_build_add(ctx, n, anvil_const_i32(ctx, 7), "x") : anvil_build_shl(ctx, n, n, "x");
            break;
        case SHAPE_COUNT:
            break;
        }
        anvil_build_br(ctx, join);
    }
    anvil_set_insert_point(ctx, join);
    anvil_value_t *result = n;
    if (values[0]) {
        result = anvil_build_phi(ctx, i32, "x");
        anvil_phi_add_incoming(result, values[0], left);
        anvil_phi_add_incoming(result, values[1], right);
    }
    anvil_build_ret(ctx, result);
}

static counts_t count(const anvil_func_t *func)
{
    counts_t counts = { 0 };
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            counts.loads += instr->op == ANVIL_OP_LOAD;
            counts.stores += instr->op == ANVIL_OP_STORE;
            counts.branches += instr->op == ANVIL_OP_BR_COND;
            counts.selects += instr->op == ANVIL_OP_SELECT;
            counts.phis += instr->op == ANVIL_OP_PHI;
            counts.adds += instr->op == ANVIL_OP_ADD;
            counts.shifts += instr->op == ANVIL_OP_SHL;
        }
    }
    return counts;
}

/* Whether the store to p comes before the store to q in one block. */
static bool p_before_q(anvil_func_t *func)
{
    const anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1);
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        bool seen_p = false;
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_STORE)
                continue;
            if (instr->operands[1] == p)
                seen_p = true;
            else if (instr->operands[1] == q)
                return seen_p;
        }
    }
    return false;
}

static void test_shape(anvil_arch_t arch, shape_t shape)
{
    built_t built;
    build(arch, shape, &built);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(built.func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "input: %s\n", error);
    check(valid, "the input is valid", arch, shape);
    counts_t before = count(built.func);
    check(anvil_pass_simplify_cfg(built.func) != ANVIL_PASS_RUN_ERROR, "the pass runs", arch, shape);
    counts_t after = count(built.func);
    /* Folded: no branch and the select; kept: the branch and no select. */
    anvil_select_query_t query = { .computed_arms = true };
    bool selects = anvil_ctx_select_branchless(built.ctx, anvil_type_i32(built.ctx), built.func, &query);
    bool folded = selects ? after.branches == 0 && after.selects == 1 : after.branches == 1 && after.selects == 0;
    valid = anvil_func_verify(built.func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "result: %s\n", error);
    check(valid, "the result is valid", arch, shape);
    switch (shape) {
    case SHAPE_HOIST_LOAD:
        check(after.loads == 1 && folded, "the load leaves both sides, a select remains where it is branchless", arch, shape);
        break;
    case SHAPE_SINK_STORE:
        check(after.stores == 1 && folded, "one store of a select, or of a PHI where the select would branch", arch, shape);
        break;
    case SHAPE_SINK_TWO:
        /* One instruction of side work (n + 2): a select by a branch runs it as cheaply, so it folds everywhere. */
        check(after.stores == 2 && after.branches == 0 && p_before_q(built.func), "two stores in their order", arch, shape);
        break;
    case SHAPE_SINK_SAME:
        check(after.stores == 1 && folded, "one store, the value a select where it is branchless", arch, shape);
        break;
    case SHAPE_SINK_CONSTANT:
        check(after.stores == 1 && after.branches == 0 && after.phis == 0 && after.selects == 0, "one store of the constant", arch, shape);
        break;
    case SHAPE_STORE_FIRST:
        check(after.loads == 2 && after.stores == 1, "the load stays below the store", arch, shape);
        break;
    case SHAPE_THIRD_EDGE:
        check(after.stores == before.stores && after.phis == 0, "the stores stay on their sides", arch, shape);
        break;
    case SHAPE_HOIST_INNER:
        check(after.adds == 1, "one add before the branch", arch, shape);
        break;
    case SHAPE_INNER_SHIFT:
        check(after.shifts == 2, "the shifts stay on their sides", arch, shape);
        break;
    default:
        check(after.loads == before.loads && after.stores == before.stores && after.branches == before.branches,
              "nothing moves", arch, shape);
        break;
    }
    check(anvil_pass_simplify_cfg(built.func) == ANVIL_PASS_RUN_UNCHANGED, "a second run changes nothing", arch, shape);
    char *output = NULL;
    size_t length = 0;
    check(anvil_module_codegen(built.module, &output, &length) == ANVIL_OK && output && length, "the result prints", arch, shape);
    free(output);
    anvil_module_destroy(built.module);
    anvil_ctx_destroy(built.ctx);
}

/* The sides' join is the entry, which also runs first without either:
 *     entry: v = load p; br (v < 7), test, done
 *     test: br (n < 0), left, right
 *     left: store 7, p; br entry      right: store 7, p; br entry
 *     done: ret v
 * returns 9 for *p == 9; a store sunk into the entry would return 7.  The
 * stores stay out of the entry. */
static void test_entry_join(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "entry_join");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = { pointer, i32 };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_block_t *entry = anvil_func_get_entry(func), *test = anvil_block_create(func, "test"), *done = anvil_block_create(func, "done");
    anvil_block_t *left = anvil_block_create(func, "left"), *right = anvil_block_create(func, "right");
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *v = anvil_build_load(ctx, i32, p, "v");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, v, anvil_const_i32(ctx, 7), "small"), test, done);
    anvil_set_insert_point(ctx, test);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "negative"), left, right);
    for (int side = 0; side < 2; side++) {
        anvil_set_insert_point(ctx, side ? right : left);
        anvil_build_store(ctx, anvil_const_i32(ctx, 7), p);
        anvil_build_br(ctx, entry);
    }
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, v);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "the entry-join input is valid", arch, -1);
    check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR, "the pass runs on the entry join", arch, -1);
    bool entry_stores = false;
    for (const anvil_instr_t *instr = anvil_func_get_entry(func)->first; instr; instr = instr->next)
        entry_stores |= instr->op == ANVIL_OP_STORE;
    check(anvil_func_verify(func, error, sizeof(error)) && !entry_stores, "no store sinks into the entry", arch, -1);
    char *output = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &output, &length) == ANVIL_OK && output && length, "the entry join prints", arch, -1);
    free(output);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A condition chain computes its second test's work on every path:
 *     entry: br (x u>= 48), S, X
 *     S: t = add nowrap x, 1; br (x u<= 57), T, X
 *     T: ret t      X: ret 0
 * becomes one branch on (x u>= 48) & (x u<= 57) with t computed ahead of it,
 * where x + 1 may wrap: t loses its no-wrap flag. */
static void test_chain_flags(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "chain_flags");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u32, &u32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_block_t *entry = anvil_func_get_entry(func), *second = anvil_block_create(func, "second");
    anvil_block_t *inside = anvil_block_create(func, "inside"), *outside = anvil_block_create(func, "outside");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_uge(ctx, x, anvil_const_u32(ctx, 48), "low"), second, outside);
    anvil_set_insert_point(ctx, second);
    anvil_value_t *t = anvil_build_add(ctx, x, anvil_const_u32(ctx, 1), "t");
    anvil_set_no_wrap(t, true);
    anvil_build_br_cond(ctx, anvil_build_cmp_ule(ctx, x, anvil_const_u32(ctx, 57), "high"), inside, outside);
    anvil_set_insert_point(ctx, inside);
    anvil_build_ret(ctx, t);
    anvil_set_insert_point(ctx, outside);
    anvil_build_ret(ctx, anvil_const_u32(ctx, 0));
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "the chain input is valid", arch, -1);
    check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR, "the pass runs on the chain", arch, -1);
    check(anvil_func_verify(func, error, sizeof(error)) && t->data.instr->parent == anvil_func_get_entry(func) && !anvil_is_no_wrap(t),
          "the chained test's add runs ahead without its no-wrap flag", arch, -1);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A loop's body and its exit share no work: with
 *     header: i = phi; br (i < n), body, exit
 *     body: x = n + 7; store x, p; i' = i + 1; br header
 *     exit: y = n + 7; ret y
 * the exit's add stays there (hoisted, it would run on every pass and live
 * across the loop). */
static void test_loop_exit_sides(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "loop_exit");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = { pointer, i32 };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_block_t *entry = anvil_func_get_entry(func), *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_build_store(ctx, anvil_build_add(ctx, n, anvil_const_i32(ctx, 7), "x"), p);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_value_t *y = anvil_build_add(ctx, n, anvil_const_i32(ctx, 7), "y");
    anvil_build_ret(ctx, y);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "the loop input is valid", arch, -1);
    check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, error, sizeof(error)), "the pass runs on the loop", arch, -1);
    check(y->data.instr->parent == exit, "the exit keeps its own work", arch, -1);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_allocation_failures(anvil_arch_t arch, shape_t shape)
{
    for (size_t allowance = 0;; allowance++) {
        built_t built;
        build(arch, shape, &built);
        anvil_test_fail_alloc_after(built.ctx, allowance);
        anvil_pass_result_t status = anvil_pass_simplify_cfg(built.func);
        anvil_test_disable_alloc_fail(built.ctx);
        anvil_ctx_clear_error(built.ctx);
        char error[256] = { 0 };
        check(anvil_func_verify(built.func, error, sizeof(error)), "valid IR after an allocation failure", arch, shape);
        bool done = status != ANVIL_PASS_RUN_ERROR;
        anvil_module_destroy(built.module);
        anvil_ctx_destroy(built.ctx);
        if (done || allowance > 256) {
            check(done, "the pass completes once allocations succeed", arch, shape);
            break;
        }
    }
}

/* Both sides begin with one address and end with a store through it, a
 * call of their own between (the branch stays):
 *     left: a = gep p, n; g(); store n + 1, a; br join
 *     right: b = gep p, n; h(); store n * 3, b; br join
 * The address the store alone reads goes down with the sunk store, into
 * the join: the access and its address in one block. */
static void test_sunk_address(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "sunk_address");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32), *none = anvil_type_void(ctx);
    anvil_type_t *params[] = { pointer, anvil_type_i1(ctx), i32 };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, none, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *g = anvil_func_declare(module, "g", anvil_type_func(ctx, none, NULL, 0, false));
    anvil_func_t *h = anvil_func_declare(module, "h", anvil_type_func(ctx, none, NULL, 0, false));
    anvil_value_t *p = anvil_func_get_param(func, 0), *c = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_block_t *left = anvil_block_create(func, "left"), *right = anvil_block_create(func, "right"), *join = anvil_block_create(func, "join");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, c, left, right);
    anvil_set_insert_point(ctx, left);
    anvil_value_t *a = anvil_build_gep(ctx, i32, p, &n, 1, "a");
    anvil_build_call_checked(ctx, anvil_func_get_value(g), NULL, 0, NULL, NULL);
    anvil_build_store(ctx, anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "more"), a);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, right);
    anvil_value_t *b = anvil_build_gep(ctx, i32, p, &n, 1, "b");
    anvil_build_call_checked(ctx, anvil_func_get_value(h), NULL, 0, NULL, NULL);
    anvil_build_store(ctx, anvil_build_mul(ctx, n, anvil_const_i32(ctx, 3), "times"), b);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_build_ret_void(ctx);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "the input is valid", arch, -1);
    check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, error, sizeof(error)), "the pass runs", arch, -1);
    const anvil_instr_t *store = NULL;
    size_t stores = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_STORE) {
                store = instr;
                stores++;
            }
        }
    }
    const anvil_value_t *address = store ? store->operands[1] : NULL;
    check(stores == 1 && address && address->kind == ANVIL_VAL_INSTR && address->data.instr->parent == store->parent,
          "one store, its address in its block", arch, -1);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    static const anvil_arch_t archs[] = {
        ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH,
    };
    for (size_t index = 0; index < sizeof(archs) / sizeof(archs[0]); index++) {
        for (int shape = 0; shape < SHAPE_COUNT; shape++)
            test_shape(archs[index], (shape_t)shape);
        test_allocation_failures(archs[index], SHAPE_SINK_TWO);
        test_entry_join(archs[index]);
        test_chain_flags(archs[index]);
        test_loop_exit_sides(archs[index]);
        test_sunk_address(archs[index]);
    }
    if (failures) {
        fprintf(stderr, "merge sides regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("merge sides regression tests passed\n");
    return 0;
}
