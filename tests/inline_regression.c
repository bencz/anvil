#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_x86_64_mir.h>
#include <stdio.h>
#include <stdlib.h>

static size_t count_calls(anvil_func_t *func)
{
    size_t count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
    {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == ANVIL_OP_CALL;
    }

    return count;
}

/* An internal callee inlines, and an external one when nothing can replace
 * it; a weak one, or an external one under PIC (interposable at load time),
 * keeps its call. */
static bool run_case(anvil_arch_t arch, anvil_linkage_t linkage, bool pic, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (pic && anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) != ANVIL_OK)
    {
        anvil_ctx_destroy(ctx);
        *completed = true;
        return true;
    }
    anvil_module_t *module = anvil_module_create(ctx, "inline_contracts");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, integer, &integer, 1, false);
    anvil_func_t *callee = anvil_func_create(module, "select_value", type, linkage);
    anvil_value_t *parameter = anvil_func_get_param(callee, 0);
    anvil_value_t *zero = anvil_const_i32(ctx, 0);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_block_t *positive = anvil_block_create(callee, "positive");
    anvil_block_t *negative = anvil_block_create(callee, "negative");
    anvil_set_insert_point(ctx, callee->entry);
    anvil_instr_t *selection = anvil_build_switch(ctx, parameter, positive);
    anvil_switch_add_case(selection, zero, negative);
    anvil_set_insert_point(ctx, positive);
    anvil_build_ret(ctx, anvil_build_add(ctx, parameter, one, "incremented"));
    anvil_set_insert_point(ctx, negative);
    anvil_build_ret(ctx, one);

    anvil_func_t *caller = anvil_func_create(module, "caller", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(caller, "header");
    anvil_block_t *body = anvil_block_create(caller, "body");
    anvil_block_t *exit = anvil_block_create(caller, "exit");
    anvil_set_insert_point(ctx, caller->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, integer, "index");
    anvil_value_t *condition = anvil_build_cmp_lt(ctx, index, anvil_func_get_param(caller, 0), "condition");
    anvil_build_br_cond(ctx, condition, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *next = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), &index, 1, "next", &next);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, zero, caller->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, index);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);

    anvil_pass_result_t status = anvil_pass_inline(caller);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(caller, error, sizeof(error)) && anvil_func_verify(callee, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed)
    {
        bool eligible = linkage == ANVIL_LINK_INTERNAL || (linkage == ANVIL_LINK_EXTERNAL && !pic);
        valid &= status == (eligible ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED);
        valid &= count_calls(caller) == (eligible ? 0 : 1);
        valid &= anvil_pass_inline(caller) == ANVIL_PASS_RUN_UNCHANGED;
        anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
        anvil_pass_manager_set_level(manager, ANVIL_OPT_AGGRESSIVE);
        valid &= anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR;
        anvil_pass_manager_destroy(manager);
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length != 0;
        free(assembly);
    }
    else
        valid &= count_calls(caller) == 1;

    if (!valid)
    {
        fprintf(stderr, "inline failure: arch=%d linkage=%d pic=%d allowance=%zu status=%d error=%s context=%s\n", arch, linkage, pic, allowance, status, error,
                anvil_ctx_get_error(ctx));
        anvil_dump_module(stderr, module);
        if (arch == ANVIL_ARCH_X86_64)
        {
            anvil_mir_func_t *mir = anvil_x86_64_lower_func_to_mir(caller);
            if (mir)
            {
                bool legal = anvil_x86_64_verify_mir_legal(mir, error, sizeof(error));
                fprintf(stderr, "lowered legal=%d %s\n", legal, error);
                bool allocated = anvil_x86_64_regalloc_mir(mir);
                legal = anvil_x86_64_verify_mir_legal(mir, error, sizeof(error));
                fprintf(stderr, "allocated=%d legal=%d %s\n", allocated, legal, error);
                anvil_mir_func_destroy(mir);
            }
        }
    }

    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* The target of the only call in `func`, or NULL. */
