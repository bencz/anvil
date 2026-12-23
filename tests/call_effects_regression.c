/* Call effects: what a module run infers of each defined function's body,
 * and what CSE, GVN, LICM, load and dead-store elimination and DCE do with
 * the effects of a call (inferred, or a declaration's contract). */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include "../src/opt/opt_utils.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

static size_t count_op(const anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

/* The calls in a loop of a header and a latch (the same block or two). */
static size_t calls_in_loop(const anvil_block_t *header, const anvil_block_t *latch)
{
    size_t count = 0;
    for (const anvil_instr_t *instr = header->first; instr; instr = instr->next)
        count += instr->op == ANVIL_OP_CALL;
    for (const anvil_instr_t *instr = latch == header ? NULL : latch->first; instr; instr = instr->next)
        count += instr->op == ANVIL_OP_CALL;
    return count;
}

static anvil_value_t *address_of(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *global)
{
    anvil_value_t *zero[] = { anvil_const_i32(ctx, 0) };
    return anvil_build_gep(ctx, type, global, zero, 1, "address");
}

static anvil_value_t *call_value(anvil_ctx_t *ctx, anvil_value_t *callee, anvil_value_t **args, size_t count)
{
    anvil_value_t *result = NULL;
    check(anvil_build_call_checked(ctx, callee, args, count, "call", &result), "build call");
    return result;
}

static anvil_value_t *call(anvil_ctx_t *ctx, anvil_func_t *callee, anvil_value_t **args, size_t count)
{
    return call_value(ctx, anvil_func_get_value(callee), args, count);
}

/* The shapes of the callee `g`, with the effects its body has. */
typedef enum {
    SHAPE_PURE,          /* a * 3 + 1 */
    SHAPE_CONST_TABLE,   /* a read-only table at a & 15 (may fault) */
    SHAPE_READ_GLOBAL,   /* reads a global variable */
    SHAPE_WRITE_ARGUMENT,
    SHAPE_DIVIDE,        /* a / b */
    SHAPE_LOOP,          /* sums 0..a-1 */
    SHAPE_RECURSIVE,
    SHAPE_VOLATILE,
    SHAPE_WEAK,          /* SHAPE_PURE's body, replaceable at link time */
    SHAPE_UNKNOWN_CALL,  /* calls a declaration */
    SHAPE_OWN_BUFFER,    /* passes its own alloca to a callee writing through it */
    SHAPE_SHIFT,         /* a << b: undefined for b out of range */
    SHAPE_ATOMIC,        /* atomic add to a global */
    SHAPE_CYCLE,         /* calls h, which calls g */
    SHAPE_READ_ONLY,     /* passes a read-only table to a callee reading through it */
    SHAPE_FORWARD,       /* g(p) passes p to a callee writing through it */
    SHAPE_PREEMPTIBLE,   /* SHAPE_PURE's body, external in position-independent code */
    SHAPE_GLOBAL_ARGUMENT, /* passes a global's address to callees writing and reading through it */
    SHAPE_VARIADIC,      /* g(a, ...) reads through the pointer it takes from its list */
    SHAPE_INDIRECT,      /* calls through a function pointer */
    SHAPE_COUNT
} shape_t;

static unsigned expected_effects(shape_t shape)
{
    switch (shape) {
    case SHAPE_PURE: return 0;
    case SHAPE_CONST_TABLE: return ANVIL_EFFECT_MAY_TRAP;
    case SHAPE_READ_GLOBAL: return ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_OTHER_MEMORY;
    case SHAPE_WRITE_ARGUMENT: return ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_CAPTURE_POINTERS;
    case SHAPE_DIVIDE: return ANVIL_EFFECT_MAY_TRAP;
    case SHAPE_LOOP: return ANVIL_EFFECT_MAY_NOT_RETURN;
    case SHAPE_VOLATILE: return ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_OTHER_MEMORY | ANVIL_EFFECT_OBSERVABLE;
    case SHAPE_OWN_BUFFER: return ANVIL_EFFECT_MAY_TRAP;
    case SHAPE_SHIFT: return ANVIL_EFFECT_MAY_TRAP;
    case SHAPE_ATOMIC:
        return ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OTHER_MEMORY | ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_OBSERVABLE;
    case SHAPE_READ_ONLY: return ANVIL_EFFECT_MAY_TRAP;
    case SHAPE_FORWARD: return ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_CAPTURE_POINTERS;
    case SHAPE_GLOBAL_ARGUMENT:
        return ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OTHER_MEMORY | ANVIL_EFFECT_MAY_TRAP;
    /* A pointer in the list is captured; the cursor's own updates are not
     * the callers' memory. */
    case SHAPE_VARIADIC:
        return ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_OTHER_MEMORY | ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_CAPTURE_POINTERS;
    /* Without pointer parameters g has nothing to capture. */
    case SHAPE_RECURSIVE:
    case SHAPE_CYCLE:
    case SHAPE_INDIRECT:
    case SHAPE_UNKNOWN_CALL: return ANVIL_CALL_EFFECTS_ALL & ~(unsigned)ANVIL_EFFECT_CAPTURE_POINTERS;
    default: return ANVIL_CALL_EFFECTS_ALL;
    }
}

static bool writes_argument(shape_t shape)
{
    return shape == SHAPE_WRITE_ARGUMENT || shape == SHAPE_FORWARD;
}

/* g(a, b) or, for SHAPE_WRITE_ARGUMENT and SHAPE_FORWARD, g(p) storing 1
 * to *p. */
static anvil_func_t *build_callee(anvil_ctx_t *ctx, anvil_module_t *module, shape_t shape, anvil_value_t *counter)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = { i32, i32 };
    anvil_type_t *argument_params[] = { pointer };
    anvil_type_t *type = writes_argument(shape) ? anvil_type_func(ctx, anvil_type_void(ctx), argument_params, 1, false)
                         : shape == SHAPE_VARIADIC ? anvil_type_func(ctx, i32, params, 1, true)
                                                   : anvil_type_func(ctx, i32, params, 2, false);
    anvil_linkage_t linkage = shape == SHAPE_WEAK ? ANVIL_LINK_WEAK : shape == SHAPE_PREEMPTIBLE ? ANVIL_LINK_EXTERNAL : ANVIL_LINK_INTERNAL;
    anvil_func_t *g = anvil_func_create(module, "g", type, linkage);
    anvil_block_t *entry = anvil_func_get_entry(g);
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *a = anvil_func_get_param(g, 0), *b = writes_argument(shape) || shape == SHAPE_VARIADIC ? NULL : anvil_func_get_param(g, 1);
    switch (shape) {
    case SHAPE_PURE:
    case SHAPE_WEAK:
    case SHAPE_PREEMPTIBLE:
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_mul(ctx, a, anvil_const_i32(ctx, 3), "triple"), anvil_const_i32(ctx, 1), "result"));
        break;
    case SHAPE_CONST_TABLE: {
        anvil_type_t *table_type = anvil_type_array(ctx, i32, 16);
        anvil_value_t *elements[16];
        for (int index = 0; index < 16; index++)
            elements[index] = anvil_const_i32(ctx, index * 7);
        anvil_value_t *table = anvil_module_add_global(module, "table", table_type, ANVIL_LINK_INTERNAL);
        anvil_global_set_initializer(table, anvil_const_array(ctx, i32, elements, 16));
        anvil_global_set_constant(table, true);
        anvil_value_t *indices[] = { anvil_const_i32(ctx, 0), anvil_build_and(ctx, a, anvil_const_i32(ctx, 15), "low") };
        anvil_value_t *element = anvil_build_gep(ctx, table_type, table, indices, 2, "element");
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, element, "entry"));
        break;
    }
    case SHAPE_READ_GLOBAL:
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, counter, "counter"), a, "result"));
        break;
    case SHAPE_VOLATILE: {
        anvil_memory_access_t access = { .is_volatile = true };
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_load_ex(ctx, i32, counter, &access, "counter"), a, "result"));
        break;
    }
    case SHAPE_WRITE_ARGUMENT:
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), a);
        anvil_build_ret_void(ctx);
        break;
    case SHAPE_DIVIDE:
        anvil_build_ret(ctx, anvil_build_sdiv(ctx, a, b, "quotient"));
        break;
    case SHAPE_LOOP: {
        anvil_block_t *header = anvil_block_create(g, "header"), *body = anvil_block_create(g, "body"), *exit = anvil_block_create(g, "exit");
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, a, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *next_sum = anvil_build_xor(ctx, anvil_build_mul(ctx, sum, b, "scaled"), i, "next_sum");
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(sum, next_sum, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        break;
    }
    case SHAPE_RECURSIVE: {
        anvil_block_t *recurse = anvil_block_create(g, "recurse"), *done = anvil_block_create(g, "done");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, a, anvil_const_i32(ctx, 0), "positive"), recurse, done);
        anvil_set_insert_point(ctx, recurse);
        /* Two calls: no tail call for tail recursion to turn into a loop. */
        anvil_value_t *one[] = { anvil_build_sub(ctx, a, anvil_const_i32(ctx, 1), "one_less"), b };
        anvil_value_t *two[] = { anvil_build_sub(ctx, a, anvil_const_i32(ctx, 2), "two_less"), b };
        anvil_build_ret(ctx, anvil_build_mul(ctx, call(ctx, g, one, 2), call(ctx, g, two, 2), "result"));
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, b);
        break;
    }
    case SHAPE_UNKNOWN_CALL: {
        anvil_func_t *unknown = anvil_func_declare(module, "unknown", anvil_type_func(ctx, i32, params, 2, false));
        anvil_value_t *args[] = { a, b };
        anvil_build_ret(ctx, call(ctx, unknown, args, 2));
        break;
    }
    case SHAPE_OWN_BUFFER: {
        anvil_func_t *fill = anvil_func_declare(module, "fill", anvil_type_func(ctx, anvil_type_void(ctx), argument_params, 1, false));
        anvil_func_set_effects(fill, ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP);
        anvil_func_set_argument_memory_only(fill, true);
        anvil_type_t *buffer_type = anvil_type_array(ctx, i32, 4);
        anvil_value_t *buffer = anvil_build_alloca(ctx, buffer_type, "buffer");
        anvil_value_t *indices[] = { anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 0) };
        anvil_value_t *first = anvil_build_gep(ctx, buffer_type, buffer, indices, 2, "first");
        anvil_value_t *args[] = { first };
        call(ctx, fill, args, 1);
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, first, "value"), a, "result"));
        break;
    }
    case SHAPE_SHIFT:
        anvil_build_ret(ctx, anvil_build_shl(ctx, a, b, "shifted"));
        break;
    case SHAPE_ATOMIC:
        anvil_build_ret(ctx, anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_ADD, counter, a, ANVIL_ORDER_SEQ_CST, "old"));
        break;
    case SHAPE_CYCLE: {
        anvil_func_t *h = anvil_func_create(module, "h", type, ANVIL_LINK_INTERNAL);
        anvil_block_t *recurse = anvil_block_create(g, "recurse"), *done = anvil_block_create(g, "done");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, a, anvil_const_i32(ctx, 0), "positive"), recurse, done);
        anvil_set_insert_point(ctx, recurse);
        anvil_value_t *down[] = { anvil_build_sub(ctx, a, anvil_const_i32(ctx, 1), "less"), b };
        anvil_build_ret(ctx, anvil_build_add(ctx, call(ctx, h, down, 2), b, "result"));
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, b);
        anvil_set_insert_point(ctx, anvil_func_get_entry(h));
        anvil_value_t *back[] = { anvil_build_sub(ctx, anvil_func_get_param(h, 0), anvil_const_i32(ctx, 2), "less"), anvil_func_get_param(h, 1) };
        anvil_build_ret(ctx, anvil_build_mul(ctx, call(ctx, g, back, 2), anvil_const_i32(ctx, 3), "result"));
        break;
    }
    case SHAPE_READ_ONLY: {
        anvil_func_t *lookup = anvil_func_declare(module, "lookup", anvil_type_func(ctx, i32, argument_params, 1, false));
        anvil_func_set_effects(lookup, ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP);
        anvil_func_set_argument_memory_only(lookup, true);
        anvil_value_t *table = anvil_module_add_global(module, "table", i32, ANVIL_LINK_INTERNAL);
        anvil_global_set_initializer(table, anvil_const_i32(ctx, 11));
        anvil_global_set_constant(table, true);
        anvil_value_t *args[] = { address_of(ctx, i32, table) };
        anvil_build_ret(ctx, anvil_build_add(ctx, call(ctx, lookup, args, 1), a, "result"));
        break;
    }
    case SHAPE_FORWARD: {
        anvil_func_t *fill = anvil_func_declare(module, "fill", anvil_type_func(ctx, anvil_type_void(ctx), argument_params, 1, false));
        anvil_func_set_effects(fill, ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP);
        anvil_func_set_argument_memory_only(fill, true);
        anvil_value_t *args[] = { a };
        call(ctx, fill, args, 1);
        anvil_build_ret_void(ctx);
        break;
    }
    case SHAPE_GLOBAL_ARGUMENT: {
        anvil_func_t *fill = anvil_func_declare(module, "fill", anvil_type_func(ctx, anvil_type_void(ctx), argument_params, 1, false));
        anvil_func_t *lookup = anvil_func_declare(module, "lookup", anvil_type_func(ctx, i32, argument_params, 1, false));
        anvil_func_set_effects(fill, ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP);
        anvil_func_set_argument_memory_only(fill, true);
        anvil_func_set_effects(lookup, ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP);
        anvil_func_set_argument_memory_only(lookup, true);
        anvil_value_t *args[] = { address_of(ctx, i32, counter) };
        call(ctx, fill, args, 1);
        anvil_build_ret(ctx, anvil_build_add(ctx, call(ctx, lookup, args, 1), a, "result"));
        break;
    }
    case SHAPE_VARIADIC: {
        anvil_type_t *cursor_type = anvil_type_ptr(ctx, anvil_type_i8(ctx));
        anvil_value_t *cursor = anvil_build_alloca(ctx, cursor_type, "cursor");
        anvil_build_store(ctx, anvil_build_va_start(ctx, "list"), cursor);
        anvil_value_t *element = anvil_build_va_arg(ctx, cursor, pointer, "element");
        anvil_value_t *target = anvil_build_load(ctx, pointer, element, "target");
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, target, "value"), a, "result"));
        break;
    }
    case SHAPE_INDIRECT: {
        anvil_type_t *handler_type = anvil_type_ptr(ctx, anvil_type_func(ctx, i32, params, 2, false));
        anvil_value_t *handler = anvil_module_add_global(module, "handler", handler_type, ANVIL_LINK_EXTERNAL);
        anvil_value_t *args[] = { a, b };
        anvil_build_ret(ctx, call_value(ctx, anvil_build_load(ctx, handler_type, handler, "target"), args, 2));
        break;
    }
    default:
        break;
    }
    return g;
}

