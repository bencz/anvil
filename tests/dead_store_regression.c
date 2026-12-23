/* Dead-store elimination over paths (R34) with the alias classes (R204):
 * a write goes when a later write covers its bytes on every path from it,
 * or the function returns from its stack object, before anything may read
 * them; a fault, a call or a cycle that may let a handler or a caller see
 * it keeps it, unless only the function's own accesses reach the object
 * (anvil_memory_hidden).  Each shape on every target, printed, and under
 * allocation failures. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_analysis.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool condition, const char *message, anvil_arch_t arch)
{
    if (!condition) {
        fprintf(stderr, "FAIL (arch %d): %s\n", (int)arch, message);
        failures++;
    }
}

typedef enum {
    SHAPE_STACK_INIT,     /* int t[4] = {0}; t[0..3] = n + k; return t[i & 3]: the zeros go */
    SHAPE_DIAMOND,        /* g = 1; if (c) x = n + 1; g = n: the first goes */
    SHAPE_READ_ONE_PATH,  /* g = 1; if (c) y = g; g = n; return y: kept */
    SHAPE_RETURN_ONE_PATH, /* g = 1; if (c) return 0; g = n: kept, the caller sees g */
    SHAPE_LOCAL_RETURN,   /* t[0] = n; if (c) t[1] = n + 1; else t[1] = n + 2; return t[1]: t[0] goes */
    SHAPE_CALL_HIDDEN,    /* t = n; clobber(); t = n + 1; return t: the first goes, nothing else sees t */
    SHAPE_CALL_ESCAPED,   /* the same after use(&t): kept */
    SHAPE_LOOP_LOCAL,     /* t[0] = n; do t[0] = i; while (++i < n); return n: t is never read, both go */
    SHAPE_LOOP_READ,      /* the same, returning t[0]: the loop's store covers the first, which goes */
    SHAPE_LOOP_AGAIN,     /* t[0] = n; do { v = t[0]; t[0] = i; } while (...); return v: both read, kept */
    SHAPE_LOOP_GLOBAL,    /* g = 1; do {} while (++i < n); g = n: the loop may not end, kept */
    SHAPE_CLASS,          /* *p = 1 (int); f = gf (float); *p = n (int); gf = f + 1: the first goes */
    SHAPE_CLASS_NONE,     /* the same without classes: kept */
    SHAPE_FAULT_MOVES,    /* *p = 1; g = 5; *p = n: *p's fault would move after g's store, kept */
    SHAPE_FAULT_QUIET,    /* *p = 1; x = n * 3; *p = x: the first goes */
    SHAPE_NARROW_SAME,    /* *p = n (i32); *(i8 *)p = n (one address, fewer bytes): kept */
    SHAPE_DIVIDE_CONST,   /* g = 1; g = n / 4: a constant divisor cannot trap, the first goes */
    SHAPE_DIVIDE_VARIABLE, /* g = 1; g = 100 / n: the division may trap first, kept */
    SHAPE_FP_BETWEEN,     /* g = 1; g = (int)(float)n reading the FP environment: an exception may trap first, kept */
    SHAPE_FP_QUIET,       /* the same where the environment is not read (the default): the first goes */
    SHAPE_LOOP_INDEX,     /* do { q = &t[i & 1]; q[1] = i; v = q[0]; } while (...): the next round reads it, kept */
    SHAPE_COPY_SOURCE,    /* copy(t, p, 4); t[0] = n: the copy's read of p may fault, kept */
    SHAPE_COPY_KNOWN,     /* k = n; copy(t, &k, 4); t[0] = n: the copy goes (a stack source cannot fault), then k's store */
    SHAPE_FILL_JOIN,      /* fill(t, 0, 16); if (c) x = n + 1; fill(t, 7, 16): the first fill goes */
    SHAPE_PHI_ADDRESS,    /* q = c ? &t[0] : &t[1] (a PHI); *q = 1; *q = n: the first goes */
    SHAPE_PHI_READ,       /* the same reading t[1] between: kept */
    SHAPE_HIDDEN_VARIABLE, /* q = &t[n] (may fault); *q = 1; clobber(); *q = n: kept, clobber may leave */
    SHAPE_COUNT
} shape_t;

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_func_t *func;
} built_t;