static anvil_func_t *only_callee(anvil_func_t *func)
{
    anvil_func_t *target = NULL;
    size_t calls = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->op == ANVIL_OP_CALL && calls++ == 0 && instr->operands[0]->kind == ANVIL_VAL_FUNC)
                target = instr->operands[0]->data.func;
    return calls == 1 ? target : NULL;
}

/* even(n) = n ? odd(n - 1) : 1 and odd(n) = n ? even(n - 1) : 0 call each
 * other, is_even calls even.  odd, called from even alone, inlines there:
 * the copy holds no call to odd, and even's call to itself becomes a loop,
 * so the -O3 pipeline leaves even no call.  With is_even calling odd too
 * (`shared`), neither inlines into the other (each copy would bring a call
 * into the cycle back), and the pipeline converges. */
static bool run_mutual_recursion(anvil_arch_t arch, bool shared)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "mutual_recursion");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, integer, &integer, 1, false);
    anvil_func_t *even = anvil_func_create(module, "even", type, ANVIL_LINK_INTERNAL);
    anvil_func_t *odd = anvil_func_create(module, "odd", type, ANVIL_LINK_INTERNAL);
    anvil_func_t *pair[] = {even, odd};
    for (int i = 0; i < 2; i++) {
        anvil_func_t *func = pair[i];
        anvil_block_t *recurse = anvil_block_create(func, "recurse");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_value_t *n = anvil_func_get_param(func, 0);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, n, anvil_const_i32(ctx, 0), "nonzero"), recurse, done);
        anvil_set_insert_point(ctx, recurse);
        anvil_value_t *less = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "less");
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(pair[1 - i]), &less, 1, "result", &result);
        anvil_build_ret(ctx, result);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_const_i32(ctx, i == 0 ? 1 : 0));
    }
    anvil_func_t *caller = anvil_func_create(module, "is_even", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, caller->entry);
    anvil_value_t *argument = anvil_func_get_param(caller, 0), *result = NULL, *other = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(even), &argument, 1, "result", &result);
    if (shared)
        anvil_build_call_checked(ctx, anvil_func_get_value(odd), &argument, 1, "other", &other);
    anvil_build_ret(ctx, shared ? anvil_build_xor(ctx, result, other, "both") : result);

    anvil_pass_result_t inlined = anvil_pass_inline(even);
    bool valid = shared ? inlined == ANVIL_PASS_RUN_UNCHANGED && only_callee(even) == odd
                        : inlined == ANVIL_PASS_RUN_CHANGED && only_callee(even) == even && anvil_func_verify(even, NULL, 0);
    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_AGGRESSIVE);
    valid &= anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR;
    anvil_pass_manager_destroy(manager);
    valid &= anvil_module_verify(module, NULL, 0) && count_calls(caller) == (shared ? 2u : 1u);
    if (shared)
        valid &= only_callee(even) == odd && only_callee(odd) == even;
    else
        valid &= count_calls(even) == 0;
    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length != 0;
    free(assembly);
    if (!valid)
        fprintf(stderr, "mutual recursion failure: arch=%d shared=%d context=%s\n", arch, shared, anvil_ctx_get_error(ctx));
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* `groups` groups of ten calls in straight code, sum += c_k(a[g % 64] + g),
 * of the one-compare callees c_k(x) = x > 7k + 3: cleanup shrinks the caller
 * after each round of inlining, and the pipeline converges anyway (the
 * inliner spends a growth budget, not a cap on the shrinking caller's size),
 * leaving no budget behind; ten groups inline whole. */
static bool run_growth_budget(anvil_arch_t arch, anvil_opt_level_t level, unsigned groups)
{
    enum { CALLEES = 10, ELEMENTS = 64 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "growth_budget");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_type_t *compare_type = anvil_type_func(ctx, integer, &integer, 1, false);
    anvil_func_t *callees[CALLEES];
    for (unsigned k = 0; k < CALLEES; k++)
    {
        char name[16];
        snprintf(name, sizeof(name), "c%u", k);
        callees[k] = anvil_func_create(module, name, compare_type, ANVIL_LINK_INTERNAL);
        anvil_set_insert_point(ctx, callees[k]->entry);
        anvil_value_t *above = anvil_build_cmp_gt(ctx, anvil_func_get_param(callees[k], 0), anvil_const_i32(ctx, 7 * (int32_t)k + 3), "above");
        anvil_build_ret(ctx, anvil_build_zext(ctx, above, integer, "result"));
    }
    anvil_func_t *caller = anvil_func_create(module, "work", anvil_type_func(ctx, integer, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, caller->entry);
    anvil_value_t *sum = anvil_const_i32(ctx, 0);
    for (unsigned group = 0; group < groups; group++)
    {
        anvil_value_t *index = anvil_const_i32(ctx, (int32_t)(group % ELEMENTS));
        anvil_value_t *address = anvil_build_gep(ctx, integer, anvil_func_get_param(caller, 0), &index, 1, "address");
        anvil_value_t *argument = anvil_build_add(ctx, anvil_build_load(ctx, integer, address, "element"), anvil_const_i32(ctx, (int32_t)group), "argument");
        for (unsigned k = 0; k < CALLEES; k++)
        {
            anvil_value_t *result = NULL;
            anvil_build_call_checked(ctx, anvil_func_get_value(callees[k]), &argument, 1, "result", &result);
            sum = anvil_build_add(ctx, sum, result, "sum");
        }
    }
    anvil_build_ret(ctx, sum);

    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, level);
    bool valid = anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR;
    anvil_pass_manager_destroy(manager);
    char error[256] = { 0 };
    valid &= anvil_func_verify(caller, error, sizeof(error));
    valid &= caller->inline_budget == ANVIL_INLINE_BUDGET_NONE;
    if (groups <= 10)
        valid &= count_calls(caller) == 0;
    char *assembly = NULL;
    size_t length = 0;
    valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length != 0;
    free(assembly);
    if (!valid)
        fprintf(stderr, "growth budget failure: arch=%d level=%d groups=%u calls=%zu error=%s context=%s\n", arch, level, groups, count_calls(caller), error,
                anvil_ctx_get_error(ctx));
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A module run marks the functions on cycles of calls once: a chain c1 ->
 * c2 -> c3 of small functions inlines whole, while no member of the cycle p
 * -> q -> r -> p, nor the self-recursive s, is inlined, into the cycle or
 * into a caller outside it (outer).  `allowance`: allocations allowed
 * before a failure (SIZE_MAX: none fails); a failed run leaves verifiable
 * IR and no marks. */
static bool run_cycles(anvil_arch_t arch, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "cycles");
    anvil_type_t *integer = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, integer, &integer, 1, false);
    static const char *const chain_names[] = {"c1", "c2", "c3"}, *const cycle_names[] = {"p", "q", "r"};
    anvil_func_t *chain[3], *cycle[4];
    for (int i = 0; i < 3; i++) {
        chain[i] = anvil_func_create(module, chain_names[i], type, ANVIL_LINK_EXTERNAL);
        cycle[i] = anvil_func_create(module, cycle_names[i], type, ANVIL_LINK_EXTERNAL);
    }
    cycle[3] = anvil_func_create(module, "s", type, ANVIL_LINK_EXTERNAL);
    for (int i = 0; i < 4; i++) {
        anvil_value_t *n, *result = NULL;
        if (i < 3) {
            n = anvil_func_get_param(chain[i], 0);
            anvil_set_insert_point(ctx, chain[i]->entry);
            anvil_value_t *next = anvil_build_add(ctx, n, anvil_const_i32(ctx, i + 1), "next");
            if (i < 2)
                anvil_build_call_checked(ctx, anvil_func_get_value(chain[i + 1]), &next, 1, "result", &result);
            anvil_build_ret(ctx, i < 2 ? result : next);
        }
        anvil_block_t *recurse = anvil_block_create(cycle[i], "recurse"), *done = anvil_block_create(cycle[i], "done");
        n = anvil_func_get_param(cycle[i], 0);
        anvil_set_insert_point(ctx, cycle[i]->entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, n, anvil_const_i32(ctx, 0), "nonzero"), recurse, done);
        anvil_set_insert_point(ctx, recurse);
        anvil_value_t *less = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "less");
        anvil_build_call_checked(ctx, anvil_func_get_value(cycle[i == 3 ? 3 : (i + 1) % 3]), &less, 1, "result", &result);
        /* s subtracts from its call's result: no accumulator turns its call into a loop. */
        anvil_build_ret(ctx, i == 3 ? anvil_build_sub(ctx, result, n, "difference") : result);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_const_i32(ctx, i));
    }
    anvil_func_t *outer = anvil_func_create(module, "outer", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, outer->entry);
    anvil_value_t *argument = anvil_func_get_param(outer, 0), *first = NULL, *second = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(cycle[0]), &argument, 1, "first", &first);
    anvil_build_call_checked(ctx, anvil_func_get_value(cycle[3]), &first, 1, "second", &second);
    anvil_build_ret(ctx, second);

    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_AGGRESSIVE);
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t result = anvil_pass_manager_run_module(manager, module);
    anvil_test_fail_alloc_after(ctx, SIZE_MAX);
    anvil_pass_manager_destroy(manager);
    *completed = result != ANVIL_PASS_RUN_ERROR;
    bool valid = anvil_module_verify(module, NULL, 0);
    for (anvil_func_t *func = module->funcs; func; func = func->next)
        valid &= func->call_cycle == ANVIL_CALL_CYCLE_UNKNOWN;
    if (*completed) {
        size_t outer_calls = count_calls(outer), outer_size = 0;
        for (anvil_block_t *block = outer->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                outer_size++;
        valid &= count_calls(chain[0]) == 0 && only_callee(cycle[0]) == cycle[1] && only_callee(cycle[1]) == cycle[2] &&
                 only_callee(cycle[2]) == cycle[0] && only_callee(cycle[3]) == cycle[3] && outer_calls == 2 && outer_size <= 4;
        if (!valid)
            fprintf(stderr, "call cycles failure: arch=%d calls c1=%zu outer=%zu (%zu instructions) p=%zu q=%zu r=%zu s=%zu\n", arch,
                    count_calls(chain[0]), outer_calls, outer_size, count_calls(cycle[0]), count_calls(cycle[1]), count_calls(cycle[2]),
                    count_calls(cycle[3]));
    } else if (!valid)
        fprintf(stderr, "call cycles failure: arch=%d allowance=%zu left unverifiable IR or marks\n", arch, allowance);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

int main(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
    {
        bool completed = false;
        if (!run_mutual_recursion(arch, false) || !run_mutual_recursion(arch, true) || !run_cycles(arch, SIZE_MAX, &completed) || !completed)
            return 1;
        if (!run_growth_budget(arch, ANVIL_OPT_STANDARD, 10) || !run_growth_budget(arch, ANVIL_OPT_STANDARD, 35))
            return 1;
    }
    for (unsigned groups = 20; groups <= 60; groups += 4)
    {
        if (!run_growth_budget(ANVIL_ARCH_X86_64, ANVIL_OPT_STANDARD, groups) || !run_growth_budget(ANVIL_ARCH_X86_64, ANVIL_OPT_AGGRESSIVE, groups))
            return 1;
    }
    for (size_t allowance = 0, done = 0; !done; allowance++)
    {
        bool completed = false;
        if (allowance > 5000 || !run_cycles(ANVIL_ARCH_X86_64, allowance, &completed))
            return 1;
        done = completed;
    }

    bool completed = false;
    for (size_t allowance = 0; allowance < 500 && !completed; allowance++)
    {
        if (!run_case(ANVIL_ARCH_X86_64, ANVIL_LINK_INTERNAL, false, allowance, &completed))
            return 1;
    }

    if (!completed)
        return 1;

    static const anvil_linkage_t linkages[] = { ANVIL_LINK_INTERNAL, ANVIL_LINK_EXTERNAL, ANVIL_LINK_WEAK };
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
    {
        for (size_t linkage = 0; linkage < sizeof(linkages) / sizeof(linkages[0]); linkage++)
        {
            for (int pic = 0; pic < 2; pic++)
            {
                if (!run_case(arch, linkages[linkage], pic != 0, SIZE_MAX, &completed) || !completed)
                    return 1;
            }
        }
    }

    return 0;
}