/* How the caller `f` uses g. */
typedef enum {
    USE_TWICE,          /* g(a, b) + g(a, b) */
    USE_UNUSED,         /* g(a, b); return a */
    USE_LOOP,           /* for (i < n) s += g(a, b): the call is invariant */
    USE_STORE_BETWEEN,  /* g(a, b) + (counter = 5, g(a, b)) */
    USE_BY_ADDRESS,     /* USE_TWICE through g's constant address */
    USE_COUNT
} use_t;

typedef struct {
    anvil_func_t *g;
    anvil_func_t *f;
    bool seen;
    unsigned effects;
} observed_t;

/* While f is optimized, g's are final: record what the run ruled out. */
static void observe(const anvil_func_t *func, const anvil_pass_info_t *pass, const anvil_pass_statistics_t *event, void *user_data)
{
    observed_t *observed = user_data;
    (void)pass;
    (void)event;
    if (func == observed->f && !observed->seen) {
        observed->seen = true;
        observed->effects = anvil_instr_call_effects(&(anvil_instr_t){ .op = ANVIL_OP_CALL, .operands = &observed->g->value, .num_operands = 1 });
    }
}

static bool run_inference_case(anvil_arch_t arch, shape_t shape, use_t use, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    /* Where the target has no position-independent code, g is final. */
    bool preempted = shape == SHAPE_PREEMPTIBLE && anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) == ANVIL_OK;
    anvil_module_t *module = anvil_module_create(ctx, "call_effects");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL);
    anvil_value_t *other = anvil_module_add_global(module, "other", i32, ANVIL_LINK_INTERNAL);
    anvil_func_t *g = build_callee(ctx, module, shape, counter);
    anvil_type_t *params[] = { i32, i32, i32 };
    anvil_func_t *f = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(f), *header = NULL, *body = NULL;
    anvil_value_t *a = anvil_func_get_param(f, 0), *b = anvil_func_get_param(f, 1), *n = anvil_func_get_param(f, 2);
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *args[2] = { a, b };
    size_t count = 2;
    if (writes_argument(shape)) {
        args[0] = address_of(ctx, i32, other);
        count = 1;
    }
    if (shape == SHAPE_VARIADIC)
        args[1] = address_of(ctx, i32, counter);
    /* A call through g's constant address names g as directly. */
    anvil_value_t *callee = use == USE_BY_ADDRESS ? anvil_const_symbol_addr(anvil_func_get_value(g)) : anvil_func_get_value(g);
    /* A callee writing through its argument returns nothing: f reads the
     * cell it wrote instead. */
    anvil_value_t *first, *second = NULL;
    switch (use) {
    case USE_TWICE:
    case USE_STORE_BETWEEN:
    case USE_BY_ADDRESS:
        first = call_value(ctx, callee, args, count);
        if (use == USE_STORE_BETWEEN)
            anvil_build_store(ctx, anvil_const_i32(ctx, 5), counter);
        second = call_value(ctx, callee, args, count);
        if (writes_argument(shape))
            anvil_build_ret(ctx, anvil_build_load(ctx, i32, other, "cell"));
        else
            anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
        break;
    case USE_UNUSED:
        call(ctx, g, args, count);
        anvil_build_ret(ctx, a);
        break;
    case USE_LOOP: {
        anvil_block_t *exit = anvil_block_create(f, "exit");
        header = anvil_block_create(f, "header");
        body = anvil_block_create(f, "body");
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *value = call(ctx, g, args, count);
        anvil_value_t *next_sum = writes_argument(shape) ? sum : anvil_build_add(ctx, anvil_build_xor(ctx, sum, value, "mixed"), i, "next_sum");
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(sum, next_sum, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        break;
    }
    default:
        break;
    }

    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    anvil_pass_manager_disable(manager, ANVIL_PASS_INLINE);
    observed_t observed = { g, f, false, 0 };
    anvil_pass_manager_set_observer(manager, observe, &observed);
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_manager_run_module(manager, module);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    anvil_pass_manager_destroy(manager);

    char error[256] = { 0 };
    bool valid = anvil_module_verify(module, error, sizeof(error));
    for (anvil_func_t *func = module->funcs; func; func = func->next)
        valid &= func->effects_ruled_out == 0 && func->call_cycle == ANVIL_CALL_CYCLE_UNKNOWN;
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        unsigned effects = shape == SHAPE_PREEMPTIBLE && !preempted ? 0 : expected_effects(shape);
        bool repeatable = !(effects & (ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OBSERVABLE));
        bool kept = (effects & (ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_MAY_UNWIND | ANVIL_EFFECT_MAY_NOT_RETURN |
                                ANVIL_EFFECT_OBSERVABLE)) != 0;
        size_t calls = count_op(f, ANVIL_OP_CALL);
        valid &= observed.seen && observed.effects == effects;
        switch (use) {
        case USE_TWICE:
        case USE_BY_ADDRESS:
            valid &= calls == (repeatable ? 1u : 2u);
            break;
        case USE_STORE_BETWEEN:
            valid &= calls == (repeatable && !(effects & ANVIL_EFFECT_READ_MEMORY) ? 1u : 2u);
            break;
        case USE_UNUSED:
            valid &= calls == (kept ? 1u : 0u);
            break;
        case USE_LOOP:
            /* Hoisted, or (when it only runs once the loop does, and
             * returns the same value each time) kept in the loop. */
            valid &= calls == 1 && (calls_in_loop(header, body) == 0) == !kept;
            break;
        default:
            break;
        }
        char *assembly = NULL;
        size_t length = 0;
        /* Atomics are generated only where the target has them (doc/IR.md). */
        valid &= shape == SHAPE_ATOMIC || (anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0);
        free(assembly);
        if (!valid)
            fprintf(stderr, "inference: arch=%d shape=%d use=%d effects=%#x (expected %#x) calls=%zu error=%s\n", (int)arch, (int)shape,
                    (int)use, observed.effects, effects, calls, error);
    } else if (!valid) {
        fprintf(stderr, "inference: arch=%d shape=%d use=%d allowance=%zu left invalid IR or facts: %s\n", (int)arch, (int)shape, (int)use,
                allowance, error);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* return a * 3.0: a function reading the FP environment keeps OBSERVABLE
 * and MAY_TRAP (its calls stay in order with the environment's routines);
 * one ignoring it has neither, but for MAY_TRAP where its FP is
 * hexadecimal (an exponent overflow interrupts whatever the setting). */
static void test_fp_environment(anvil_arch_t arch)
{
    for (int unread = 0; unread < 2; unread++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fp_environment");
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { f64 };
        anvil_func_t *func = anvil_func_create(module, "scale", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_INTERNAL);
        anvil_func_set_fp_environment_access(func, !unread);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_func_get_param(func, 0), anvil_const_f64(ctx, 3.0), "scaled"));
        bool ignored = unread && anvil_ctx_get_fp_format(ctx) != ANVIL_FP_HFP;
        bool inferred = anvil_opt_infer_call_effects(func);
        check(inferred && ((func->effects_ruled_out & ANVIL_EFFECT_OBSERVABLE) != 0) == (bool)unread,
              "FP arithmetic is observable only where the FP environment is read");
        check(inferred && ((func->effects_ruled_out & ANVIL_EFFECT_MAY_TRAP) != 0) == ignored,
              "FP arithmetic may trap where the FP environment is read and in hexadecimal FP");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

static void test_inference(anvil_arch_t arch, bool sweep)
{
    for (int shape = 0; shape < SHAPE_COUNT; shape++)
        for (int use = 0; use < USE_COUNT; use++) {
            bool completed = false;
            bool swept = sweep && shape == SHAPE_PURE && use == USE_LOOP;
            for (size_t allowance = 0; !completed && allowance <= 4000; allowance++)
                check(run_inference_case(arch, (shape_t)shape, (use_t)use, swept ? allowance : SIZE_MAX, &completed), "call effects inferred and used");
            check(completed, "the module run completes once allocations succeed");
        }
}

/* Passes alone, the callee a declaration with an explicit contract: its
 * effects, through p only with ARGUMENTS_ONLY. */
#define ARGUMENTS_ONLY (1u << 16)

/* Whether a case's callee may touch memory its argument does not reach. */
static bool touches_other_memory(unsigned effects)
{
    return (effects & (ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY)) && !(effects & ARGUMENTS_ONLY);
}

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_type_t *i32;
    anvil_value_t *g1, *g2;
    anvil_func_t *callee;
    anvil_func_t *func;
} pass_case_t;

static void pass_case_begin(pass_case_t *test, unsigned effects, bool returns)
{
    test->ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    test->module = anvil_module_create(test->ctx, "call_effect_passes");
    test->i32 = anvil_type_i32(test->ctx);
    test->g1 = anvil_module_add_global(test->module, "g1", test->i32, ANVIL_LINK_INTERNAL);
    test->g2 = anvil_module_add_global(test->module, "g2", test->i32, ANVIL_LINK_INTERNAL);
    anvil_type_t *params[] = { anvil_type_ptr(test->ctx, test->i32) };
    test->callee = anvil_func_declare(test->module, "callee", anvil_type_func(test->ctx, returns ? test->i32 : anvil_type_void(test->ctx), params, 1, false));
    anvil_func_set_effects(test->callee, effects & ~ARGUMENTS_ONLY);
    anvil_func_set_argument_memory_only(test->callee, (effects & ARGUMENTS_ONLY) != 0);
    anvil_type_t *func_params[] = { test->i32 };
    test->func = anvil_func_create(test->module, "f", anvil_type_func(test->ctx, test->i32, func_params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(test->ctx, anvil_func_get_entry(test->func));
}

static void pass_case_end(pass_case_t *test, const char *message)
{
    char error[256] = { 0 };
    check(anvil_func_verify(test->func, error, sizeof(error)), message);
    anvil_module_destroy(test->module);
    anvil_ctx_destroy(test->ctx);
}

/* g1 = 7; callee(&target); return g1: forwarded unless the callee may
 * write g1. */
static void test_load_forwarding(void)
{
    static const struct { unsigned effects; bool same; bool forwarded; } cases[] = {
        { ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, false, true },
        { ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, true, false },
        { ANVIL_EFFECT_WRITE_MEMORY, false, false },
        { ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP, true, true },
        { ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OBSERVABLE | ARGUMENTS_ONLY, false, false },
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        pass_case_t test;
        pass_case_begin(&test, cases[index].effects, false);
        anvil_build_store(test.ctx, anvil_const_i32(test.ctx, 7), test.g1);
        anvil_value_t *args[] = { address_of(test.ctx, test.i32, cases[index].same ? test.g1 : test.g2) };
        call(test.ctx, test.callee, args, 1);
        anvil_build_ret(test.ctx, anvil_build_load(test.ctx, test.i32, test.g1, "value"));
        check((anvil_pass_load_elim(test.func) == ANVIL_PASS_RUN_CHANGED) == cases[index].forwarded, "load forwarding follows the call's effects");
        check(count_op(test.func, ANVIL_OP_LOAD) == (cases[index].forwarded ? 0u : 1u), "forwarded load is gone");
        pass_case_end(&test, "load forwarding leaves valid IR");
    }
}

/* g1 = 1; callee(&target); g1 = 2: the first store dies unless the callee
 * may read g1 or control may leave through it.  READ_MEMORY alone means
 * any memory, g1 included. */
static void test_dead_store(void)
{
    static const struct { unsigned effects; bool same; bool dead; } cases[] = {
        { ANVIL_EFFECT_READ_MEMORY | ARGUMENTS_ONLY, false, true },
        { ANVIL_EFFECT_READ_MEMORY | ARGUMENTS_ONLY, true, false },
        { ANVIL_EFFECT_READ_MEMORY, false, false },
        { ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, false, false },
        { ANVIL_EFFECT_MAY_NOT_RETURN, false, false },
        { 0, true, true },
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        pass_case_t test;
        pass_case_begin(&test, cases[index].effects, false);
        anvil_build_store(test.ctx, anvil_const_i32(test.ctx, 1), test.g1);
        anvil_value_t *args[] = { address_of(test.ctx, test.i32, cases[index].same ? test.g1 : test.g2) };
        call(test.ctx, test.callee, args, 1);
        anvil_build_store(test.ctx, anvil_const_i32(test.ctx, 2), test.g1);
        anvil_build_ret(test.ctx, anvil_const_i32(test.ctx, 0));
        check((anvil_pass_dead_store(test.func) == ANVIL_PASS_RUN_CHANGED) == cases[index].dead, "dead stores follow the call's effects");
        check(count_op(test.func, ANVIL_OP_STORE) == (cases[index].dead ? 1u : 2u), "dead store is gone");
        pass_case_end(&test, "dead-store elimination leaves valid IR");
    }
}

/* x = callee(&g2); [g1 = 3 or g2 = 3]; y = callee(&g2); return x + y:
 * CSE merges the calls unless something between may change what they read,
 * or they write or are observable. */
static void test_call_cse(void)
{
    static const struct { unsigned effects; int store; size_t calls; } cases[] = {
        { ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, 0, 1 },
        { ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, 1, 1 },
        { ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP, 1, 2 },
        { ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, 2, 2 },
        { ANVIL_EFFECT_MAY_TRAP, 2, 1 },
        { ANVIL_EFFECT_WRITE_MEMORY, 0, 2 },
        { ANVIL_EFFECT_OBSERVABLE, 0, 2 },
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        pass_case_t test;
        pass_case_begin(&test, cases[index].effects, true);
        anvil_value_t *args[] = { address_of(test.ctx, test.i32, test.g2) };
        anvil_value_t *x = call(test.ctx, test.callee, args, 1);
        if (cases[index].store)
            anvil_build_store(test.ctx, anvil_const_i32(test.ctx, 3), cases[index].store == 1 ? test.g1 : test.g2);
        anvil_value_t *y = call(test.ctx, test.callee, args, 1);
        anvil_build_ret(test.ctx, anvil_build_add(test.ctx, x, y, "sum"));
        anvil_pass_cse(test.func);
        check(count_op(test.func, ANVIL_OP_CALL) == cases[index].calls, "CSE merges repeatable calls");
        pass_case_end(&test, "call CSE leaves valid IR");
    }
}

/* Many calls callee(&h[i]), stores to every other h[i], then each call
 * again, the unchanged ones first: CSE merges exactly the calls whose
 * global no store changed.  Forgetting the changed ones from CSE's table
 * must leave every other entry reachable (its slots follow pointer values,
 * so a lookup that a removal cut off made the merges depend on where
 * values live). */
static void test_call_cse_forget(void)
{
    enum { MAX_GLOBALS = 22 };
    static const size_t counts[] = { 8, 16, 20, MAX_GLOBALS };
    for (size_t index = 0; index < sizeof(counts) / sizeof(counts[0]); index++) {
        size_t count = counts[index];
        pass_case_t test;
        pass_case_begin(&test, ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, true);
        anvil_value_t *addresses[MAX_GLOBALS];
        anvil_value_t *sum = anvil_const_i32(test.ctx, 0);
        for (size_t global = 0; global < count; global++) {
            char name[16];
            snprintf(name, sizeof(name), "h%zu", global);
            addresses[global] = address_of(test.ctx, test.i32, anvil_module_add_global(test.module, name, test.i32, ANVIL_LINK_INTERNAL));
        }
        for (size_t global = 0; global < count; global++)
            sum = anvil_build_add(test.ctx, sum, call(test.ctx, test.callee, &addresses[global], 1), "sum");
        for (size_t global = 0; global < count; global += 2)
            anvil_build_store(test.ctx, anvil_const_i32(test.ctx, 3), addresses[global]);
        for (size_t global = 1; global < count; global += 2)
            sum = anvil_build_add(test.ctx, sum, call(test.ctx, test.callee, &addresses[global], 1), "sum");
        for (size_t global = 0; global < count; global += 2)
            sum = anvil_build_add(test.ctx, sum, call(test.ctx, test.callee, &addresses[global], 1), "sum");
        anvil_build_ret(test.ctx, sum);
        anvil_pass_cse(test.func);
        check(count_op(test.func, ANVIL_OP_CALL) == count + (count + 1) / 2, "CSE keeps every call no store changed reachable");
        pass_case_end(&test, "call CSE after forgetting leaves valid IR");
    }
}

/* More distinct memory-reading calls than CSE's first table holds, with
 * each of its allocations failing in turn: a table that cannot grow takes
 * no more entries (adding past full never found an empty slot), and the
 * IR stays valid. */
static void test_call_cse_no_memory(void)
{
    enum { CALLS = 40, ALLOWANCES = 8 };
    for (size_t allowance = 0; allowance < ALLOWANCES; allowance++) {
        pass_case_t test;
        pass_case_begin(&test, ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP | ARGUMENTS_ONLY, true);
        anvil_value_t *sum = anvil_const_i32(test.ctx, 0);
        for (size_t global = 0; global < CALLS; global++) {
            char name[16];
            snprintf(name, sizeof(name), "h%zu", global);
            anvil_value_t *address = address_of(test.ctx, test.i32, anvil_module_add_global(test.module, name, test.i32, ANVIL_LINK_INTERNAL));
            sum = anvil_build_add(test.ctx, sum, call(test.ctx, test.callee, &address, 1), "sum");
        }
        anvil_build_ret(test.ctx, sum);
        anvil_test_fail_alloc_after(test.ctx, allowance);
        anvil_pass_cse(test.func);
        anvil_test_disable_alloc_fail(test.ctx);
        anvil_ctx_clear_error(test.ctx);
        check(count_op(test.func, ANVIL_OP_CALL) == CALLS, "CSE keeps distinct calls when its tables cannot grow");
        pass_case_end(&test, "call CSE after a failed allocation leaves valid IR");
    }
}

/* A call in the entry block and its copy in a successor: GVN merges them
 * only when the call reads no memory (memory may change on the way). */
static void test_call_gvn(void)
{
    for (int reads = 0; reads < 2; reads++) {
        pass_case_t test;
        pass_case_begin(&test, reads ? ANVIL_EFFECT_READ_MEMORY : ANVIL_EFFECT_MAY_TRAP, true);
        anvil_block_t *next = anvil_block_create(test.func, "next");
        anvil_value_t *args[] = { address_of(test.ctx, test.i32, test.g2) };
        anvil_value_t *x = call(test.ctx, test.callee, args, 1);
        anvil_build_br(test.ctx, next);
        anvil_set_insert_point(test.ctx, next);
        anvil_value_t *y = call(test.ctx, test.callee, args, 1);
        anvil_build_ret(test.ctx, anvil_build_add(test.ctx, x, y, "sum"));
        anvil_pass_gvn(test.func);
        check(count_op(test.func, ANVIL_OP_CALL) == (reads ? 2u : 1u), "GVN merges calls that read no memory");
        pass_case_end(&test, "call GVN leaves valid IR");
    }
}

/* for (i < n) { [g2 = i;] s += callee(&g1); }: the call leaves the loop
 * when it need not run there and nothing in the loop writes what it reads;
 * and total += callee(&g1) keeps total in a register when the call cannot
 * touch it. */
static void test_loop_motion(void)
{
    static const struct { unsigned effects; bool store; bool hoisted; } cases[] = {
        { 0, true, true },
        { ANVIL_EFFECT_READ_MEMORY | ARGUMENTS_ONLY, true, true },
        { ANVIL_EFFECT_READ_MEMORY, true, false },
        { ANVIL_EFFECT_READ_MEMORY, false, true },
        { ANVIL_EFFECT_MAY_TRAP, false, false },
        { ANVIL_EFFECT_MAY_NOT_RETURN, false, false },
        { ANVIL_EFFECT_WRITE_MEMORY, false, false },
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        for (int promote = 0; promote < 2; promote++) {
            pass_case_t test;
            pass_case_begin(&test, cases[index].effects, true);
            anvil_ctx_t *ctx = test.ctx;
            anvil_value_t *total = anvil_module_add_global(test.module, "total", test.i32, ANVIL_LINK_INTERNAL);
            anvil_block_t *entry = anvil_func_get_entry(test.func);
            anvil_block_t *preheader = anvil_block_create(test.func, "preheader");
            anvil_block_t *header = anvil_block_create(test.func, "header");
            anvil_block_t *body = anvil_block_create(test.func, "body");
            anvil_block_t *exit = anvil_block_create(test.func, "exit");
            anvil_value_t *target = address_of(ctx, test.i32, test.g1);
            anvil_build_br(ctx, preheader);
            anvil_set_insert_point(ctx, preheader);
            anvil_build_br(ctx, header);
            anvil_set_insert_point(ctx, header);
            anvil_value_t *i = anvil_build_phi(ctx, test.i32, "i"), *sum = anvil_build_phi(ctx, test.i32, "sum");
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(test.func, 0), "more"), body, exit);
            anvil_set_insert_point(ctx, body);
            if (cases[index].store)
                anvil_build_store(ctx, i, test.g2);
            anvil_value_t *args[] = { target };
            anvil_value_t *value = call(ctx, test.callee, args, 1);
            anvil_value_t *next_sum = anvil_build_add(ctx, sum, value, "next_sum");
            if (promote)
                anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, test.i32, total, "old"), value, "new"), total);
            anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
            anvil_build_br(ctx, header);
            anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), preheader);
            anvil_phi_add_incoming(i, next, body);
            anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), preheader);
            anvil_phi_add_incoming(sum, next_sum, body);
            anvil_set_insert_point(ctx, exit);
            anvil_build_ret(ctx, sum);
            (void)entry;

            unsigned effects = cases[index].effects;
            check(anvil_pass_licm(test.func) != ANVIL_PASS_RUN_ERROR, "LICM runs");
            /* The store to total also keeps in the loop a call that may
             * read it. */
            bool hoisted = cases[index].hoisted && !(promote && touches_other_memory(effects));
            check((calls_in_loop(header, body) == 0) == hoisted, "LICM hoists a call only when it need not run in the loop");
            if (promote) {
                /* total stays in memory where control may leave through
                 * the call, or the call may touch it. */
                size_t inside = 0;
                for (anvil_instr_t *instr = body->first; instr; instr = instr->next)
                    inside += (instr->op == ANVIL_OP_LOAD && instr->operands[0] == total) || (instr->op == ANVIL_OP_STORE && instr->operands[1] == total);
                bool blocked = (effects & (ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_MAY_UNWIND | ANVIL_EFFECT_MAY_NOT_RETURN | ANVIL_EFFECT_OBSERVABLE)) ||
                               touches_other_memory(effects);
                check((inside == 0) == !blocked, "LICM promotes a cell the loop's calls cannot touch");
            }
            pass_case_end(&test, "call motion leaves valid IR");
        }
    }
}