static anvil_value_t *element(anvil_ctx_t *ctx, anvil_type_t *array, anvil_value_t *object, int64_t index)
{
    anvil_value_t *indices[] = { anvil_const_i64(ctx, 0), anvil_const_i64(ctx, index) };
    return anvil_build_gep(ctx, array, object, indices, 2, "element");
}

static void call(anvil_ctx_t *ctx, anvil_func_t *callee, anvil_value_t *argument)
{
    anvil_value_t *unused = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument ? &argument : NULL, argument ? 1 : 0, "", &unused);
}

/* A loop of one block that runs at least once (close_loop ends it): its induction variable from 0. */
static anvil_value_t *loop(anvil_ctx_t *ctx, anvil_func_t *func, anvil_block_t **exit)
{
    anvil_block_t *before = anvil_get_insert_block(ctx), *header = anvil_block_create(func, "header");
    *exit = anvil_block_create(func, "exit");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, anvil_type_i32(ctx), "i");
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), before);
    return i;
}

static void close_loop(anvil_ctx_t *ctx, anvil_value_t *i, anvil_value_t *n, anvil_block_t *exit)
{
    anvil_block_t *header = anvil_get_insert_block(ctx);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next, n, "more"), header, exit);
    anvil_phi_add_incoming(i, next, header);
    anvil_set_insert_point(ctx, exit);
}

static anvil_value_t *size_constant(anvil_ctx_t *ctx, uint64_t size)
{
    return anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_const_u64(ctx, size) : anvil_const_u32(ctx, (uint32_t)size);
}

