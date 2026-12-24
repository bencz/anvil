#include <anvil/anvil_internal.h>
#include <anvil/anvil_analysis.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>

/* index from 0 while < count (or from count while > 0), its step index + 1
 * (1 + index when `commuted`) or index - 1, with a volatile store and load
 * per iteration: count <= 8 unrolls completely, one copy per iteration. */
static bool run_case(anvil_arch_t arch, int count, bool descending, bool commuted, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "unroll_contracts");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_type_t *type = anvil_type_func(ctx, integer, &pointer, 1, false);
    anvil_func_t *func = anvil_func_create(module, "iterate", type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *address = anvil_func_get_param(func, 0);
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_value_t *zero = anvil_const_i32(ctx, 0);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_value_t *bound = anvil_const_i32(ctx, count);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, integer, "index");
    anvil_value_t *a = anvil_build_phi(ctx, integer, "a");
    anvil_value_t *b = anvil_build_phi(ctx, integer, "b");
    anvil_value_t *condition = descending ? anvil_build_cmp_gt(ctx, index, zero, "condition") : anvil_build_cmp_lt(ctx, index, bound, "condition");
    anvil_build_br_cond(ctx, condition, body, exit);

    anvil_set_insert_point(ctx, body);
    anvil_memory_access_t access = { .is_volatile = true };
    anvil_build_store_ex(ctx, a, address, &access);
    anvil_value_t *loaded = anvil_build_load_ex(ctx, integer, address, &access, "loaded");
    anvil_value_t *sum = anvil_build_add(ctx, loaded, b, "sum");
    anvil_value_t *next = descending ? anvil_build_sub(ctx, index, one, "next")
                        : commuted   ? anvil_build_add(ctx, one, index, "next")
                                     : anvil_build_add(ctx, index, one, "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, descending ? bound : zero, func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(a, zero, func->entry);
    anvil_phi_add_incoming(a, b, body);
    anvil_phi_add_incoming(b, one, func->entry);
    anvil_phi_add_incoming(b, sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_value_t *result = anvil_build_add(ctx, a, b, "result");
    anvil_build_ret(ctx, result);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);

    anvil_pass_result_t status = anvil_pass_unroll(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed)
    {
        bool eligible = count <= 8;
        valid &= status == (eligible ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED);
        size_t loads = 0;
        size_t stores = 0;
        size_t phis = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
        {
            for (anvil_instr_t *instruction = block->first; instruction; instruction = instruction->next)
            {
                loads += instruction->op == ANVIL_OP_LOAD && instruction->memory_access.is_volatile;
                stores += instruction->op == ANVIL_OP_STORE && instruction->memory_access.is_volatile;
                phis += instruction->op == ANVIL_OP_PHI;
            }
        }

        valid &= loads == (eligible ? (size_t)count : 1) && stores == loads && phis == (eligible ? 0 : 3);
        valid &= anvil_pass_unroll(func) == ANVIL_PASS_RUN_UNCHANGED;
        anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
        anvil_pass_manager_set_level(manager, ANVIL_OPT_AGGRESSIVE);
        valid &= anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR;
        anvil_pass_manager_destroy(manager);
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length != 0;
        free(assembly);
    }

    if (!valid)
    {
        fprintf(stderr, "unroll failure: arch=%d count=%d descending=%d commuted=%d allowance=%zu status=%d error=%s context=%s\n", arch, count, descending, commuted,
                allowance, status, error, anvil_ctx_get_error(ctx));
        anvil_dump_module(stderr, module);
    }

    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A narrow counter as C promotes it: i is u16 from 0 while < 16, the
 * header widens it (read by the body and after the loop), the step is
 * trunc(zext(i) + 4); or i is i8 from 8 while > -8, by trunc(sext(i) - 3).
 * Four or six iterations unroll; the value read after the loop is the
 * header's work once more, on the final counter (16, or -10). */
static bool run_narrow_case(anvil_arch_t arch, bool down, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "unroll_narrow");
    anvil_type_t *narrow = down ? anvil_type_i8(ctx) : anvil_type_u16(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_func_t *func = anvil_func_create(module, "narrow", anvil_type_func(ctx, i32, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, narrow, "i");
    anvil_value_t *wide = down ? anvil_build_sext(ctx, index, i32, "wide") : anvil_build_zext(ctx, index, i32, "wide");
    anvil_value_t *more = down ? anvil_build_cmp_gt(ctx, index, anvil_const_i8(ctx, -8), "more") : anvil_build_cmp_ult(ctx, index, anvil_const_u16(ctx, 16), "more");
    anvil_build_br_cond(ctx, more, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_memory_access_t access = { .is_volatile = true };
    anvil_build_store_ex(ctx, wide, anvil_func_get_param(func, 0), &access);
    anvil_value_t *step = down ? anvil_build_sub(ctx, wide, anvil_const_i32(ctx, 3), "step") : anvil_build_add(ctx, wide, anvil_const_i32(ctx, 4), "step");
    anvil_value_t *next = anvil_build_trunc(ctx, step, narrow, "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, down ? anvil_const_i8(ctx, 8) : anvil_const_u16(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, wide);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_unroll(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed)
    {
        size_t stores = 0, phis = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instruction = block->first; instruction; instruction = instruction->next)
            {
                stores += instruction->op == ANVIL_OP_STORE;
                phis += instruction->op == ANVIL_OP_PHI;
            }
        valid &= status == ANVIL_PASS_RUN_CHANGED && stores == (down ? 6u : 4u) && phis == 0;
        valid &= anvil_pass_const_fold(func) != ANVIL_PASS_RUN_ERROR;
        const anvil_value_t *returned = exit->last && exit->last->op == ANVIL_OP_RET ? exit->last->operands[0] : NULL;
        valid &= returned && returned->kind == ANVIL_VAL_CONST_INT && returned->data.i == (down ? -10 : 16);
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length != 0;
        free(assembly);
    }
    if (!valid)
    {
        fprintf(stderr, "narrow unroll failure: arch=%d down=%d allowance=%zu status=%d error=%s\n", arch, down, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

typedef enum { NEST_TRIANGLE, NEST_SQUARE_TOO_LARGE, DO_WHILE_ONE_BLOCK, DO_WHILE_LATCH } nest_shape_t;

static anvil_value_t *element(anvil_ctx_t *ctx, anvil_value_t *base, anvil_value_t *row, anvil_value_t *column, int64_t width)
{
    anvil_value_t *scaled = anvil_build_mul(ctx, row, anvil_const_i32(ctx, (int32_t)width), "scaled");
    anvil_value_t *index = anvil_build_add(ctx, scaled, column, "index");
    return anvil_build_gep(ctx, anvil_type_i32(ctx), base, &index, 1, "element");
}

/* for (i = 0; i < n; i++) for (j = i + 1 (or 0); j < n; j++) swap a[i][j] and
 * a[j][i] through volatile accesses: n = 4 from i + 1 (a transpose, six
 * swaps) unrolls whole, the outer loop first and then each copy's inner
 * loop, whose start is a constant there; n = 8 from 0 (64 swaps) is past
 * the growth limit, so only the inner loop unrolls, and the outer one
 * stays.  A do-while loop (its test after the body, in its one block or
 * in its latch) storing i for i = 0 to 4 unrolls to five stores. */
static bool run_nest_case(anvil_arch_t arch, nest_shape_t shape, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "unroll_nest");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_func_t *func = anvil_func_create(module, "nest", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *base = anvil_func_get_param(func, 0);
    anvil_value_t *zero = anvil_const_i32(ctx, 0), *one = anvil_const_i32(ctx, 1);
    anvil_memory_access_t access = { .is_volatile = true };
    bool nest = shape == NEST_TRIANGLE || shape == NEST_SQUARE_TOO_LARGE;
    int64_t n = shape == NEST_TRIANGLE ? 4 : 8;
    anvil_block_t *exit = NULL;
    if (nest)
    {
        anvil_value_t *bound = anvil_const_i32(ctx, (int32_t)n);
        anvil_block_t *outer = anvil_block_create(func, "outer"), *inner_entry = anvil_block_create(func, "inner.entry");
        anvil_block_t *inner = anvil_block_create(func, "inner"), *body = anvil_block_create(func, "body");
        anvil_block_t *latch = anvil_block_create(func, "latch");
        exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, outer);
        anvil_set_insert_point(ctx, outer);
        anvil_value_t *i = anvil_build_phi(ctx, integer, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, bound, "more.i"), inner_entry, exit);
        anvil_set_insert_point(ctx, inner_entry);
        anvil_value_t *start = shape == NEST_TRIANGLE ? anvil_build_add(ctx, i, one, "start") : zero;
        anvil_build_br(ctx, inner);
        anvil_set_insert_point(ctx, inner);
        anvil_value_t *j = anvil_build_phi(ctx, integer, "j");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, bound, "more.j"), body, latch);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *upper = element(ctx, base, i, j, n), *lower = element(ctx, base, j, i, n);
        anvil_value_t *x = anvil_build_load_ex(ctx, integer, upper, &access, "x");
        anvil_value_t *y = anvil_build_load_ex(ctx, integer, lower, &access, "y");
        anvil_build_store_ex(ctx, y, upper, &access);
        anvil_build_store_ex(ctx, x, lower, &access);
        anvil_value_t *j_next = anvil_build_add(ctx, j, one, "j.next");
        anvil_build_br(ctx, inner);
        anvil_set_insert_point(ctx, latch);
        anvil_value_t *i_next = anvil_build_add(ctx, i, one, "i.next");
        anvil_build_br(ctx, outer);
        anvil_phi_add_incoming(i, zero, func->entry);
        anvil_phi_add_incoming(i, i_next, latch);
        anvil_phi_add_incoming(j, start, inner_entry);
        anvil_phi_add_incoming(j, j_next, body);
    }
    else
    {
        anvil_block_t *header = anvil_block_create(func, "header");
        anvil_block_t *latch = shape == DO_WHILE_LATCH ? anvil_block_create(func, "latch") : header;
        exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, integer, "i");
        anvil_build_store_ex(ctx, i, base, &access);
        if (latch != header)
        {
            anvil_build_br(ctx, latch);
            anvil_set_insert_point(ctx, latch);
        }
        anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
        anvil_value_t *more = latch != header ? anvil_build_cmp_lt(ctx, next, anvil_const_i32(ctx, 5), "more") : anvil_build_cmp_ne(ctx, next, anvil_const_i32(ctx, 5), "more");
        anvil_build_br_cond(ctx, more, header, exit);
        anvil_phi_add_incoming(i, zero, func->entry);
        anvil_phi_add_incoming(i, next, latch);
    }
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_unroll(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed && valid)
    {
        size_t loads = 0, stores = 0, phis = 0, loops = SIZE_MAX;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            {
                loads += instr->op == ANVIL_OP_LOAD && instr->memory_access.is_volatile;
                stores += instr->op == ANVIL_OP_STORE && instr->memory_access.is_volatile;
                phis += instr->op == ANVIL_OP_PHI;
            }
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t analysis;
        if (anvil_opt_cfg_build(func, &cfg))
        {
            if (anvil_loop_analysis_build(&cfg, &analysis))
            {
                loops = analysis.count;
                anvil_loop_analysis_destroy(&analysis);
            }
            anvil_opt_cfg_destroy(&cfg);
        }
        switch (shape)
        {
        case NEST_TRIANGLE:
            valid = status == ANVIL_PASS_RUN_CHANGED && loads == 12 && stores == 12 && phis == 0 && loops == 0;
            break;
        case NEST_SQUARE_TOO_LARGE:
            valid = status == ANVIL_PASS_RUN_CHANGED && loads == 16 && stores == 16 && phis == 1 && loops == 1;
            break;
        default:
            valid = status == ANVIL_PASS_RUN_CHANGED && loads == 0 && stores == 5 && phis == 0 && loops == 0;
            break;
        }
        valid &= anvil_pass_unroll(func) == ANVIL_PASS_RUN_UNCHANGED;
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length != 0;
        free(assembly);
    }
    if (!valid)
    {
        fprintf(stderr, "unroll nest failure: arch=%d shape=%d allowance=%zu status=%d error=%s\n", arch, shape, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A loop of four trips calling `callee`: a declaration costs its call and
 * the loop unrolls into four calls; a body of 40 instructions the inliner
 * may bring costs that body in each copy, past the budget, and the loop
 * stays (unrolled first, each copy would be inlined and grow again). */
static bool run_call_case(anvil_arch_t arch, bool defined)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "unroll_calls");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *signature = anvil_type_func(ctx, integer, &integer, 1, false);
    anvil_func_t *callee = defined ? anvil_func_create(module, "mix", signature, ANVIL_LINK_INTERNAL) : anvil_func_declare(module, "mix", signature);
    if (defined)
    {
        anvil_set_insert_point(ctx, callee->entry);
        anvil_value_t *value = anvil_func_get_param(callee, 0);
        for (int step = 0; step < 40; step++)
            value = anvil_build_xor(ctx, anvil_build_mul(ctx, value, anvil_const_i32(ctx, 31 + step), "scaled"), anvil_const_i32(ctx, step), "mixed");
        anvil_build_ret(ctx, value);
    }
    anvil_func_t *func = anvil_func_create(module, "calls", anvil_type_func(ctx, integer, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, integer, "i"), *sum = anvil_build_phi(ctx, integer, "sum");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_const_i32(ctx, 4), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *argument = i;
    anvil_value_t *mixed = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), &argument, 1, "mixed", &mixed);
    anvil_value_t *next_sum = anvil_build_add(ctx, sum, mixed, "next.sum");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(sum, next_sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, sum);

    anvil_pass_result_t status = anvil_pass_unroll(func);
    char error[256] = { 0 };
    size_t calls = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            calls += instr->op == ANVIL_OP_CALL;
    bool valid = anvil_func_verify(func, error, sizeof(error)) &&
                 (defined ? status == ANVIL_PASS_RUN_UNCHANGED && calls == 1 : status == ANVIL_PASS_RUN_CHANGED && calls == 4);
    if (!valid)
    {
        fprintf(stderr, "unroll call failure: arch=%d defined=%d status=%d calls=%zu error=%s\n", arch, defined, status, calls, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

int main(void)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 500 && !completed; allowance++)
    {
        if (!run_case(ANVIL_ARCH_X86_64, 5, false, false, allowance, &completed))
            return 1;
    }

    if (!completed)
        return 1;

    completed = false;
    for (size_t allowance = 0; allowance < 500 && !completed; allowance++)
    {
        if (!run_narrow_case(ANVIL_ARCH_X86_64, false, allowance, &completed))
            return 1;
    }
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
    {
        for (int down = 0; down < 2; down++)
        {
            if (!run_narrow_case(arch, down != 0, SIZE_MAX, &completed) || !completed)
                return 1;
        }
    }

    for (nest_shape_t shape = NEST_TRIANGLE; shape <= DO_WHILE_LATCH; shape++)
    {
        completed = false;
        for (size_t allowance = 0; allowance < 2000 && !completed; allowance++)
        {
            if (!run_nest_case(ANVIL_ARCH_X86_64, shape, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
        for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
        {
            if (!run_nest_case(arch, shape, SIZE_MAX, &completed) || !completed)
                return 1;
        }
    }
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
    {
        for (int defined = 0; defined < 2; defined++)
        {
            if (!run_call_case(arch, defined != 0))
                return 1;
        }
    }

    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
    {
        for (int count = 0; count <= 9; count++)
        {
            for (unsigned shape = 0; shape < 3; shape++)
            {
                if (!run_case(arch, count, shape == 1, shape == 2, SIZE_MAX, &completed) || !completed)
                    return 1;
            }
        }
    }

    return 0;
}