/* do { v = callee(&g1); s += v; } while (++i < n), the call first in the
 * header: it leaves the loop even when it may trap or not return, as the
 * first iteration ran it there; not after an effect, nor when it writes or
 * is observable. */
static void test_header_call_motion(void)
{
    static const struct { unsigned effects; bool store_before; bool hoisted; } cases[] = {
        { ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_READ_MEMORY | ARGUMENTS_ONLY, false, true },
        { ANVIL_EFFECT_MAY_NOT_RETURN | ANVIL_EFFECT_MAY_UNWIND, false, true },
        { ANVIL_EFFECT_MAY_TRAP, true, false },
        { ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_READ_MEMORY, true, false },
        { ANVIL_EFFECT_OBSERVABLE, false, false },
        { ANVIL_EFFECT_WRITE_MEMORY, false, false },
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        pass_case_t test;
        pass_case_begin(&test, cases[index].effects, true);
        anvil_ctx_t *ctx = test.ctx;
        anvil_block_t *preheader = anvil_block_create(test.func, "preheader");
        anvil_block_t *header = anvil_block_create(test.func, "header");
        anvil_block_t *exit = anvil_block_create(test.func, "exit");
        anvil_value_t *target = address_of(ctx, test.i32, test.g1);
        anvil_build_br(ctx, preheader);
        anvil_set_insert_point(ctx, preheader);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, test.i32, "i"), *sum = anvil_build_phi(ctx, test.i32, "sum");
        if (cases[index].store_before)
            anvil_build_store(ctx, i, test.g2);
        anvil_value_t *args[] = { target };
        anvil_value_t *next_sum = anvil_build_add(ctx, sum, call(ctx, test.callee, args, 1), "next_sum");
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next, anvil_func_get_param(test.func, 0), "more"), header, exit);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), preheader);
        anvil_phi_add_incoming(i, next, header);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), preheader);
        anvil_phi_add_incoming(sum, next_sum, header);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, next_sum);

        check(anvil_pass_licm(test.func) != ANVIL_PASS_RUN_ERROR, "LICM runs");
        check((calls_in_loop(header, header) == 0) == cases[index].hoisted, "LICM hoists a call the first iteration runs first");
        check(count_op(test.func, ANVIL_OP_CALL) == 1, "the call is moved, not copied");
        pass_case_end(&test, "header call motion leaves valid IR");
    }
}