static void build(anvil_arch_t arch, shape_t shape, built_t *out)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "dead_store");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f32 = anvil_type_f32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = { pointer, anvil_type_i1(ctx), i32 };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *clobber = anvil_func_declare(module, "clobber", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_t *use = anvil_func_declare(module, "use", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false));
    anvil_value_t *g = anvil_module_add_global(module, "g", i32, ANVIL_LINK_INTERNAL);
    anvil_value_t *gf = anvil_module_add_global(module, "gf", f32, ANVIL_LINK_INTERNAL);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c");
    anvil_memory_access_t int_access = { .alias_class = shape == SHAPE_CLASS ? anvil_alias_class_create(ctx, root, "int") : NULL };
    anvil_memory_access_t float_access = { .alias_class = shape == SHAPE_CLASS ? anvil_alias_class_create(ctx, root, "float") : NULL };
    *out = (built_t){ .ctx = ctx, .module = module, .func = func };
    anvil_value_t *p = anvil_func_get_param(func, 0), *c = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_block_t *entry = anvil_func_get_entry(func), *left = NULL, *right = NULL, *join = NULL, *exit = NULL;
    anvil_type_t *array = anvil_type_array(ctx, i32, 4);
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *t = anvil_build_alloca(ctx, array, "t");
    anvil_value_t *result = n;

    switch (shape) {
    case SHAPE_STACK_INIT:
        for (int64_t index = 0; index < 4; index++)
            anvil_build_store(ctx, anvil_const_i32(ctx, 0), element(ctx, array, t, index));
        for (int64_t index = 0; index < 4; index++)
            anvil_build_store(ctx, anvil_build_add(ctx, n, anvil_const_i32(ctx, (int32_t)index), "value"), element(ctx, array, t, index));
        {
            anvil_value_t *masked = anvil_build_sext(ctx, anvil_build_and(ctx, n, anvil_const_i32(ctx, 3), "masked"), anvil_type_i64(ctx), "at");
            anvil_value_t *indices[] = { anvil_const_i64(ctx, 0), masked };
            result = anvil_build_load(ctx, i32, anvil_build_gep(ctx, array, t, indices, 2, "picked"), "pick");
        }
        break;
    case SHAPE_DIAMOND:
    case SHAPE_READ_ONE_PATH:
    case SHAPE_RETURN_ONE_PATH: {
        left = anvil_block_create(func, "left");
        join = anvil_block_create(func, "join");
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), g);
        anvil_build_br_cond(ctx, c, left, join);
        anvil_set_insert_point(ctx, left);
        anvil_value_t *seen = shape == SHAPE_READ_ONE_PATH ? anvil_build_load(ctx, i32, g, "seen") : anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "x");
        if (shape == SHAPE_RETURN_ONE_PATH)
            anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        else
            anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        if (shape == SHAPE_READ_ONE_PATH) {
            result = anvil_build_phi(ctx, i32, "y");
            anvil_phi_add_incoming(result, seen, left);
            anvil_phi_add_incoming(result, anvil_const_i32(ctx, 0), entry);
        }
        anvil_build_store(ctx, n, g);
        break;
    }
    case SHAPE_LOCAL_RETURN:
        left = anvil_block_create(func, "left");
        right = anvil_block_create(func, "right");
        join = anvil_block_create(func, "join");
        anvil_build_store(ctx, n, element(ctx, array, t, 0));
        anvil_build_br_cond(ctx, c, left, right);
        anvil_set_insert_point(ctx, left);
        anvil_build_store(ctx, anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "one"), element(ctx, array, t, 1));
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, right);
        anvil_build_store(ctx, anvil_build_add(ctx, n, anvil_const_i32(ctx, 2), "two"), element(ctx, array, t, 1));
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        result = anvil_build_load(ctx, i32, element(ctx, array, t, 1), "second");
        break;
    case SHAPE_CALL_HIDDEN:
    case SHAPE_CALL_ESCAPED: {
        anvil_value_t *cell = element(ctx, array, t, 0);
        if (shape == SHAPE_CALL_ESCAPED)
            call(ctx, use, cell);
        anvil_build_store(ctx, n, cell);
        call(ctx, clobber, NULL);
        anvil_build_store(ctx, anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "later"), cell);
        result = anvil_build_load(ctx, i32, cell, "cell");
        break;
    }
    case SHAPE_LOOP_LOCAL:
    case SHAPE_LOOP_READ:
    case SHAPE_LOOP_AGAIN: {
        anvil_value_t *cell = element(ctx, array, t, 0);
        anvil_build_store(ctx, n, cell);
        anvil_value_t *i = loop(ctx, func, &exit);
        anvil_value_t *seen = shape == SHAPE_LOOP_AGAIN ? anvil_build_load(ctx, i32, cell, "seen") : NULL;
        anvil_build_store(ctx, i, cell);
        close_loop(ctx, i, n, exit);
        if (shape == SHAPE_LOOP_READ)
            result = anvil_build_load(ctx, i32, cell, "last");
        else if (seen)
            result = seen;
        break;
    }
    case SHAPE_LOOP_GLOBAL: {
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), g);
        anvil_value_t *i = loop(ctx, func, &exit);
        close_loop(ctx, i, n, exit);
        anvil_build_store(ctx, n, g);
        break;
    }
    case SHAPE_CLASS:
    case SHAPE_CLASS_NONE: {
        anvil_build_store_ex(ctx, anvil_const_i32(ctx, 1), p, &int_access);
        anvil_value_t *f = anvil_build_load_ex(ctx, f32, gf, &float_access, "f");
        anvil_build_store_ex(ctx, n, p, &int_access);
        anvil_build_store_ex(ctx, anvil_build_fadd(ctx, f, anvil_const_f32(ctx, 1.0f), "f1"), gf, &float_access);
        break;
    }
    case SHAPE_FAULT_MOVES:
    case SHAPE_FAULT_QUIET:
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), p);
        if (shape == SHAPE_FAULT_MOVES)
            anvil_build_store(ctx, anvil_const_i32(ctx, 5), g);
        anvil_build_store(ctx, shape == SHAPE_FAULT_QUIET ? anvil_build_mul(ctx, n, anvil_const_i32(ctx, 3), "x") : n, p);
        break;
    case SHAPE_NARROW_SAME:
        anvil_build_store(ctx, n, p);
        anvil_build_store(ctx, anvil_build_trunc(ctx, n, anvil_type_i8(ctx), "low"), p);
        result = anvil_build_load(ctx, i32, p, "whole");
        break;
    case SHAPE_DIVIDE_CONST:
    case SHAPE_DIVIDE_VARIABLE:
    case SHAPE_FP_BETWEEN:
    case SHAPE_FP_QUIET: {
        if (shape == SHAPE_FP_BETWEEN)
            anvil_func_set_fp_environment_access(func, true);
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), g);
        anvil_value_t *value;
        if (shape == SHAPE_DIVIDE_CONST)
            value = anvil_build_sdiv(ctx, n, anvil_const_i32(ctx, 4), "quarter");
        else if (shape == SHAPE_DIVIDE_VARIABLE)
            value = anvil_build_sdiv(ctx, anvil_const_i32(ctx, 100), n, "ratio");
        else
            value = anvil_build_fptosi(ctx, anvil_build_sitofp(ctx, n, f32, "real"), i32, "back");
        anvil_build_store(ctx, value, g);
        break;
    }
    case SHAPE_LOOP_INDEX: {
        anvil_value_t *i = loop(ctx, func, &exit);
        anvil_value_t *index = anvil_build_sext(ctx, anvil_build_and(ctx, i, anvil_const_i32(ctx, 1), "low"), anvil_type_i64(ctx), "at");
        anvil_value_t *indices[] = { anvil_const_i64(ctx, 0), index }, *one[] = { anvil_const_i64(ctx, 1) };
        anvil_value_t *q = anvil_build_gep(ctx, array, t, indices, 2, "q");
        anvil_build_store(ctx, i, anvil_build_gep(ctx, i32, q, one, 1, "next"));
        anvil_value_t *seen = anvil_build_load(ctx, i32, q, "seen");
        close_loop(ctx, i, n, exit);
        result = seen;
        break;
    }
    case SHAPE_COPY_SOURCE:
    case SHAPE_COPY_KNOWN: {
        anvil_type_t *bytes = anvil_type_ptr(ctx, anvil_type_i8(ctx));
        anvil_value_t *known = shape == SHAPE_COPY_KNOWN ? anvil_build_alloca(ctx, i32, "known") : NULL;
        if (known)
            anvil_build_store(ctx, n, known);
        anvil_value_t *source = anvil_build_bitcast(ctx, known ? known : p, bytes, "source");
        anvil_build_mem_copy(ctx, anvil_build_bitcast(ctx, t, bytes, "bytes"), source, size_constant(ctx, 4), NULL);
        anvil_build_store(ctx, n, element(ctx, array, t, 0));
        result = anvil_build_load(ctx, i32, element(ctx, array, t, 0), "first");
        break;
    }
    case SHAPE_FILL_JOIN: {
        anvil_value_t *bytes = anvil_build_bitcast(ctx, t, anvil_type_ptr(ctx, anvil_type_i8(ctx)), "bytes");
        left = anvil_block_create(func, "left");
        join = anvil_block_create(func, "join");
        anvil_build_mem_fill(ctx, bytes, anvil_const_u8(ctx, 0), size_constant(ctx, 16), NULL);
        anvil_build_br_cond(ctx, c, left, join);
        anvil_set_insert_point(ctx, left);
        anvil_value_t *x = anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "x");
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_value_t *merged = anvil_build_phi(ctx, i32, "merged");
        anvil_phi_add_incoming(merged, x, left);
        anvil_phi_add_incoming(merged, n, entry);
        anvil_build_mem_fill(ctx, bytes, anvil_const_u8(ctx, 7), size_constant(ctx, 16), NULL);
        result = anvil_build_add(ctx, merged, anvil_build_load(ctx, i32, element(ctx, array, t, 1), "second"), "sum");
        break;
    }
    case SHAPE_PHI_ADDRESS:
    case SHAPE_PHI_READ:
    case SHAPE_HIDDEN_VARIABLE: {
        anvil_value_t *q;
        if (shape != SHAPE_HIDDEN_VARIABLE) {
            left = anvil_block_create(func, "left");
            right = anvil_block_create(func, "right");
            join = anvil_block_create(func, "join");
            anvil_build_br_cond(ctx, c, left, right);
            anvil_set_insert_point(ctx, left);
            anvil_value_t *first = element(ctx, array, t, 0);
            anvil_build_br(ctx, join);
            anvil_set_insert_point(ctx, right);
            anvil_value_t *second = element(ctx, array, t, 1);
            anvil_build_br(ctx, join);
            anvil_set_insert_point(ctx, join);
            q = anvil_build_phi(ctx, pointer, "q");
            anvil_phi_add_incoming(q, first, left);
            anvil_phi_add_incoming(q, second, right);
        } else {
            anvil_value_t *indices[] = { anvil_const_i64(ctx, 0), anvil_build_sext(ctx, n, anvil_type_i64(ctx), "at") };
            q = anvil_build_gep(ctx, array, t, indices, 2, "q");
        }
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), q);
        if (shape == SHAPE_HIDDEN_VARIABLE)
            call(ctx, clobber, NULL);
        else if (shape == SHAPE_PHI_READ)
            result = anvil_build_load(ctx, i32, element(ctx, array, t, 1), "between");
        anvil_build_store(ctx, n, q);
        if (shape != SHAPE_PHI_READ)
            result = anvil_build_load(ctx, i32, element(ctx, array, t, 0), "first");
        break;
    }
    case SHAPE_COUNT:
        break;
    }
    anvil_build_ret(ctx, result);
}