/* p[k + 8] = p[k] + p[k + 4] (k = 0..3, p a local array) with a call after
 * the second lane: the SLP vectorizer moves the last loads and stores to
 * the first store, across the call, only when it cannot touch the array. */
static void test_slp_across_call(void)
{
    static const struct { unsigned effects; bool local; size_t stores; } cases[] = {
        { ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_READ_MEMORY | ARGUMENTS_ONLY, false, 1 },
        { ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_READ_MEMORY | ARGUMENTS_ONLY, true, 4 },
        { ANVIL_EFFECT_WRITE_MEMORY, false, 4 },
        { ANVIL_EFFECT_MAY_TRAP, false, 4 },
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        pass_case_t test;
        pass_case_begin(&test, cases[index].effects, false);
        anvil_type_t *pointer = anvil_type_ptr(test.ctx, test.i32);
        anvil_value_t *storage = anvil_build_alloca(test.ctx, anvil_type_array(test.ctx, test.i32, 12), "storage");
        anvil_value_t *base = anvil_build_bitcast(test.ctx, storage, pointer, "base");
        for (int lane = 0; lane < 4; lane++) {
            if (lane == 2) {
                anvil_value_t *args[] = { cases[index].local ? base : address_of(test.ctx, test.i32, test.g2) };
                call(test.ctx, test.callee, args, 1);
            }
            anvil_value_t *left_index = anvil_const_i64(test.ctx, lane), *right_index = anvil_const_i64(test.ctx, lane + 4);
            anvil_value_t *target_index = anvil_const_i64(test.ctx, lane + 8);
            anvil_value_t *left = anvil_build_load(test.ctx, test.i32, anvil_build_gep(test.ctx, test.i32, base, &left_index, 1, "left"), "left");
            anvil_value_t *right = anvil_build_load(test.ctx, test.i32, anvil_build_gep(test.ctx, test.i32, base, &right_index, 1, "right"), "right");
            anvil_value_t *target = anvil_build_gep(test.ctx, test.i32, base, &target_index, 1, "target");
            anvil_build_store(test.ctx, anvil_build_add(test.ctx, left, right, "sum"), target);
        }
        anvil_build_ret(test.ctx, anvil_const_i32(test.ctx, 0));
        check(anvil_pass_vectorize(test.func) != ANVIL_PASS_RUN_ERROR, "SLP runs");
        check(count_op(test.func, ANVIL_OP_STORE) == cases[index].stores, "SLP moves accesses across calls that cannot touch them");
        pass_case_end(&test, "SLP leaves valid IR");
    }
}