static size_t count_stores(const anvil_func_t *func)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == ANVIL_OP_STORE || anvil_mem_op_writes(instr->op);
    }
    return count;
}

/* The stores each shape removes. */
/* Hexadecimal FP (the S/370 and S/390 default) traps on exponent overflow
 * whatever the environment setting: its conversions stay in place. */
static size_t removed(shape_t shape, bool hexadecimal)
{
    if (shape == SHAPE_FP_QUIET)
        return hexadecimal ? 0 : 1;
    switch (shape) {
    case SHAPE_STACK_INIT:
        return 4;
    case SHAPE_DIAMOND:
    case SHAPE_LOCAL_RETURN:
    case SHAPE_CALL_HIDDEN:
    case SHAPE_LOOP_READ:
    case SHAPE_CLASS:
    case SHAPE_FAULT_QUIET:
    case SHAPE_DIVIDE_CONST:
    case SHAPE_FILL_JOIN:
    case SHAPE_PHI_ADDRESS:
        return 1;
    case SHAPE_LOOP_LOCAL:
    case SHAPE_COPY_KNOWN:
        return 2;
    default:
        return 0;
    }
}

static void test_shape(anvil_arch_t arch, shape_t shape)
{
    built_t built;
    build(arch, shape, &built);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(built.func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "shape %d input: %s\n", (int)shape, error);
    check(valid, "the input is valid", arch);
    size_t before = count_stores(built.func);
    size_t expected = removed(shape, anvil_ctx_get_fp_format(built.ctx) == ANVIL_FP_HFP);
    anvil_pass_result_t status = anvil_pass_dead_store(built.func);
    check(status == (expected ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED), "the pass reports its change", arch);
    if (count_stores(built.func) + expected != before)
        fprintf(stderr, "shape %d: %zu of %zu stores left\n", (int)shape, count_stores(built.func), before);
    check(count_stores(built.func) + expected == before, "the dead stores go, the others stay", arch);
    valid = anvil_func_verify(built.func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "shape %d: %s\n", (int)shape, error);
    check(valid, "the result is valid", arch);
    check(anvil_pass_dead_store(built.func) == ANVIL_PASS_RUN_UNCHANGED, "a second run changes nothing", arch);

    char *output = NULL;
    size_t length = 0;
    check(anvil_module_codegen(built.module, &output, &length) == ANVIL_OK && output && length, "the result prints", arch);
    free(output);
    anvil_module_destroy(built.module);
    anvil_ctx_destroy(built.ctx);
}