/* A by-value argument is read by the call itself (its copy), whatever the
 * callee's contract: a trap too unless the object is known to be there. */
static void test_by_value_copy(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "by_value");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = { i32, i32 };
    anvil_type_t *record = anvil_type_named_struct(ctx, "pair");
    anvil_type_struct_set_body(record, fields, 2, false);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, record) };
    anvil_param_attr_t attrs[] = { ANVIL_PARAM_BYVAL };
    anvil_func_t *take = anvil_func_declare(module, "take", anvil_type_func_attrs(ctx, i32, params, attrs, 1, false, ANVIL_CC_DEFAULT));
    anvil_func_set_effects(take, 0);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *own = anvil_build_alloca(ctx, record, "own");
    anvil_value_t *from_param[] = { anvil_func_get_param(func, 0) }, *from_own[] = { own };
    anvil_value_t *first = call(ctx, take, from_param, 1), *second = call(ctx, take, from_own, 1);
    anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
    unsigned unknown = anvil_instr_call_effects(first->data.instr), known = anvil_instr_call_effects(second->data.instr);
    check(unknown == (ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP), "a by-value copy of an unknown object reads and may trap");
    check(known == ANVIL_EFFECT_READ_MEMORY, "a by-value copy of a known object only reads");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The argument-only assertion is a separate opt-in: the effect masks keep
 * their meaning (READ_MEMORY, WRITE_MEMORY: any memory). */
static void test_contract_api(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "contract");
    anvil_func_t *callee = anvil_func_declare(module, "callee", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    check(ANVIL_EFFECT_ALL == 0x7F, "ANVIL_EFFECT_ALL keeps its value");
    check(anvil_func_get_effects(callee) == ANVIL_EFFECT_ALL && !anvil_func_get_argument_memory_only(callee), "a declaration has every effect");
    check(anvil_func_set_effects(callee, ANVIL_EFFECT_ALL + 1) == ANVIL_ERR_INVALID_ARG, "a mask beyond ANVIL_EFFECT_ALL is refused");
    check(anvil_func_set_argument_memory_only(callee, true) == ANVIL_OK && anvil_func_get_argument_memory_only(callee), "argument memory only");
    check(anvil_func_set_argument_memory_only(NULL, true) == ANVIL_ERR_INVALID_ARG && !anvil_func_get_argument_memory_only(NULL),
          "no function, no assertion");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static size_t added_functions;

/* Adds functions to the module the first time it runs, more than the
 * module had: the run goes on over the functions it ordered. */
static anvil_pass_result_t add_functions(anvil_func_t *func)
{
    anvil_module_t *module = func->parent;
    anvil_ctx_t *ctx = module->ctx;
    for (; added_functions < 8; added_functions++) {
        char name[32];
        snprintf(name, sizeof(name), "added%zu", added_functions);
        anvil_func_t *added = anvil_func_create(module, name, anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
        if (!added)
            return ANVIL_PASS_RUN_ERROR;
        anvil_set_insert_point(ctx, anvil_func_get_entry(added));
        anvil_build_ret_void(ctx);
    }
    return ANVIL_PASS_RUN_UNCHANGED;
}

static void test_custom_pass_adds_functions(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "custom");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
    anvil_func_t *leaf = anvil_func_create(module, "leaf", type, ANVIL_LINK_INTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(leaf));
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(leaf, 0), anvil_const_i32(ctx, 3), "triple"));
    anvil_func_t *root = anvil_func_create(module, "root", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(root));
    anvil_value_t *args[] = { anvil_func_get_param(root, 0) };
    anvil_build_ret(ctx, call(ctx, leaf, args, 1));

    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    anvil_pass_manager_disable(manager, ANVIL_PASS_INLINE);
    anvil_pass_info_t pass = { ANVIL_PASS_CUSTOM, "add_functions", "adds functions to the module", add_functions, ANVIL_OPT_STANDARD };
    check(anvil_pass_manager_register(manager, &pass) == ANVIL_OK, "register the custom pass");
    added_functions = 0;
    check(anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR, "a module run survives functions added by a pass");
    char error[256] = { 0 };
    check(added_functions == 8 && module->num_funcs == 10, "the pass added its functions");
    check(anvil_module_verify(module, error, sizeof(error)), "the module stays valid");
    for (anvil_func_t *func = module->funcs; func; func = func->next)
        check(func->effects_ruled_out == 0, "the run clears its facts");
    anvil_pass_manager_destroy(manager);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    static const anvil_arch_t archs[] = {
        ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH,
    };
    for (size_t index = 0; index < sizeof(archs) / sizeof(archs[0]); index++) {
        test_inference(archs[index], index == 0);
        test_fp_environment(archs[index]);
    }
    test_load_forwarding();
    test_dead_store();
    test_call_cse();
    test_call_cse_forget();
    test_call_cse_no_memory();
    test_call_gvn();
    test_loop_motion();
    test_header_call_motion();
    test_slp_across_call();
    test_by_value_copy();
    test_contract_api();
    test_custom_pass_adds_functions();
    if (failures) {
        fprintf(stderr, "call effects regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("call effects regression tests passed\n");
    return 0;
}