/* Every allocation the pass makes may fail: it then reports an error and
 * leaves the function as it was; past them it completes as without failures. */
static void test_allocation_failures(anvil_arch_t arch, shape_t shape)
{
    for (size_t allowance = 0;; allowance++) {
        built_t built;
        build(arch, shape, &built);
        size_t before = count_stores(built.func);
        anvil_test_fail_alloc_after(built.ctx, allowance);
        anvil_pass_result_t status = anvil_pass_dead_store(built.func);
        anvil_test_disable_alloc_fail(built.ctx);
        anvil_ctx_clear_error(built.ctx);
        char error[256] = { 0 };
        check(anvil_func_verify(built.func, error, sizeof(error)), "valid IR after an allocation failure", arch);
        bool done = status != ANVIL_PASS_RUN_ERROR;
        check(count_stores(built.func) + (done ? removed(shape, anvil_ctx_get_fp_format(built.ctx) == ANVIL_FP_HFP) : 0) == before, "a failed run removes nothing", arch);
        anvil_module_destroy(built.module);
        anvil_ctx_destroy(built.ctx);
        if (done || allowance > 64) {
            check(done, "the pass completes once allocations succeed", arch);
            break;
        }
    }
}

/* anvil_memory_hidden: a stack object only accesses, address arithmetic,
 * merges and compares reach stays hidden; passed, stored, converted or
 * returned, it is not. */
static void test_hidden(anvil_arch_t arch)
{
    enum { ACCESSED, COMPARED, PASSED, STORED, CONVERTED, RETURNED, MERGED_PASSED, PHI_PASSED, ATOMIC, CASES };
    for (int kind = ACCESSED; kind < CASES; kind++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "hidden");
        anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
        anvil_type_t *params[] = { pointer, anvil_type_i1(ctx) };
        anvil_type_t *returned = kind == RETURNED ? pointer : i32;
        anvil_func_t *func = anvil_func_create(module, "h", anvil_type_func(ctx, returned, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_func_t *use = anvil_func_declare(module, "use", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false));
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *t = anvil_build_alloca(ctx, i32, "t"), *other = anvil_build_alloca(ctx, i32, "other");
        anvil_value_t *p = anvil_func_get_param(func, 0);
        anvil_value_t *zero[] = { anvil_const_i32(ctx, 0) };
        anvil_value_t *cell = anvil_build_gep(ctx, i32, t, zero, 1, "cell");
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), cell);
        anvil_value_t *value = anvil_build_load(ctx, i32, cell, "value");
        if (kind == COMPARED)
            value = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, cell, p, "same"), i32, "flag");
        else if (kind == PASSED || kind == MERGED_PASSED)
            call(ctx, use, kind == PASSED ? cell : anvil_build_select(ctx, anvil_func_get_param(func, 1), other, cell, "either"));
        else if (kind == STORED)
            anvil_build_store(ctx, cell, anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, pointer), "slot"));
        else if (kind == ATOMIC)
            anvil_build_atomic_store(ctx, cell, anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, pointer), "slot"), ANVIL_ORDER_SEQ_CST);
        else if (kind == PHI_PASSED) {
            anvil_block_t *left = anvil_block_create(func, "left"), *right = anvil_block_create(func, "right");
            anvil_block_t *join = anvil_block_create(func, "join");
            anvil_build_br_cond(ctx, anvil_func_get_param(func, 1), left, right);
            anvil_set_insert_point(ctx, left);
            anvil_build_br(ctx, join);
            anvil_set_insert_point(ctx, right);
            anvil_build_br(ctx, join);
            anvil_set_insert_point(ctx, join);
            anvil_value_t *either = anvil_build_phi(ctx, pointer, "either");
            anvil_phi_add_incoming(either, other, left);
            anvil_phi_add_incoming(either, cell, right);
            call(ctx, use, either);
        } else if (kind == CONVERTED)
            value = anvil_build_trunc(ctx, anvil_build_ptrtoint(ctx, cell, anvil_type_i64(ctx), "bits"), i32, "low");
        anvil_build_ret(ctx, kind == RETURNED ? cell : value);
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)), "the hidden-object input is valid", arch);
        check(anvil_memory_hidden(t) == (kind == ACCESSED || kind == COMPARED), "a stack object is hidden until its address leaves", arch);
        check(anvil_memory_hidden(other) == (kind != MERGED_PASSED && kind != PHI_PASSED), "a merge passes on what it merges", arch);
        check(!anvil_memory_hidden(p), "only a stack allocation is hidden", arch);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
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
        test_allocation_failures(archs[index], SHAPE_DIAMOND);
        test_allocation_failures(archs[index], SHAPE_LOOP_LOCAL);
        test_hidden(archs[index]);
    }
    if (failures) {
        fprintf(stderr, "dead store regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("dead store regression tests passed\n");
    return 0;
}
