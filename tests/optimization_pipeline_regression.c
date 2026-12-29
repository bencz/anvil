#include <anvil/anvil_internal.h>
#include <anvil/anvil_analysis.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_x86_64_mir.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void test_machine_call_effects(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "machine_effects");
    anvil_type_t *type = anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false);
    anvil_func_t *callee = anvil_func_declare(module, "pure_void", type);
    anvil_func_set_effects(callee, 0);
    anvil_func_t *caller = anvil_func_create(module, "caller", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *unused = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "call", &unused);
    anvil_build_ret_void(ctx);

    anvil_mir_func_t *mir = anvil_x86_64_lower_func_to_mir(caller);
    bool found = false;
    if (mir)
    {
        for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++)
        {
            anvil_mir_instr_info_t info;
            anvil_mir_get_instr_info(mir, index, &info);
            if (info.op == ANVIL_MIR_OP_CALL)
                found = info.call_effects == 0;
        }
    }

    if (!found || anvil_pass_dce(caller) != ANVIL_PASS_RUN_CHANGED)
    {
        fprintf(stderr, "FAIL: pure void calls preserve their contract through MIR and DCE\n");
        failures++;
    }

    anvil_mir_func_destroy(mir);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_register_clobbers(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("clobbers");
    anvil_mir_block_t block = anvil_mir_current_block(mir);
    anvil_mir_set_current_block(mir, block);
    anvil_mir_vreg_t across = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t after = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, across, 17);
    anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0);
    anvil_mir_set_instr_clobbers(mir, 1, ANVIL_MIR_REG_GPR, UINT64_C(1));
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, after, 25);
    anvil_mir_vreg_t operands[] = { across, after };
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, sum, operands, 2);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &sum, 1);
    const int registers[] = { 0, 1 };
    const anvil_regalloc_class_config_t config = { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = registers };
    bool allocated = anvil_regalloc_linear_scan_classes(mir, &config, 1);
    const anvil_regalloc_assignment_t *preserved = anvil_mir_get_assignment(mir, across);
    const anvil_regalloc_assignment_t *temporary = anvil_mir_get_assignment(mir, after);
    if (!allocated || !preserved || !temporary || preserved->spilled || temporary->spilled || preserved->phys_reg != 1 || temporary->phys_reg != 0)
    {
        fprintf(stderr, "FAIL: allocation must distinguish values crossing a physical clobber\n");
        failures++;
    }

    char error[256] = { 0 };
    if (!anvil_mir_verify(mir, error, sizeof(error)))
    {
        fprintf(stderr, "FAIL: valid register allocation rejected: %s\n", error);
        failures++;
    }

    if (preserved)
    {
        anvil_regalloc_assignment_t *corrupted = (anvil_regalloc_assignment_t *)preserved;
        corrupted->phys_reg = 0;
        if (anvil_mir_verify(mir, error, sizeof(error)) || !strstr(error, "clobbers"))
        {
            fprintf(stderr, "FAIL: verifier accepted a live value destroyed by a call\n");
            failures++;
        }
    }

    anvil_mir_func_destroy(mir);
}

static void check(bool condition, const char *message)
{
    if (!condition)
    {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

static size_t count_opcode(const anvil_func_t *func, anvil_op_t opcode)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
    {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
        {
            if (instr->op == opcode)
                count++;
        }
    }

    return count;
}

static void test_promotion(anvil_arch_t arch, bool loop, bool initialized, bool escaped)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "promotion");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
    anvil_func_t *func = anvil_func_create(module, "promotion", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *left = anvil_block_create(func, "left");
    anvil_block_t *right = anvil_block_create(func, "right");
    anvil_block_t *join = anvil_block_create(func, "join");
    anvil_value_t *argument = anvil_func_get_param(func, 0);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_value_t *two = anvil_const_i32(ctx, 2);
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *slot = anvil_build_alloca(ctx, i32, "slot");
    if (initialized)
        check(anvil_build_store(ctx, one, slot), "initialize promoted slot");

    if (escaped)
    {
        anvil_type_t *callee_params[] = { slot->type };
        anvil_type_t *callee_type = anvil_type_func(ctx, anvil_type_void(ctx), callee_params, 1, false);
        anvil_func_t *callee = anvil_func_declare(module, "observe", callee_type);
        anvil_value_t *args[] = { slot };
        anvil_value_t *result = NULL;
        check(anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, NULL, &result), "escape allocation to call");
    }

    anvil_value_t *condition = anvil_build_cmp_eq(ctx, argument, one, "condition");
    check(anvil_build_br_cond(ctx, condition, left, right), "branch before promotion");
    anvil_set_insert_point(ctx, left);
    check(anvil_build_store(ctx, two, slot), "left definition");
    check(anvil_build_br(ctx, join), "left branch");
    anvil_set_insert_point(ctx, right);
    check(anvil_build_br(ctx, join), "right branch");
    anvil_set_insert_point(ctx, join);
    anvil_value_t *value = anvil_build_load(ctx, i32, slot, "joined");
    if (loop)
    {
        anvil_block_t *body = anvil_block_create(func, "body");
        anvil_block_t *exit = anvil_block_create(func, "exit");
        anvil_value_t *again = anvil_build_cmp_lt(ctx, value, argument, "again");
        check(anvil_build_br_cond(ctx, again, body, exit), "loop condition");
        anvil_set_insert_point(ctx, body);
        anvil_value_t *next = anvil_build_add(ctx, value, one, "next");
        check(anvil_build_store(ctx, next, slot), "loop definition");
        check(anvil_build_br(ctx, join), "loop backedge");
        anvil_set_insert_point(ctx, exit);
    }

    check(anvil_build_ret(ctx, value), "return joined value");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "valid input to promotion");
    bool eligible = initialized && !escaped;
    check(anvil_pass_mem2reg(func) == (eligible ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED), "promotion eligibility");
    if (!anvil_func_verify(func, error, sizeof(error)))
    {
        fprintf(stderr, "promotion verifier: %s\n", error);
        check(false, "valid promoted SSA");
    }

    check(count_opcode(func, ANVIL_OP_ALLOCA) == (eligible ? 0u : 1u), "only eligible allocation disappears");
    check(count_opcode(func, ANVIL_OP_PHI) == (eligible ? 1u : 0u), "join and loop PHI placement");
    check(anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_UNCHANGED, "promotion reaches a fixpoint");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "lower promoted joins and loops");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A chain of slots, each holding the address of the one before it, read
 * back through every level: promoting the outermost slot leaves the next
 * one only loaded and stored, so one run of mem2reg promotes them all, and
 * the pipeline converges within its default iteration limit. */
static void test_promotion_chain(anvil_arch_t arch)
{
    enum { CHAIN_DEPTH = 24 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "promotion_chain");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
    anvil_func_t *func = anvil_func_create(module, "promotion_chain", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_type_t *types[CHAIN_DEPTH + 1];
    anvil_value_t *slots[CHAIN_DEPTH + 1];
    types[0] = i32;
    slots[0] = anvil_build_alloca(ctx, i32, "level");
    check(anvil_build_store(ctx, anvil_func_get_param(func, 0), slots[0]), "store the innermost value");
    for (size_t level = 1; level <= CHAIN_DEPTH; level++)
    {
        types[level] = anvil_type_ptr(ctx, types[level - 1]);
        slots[level] = anvil_build_alloca(ctx, types[level], "level");
        check(anvil_build_store(ctx, slots[level - 1], slots[level]), "store the address of the level below");
    }

    anvil_value_t *value = slots[CHAIN_DEPTH];
    for (size_t level = CHAIN_DEPTH + 1; level-- > 0;)
        value = anvil_build_load(ctx, types[level], value, "through");
    check(anvil_build_ret(ctx, value), "return the innermost value");

    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "valid chain before promotion");
    check(anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_CHANGED, "promote the chain");
    check(anvil_func_verify(func, error, sizeof(error)), "valid chain after promotion");
    check(count_opcode(func, ANVIL_OP_ALLOCA) == 0, "one run promotes every level");
    check(count_opcode(func, ANVIL_OP_LOAD) == 0 && count_opcode(func, ANVIL_OP_STORE) == 0, "no access is left");
    check(anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_UNCHANGED, "chain promotion reaches a fixpoint");

    check(anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC) == ANVIL_OK, "select optimization level");
    check(anvil_module_optimize(module) == ANVIL_OK, "the pipeline converges on the chain");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "lower the promoted chain");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_memory_contract(anvil_arch_t arch, bool is_volatile)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    check(ctx != NULL, "create target context");
    if (!ctx)
        return;

    anvil_module_t *module = anvil_module_create(ctx, "memory_contract");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, NULL, 0, false);
    anvil_func_t *func = anvil_func_create(module, "memory_contract", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));

    anvil_value_t *slot = anvil_build_alloca(ctx, i32, "slot");
    anvil_memory_access_t access = { .alignment = 4, .is_volatile = is_volatile };
    check(anvil_build_store_ex(ctx, anvil_const_i32(ctx, 1), slot, &access), "first store");
    check(anvil_build_store_ex(ctx, anvil_const_i32(ctx, 2), slot, &access), "second store");
    anvil_value_t *first = anvil_build_load_ex(ctx, i32, slot, &access, "first");
    anvil_value_t *second = anvil_build_load_ex(ctx, i32, slot, &access, "second");
    check(anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum")), "memory return");

    check(anvil_ctx_set_opt_level(ctx, ANVIL_OPT_AGGRESSIVE) == ANVIL_OK, "select optimization level");
    check(anvil_module_optimize(module) == ANVIL_OK, "optimize memory function");
    check(count_opcode(func, ANVIL_OP_STORE) == (is_volatile ? 2u : 0u), "preserve observable stores and promote ordinary storage");
    check(count_opcode(func, ANVIL_OP_LOAD) == (is_volatile ? 2u : 0u), "preserve volatile reads and forward ordinary reads");

    if (arch == ANVIL_ARCH_X86_64)
    {
        anvil_mir_func_t *mir = anvil_x86_64_lower_func_to_mir(func);
        check(mir != NULL, "lower memory function to MIR");
        size_t ordered = 0;
        for (size_t index = 0; mir && index < anvil_mir_num_instrs(mir); index++)
        {
            anvil_mir_instr_info_t info;
            check(anvil_mir_get_instr_info(mir, index, &info), "read MIR instruction");
            if (info.memory_access.is_volatile)
                ordered++;
        }

        check(ordered == (is_volatile ? 4u : 0u), "volatile attributes survive MIR lowering");
        anvil_mir_func_destroy(mir);
    }

    char *assembly = NULL;
    size_t length = 0;
    anvil_error_t status = anvil_module_codegen(module, &assembly, &length);
    if (status != ANVIL_OK)
        fprintf(stderr, "target %d: %s\n", (int)arch, anvil_ctx_get_error(ctx));

    check(status == ANVIL_OK && length > 0, "generate target assembly with memory semantics");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_promotion_allocation_failure(void)
{
    bool succeeded = false;
    for (size_t allowance = 0; allowance < 80 && !succeeded; allowance++)
    {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "promotion_failure");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { anvil_type_i1(ctx) };
        anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
        anvil_func_t *func = anvil_func_create(module, "promotion_failure", type, ANVIL_LINK_EXTERNAL);
        anvil_block_t *left = anvil_block_create(func, "left");
        anvil_block_t *join = anvil_block_create(func, "join");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *slot = anvil_build_alloca(ctx, i32, "slot");
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), slot);
        anvil_build_br_cond(ctx, anvil_func_get_param(func, 0), left, join);
        anvil_set_insert_point(ctx, left);
        anvil_build_store(ctx, anvil_const_i32(ctx, 2), slot);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, slot, "joined"));

        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t result = anvil_pass_mem2reg(func);
        anvil_test_disable_alloc_fail(ctx);
        if (result == ANVIL_PASS_RUN_ERROR)
        {
            check(anvil_ctx_get_last_error(ctx) == ANVIL_ERR_NOMEM, "promotion reports allocation failure");
            check(count_opcode(func, ANVIL_OP_ALLOCA) == 1, "failed promotion preserves original allocation");
        }
        else
        {
            check(result == ANVIL_PASS_RUN_CHANGED, "promotion succeeds after all allocations are available");
            succeeded = true;
        }

        anvil_ctx_clear_error(ctx);
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)), "allocation failure preserves valid IR");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }

    check(succeeded, "exercise every promotion allocation failure");
}

/* Every allocation of a chain's promotion fails in turn, in the first walk
 * or a later one: the run reports it and leaves valid IR, whatever levels
 * it promoted before. */
static void test_promotion_chain_allocation_failure(void)
{
    enum { CHAIN_DEPTH = 3 };
    bool succeeded = false;
    for (size_t allowance = 0; allowance < 200 && !succeeded; allowance++)
    {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "promotion_chain_failure");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = anvil_func_create(module, "promotion_chain_failure", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_type_t *types[CHAIN_DEPTH + 1];
        anvil_value_t *slots[CHAIN_DEPTH + 1];
        types[0] = i32;
        slots[0] = anvil_build_alloca(ctx, i32, "level");
        anvil_build_store(ctx, anvil_func_get_param(func, 0), slots[0]);
        for (size_t level = 1; level <= CHAIN_DEPTH; level++)
        {
            types[level] = anvil_type_ptr(ctx, types[level - 1]);
            slots[level] = anvil_build_alloca(ctx, types[level], "level");
            anvil_build_store(ctx, slots[level - 1], slots[level]);
        }
        anvil_value_t *value = slots[CHAIN_DEPTH];
        for (size_t level = CHAIN_DEPTH + 1; level-- > 0;)
            value = anvil_build_load(ctx, types[level], value, "through");
        anvil_build_ret(ctx, value);

        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t result = anvil_pass_mem2reg(func);
        anvil_test_disable_alloc_fail(ctx);
        if (result == ANVIL_PASS_RUN_ERROR)
        {
            check(anvil_ctx_get_last_error(ctx) == ANVIL_ERR_NOMEM, "chain promotion reports allocation failure");
        }
        else
        {
            check(result == ANVIL_PASS_RUN_CHANGED && count_opcode(func, ANVIL_OP_ALLOCA) == 0, "chain promotion completes with every allocation");
            succeeded = true;
        }

        anvil_ctx_clear_error(ctx);
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)), "chain allocation failure preserves valid IR");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }

    check(succeeded, "exercise every chain promotion allocation failure");
}

static void test_global_values(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "global_values");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
    anvil_func_t *func = anvil_func_create(module, "global_values", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *argument = anvil_func_get_param(func, 0);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_build_br(ctx, body);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *first = anvil_build_add(ctx, argument, one, "first");
    anvil_build_br(ctx, exit);
    anvil_set_insert_point(ctx, exit);
    anvil_value_t *second = anvil_build_add(ctx, one, argument, "second");
    anvil_build_ret(ctx, anvil_build_mul(ctx, first, second, "product"));

    check(anvil_pass_gvn(func) == ANVIL_PASS_RUN_CHANGED, "GVN reuses a dominating commuted expression");
    check(count_opcode(func, ANVIL_OP_ADD) == 1, "GVN removes cross-block duplicate");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "GVN preserves SSA dominance");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "lower definition preceding use in CFG but following it in block list");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_call_effects(unsigned effects)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "call_effects");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *callee_type = anvil_type_func(ctx, i32, NULL, 0, false);
    anvil_func_t *callee = anvil_func_declare(module, "callee", callee_type);
    check(anvil_func_get_effects(callee) == ANVIL_EFFECT_ALL, "unknown declarations retain every effect");
    check(anvil_func_set_effects(callee, effects) == ANVIL_OK, "set explicit call contract");
    anvil_type_t *params[] = { anvil_type_ptr(ctx, i32) };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
    anvil_func_t *func = anvil_func_create(module, "call_effects", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *pointer = anvil_func_get_param(func, 0);
    anvil_value_t *first = anvil_build_load(ctx, i32, pointer, "first");
    anvil_value_t *unused = NULL;
    check(anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "unused", &unused), "create contracted call");
    anvil_value_t *second = anvil_build_load(ctx, i32, pointer, "second");
    anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));

    bool barrier = (effects & (ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OBSERVABLE)) != 0;
    check(anvil_pass_load_elim(func) == (barrier ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED), "memory forwarding respects call effects");
    check(count_opcode(func, ANVIL_OP_LOAD) == (barrier ? 2u : 1u), "load count reflects memory contract");
    /* A call that only reads memory goes like one without effects. */
    bool kept = (effects & ~(unsigned)(ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_CAPTURE_POINTERS)) != 0;
    check(anvil_pass_dce(func) == (kept ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED), "unused call removal requires no write or escape");
    check(count_opcode(func, ANVIL_OP_CALL) == (kept ? 1u : 0u), "observable calls remain");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "call transformations preserve valid IR");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_scalar_replacement(anvil_arch_t arch, bool is_volatile)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "scalar_replacement");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *array = anvil_type_array(ctx, i32, 3);
    anvil_type_t *fields[] = { i32, array };
    anvil_type_t *record = anvil_type_struct(ctx, "record", fields, 2);
    anvil_type_t *type = anvil_type_func(ctx, i32, NULL, 0, false);
    anvil_func_t *func = anvil_func_create(module, "scalar_replacement", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *storage = anvil_build_alloca(ctx, record, "record");
    anvil_value_t *first = anvil_build_struct_gep(ctx, record, storage, 0, "first");
    anvil_value_t *elements = anvil_build_struct_gep(ctx, record, storage, 1, "elements");
    anvil_value_t *indices[] = { anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 2) };
    anvil_value_t *last = anvil_build_gep(ctx, array, elements, indices, 2, "last");
    anvil_memory_access_t access = { .is_volatile = is_volatile };
    anvil_build_store_ex(ctx, anvil_const_i32(ctx, 11), first, &access);
    anvil_build_store(ctx, anvil_const_i32(ctx, 31), last);
    anvil_value_t *left = anvil_build_load_ex(ctx, i32, first, &access, "left");
    anvil_value_t *right = anvil_build_load(ctx, i32, last, "right");
    anvil_build_ret(ctx, anvil_build_add(ctx, left, right, "sum"));

    check(anvil_pass_sroa(func) == (is_volatile ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED), "SROA respects observable aggregate accesses");
    check(anvil_pass_mem2reg(func) == (is_volatile ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED), "promote scalarized fields");
    check(count_opcode(func, ANVIL_OP_ALLOCA) == (is_volatile ? 1u : 0u), "scalarized aggregate leaves no stack allocation");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "SROA preserves valid IR");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "generate scalarized nested aggregate");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void observe_pass(const anvil_func_t *func, const anvil_pass_info_t *pass, const anvil_pass_statistics_t *event, void *user_data)
{
    size_t *events = user_data;
    check(func && pass && event->runs == 1, "observer receives a pass/function event");
    check(event->failures == 0 && event->cpu_seconds >= 0.0, "observer receives successful pass statistics");
    (*events)++;
}

static void test_loop_motion(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "loop_motion");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32, i32 };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 2, false);
    anvil_func_t *func = anvil_func_create(module, "loop_motion", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "index");
    anvil_value_t *sum = anvil_build_phi(ctx, i32, "sum");
    anvil_value_t *limit = anvil_func_get_param(func, 0);
    anvil_value_t *divisor = anvil_func_get_param(func, 1);
    anvil_value_t *condition = anvil_build_cmp_lt(ctx, index, limit, "condition");
    anvil_build_br_cond(ctx, condition, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *invariant = anvil_build_mul(ctx, limit, anvil_const_i32(ctx, 7), "invariant");
    anvil_value_t *division = anvil_build_sdiv(ctx, invariant, divisor, "may_trap");
    anvil_value_t *next_sum = anvil_build_add(ctx, sum, division, "next_sum");
    anvil_value_t *next_index = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next_index");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(index, next_index, body);
    anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(sum, next_sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, sum);

    anvil_pass_manager_t *pm = anvil_pass_manager_create(ctx);
    check(anvil_pass_manager_set_level(pm, ANVIL_OPT_STANDARD) == ANVIL_OK, "select O2 pipeline");
    /* Like GCC/Clang -O2: invariant motion of nontrapping operations only
     * (the division below must stay in the loop). */
    check(anvil_pass_manager_is_enabled(pm, ANVIL_PASS_LICM), "O2 enables nontrapping loop invariant motion");
    check(anvil_pass_manager_set_level(pm, ANVIL_OPT_AGGRESSIVE) == ANVIL_OK, "select O3 pipeline");
    check(anvil_pass_manager_is_enabled(pm, ANVIL_PASS_LICM), "O3 enables loop invariant motion");
    size_t events = 0;
    anvil_pass_manager_set_observer(pm, observe_pass, &events);
    check(anvil_pass_manager_run_func(pm, func) == ANVIL_PASS_RUN_CHANGED, "optimize loop with statistics");
    check(invariant->data.instr->parent == entry, "hoist invariant into preheader");
    check(division->data.instr->parent == body, "do not speculate potentially trapping division in zero-trip loop");
    anvil_pass_statistics_t statistics;
    check(anvil_pass_manager_get_statistics(pm, ANVIL_PASS_LICM, &statistics), "retrieve LICM statistics");
    check(statistics.runs >= 2 && statistics.changes == 1 && statistics.failures == 0 && events > statistics.runs, "statistics track changes and fixpoint iterations");
    anvil_pass_manager_reset_statistics(pm);
    check(anvil_pass_manager_get_statistics(pm, ANVIL_PASS_LICM, &statistics) && statistics.runs == 0, "reset collected statistics");
    anvil_pass_manager_destroy(pm);
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "generate optimized loop");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_conditional_constants(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "conditional_constants");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, NULL, 0, false);
    anvil_func_t *func = anvil_func_create(module, "conditional_constants", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *left = anvil_block_create(func, "left");
    anvil_block_t *right = anvil_block_create(func, "right");
    anvil_block_t *join = anvil_block_create(func, "join");
    anvil_block_t *good = anvil_block_create(func, "good");
    anvil_block_t *bad = anvil_block_create(func, "bad");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_const_i1(ctx, true), left, right);
    anvil_set_insert_point(ctx, left);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, right);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *phi = anvil_build_phi(ctx, i32, "selected");
    anvil_value_t *eleven = anvil_const_i32(ctx, 11);
    anvil_phi_add_incoming(phi, eleven, left);
    anvil_phi_add_incoming(phi, anvil_const_i32(ctx, 99), right);
    anvil_value_t *condition = anvil_build_cmp_eq(ctx, phi, eleven, "known");
    anvil_build_br_cond(ctx, condition, good, bad);
    anvil_set_insert_point(ctx, good);
    anvil_build_ret(ctx, anvil_build_add(ctx, phi, anvil_const_i32(ctx, 3), "result"));
    anvil_set_insert_point(ctx, bad);
    anvil_build_ret(ctx, anvil_build_sdiv(ctx, eleven, anvil_const_i32(ctx, 0), "unreachable_trap"));

    check(anvil_pass_sccp(func) == ANVIL_PASS_RUN_CHANGED, "SCCP propagates executable PHI inputs");
    check(count_opcode(func, ANVIL_OP_PHI) == 0 && count_opcode(func, ANVIL_OP_SDIV) == 0, "SCCP removes infeasible path and its trap");
    check(func->entry->last->op == ANVIL_OP_RET && func->entry->last->operands[0]->kind == ANVIL_VAL_CONST_INT &&
          func->entry->last->operands[0]->data.i == 14, "SCCP computes result across two conditional joins");
    check(anvil_pass_sccp(func) == ANVIL_PASS_RUN_UNCHANGED, "SCCP reaches a fixpoint");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "SCCP preserves verified IR");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "generate conditional constant result");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_cfg_cache(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "cfg_cache");
    anvil_type_t *params[] = { anvil_type_i1(ctx) };
    anvil_type_t *type = anvil_type_func(ctx, anvil_type_i32(ctx), params, 1, false);
    anvil_func_t *func = anvil_func_create(module, "cfg_cache", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *left = anvil_block_create(func, "left");
    anvil_block_t *right = anvil_block_create(func, "right");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_func_get_param(func, 0), left, right);
    anvil_set_insert_point(ctx, left);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, right);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 2));

    anvil_opt_cfg_t original;
    anvil_opt_cfg_t reused;
    anvil_opt_cfg_t rebuilt;
    check(anvil_opt_cfg_build(func, &original), "build cached CFG");
    check(anvil_opt_cfg_build(func, &reused), "reuse cached CFG");
    check(original.successors == reused.successors, "unchanged CFG shares its immutable snapshot");
    entry->last->true_block = right;
    check(anvil_opt_cfg_build(func, &rebuilt), "rebuild after direct terminator mutation");
    check(original.successors != rebuilt.successors, "CFG mutation invalidates cached analyses");
    check(original.successor_offsets[1] == 2 && rebuilt.successor_offsets[1] == 1, "retain old snapshot and deduplicate new parallel edges");
    check(original.reachable_count == 3 && rebuilt.reachable_count == 2, "recompute reachability after mutation");
    anvil_func_invalidate_cfg(func);
    check(rebuilt.successor_offsets[1] == 1, "explicit invalidation preserves acquired snapshots");
    anvil_opt_cfg_destroy(&original);
    anvil_opt_cfg_destroy(&reused);
    anvil_opt_cfg_destroy(&rebuilt);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_parallel_copies(void)
{
    uint32_t random = UINT32_C(0x1937a501);
    for (size_t trial = 0; trial < 160; trial++)
    {
        anvil_mir_func_t *mir = anvil_mir_func_create("parallel_copies");
        size_t count = 3 + trial % 67;
        anvil_mir_parallel_copy_t copies[70];
        uint64_t expected[70];
        for (size_t index = 0; index < count; index++)
        {
            anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 64, false);
            check(value == index && anvil_mir_set_live_in(mir, value, true), "create parallel copy live-in");
            random = random * UINT32_C(1664525) + UINT32_C(1013904223);
            copies[index].dst = value;
            copies[index].src = random % count;
            expected[index] = UINT64_C(0x1234000000000000) + copies[index].src;
        }

        check(anvil_mir_emit_parallel_copies(mir, copies, count), "emit parallel assignments with cycles and fanout");
        size_t registers = anvil_mir_num_vregs(mir);
        uint64_t *values = calloc(registers, sizeof(*values));
        check(values != NULL, "allocate copy execution state");
        if (!values)
        {
            anvil_mir_func_destroy(mir);
            return;
        }

        for (size_t index = 0; index < count; index++)
            values[index] = UINT64_C(0x1234000000000000) + index;

        for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++)
        {
            anvil_mir_instr_info_t instr;
            check(anvil_mir_get_instr_info(mir, index, &instr) && instr.op == ANVIL_MIR_OP_COPY && instr.num_uses == 1, "parallel assignments lower to scalar copies");
            anvil_mir_vreg_t source = anvil_mir_get_instr_use(mir, index, 0);
            values[instr.def] = values[source];
        }

        for (size_t index = 0; index < count; index++)
            check(values[index] == expected[index], "sequential copy execution matches simultaneous assignment");

        size_t instructions = anvil_mir_num_instrs(mir);
        anvil_mir_parallel_copy_t conflicting[] = { { 0, 1 }, { 0, 2 } };
        check(!anvil_mir_emit_parallel_copies(mir, conflicting, 2), "reject duplicate parallel destinations");
        check(anvil_mir_num_instrs(mir) == instructions && anvil_mir_num_vregs(mir) == registers, "invalid copies leave MIR unchanged");
        free(values);
        anvil_mir_func_destroy(mir);
    }
}

static void test_spill_slot_reuse(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("spill_slot_reuse");
    anvil_mir_vreg_t result = ANVIL_MIR_NO_VREG;
    for (size_t phase = 0; phase < 12; phase++)
    {
        anvil_mir_vreg_t left = anvil_mir_add_vreg(mir);
        anvil_mir_vreg_t right = anvil_mir_add_vreg(mir);
        result = anvil_mir_add_vreg(mir);
        anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, left, 17);
        anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, right, 25);
        anvil_mir_vreg_t uses[] = { left, right };
        anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, result, uses, 2);
        anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &result, 1);
    }

    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &result, 1);
    check(anvil_regalloc_linear_scan(mir, 1), "allocate consecutive regions under register pressure");
    check(anvil_mir_num_spills(mir) == 1, "reuse one spill slot across twelve disjoint live intervals");
    int scratch_registers[] = { 2, 3, 4 };
    anvil_regalloc_class_config_t scratch[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = scratch_registers } };
    check(anvil_mir_materialize_spills(mir, scratch, 1), "rematerialize spilled integer constants");
    size_t spill_accesses = 0;
    uint64_t *values = calloc(anvil_mir_num_vregs(mir), sizeof(*values));
    check(values != NULL, "allocate rematerialization execution state");
    for (size_t index = 0; values && index < anvil_mir_num_instrs(mir); index++)
    {
        anvil_mir_instr_info_t instr;
        anvil_mir_get_instr_info(mir, index, &instr);
        if (instr.op == ANVIL_MIR_OP_SPILL_LOAD || instr.op == ANVIL_MIR_OP_SPILL_STORE)
            spill_accesses++;
        else if (instr.op == ANVIL_MIR_OP_MOV && instr.has_imm)
            values[instr.def] = (uint64_t)instr.imm;
        else if (instr.op == ANVIL_MIR_OP_ADD)
            values[instr.def] = values[anvil_mir_get_instr_use(mir, index, 0)] + values[anvil_mir_get_instr_use(mir, index, 1)];
        else if (instr.op == ANVIL_MIR_OP_RET)
            check(values[anvil_mir_get_instr_use(mir, index, 0)] == 42, "rematerialized constants preserve execution result");
    }

    check(spill_accesses == 0, "integer constants require no spill loads or stores");
    free(values);
    char error[256] = { 0 };
    check(anvil_mir_verify(mir, error, sizeof(error)), "reused spill storage preserves valid MIR");
    anvil_mir_func_destroy(mir);
}

static bool fp_constants_expensive(void *user, anvil_mir_reg_class_t reg_class, uint16_t size_bits, int64_t value)
{
    (void)user;
    (void)size_bits;
    (void)value;
    return reg_class == ANVIL_MIR_REG_FPR;
}

/* A spilled FP constant is built again where it is read when the target
 * builds it in one instruction (no recompute cost hook, or one calling it
 * cheap), and goes through its spill slot where the hook calls it
 * expensive. */
static void test_fp_constant_rematerialization(void)
{
    for (int expensive = 0; expensive < 2; expensive++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("fp_constant_rematerialization");
        if (expensive)
            anvil_mir_func_set_recompute_costs(mir, fp_constants_expensive, NULL, false);
        anvil_mir_vreg_t result = ANVIL_MIR_NO_VREG;
        for (size_t phase = 0; phase < 4; phase++) {
            anvil_mir_vreg_t left = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
            anvil_mir_vreg_t right = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
            result = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
            anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, left, INT64_C(0x3ff8000000000000));
            anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, right, INT64_C(0x4004000000000000));
            anvil_mir_vreg_t uses[] = { left, right };
            anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, result, uses, 2);
            anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &result, 1);
        }
        anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &result, 1);
        int pool[] = { 0 };
        int scratch_registers[] = { 1, 2, 3 };
        anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 1, .phys_regs = pool } };
        anvil_regalloc_class_config_t scratch[] = { { .reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 3, .phys_regs = scratch_registers } };
        check(anvil_regalloc_linear_scan_classes(mir, configs, 1) && anvil_mir_materialize_spills(mir, scratch, 1), "allocate FP constants under pressure");
        size_t spill_accesses = 0;
        for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
            anvil_mir_instr_info_t instr;
            if (anvil_mir_get_instr_info(mir, index, &instr) && (instr.op == ANVIL_MIR_OP_SPILL_LOAD || instr.op == ANVIL_MIR_OP_SPILL_STORE))
                spill_accesses++;
        }
        check(anvil_mir_num_spills(mir) == 1 && (spill_accesses == 0) == !expensive,
              "a spilled FP constant is rebuilt where one instruction builds it, else reloaded");
        char error[256] = { 0 };
        check(anvil_mir_verify(mir, error, sizeof(error)), "FP constant rematerialization leaves valid MIR");
        anvil_mir_func_destroy(mir);
    }
}

static void test_bit_facts(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "bit_facts");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = { u32 };
    anvil_type_t *type = anvil_type_func(ctx, u32, params, 1, false);
    anvil_func_t *func = anvil_func_create(module, "bit_facts", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *argument = anvil_func_get_param(func, 0);
    anvil_value_t *masked = anvil_build_and(ctx, argument, anvil_const_u32(ctx, 15), "masked");
    anvil_value_t *bounded = anvil_build_cmp_ult(ctx, masked, anvil_const_u32(ctx, 16), "bounded");
    anvil_value_t *positive = anvil_build_zext(ctx, bounded, u32, "positive");
    anvil_value_t *negative = anvil_build_sext(ctx, bounded, u32, "negative");
    anvil_value_t *shifted = anvil_build_shl(ctx, masked, anvil_const_u32(ctx, 8), "shifted");
    anvil_value_t *zero = anvil_build_and(ctx, shifted, anvil_const_u32(ctx, 255), "zero");
    anvil_value_t *sum = anvil_build_add(ctx, positive, negative, "wrap");
    anvil_build_ret(ctx, anvil_build_or(ctx, sum, zero, "result"));
    check(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED, "bit masks and unsigned bounds expose constants");
    check(func->entry->last->operands[0]->kind == ANVIL_VAL_CONST_INT && func->entry->last->operands[0]->data.u == 0,
          "bit facts preserve modulo arithmetic and i1 sign extension");

    anvil_type_t *boolean_type = anvil_type_func(ctx, anvil_type_i1(ctx), params, 1, false);
    anvil_func_t *uncertain = anvil_func_create(module, "uncertain_range", boolean_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(uncertain));
    argument = anvil_func_get_param(uncertain, 0);
    masked = anvil_build_and(ctx, argument, anvil_const_u32(ctx, 15), "masked");
    anvil_build_ret(ctx, anvil_build_cmp_ult(ctx, masked, anvil_const_u32(ctx, 7), "uncertain"));
    check(anvil_pass_known_bits(uncertain) == ANVIL_PASS_RUN_UNCHANGED, "do not fold bounds that straddle the comparison threshold");

    anvil_type_t *signed_type = anvil_type_func(ctx, anvil_type_i32(ctx), NULL, 0, false);
    anvil_func_t *sign = anvil_func_create(module, "sign_extension", signed_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(sign));
    anvil_build_ret(ctx, anvil_build_sext(ctx, anvil_const_i1(ctx, true), anvil_type_i32(ctx), "sign"));
    check(anvil_pass_sccp(sign) == ANVIL_PASS_RUN_CHANGED && sign->entry->last->operands[0]->data.i == -1, "SCCP uses the one-bit source width for sign extension");

    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *signed_params[] = { i32 };
    anvil_type_t *predicate_type = anvil_type_func(ctx, anvil_type_i1(ctx), signed_params, 1, false);
    anvil_func_t *range = anvil_func_create(module, "signed_range", predicate_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(range));
    argument = anvil_func_get_param(range, 0);
    masked = anvil_build_and(ctx, argument, anvil_const_i32(ctx, 127), "nonnegative");
    anvil_value_t *sign_bit = anvil_build_or(ctx, argument, anvil_const_i32(ctx, INT32_MIN), "negative");
    anvil_value_t *nonnegative = anvil_build_cmp_ge(ctx, masked, anvil_const_i32(ctx, 0), "lower.bound");
    anvil_value_t *is_negative = anvil_build_cmp_lt(ctx, sign_bit, anvil_const_i32(ctx, 0), "upper.bound");
    anvil_build_ret(ctx, anvil_build_and(ctx, nonnegative, is_negative, "signed.bounds"));
    check(anvil_pass_known_bits(range) == ANVIL_PASS_RUN_CHANGED && range->entry->last->operands[0]->kind == ANVIL_VAL_CONST_INT &&
          range->entry->last->operands[0]->data.u == 1, "signed bounds preserve sign-bit ordering");

    /* m = x & 0x7fff: its sign bit is known zero, its value unknown.  The
     * signed operations of m become unsigned ones, an AND clearing only known
     * zeros is m itself, and so is an extension of m's low half; a quotient of
     * (i32)((u32)x >> 1) shifts too (facts cross integer bitcasts); sdiv of
     * the unknown x stays signed, and the low half of x & 0x1ffff extended
     * stays an extension (bit 16 is unknown). */
    anvil_type_t *i16 = anvil_type_i16(ctx);
    anvil_func_t *partial = anvil_func_create(module, "partial_facts", anvil_type_func(ctx, i32, signed_params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(partial));
    argument = anvil_func_get_param(partial, 0);
    anvil_value_t *low = anvil_build_and(ctx, argument, anvil_const_i32(ctx, 0x7fff), "low");
    anvil_value_t *widened = anvil_build_sext(ctx, anvil_build_trunc(ctx, low, i16, "narrow"), i32, "widened");
    anvil_value_t *shifted_right = anvil_build_sar(ctx, low, anvil_const_i32(ctx, 3), "shifted");
    anvil_value_t *quotient = anvil_build_sdiv(ctx, low, anvil_const_i32(ctx, 8), "quotient");
    anvil_value_t *remainder = anvil_build_smod(ctx, low, anvil_const_i32(ctx, 16), "remainder");
    anvil_value_t *same = anvil_build_and(ctx, low, anvil_const_i32(ctx, 0xffff), "same");
    anvil_value_t *signed_quotient = anvil_build_sdiv(ctx, argument, anvil_const_i32(ctx, 8), "signed");
    anvil_value_t *wider_mask = anvil_build_and(ctx, argument, anvil_const_i32(ctx, 0x1ffff), "wider");
    anvil_value_t *kept = anvil_build_zext(ctx, anvil_build_trunc(ctx, wider_mask, i16, "wider.narrow"), i32, "kept");
    anvil_value_t *unsigned_argument = anvil_build_bitcast(ctx, argument, u32, "unsigned");
    anvil_value_t *half = anvil_build_bitcast(ctx, anvil_build_shr(ctx, unsigned_argument, anvil_const_u32(ctx, 1), "halved"), i32, "half");
    anvil_value_t *half_quotient = anvil_build_sdiv(ctx, half, anvil_const_i32(ctx, 4), "half.quotient");
    anvil_value_t *total = anvil_build_add(ctx, widened, shifted_right, "t1");
    total = anvil_build_add(ctx, total, quotient, "t2");
    total = anvil_build_add(ctx, total, remainder, "t3");
    total = anvil_build_add(ctx, total, same, "t4");
    total = anvil_build_add(ctx, total, half_quotient, "t5");
    total = anvil_build_add(ctx, total, kept, "t6");
    anvil_build_ret(ctx, anvil_build_add(ctx, total, signed_quotient, "t7"));
    check(anvil_pass_known_bits(partial) == ANVIL_PASS_RUN_CHANGED, "known sign bits rewrite signed operations");
    anvil_pass_dce(partial);
    check(count_opcode(partial, ANVIL_OP_SEXT) == 0 && count_opcode(partial, ANVIL_OP_SAR) == 0 && count_opcode(partial, ANVIL_OP_SMOD) == 0 &&
          count_opcode(partial, ANVIL_OP_SDIV) == 1 && count_opcode(partial, ANVIL_OP_ZEXT) == 1 && count_opcode(partial, ANVIL_OP_SHR) == 4 &&
          count_opcode(partial, ANVIL_OP_AND) == 2 && count_opcode(partial, ANVIL_OP_TRUNC) == 1,
          "a sign known zero makes sar, sdiv and smod unsigned; a redundant mask, a mask the truncation drops and a round trip through a narrow type go");

    /* t[x & 3] & 15 for a read-only table t: with every element below 16
     * the load has no bits above 3 and the mask goes, and a table of zeros
     * (anvil_const_zero) reads 0; a table holding 16, or one that may be
     * written, keeps the mask. */
    anvil_type_t *u16 = anvil_type_u16(ctx), *table_type = anvil_type_array(ctx, u16, 4);
    for (int variant = 0; variant < 4; variant++)
    {
        static const char *const names[] = { "nibbles", "wider", "writable", "zeros" };
        anvil_value_t *elements[4];
        for (int k = 0; k < 4; k++)
            elements[k] = anvil_const_u16(ctx, (uint16_t)(variant == 1 && k == 3 ? 16 : 2 * k + 1));
        anvil_value_t *table = anvil_module_add_global(module, names[variant], table_type, ANVIL_LINK_INTERNAL);
        anvil_global_set_initializer(table, variant == 3 ? anvil_const_zero(ctx, table_type) : anvil_const_array(ctx, u16, elements, 4));
        anvil_global_set_constant(table, variant != 2);
        char reader_name[32];
        snprintf(reader_name, sizeof(reader_name), "read_%s", names[variant]);
        anvil_func_t *reader = anvil_func_create(module, reader_name, anvil_type_func(ctx, u16, signed_params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(reader));
        anvil_value_t *indices[] = { anvil_const_i32(ctx, 0), anvil_build_and(ctx, anvil_func_get_param(reader, 0), anvil_const_i32(ctx, 3), "slot") };
        anvil_value_t *entry = anvil_build_load(ctx, u16, anvil_build_gep(ctx, table_type, table, indices, 2, "at"), "entry");
        anvil_build_ret(ctx, anvil_build_and(ctx, entry, anvil_const_u16(ctx, 15), "low"));
        bool folded = anvil_pass_known_bits(reader) == ANVIL_PASS_RUN_CHANGED;
        anvil_pass_dce(reader);
        if (variant == 3)
            check(folded && count_opcode(reader, ANVIL_OP_AND) <= 1u, "a load from a read-only table of zeros needs no mask");
        else
            check(folded == (variant == 0) && count_opcode(reader, ANVIL_OP_AND) == (variant == 0 ? 1u : 2u),
                  variant == 0 ? "a load from a read-only table of nibbles needs no mask" : "a wider or writable table keeps the mask");
    }

    char error[256] = { 0 };
    check(anvil_module_verify(module, error, sizeof(error)), "bit facts preserve verified IR");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "generate bit fact regressions");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_memory_aliasing(anvil_arch_t arch, bool overwrite)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "memory_aliasing");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = { i32, i32 };
    anvil_type_t *record = anvil_type_struct(ctx, "pair", fields, 2);
    anvil_type_t *type = anvil_type_func(ctx, i32, NULL, 0, false);
    anvil_func_t *func = anvil_func_create(module, "memory_aliasing", type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *continuation = anvil_block_create(func, "continuation");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *storage = anvil_build_alloca(ctx, record, "pair");
    anvil_value_t *first = anvil_build_struct_gep(ctx, record, storage, 0, "first");
    anvil_value_t *second = anvil_build_struct_gep(ctx, record, storage, 1, "second");
    anvil_build_store(ctx, anvil_const_i32(ctx, 11), first);
    anvil_value_t *before = anvil_build_load(ctx, i32, first, "before");
    anvil_build_br(ctx, continuation);
    anvil_set_insert_point(ctx, continuation);
    anvil_build_store(ctx, anvil_const_i32(ctx, 31), overwrite ? first : second);
    anvil_value_t *equivalent = anvil_build_struct_gep(ctx, record, storage, 0, "equivalent");
    anvil_value_t *after = anvil_build_load(ctx, i32, equivalent, "after");
    anvil_build_ret(ctx, anvil_build_add(ctx, before, after, "sum"));

    check(anvil_memory_alias(first, 4, second, 4) == ANVIL_ALIAS_NO, "disjoint fields of one allocation do not alias");
    check(anvil_memory_alias(first, 4, equivalent, 4) == ANVIL_ALIAS_MUST, "equivalent constant field addresses must alias");
    check(anvil_memory_alias(storage, 8, first, 4) == ANVIL_ALIAS_MAY, "overlapping ranges remain conservative");
    check(anvil_pass_load_elim(func) == ANVIL_PASS_RUN_CHANGED, "forward values from the relevant dominating stores");
    check(count_opcode(func, ANVIL_OP_LOAD) == 0, "known stores provide both field loads");
    check(anvil_pass_const_fold(func) == ANVIL_PASS_RUN_CHANGED && func->last_block->last->operands[0]->kind == ANVIL_VAL_CONST_INT &&
          func->last_block->last->operands[0]->data.i == (overwrite ? 42 : 22), "an aliasing store changes the forwarded value");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "cross-block memory forwarding preserves dominance");
    char *assembly = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0, "generate alias-aware memory code");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Distinct objects (global variables, allocations) never alias, whatever
 * their indexes: pointers keep their object's provenance.  A pointer
 * parameter may point into any of them; one object's two variable indexes
 * may meet. */
static void test_identified_objects(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "identified");
    anvil_type_t *i32 = anvil_type_i32(ctx), *table = anvil_type_array(ctx, i32, 16);
    anvil_value_t *g1 = anvil_module_add_global(module, "g1", i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *array = anvil_module_add_global(module, "array", table, ANVIL_LINK_EXTERNAL);
    anvil_type_t *params[] = { i32, i32, anvil_type_ptr(ctx, i32) };
    anvil_func_t *func = anvil_func_create(module, "identified", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *local = anvil_build_alloca(ctx, table, "local");
    anvil_value_t *i[] = { anvil_const_i32(ctx, 0), anvil_func_get_param(func, 0) }, *j[] = { anvil_const_i32(ctx, 0), anvil_func_get_param(func, 1) };
    anvil_value_t *at_i = anvil_build_gep(ctx, table, array, i, 2, "at_i"), *at_j = anvil_build_gep(ctx, table, array, j, 2, "at_j");
    anvil_value_t *local_i = anvil_build_gep(ctx, table, local, i, 2, "local_i");
    anvil_value_t *pointer = anvil_func_get_param(func, 2);
    anvil_build_ret_void(ctx);
    check(anvil_memory_alias(g1, 4, at_i, 4) == ANVIL_ALIAS_NO, "a global and another global's indexed element do not alias");
    check(anvil_memory_alias(local_i, 4, at_j, 4) == ANVIL_ALIAS_NO, "an allocation and a global do not alias at any index");
    check(anvil_memory_alias(at_i, 4, at_j, 4) == ANVIL_ALIAS_MAY, "one object's two variable indexes may meet");
    check(anvil_memory_alias(pointer, 4, g1, 4) == ANVIL_ALIAS_MAY, "a pointer parameter may point at a global");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static anvil_value_t *marked_no_wrap(anvil_value_t *value)
{
    anvil_set_no_wrap(value, true);
    return value;
}

/* (*p)[1][i] against ((u8 *)p)[i + 4] and ((u8 *)p)[i + 5], p a pointer to
 * [4 x [4 x u8]] and i pointer-wide: the GEP whose constant steps come
 * before its variable index counts them once (the same byte, then the
 * next), in alias queries and in what anvil_memory_indexed_offset says. */
static void test_mixed_index_aliasing(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "mixed_index_aliasing");
    anvil_type_t *u8 = anvil_type_u8(ctx), *rows = anvil_type_array(ctx, anvil_type_array(ctx, u8, 4), 4);
    bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
    anvil_type_t *index_type = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, rows), index_type };
    anvil_func_t *func = anvil_func_create(module, "mixed", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *p = anvil_func_get_param(func, 0), *i = anvil_func_get_param(func, 1);
    anvil_value_t *zero = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0), *one = wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1);
    anvil_value_t *steps[] = { zero, one, i };
    anvil_value_t *nested = anvil_build_gep(ctx, rows, p, steps, 3, "nested");
    anvil_value_t *bytes = anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, u8), "bytes");
    anvil_value_t *plus4 = anvil_build_add(ctx, i, wide ? anvil_const_i64(ctx, 4) : anvil_const_i32(ctx, 4), "plus4");
    anvil_value_t *plus5 = anvil_build_add(ctx, i, wide ? anvil_const_i64(ctx, 5) : anvil_const_i32(ctx, 5), "plus5");
    anvil_value_t *same = anvil_build_gep(ctx, u8, bytes, &plus4, 1, "same");
    anvil_value_t *next = anvil_build_gep(ctx, u8, bytes, &plus5, 1, "next");
    anvil_build_ret_void(ctx);
    check(anvil_memory_alias(nested, 1, same, 1) == ANVIL_ALIAS_MUST, "(*p)[1][i] and ((u8 *)p)[i + 4] alias");
    check(anvil_memory_alias(nested, 1, next, 1) == ANVIL_ALIAS_NO, "(*p)[1][i] and ((u8 *)p)[i + 5] do not alias");
    anvil_memory_address_t at_nested, at_same;
    check(anvil_memory_indexed_offset(nested, &at_nested) && anvil_memory_indexed_offset(same, &at_same) && at_nested.root == at_same.root &&
              at_nested.index == at_same.index && at_nested.offset == 4 && at_same.offset == 4,
          "a nested GEP's constant steps count once");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* p[i] against p[i - 1], p[i + 1 - 1] and p[j], with i and j unknown: one
 * base and one index value are apart by the peeled constants (a narrow
 * index only without wrap); a load of p[i] survives a store to p[i - 1]. */
static void test_index_aliasing(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "index_aliasing");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), i32, i32, anvil_type_ptr(ctx, i64) };
    anvil_func_t *func = anvil_func_create(module, "index_aliasing", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *p = anvil_func_get_param(func, 0), *i = anvil_func_get_param(func, 1), *j = anvil_func_get_param(func, 2);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_value_t *before = marked_no_wrap(anvil_build_sub(ctx, i, one, "before"));
    anvil_value_t *wrapping = anvil_build_sub(ctx, i, one, "wrapping");
    anvil_value_t *back = marked_no_wrap(anvil_build_sub(ctx, marked_no_wrap(anvil_build_add(ctx, i, one, "after")), one, "back"));
    anvil_value_t *at_i = anvil_build_gep(ctx, i32, p, &i, 1, "at_i");
    anvil_value_t *at_before = anvil_build_gep(ctx, i32, p, &before, 1, "at_before");
    anvil_value_t *at_wrapping = anvil_build_gep(ctx, i32, p, &wrapping, 1, "at_wrapping");
    anvil_value_t *at_back = anvil_build_gep(ctx, i32, p, &back, 1, "at_back");
    anvil_value_t *at_j = anvil_build_gep(ctx, i32, p, &j, 1, "at_j");
    anvil_value_t *wide_index = anvil_build_sext(ctx, i, i64, "wide");
    anvil_value_t *wide_next = marked_no_wrap(anvil_build_add(ctx, wide_index, anvil_const_i64(ctx, 1), "next"));
    anvil_value_t *q = anvil_func_get_param(func, 3);
    anvil_value_t *q_i = anvil_build_gep(ctx, i64, q, &wide_index, 1, "q_i"), *q_next = anvil_build_gep(ctx, i64, q, &wide_next, 1, "q_next");
    bool pointer_wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 4;
    check(anvil_memory_alias(at_i, 4, at_before, 4) == ANVIL_ALIAS_NO, "p[i] and p[i - 1] do not alias");
    check(anvil_memory_alias(at_i, 4, at_back, 4) == ANVIL_ALIAS_MUST, "p[i] and p[i + 1 - 1] alias");
    check(anvil_memory_alias(at_i, 4, at_j, 4) == ANVIL_ALIAS_MAY, "p[i] and p[j] may alias");
    check(anvil_memory_alias(at_i, 4, at_wrapping, 4) == (pointer_wide ? ANVIL_ALIAS_NO : ANVIL_ALIAS_MAY),
          "a narrow index peels only without wrap");
    check(anvil_memory_alias(q_i, 8, q_next, 8) == ANVIL_ALIAS_NO && anvil_memory_alias(q_i, 16, q_next, 8) == ANVIL_ALIAS_MAY,
          "q[i] and q[i + 1] are apart by one element");
    anvil_value_t *first = anvil_build_load(ctx, i32, at_i, "first");
    anvil_build_store(ctx, anvil_const_i32(ctx, 7), at_before);
    anvil_value_t *second = anvil_build_load(ctx, i32, at_i, "second");
    anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
    check(anvil_pass_load_elim(func) == ANVIL_PASS_RUN_CHANGED && count_opcode(func, ANVIL_OP_LOAD) == 1, "a load of p[i] survives a store to p[i - 1]");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "index aliasing keeps valid IR");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_store_before_trap(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "store_before_trap");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), i32 };
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 2, false);
    anvil_func_t *func = anvil_func_create(module, "store_before_trap", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *pointer = anvil_func_get_param(func, 0);
    anvil_build_store(ctx, anvil_const_i32(ctx, 1), pointer);
    anvil_value_t *division = anvil_build_sdiv(ctx, anvil_const_i32(ctx, 42), anvil_func_get_param(func, 1), "may_trap");
    anvil_build_store(ctx, anvil_const_i32(ctx, 2), pointer);
    anvil_build_ret(ctx, division);
    check(anvil_pass_dead_store(func) == ANVIL_PASS_RUN_UNCHANGED && count_opcode(func, ANVIL_OP_STORE) == 2,
          "preserve a store observable by a handler before the later overwrite");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A struct written field by field (i32) and copied in words through a
 * pointer bitcast (u32): the copy reads the fields the code writes, so the
 * struct still splits into scalars (the u32 accesses through value
 * bitcasts) and no stack allocation remains.  Shape 0 copies into a second
 * struct; shapes 1 and 2 copy fields 0-1 onto fields 2-3 of one struct, the
 * copy's source address built first or last, so a converted store may store
 * a converted load either before or after that load is replaced.
 * Allocation failure at any point leaves valid IR. */
static bool run_word_copy_case(anvil_arch_t arch, int shape, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "word_copy");
    anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *fields[] = { i32, i32, i32, i32 };
    anvil_type_t *record = anvil_type_struct(ctx, "record", fields, shape ? 4 : 2);
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = anvil_func_create(module, "word_copy", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *a = anvil_build_alloca(ctx, record, "a"), *b = shape ? a : anvil_build_alloca(ctx, record, "b");
    unsigned copy = shape ? 2 : 0;
    anvil_build_store(ctx, anvil_func_get_param(func, 0), anvil_build_struct_gep(ctx, record, a, 0, "ax"));
    anvil_build_store(ctx, anvil_const_i32(ctx, 7), anvil_build_struct_gep(ctx, record, a, 1, "ay"));
    anvil_value_t *from = anvil_build_bitcast(ctx, a, anvil_type_ptr(ctx, u32), "from");
    anvil_value_t *to = shape ? from : anvil_build_bitcast(ctx, b, anvil_type_ptr(ctx, u32), "to");
    for (unsigned word = 0; word < 2; word++) {
        anvil_value_t *source_index = anvil_const_i32(ctx, (int32_t)word), *target_index = anvil_const_i32(ctx, (int32_t)(word + copy));
        anvil_value_t *source = NULL, *target = NULL;
        if (shape == 2)
            target = anvil_build_gep(ctx, u32, to, &target_index, 1, "dst");
        source = anvil_build_gep(ctx, u32, from, &source_index, 1, "src");
        if (shape != 2)
            target = anvil_build_gep(ctx, u32, to, &target_index, 1, "dst");
        anvil_build_store(ctx, anvil_build_load(ctx, u32, source, "word"), target);
    }
    anvil_value_t *x = anvil_build_load(ctx, i32, anvil_build_struct_gep(ctx, record, b, copy, "bx"), "x");
    anvil_value_t *y = anvil_build_load(ctx, i32, anvil_build_struct_gep(ctx, record, b, copy + 1, "by"), "y");
    anvil_build_ret(ctx, anvil_build_add(ctx, x, y, "sum"));

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_sroa(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= status == ANVIL_PASS_RUN_CHANGED && anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_CHANGED &&
                 count_opcode(func, ANVIL_OP_ALLOCA) == 0 && anvil_func_verify(func, error, sizeof(error));
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
        free(assembly);
    }
    if (!valid)
        fprintf(stderr, "word copy SROA failure: arch=%d shape=%d allowance=%zu status=%d error=%s\n", (int)arch, shape, allowance, status, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_word_copy(anvil_arch_t arch, bool sweep)
{
    for (int shape = 0; shape < 3; shape++) {
        bool completed = false;
        for (size_t allowance = sweep ? 0 : SIZE_MAX; !completed; allowance = allowance == SIZE_MAX ? SIZE_MAX : allowance + 1) {
            check(run_word_copy_case(arch, shape, allowance, &completed), "SROA splits a struct copied in words");
            if (allowance == SIZE_MAX || allowance > 400)
                break;
        }
        check(completed, "SROA of a word copy completes");
    }
}

/* A struct written by field and copied in words of another type of the
 * same size: f64 fields copied as u64 (shape 0), pointer fields copied as
 * integers of the pointer's size (shape 1), an f32 and an i32 field copied
 * as u32 (shape 2).  The accesses of the other type share the field's slice
 * through value bitcasts, so no stack allocation remains on any target, and
 * allocation failure at any point leaves valid IR. */
static bool run_mixed_word_copy_case(anvil_arch_t arch, int shape, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "mixed_word_copy");
    anvil_type_t *f64 = anvil_type_f64(ctx), *f32 = anvil_type_f32(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *word = shape == 0 ? anvil_type_u64(ctx) : shape == 1 ? (pointer->size == 4 ? anvil_type_u32(ctx) : anvil_type_u64(ctx)) : anvil_type_u32(ctx);
    anvil_type_t *fields[2] = { shape == 0 ? f64 : shape == 1 ? pointer : f32, shape == 0 ? f64 : shape == 1 ? pointer : i32 };
    anvil_type_t *record = anvil_type_struct(ctx, "record", fields, 2);
    anvil_type_t *result = shape == 0 ? f64 : shape == 1 ? pointer : f32;
    anvil_type_t *params[] = { fields[0], fields[1] };
    anvil_func_t *func = anvil_func_create(module, "mixed_word_copy", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *a = anvil_build_alloca(ctx, record, "a"), *b = anvil_build_alloca(ctx, record, "b");
    anvil_build_store(ctx, anvil_func_get_param(func, 0), anvil_build_struct_gep(ctx, record, a, 0, "a0"));
    anvil_build_store(ctx, anvil_func_get_param(func, 1), anvil_build_struct_gep(ctx, record, a, 1, "a1"));
    anvil_value_t *from = anvil_build_bitcast(ctx, a, anvil_type_ptr(ctx, word), "from");
    anvil_value_t *to = anvil_build_bitcast(ctx, b, anvil_type_ptr(ctx, word), "to");
    for (int index = 0; index < 2; index++) {
        anvil_value_t *at = anvil_const_i32(ctx, index);
        anvil_value_t *source = anvil_build_gep(ctx, word, from, &at, 1, "src");
        anvil_value_t *target = anvil_build_gep(ctx, word, to, &at, 1, "dst");
        anvil_build_store(ctx, anvil_build_load(ctx, word, source, "word"), target);
    }
    anvil_value_t *x = anvil_build_load(ctx, fields[0], anvil_build_struct_gep(ctx, record, b, 0, "b0"), "x");
    anvil_value_t *y = anvil_build_load(ctx, fields[1], anvil_build_struct_gep(ctx, record, b, 1, "b1"), "y");
    anvil_value_t *value = shape == 0 ? anvil_build_fadd(ctx, x, y, "sum")
                         : shape == 1 ? anvil_build_select(ctx, anvil_build_cmp_eq(ctx, x, y, "same"), x, y, "pick")
                                      : anvil_build_fadd(ctx, x, anvil_build_sitofp(ctx, y, f32, "real"), "sum");
    anvil_build_ret(ctx, value);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_sroa(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= status == ANVIL_PASS_RUN_CHANGED && anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_CHANGED &&
                 count_opcode(func, ANVIL_OP_ALLOCA) == 0 && anvil_func_verify(func, error, sizeof(error));
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
        free(assembly);
    }
    if (!valid)
        fprintf(stderr, "mixed word copy SROA failure: arch=%d shape=%d allowance=%zu status=%d error=%s %s\n", (int)arch, shape, allowance, status, error,
                anvil_ctx_get_error(ctx) ? anvil_ctx_get_error(ctx) : "");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_mixed_word_copy(anvil_arch_t arch, bool sweep)
{
    for (int shape = 0; shape < 3; shape++) {
        bool completed = false;
        for (size_t allowance = sweep ? 0 : SIZE_MAX; !completed; allowance = allowance == SIZE_MAX ? SIZE_MAX : allowance + 1) {
            check(run_mixed_word_copy_case(arch, shape, allowance, &completed), "SROA splits a struct copied in words of another type");
            if (allowance == SIZE_MAX || allowance > 400)
                break;
        }
        check(completed, "SROA of a mixed word copy completes");
    }
}

/* Accesses spanning several fields, a register-sized part of a small struct
 * passed by value: a load assembles the fields in the target's byte order
 * (the bytes no field holds read as zero), a store splits its value into
 * them.  Shapes: 0 {u32, u32} read as u64 (constant fields, so the folded
 * result shows the byte order); 1 the same written as u64 and read by
 * field; 2 {f32, f32} written and read as u64; 3 {u8, u16} read as u32 over
 * the padding byte; 4 {u16, u16, u32} read as u64 and as u32 at offset 0.
 * Shapes 5 ({u8, u16} written as u32, the padding byte held by no field)
 * and 6 (a u32 at offset 2 of shape 4's record, holding part of its last
 * field) keep the object. */
static bool run_wide_access_case(anvil_arch_t arch, int shape, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "wide_access");
    anvil_type_t *u8 = anvil_type_u8(ctx), *u16 = anvil_type_u16(ctx), *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx), *f32 = anvil_type_f32(ctx);
    anvil_type_t *pairs[2] = { shape == 2 ? f32 : u32, shape == 2 ? f32 : u32 };
    anvil_type_t *small[2] = { u8, u16 };
    anvil_type_t *triple[3] = { u16, u16, u32 };
    anvil_type_t *record = shape <= 2 ? anvil_type_struct(ctx, "pair", pairs, 2)
                         : shape == 3 || shape == 5 ? anvil_type_struct(ctx, "small", small, 2) : anvil_type_struct(ctx, "triple", triple, 3);
    anvil_type_t *params[] = { u64 };
    anvil_func_t *func = anvil_func_create(module, "wide_access", anvil_type_func(ctx, u64, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *object = anvil_build_alloca(ctx, record, "object");
    anvil_value_t *param = anvil_func_get_param(func, 0), *value = NULL;
    anvil_value_t *as_u64 = anvil_build_bitcast(ctx, object, anvil_type_ptr(ctx, u64), "as_u64");
    anvil_value_t *as_u32 = anvil_build_bitcast(ctx, object, anvil_type_ptr(ctx, u32), "as_u32");
    if (shape == 0 || shape == 3 || shape == 4) {
        anvil_value_t *constants[3] = { shape == 0 ? anvil_const_u32(ctx, 0x11223344u) : shape == 3 ? anvil_const_u8(ctx, 0x11) : anvil_const_u16(ctx, 0x1111),
                                        shape == 0 ? anvil_const_u32(ctx, 0x55667788u) : shape == 3 ? anvil_const_u16(ctx, 0x2233) : anvil_const_u16(ctx, 0x2222),
                                        anvil_const_u32(ctx, 0x33333333u) };
        for (unsigned field = 0; field < (shape == 4 ? 3u : 2u); field++)
            anvil_build_store(ctx, constants[field], anvil_build_struct_gep(ctx, record, object, field, "field"));
        value = shape == 3 ? anvil_build_zext(ctx, anvil_build_load(ctx, u32, as_u32, "whole"), u64, "wide") : anvil_build_load(ctx, u64, as_u64, "whole");
        if (shape == 4)
            value = anvil_build_xor(ctx, value, anvil_build_zext(ctx, anvil_build_load(ctx, u32, as_u32, "half"), u64, "wide"), "mixed");
    } else if (shape == 1 || shape == 2) {
        anvil_build_store(ctx, param, as_u64);
        anvil_value_t *x = anvil_build_load(ctx, pairs[0], anvil_build_struct_gep(ctx, record, object, 0, "x.at"), "x");
        anvil_value_t *y = anvil_build_load(ctx, pairs[1], anvil_build_struct_gep(ctx, record, object, 1, "y.at"), "y");
        if (shape == 2) {
            anvil_value_t *sum = anvil_build_fadd(ctx, x, y, "sum");
            anvil_build_store(ctx, sum, anvil_build_struct_gep(ctx, record, object, 1, "y.at"));
            value = anvil_build_load(ctx, u64, as_u64, "whole");
        } else {
            value = anvil_build_or(ctx, anvil_build_zext(ctx, x, u64, "low"), anvil_build_shl(ctx, anvil_build_zext(ctx, y, u64, "high"), anvil_const_u64(ctx, 32), "up"),
                                   "joined");
        }
    } else {
        anvil_value_t *at = anvil_const_i32(ctx, 2);
        anvil_value_t *bytes = anvil_build_bitcast(ctx, object, anvil_type_ptr(ctx, u8), "bytes");
        anvil_value_t *address = shape == 5 ? as_u32 : anvil_build_bitcast(ctx, anvil_build_gep(ctx, u8, bytes, &at, 1, "at"), anvil_type_ptr(ctx, u32), "across");
        anvil_build_store(ctx, anvil_build_trunc(ctx, param, u32, "narrow"), address);
        if (shape == 6)
            anvil_build_store(ctx, anvil_const_u32(ctx, 7), anvil_build_struct_gep(ctx, record, object, 2, "last"));
        anvil_value_t *first = shape == 5 ? anvil_build_zext(ctx, anvil_build_load(ctx, u8, bytes, "first"), u64, "wide")
                                          : anvil_build_load(ctx, u64, as_u64, "whole");
        value = first;
    }
    anvil_build_ret(ctx, value);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_sroa(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed && shape >= 5) {
        valid &= status == ANVIL_PASS_RUN_UNCHANGED && count_opcode(func, ANVIL_OP_ALLOCA) == 1;
    } else if (*completed) {
        valid &= status == ANVIL_PASS_RUN_CHANGED && anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_CHANGED && count_opcode(func, ANVIL_OP_ALLOCA) == 0 &&
                 anvil_func_verify(func, error, sizeof(error));
        if (shape == 0 || shape == 3 || shape == 4) {
            bool big = anvil_ctx_get_arch_info(ctx)->endian == ANVIL_ENDIAN_BIG;
            uint64_t expected = shape == 0 ? (big ? UINT64_C(0x1122334455667788) : UINT64_C(0x5566778811223344))
                              : shape == 3 ? (big ? UINT64_C(0x11002233) : UINT64_C(0x22330011))
                                           : (big ? UINT64_C(0x1111222233333333) ^ UINT64_C(0x11112222) : UINT64_C(0x3333333322221111) ^ UINT64_C(0x22221111));
            for (int round = 0; round < 4; round++) {
                anvil_pass_const_fold(func);
                anvil_pass_copy_prop(func);
                anvil_pass_dce(func);
            }
            anvil_value_t *returned = func->entry->last->op == ANVIL_OP_RET ? func->entry->last->operands[0] : NULL;
            valid &= returned && returned->kind == ANVIL_VAL_CONST_INT && returned->data.u == expected;
        }
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
        free(assembly);
    }
    if (!valid)
        fprintf(stderr, "wide access SROA failure: arch=%d shape=%d allowance=%zu status=%d error=%s %s\n", (int)arch, shape, allowance, status, error,
                anvil_ctx_get_error(ctx) ? anvil_ctx_get_error(ctx) : "");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_wide_access(anvil_arch_t arch, bool sweep)
{
    for (int shape = 0; shape < 7; shape++) {
        bool completed = false;
        for (size_t allowance = sweep ? 0 : SIZE_MAX; !completed; allowance = allowance == SIZE_MAX ? SIZE_MAX : allowance + 1) {
            check(run_wide_access_case(arch, shape, allowance, &completed), "SROA assembles and splits accesses spanning several fields");
            if (allowance == SIZE_MAX || allowance > 600)
                break;
        }
        check(completed, "SROA of accesses spanning several fields completes");
    }
}

/* c ? x << n : 0: a shift by a count at or above the width is undefined, so
 * if-conversion may run x << n unconditionally only for a constant count
 * below the width, never a variable one. */
static void test_shift_speculation(anvil_arch_t arch)
{
    for (int constant = 0; constant < 2; constant++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "shift_speculation");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32, i32, i32 };
        anvil_func_t *func = anvil_func_create(module, "shift", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *then = anvil_block_create(func, "then"), *join = anvil_block_create(func, "join");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *taken = anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "taken");
        anvil_build_br_cond(ctx, taken, then, join);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *amount = constant ? anvil_const_i32(ctx, 3) : anvil_func_get_param(func, 2);
        anvil_value_t *shifted = anvil_build_shl(ctx, anvil_func_get_param(func, 1), amount, "shifted");
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_value_t *value = anvil_build_phi(ctx, i32, "value");
        anvil_phi_add_incoming(value, shifted, then);
        anvil_phi_add_incoming(value, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
        anvil_build_ret(ctx, value);
        check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR, "if-conversion runs");
        char error[256] = { 0 };
        bool converted = count_opcode(func, ANVIL_OP_SELECT) == 1 && count_opcode(func, ANVIL_OP_BR_COND) == 0;
        check(anvil_func_verify(func, error, sizeof(error)) && converted == (constant != 0),
              "only a shift by a constant below the width runs unconditionally");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* y > 100 ? y - 100 : y written as a branch: if-conversion leaves FP
 * arithmetic in its branch (a select of it would branch again where a mask
 * costs more), a subtraction, a division or a square root alike, and
 * speculates a negation; dead code elimination drops an unused FP addition
 * only where the function does not read the FP environment (set on the
 * context or on the function) and its arithmetic cannot trap (binary FP,
 * not hexadecimal).  Every variant compiles (the square root where the
 * target prices one). */
static void test_fp_speculation(anvil_arch_t arch)
{
    enum { ACCESSED, UNREAD_CONTEXT, UNREAD_FUNCTION, UNREAD_DIVISION, UNREAD_ROOT, ACCESSED_NEGATION, VARIANTS };
    for (int variant = ACCESSED; variant < VARIANTS; variant++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_ctx_set_fp_environment_access(ctx, variant != UNREAD_CONTEXT);
        anvil_module_t *module = anvil_module_create(ctx, "fp_speculation");
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { f64 };
        anvil_func_t *func = anvil_func_create(module, "wrap", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_EXTERNAL);
        if (variant == UNREAD_FUNCTION || variant == UNREAD_DIVISION || variant == UNREAD_ROOT)
            anvil_func_set_fp_environment_access(func, false);
        anvil_block_t *then = anvil_block_create(func, "then"), *join = anvil_block_create(func, "join");
        anvil_value_t *y = anvil_func_get_param(func, 0), *hundred = anvil_const_f64(ctx, 100.0);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_fadd(ctx, y, y, "unused");
        anvil_build_br_cond(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, y, hundred, "over"), then, join);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *less = variant == UNREAD_DIVISION     ? anvil_build_fdiv(ctx, y, hundred, "less")
                              : variant == UNREAD_ROOT       ? anvil_build_fsqrt(ctx, y, "less")
                              : variant == ACCESSED_NEGATION ? anvil_build_fneg(ctx, y, "less")
                                                             : anvil_build_fsub(ctx, y, hundred, "less");
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_value_t *value = anvil_build_phi(ctx, f64, "value");
        anvil_phi_add_incoming(value, less, then);
        anvil_phi_add_incoming(value, y, anvil_func_get_entry(func));
        anvil_build_ret(ctx, value);
        bool ignored = variant != ACCESSED && variant != ACCESSED_NEGATION && anvil_ctx_get_fp_format(ctx) != ANVIL_FP_HFP;
        check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR, "if-conversion and DCE run");
        char error[256] = { 0 };
        bool converted = count_opcode(func, ANVIL_OP_SELECT) == 1 && count_opcode(func, ANVIL_OP_BR_COND) == 0;
        check(anvil_func_verify(func, error, sizeof(error)) && converted == (variant == ACCESSED_NEGATION),
              "if-conversion speculates an FP negation, never FP arithmetic");
        check(count_opcode(func, ANVIL_OP_FADD) == (ignored ? 0u : 1u), "an unused FP addition goes only where the FP environment is not read");
        char *text = NULL;
        size_t length = 0;
        /* A square root is legal only where the target prices it. */
        bool compiles = variant != UNREAD_ROOT || anvil_vector_shape_cost(ctx, ANVIL_OP_FSQRT, f64, ANVIL_VECTOR_SHAPE_SCALAR);
        check(!compiles || (anvil_module_codegen(module, &text, &length) == ANVIL_OK && text), "the FP speculation variants compile");
        free(text);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* *p = 1; q = a / b; *p = 2: the first store is dead unless the division
 * may trap between them, which it may where the function reads the FP
 * environment (traps unmasked) or computes in hexadecimal FP. */
static void test_fp_dead_store(anvil_arch_t arch)
{
    for (int unread = 0; unread < 2; unread++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fp_dead_store");
        anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), f64, f64 };
        anvil_func_t *func = anvil_func_create(module, "twice", anvil_type_func(ctx, f64, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_environment_access(func, !unread);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *p = anvil_func_get_param(func, 0);
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), p);
        anvil_value_t *quotient = anvil_build_fdiv(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 2), "quotient");
        anvil_build_store(ctx, anvil_const_i32(ctx, 2), p);
        anvil_build_ret(ctx, quotient);
        check(anvil_pass_dead_store(func) != ANVIL_PASS_RUN_ERROR, "dead store elimination runs");
        bool dropped = unread && anvil_ctx_get_fp_format(ctx) != ANVIL_FP_HFP;
        check(count_opcode(func, ANVIL_OP_STORE) == (dropped ? 1u : 2u), "a store before an FP division that may trap stays");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* c ? y > 50 : false written as a branch: if-conversion runs the FP
 * compare ahead of it where the compare raises no flag that is read (a
 * function that does not read the FP environment, or hexadecimal FP, which
 * has no NaN), never where it does. */
static void test_fp_compare_speculation(anvil_arch_t arch)
{
    for (int unread = 0; unread < 2; unread++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fp_compare_speculation");
        anvil_type_t *f64 = anvil_type_f64(ctx), *i32 = anvil_type_i32(ctx), *i1 = anvil_type_i1(ctx);
        anvil_type_t *params[] = { i32, f64 };
        anvil_func_t *func = anvil_func_create(module, "over", anvil_type_func(ctx, i1, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_environment_access(func, !unread);
        anvil_block_t *then = anvil_block_create(func, "then"), *join = anvil_block_create(func, "join");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "taken"), then, join);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *over = anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, anvil_func_get_param(func, 1), anvil_const_f64(ctx, 50.0), "over");
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_value_t *value = anvil_build_phi(ctx, i1, "value");
        anvil_phi_add_incoming(value, over, then);
        anvil_phi_add_incoming(value, anvil_const_i1(ctx, false), anvil_func_get_entry(func));
        anvil_build_ret(ctx, value);
        bool speculated = unread || anvil_ctx_get_fp_format(ctx) == ANVIL_FP_HFP;
        check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR, "if-conversion runs");
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)) && (count_opcode(func, ANVIL_OP_BR_COND) == 0) == speculated,
              "if-conversion runs an FP compare ahead of its branch only where it raises no flag that is read");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* An invariant FP product leaves its loop for the preheader only where the
 * function does not read the FP environment (binary FP: hexadecimal FP
 * keeps it in place either way); an invariant FP compare leaves where it
 * raises no flag that is read (hexadecimal FP in either setting). */
static void test_fp_licm(anvil_arch_t arch)
{
    for (int variant = 0; variant < 4; variant++) {
        bool compare = variant >= 2, unread = variant % 2;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fp_licm");
        anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { f64, f64, i32, anvil_type_ptr(ctx, compare ? i32 : f64) };
        anvil_func_t *func = anvil_func_create(module, "scale", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_environment_access(func, !unread);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 2), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *product = compare ? anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "product")
                                         : anvil_build_fmul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "product");
        anvil_memory_access_t access = { .is_volatile = true };
        anvil_value_t *stored = compare ? anvil_build_zext(ctx, product, i32, "stored") : product;
        anvil_build_store_ex(ctx, stored, anvil_func_get_param(func, 3), &access);
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        bool hexadecimal = anvil_ctx_get_fp_format(ctx) == ANVIL_FP_HFP;
        bool hoists = compare ? unread || hexadecimal : unread && !hexadecimal;
        check(anvil_pass_licm(func) != ANVIL_PASS_RUN_ERROR, "LICM runs");
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)) && (product->data.instr->parent != body) == hoists,
              "LICM hoists an invariant FP product or compare only where it raises no flag that is read");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* An FP reduction raises the flags its additions raise: an unused one
 * stays where the function reads the FP environment (or computes in
 * hexadecimal FP), and goes where it does not. */
static void test_fp_reduction_dce(anvil_arch_t arch)
{
    for (int accessed = 0; accessed < 2; accessed++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fp_reduction");
        anvil_type_t *f32 = anvil_type_f32(ctx);
        anvil_type_t *params[] = { f32 };
        anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, f32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_environment_access(func, accessed);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *lanes = anvil_build_splat(ctx, anvil_func_get_param(func, 0), anvil_type_vector(ctx, f32, 4), "lanes");
        anvil_build_reduce(ctx, ANVIL_OP_REDUCE_FADD, lanes, "unused");
        anvil_build_ret(ctx, anvil_func_get_param(func, 0));
        bool kept = accessed || anvil_ctx_get_fp_format(ctx) == ANVIL_FP_HFP;
        check(anvil_pass_dce(func) == (kept ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED),
              "an unused FP reduction stays only where its flags may be read");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* An FP product nothing reads stays through MachineIR where the function
 * reads the FP environment (or computes in hexadecimal FP), so the code
 * keeps the multiply; where it does not, the product goes.  No IR pass
 * runs: the product reaches lowering either way. */
static size_t unused_product_length(anvil_arch_t arch, bool unread)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "fp_unused");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = { f64 };
    anvil_func_t *func = anvil_func_create(module, "keep", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_environment_access(func, !unread);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_fmul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 0), "unused");
    anvil_build_ret(ctx, anvil_func_get_param(func, 0));
    char *text = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &text, &length) != ANVIL_OK || !text)
        length = 0;
    free(text);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return length;
}

static void test_fp_environment_machine(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    bool hexadecimal = anvil_ctx_get_fp_format(ctx) == ANVIL_FP_HFP;
    anvil_ctx_destroy(ctx);
    size_t accessed = unused_product_length(arch, false), unread = unused_product_length(arch, true);
    check(accessed && unread && (hexadecimal ? accessed == unread : accessed > unread),
          "an unused FP product stays in MachineIR only where the FP environment is read or the format is hexadecimal");
}

/* Two equal FP compares with a call between (one that may clear the
 * flags) stay two where the function reads the binary FP environment: the
 * second raises the invalid exception again.  Where it does not, and in
 * hexadecimal FP (no NaN: its compares raise nothing), CSE merges them.
 * With no call between they merge anywhere (optimizer_regression). */
static void test_fp_environment_cse(anvil_arch_t arch)
{
    for (int unread = 0; unread < 2; unread++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fp_cse");
        anvil_type_t *f64 = anvil_type_f64(ctx), *i1 = anvil_type_i1(ctx);
        anvil_type_t *params[] = { f64, f64 };
        anvil_func_t *clear = anvil_func_declare(module, "clear", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
        anvil_func_t *func = anvil_func_create(module, "twice", anvil_type_func(ctx, i1, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_environment_access(func, !unread);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *first = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, b, "first");
        anvil_value_t *none = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(clear), NULL, 0, "", &none);
        anvil_value_t *second = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, b, "second");
        anvil_build_ret(ctx, anvil_build_and(ctx, first, second, "both"));
        check(anvil_pass_cse(func) != ANVIL_PASS_RUN_ERROR, "CSE runs");
        bool merged = unread || anvil_ctx_get_fp_format(ctx) == ANVIL_FP_HFP;
        check(count_opcode(func, ANVIL_OP_FCMP) == (merged ? 1u : 2u), "CSE merges equal FP compares only where they raise no flag that is read");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A callee that reads the FP environment is not inlined into a caller
 * that does not (its operations would lose their place); the other way
 * round they stay in place in the caller, so it inlines. */
static void test_fp_environment_inline(anvil_arch_t arch)
{
    for (int callee_reads = 0; callee_reads < 2; callee_reads++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "fp_environment_inline");
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { f64 };
        anvil_type_t *type = anvil_type_func(ctx, f64, params, 1, false);
        anvil_func_t *callee = anvil_func_create(module, "half", type, ANVIL_LINK_INTERNAL);
        anvil_func_set_fp_environment_access(callee, callee_reads);
        anvil_set_insert_point(ctx, anvil_func_get_entry(callee));
        anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_func_get_param(callee, 0), anvil_const_f64(ctx, 0.5), "half"));
        anvil_func_t *caller = anvil_func_create(module, "caller", type, ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_environment_access(caller, !callee_reads);
        anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
        anvil_value_t *args[] = { anvil_func_get_param(caller, 0) };
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, "r", &result);
        anvil_build_ret(ctx, result);
        check(anvil_pass_inline(caller) != ANVIL_PASS_RUN_ERROR, "inlining runs");
        check(count_opcode(caller, ANVIL_OP_CALL) == (callee_reads ? 1u : 0u),
              "a callee reading the FP environment stays a call in a caller that does not; the other way round it inlines");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* In a loop, an invariant select leaves for the preheader; an invariant
 * x << n with n unknown stays, as running it before the loop's test could
 * run a shift the loop never runs (a count at or above the width is
 * undefined). */
static void test_licm_speculation(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "licm_speculation");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32, i32, i32, anvil_type_ptr(ctx, i32) };
    anvil_func_t *func = anvil_func_create(module, "licm", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, x, n, "differ"), x, n, "chosen");
    anvil_value_t *shifted = anvil_build_shl(ctx, x, n, "shifted");
    anvil_memory_access_t access = { .is_volatile = true };
    anvil_build_store_ex(ctx, anvil_build_add(ctx, chosen, shifted, "sum"), anvil_func_get_param(func, 3), &access);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    check(anvil_pass_licm(func) == ANVIL_PASS_RUN_CHANGED, "LICM runs");
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)) && chosen->data.instr->parent != body && shifted->data.instr->parent == body,
          "LICM hoists an invariant select, not a shift by an unknown count");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A small external callee with strong linkage inlines and stays defined for
 * other callers; a weak one may be replaced at link time, and under PIC any
 * external one at load time, so they keep their call.  Conversions cost
 * nothing: a body of 40 operations wrapped in 80 casts fits the budget. */
static void test_inline_external(anvil_arch_t arch)
{
    for (int variant = 0; variant < 3; variant++) {
        bool weak = variant == 1, pic = variant == 2;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        if (pic && anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) != ANVIL_OK) {
            anvil_ctx_destroy(ctx);
            continue;
        }
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "inline_external");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
        anvil_func_t *callee = anvil_func_create(module, "mix", type, weak ? ANVIL_LINK_WEAK : ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(callee));
        anvil_value_t *value = anvil_func_get_param(callee, 0);
        for (int step = 0; step < 40; step++) {
            anvil_value_t *wide = anvil_build_sext(ctx, value, i64, "wide");
            anvil_value_t *mixed = anvil_build_xor(ctx, wide, anvil_const_i64(ctx, step * 7 + 1), "mixed");
            value = anvil_build_trunc(ctx, mixed, i32, "narrow");
        }
        anvil_build_ret(ctx, value);
        anvil_func_t *caller = anvil_func_create(module, "caller", type, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
        anvil_value_t *args[] = { anvil_func_get_param(caller, 0) };
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, "r", &result);
        anvil_build_ret(ctx, result);
        check(anvil_pass_inline(caller) != ANVIL_PASS_RUN_ERROR, "inlining runs");
        check(count_opcode(caller, ANVIL_OP_CALL) == (weak || pic ? 1u : 0u), "a strong external callee inlines unless it is preemptible");
        char *assembly = NULL;
        size_t length = 0;
        check(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (strstr(assembly, "mix") || strstr(assembly, "MIX")),
              "an inlined external callee stays defined");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Two loads of a read-only global's element with a store through another
 * pointer between them: nothing writes read-only memory, so the second load
 * takes the first one's value; a writable global keeps both. */
static void test_read_only_loads(anvil_arch_t arch)
{
    for (int constant = 0; constant < 2; constant++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "read_only");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *array = anvil_type_array(ctx, i32, 16);
        anvil_value_t *table = anvil_module_add_global(module, "table", array, ANVIL_LINK_INTERNAL);
        anvil_value_t *elements[16];
        for (int index = 0; index < 16; index++)
            elements[index] = anvil_const_i32(ctx, index * 3);
        anvil_global_set_initializer(table, anvil_const_array(ctx, i32, elements, 16));
        if (constant)
            anvil_global_set_constant(table, true);
        anvil_type_t *params[] = { i32, anvil_type_ptr(ctx, i32) };
        anvil_func_t *func = anvil_func_create(module, "twice", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *indices[] = { anvil_const_i32(ctx, 0), anvil_func_get_param(func, 0) };
        anvil_value_t *address = anvil_build_gep(ctx, array, table, indices, 2, "element");
        anvil_value_t *first = anvil_build_load(ctx, i32, address, "first");
        anvil_build_store(ctx, first, anvil_func_get_param(func, 1));
        anvil_value_t *second = anvil_build_load(ctx, i32, address, "second");
        anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
        check(anvil_pass_load_elim(func) != ANVIL_PASS_RUN_ERROR, "load elimination runs");
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)) && count_opcode(func, ANVIL_OP_LOAD) == (constant ? 1u : 2u),
              "a load of read-only memory survives stores; a writable one does not");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* p[row + j] in a loop on j, the index an i32 with row invariant: without
 * wrap the GEP's extension distributes, so LICM leaves p + row outside and
 * indexes it by j; a sum that may wrap splits only where i32 is
 * pointer-wide. */
static void test_licm_narrow_split(anvil_arch_t arch)
{
    for (int no_wrap = 0; no_wrap < 2; no_wrap++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "narrow_split");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), i32, i32 };
        anvil_func_t *func = anvil_func_create(module, "split", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *j = anvil_build_phi(ctx, i32, "j");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, anvil_func_get_param(func, 2), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *index = anvil_build_add(ctx, anvil_func_get_param(func, 1), j, "index");
        anvil_set_no_wrap(index, no_wrap != 0);
        anvil_value_t *address = anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &index, 1, "address");
        anvil_build_store(ctx, j, address);
        anvil_value_t *next = marked_no_wrap(anvil_build_add(ctx, j, anvil_const_i32(ctx, 1), "next"));
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(j, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
        anvil_phi_add_incoming(j, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        check(anvil_pass_licm(func) != ANVIL_PASS_RUN_ERROR, "LICM runs");
        bool split = address->data.instr->operands[1] == j;
        bool pointer_wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 4;
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)) && split == (no_wrap || pointer_wide),
              "a narrow invariant-plus-index address splits when the sum cannot wrap");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* for (i = 0; i < n; i++) total += i, total a global: the loop keeps it in
 * a register (no load or store left inside) and writes it back on the
 * exit where it stored.  A call that may touch memory, a store through a
 * pointer that may alias, or a cell only the body reaches with an unproven
 * range keep it in memory.  A load through a pointer that may alias, a
 * call that only reads memory and may trap, or one that may trap and
 * touches no memory leave the store in place and take the load out
 * (variants 4 to 6); an observable call keeps both (7).  A cell only the
 * body reaches is loaded ahead of the loop only where that cannot fault: a
 * global declared elsewhere is promoted (9), a weak one, whose address may
 * be null, is not (8).  Allocation failure leaves valid IR. */
static bool run_promotion_case(anvil_arch_t arch, int variant, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "promotion");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_value_t *total = anvil_module_add_global(module, "total", i32, ANVIL_LINK_INTERNAL);
    anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    static const unsigned touch_effects[] = { ANVIL_EFFECT_ALL, ANVIL_EFFECT_ALL, ANVIL_EFFECT_ALL, ANVIL_EFFECT_ALL, ANVIL_EFFECT_ALL,
                                              ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP, ANVIL_EFFECT_MAY_TRAP, ANVIL_EFFECT_OBSERVABLE,
                                              ANVIL_EFFECT_ALL, ANVIL_EFFECT_ALL };
    anvil_func_set_effects(touch, touch_effects[variant]);
    anvil_type_t *params[] = { i32, pointer };
    anvil_func_t *func = anvil_func_create(module, "accumulate", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *cell = variant == 3 ? anvil_func_get_param(func, 1) : total;
    if (variant >= 8)
        cell = anvil_module_declare_global(module, "elsewhere", i32, variant == 8 ? ANVIL_LINK_WEAK : ANVIL_LINK_EXTERNAL);
    anvil_value_t *step = variant == 4 ? anvil_build_add(ctx, i, anvil_build_load(ctx, i32, anvil_func_get_param(func, 1), "other"), "step") : i;
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, cell, "old"), step, "new"), cell);
    if (variant == 1 || (variant >= 5 && variant <= 7))
        anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "call", &(anvil_value_t *){ NULL });
    if (variant == 2)
        anvil_build_store(ctx, i, anvil_func_get_param(func, 1));
    anvil_value_t *next = marked_no_wrap(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"));
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, total, "result"));

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_licm(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed)
    {
        size_t inside = 0;
        for (anvil_instr_t *instr = body->first; instr; instr = instr->next)
            inside += (instr->op == ANVIL_OP_LOAD || instr->op == ANVIL_OP_STORE) && (instr->op == ANVIL_OP_LOAD ? instr->operands[0] : instr->operands[1]) == cell;
        valid &= inside == (variant == 0 || variant == 9 ? 0u : variant >= 4 && variant <= 6 ? 1u : 2u);
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
        free(assembly);
    }
    if (!valid)
        fprintf(stderr, "promotion: arch=%d variant=%d allowance=%zu status=%d error=%s\n", (int)arch, variant, allowance, status, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* do { guard(); s += *p; } while (++i < n), with guard only able to leave
 * (a trap, an unwind, no return): where the call comes first the loop may
 * never read *p, so its load stays in the loop (shape 0); read ahead of
 * the call it is promoted, loaded once before the loop (1).  A division by
 * a variable ahead of the load may trap as well and keeps it (2). */
static void test_promotion_after_leaving_call(anvil_arch_t arch)
{
    static const unsigned leaving[] = { ANVIL_EFFECT_MAY_TRAP, ANVIL_EFFECT_MAY_UNWIND, ANVIL_EFFECT_MAY_NOT_RETURN };
    for (int shape = 0; shape < 3; shape++) {
        for (size_t effect = 0; effect < (shape == 2 ? 1 : sizeof(leaving) / sizeof(leaving[0])); effect++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
            anvil_module_t *module = anvil_module_create(ctx, "leaving");
            anvil_type_t *i32 = anvil_type_i32(ctx);
            anvil_func_t *guard = anvil_func_declare(module, "guard", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
            anvil_func_set_effects(guard, leaving[effect]);
            anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), i32 };
            anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
            anvil_block_t *entry = anvil_func_get_entry(func), *loop = anvil_block_create(func, "loop"), *exit = anvil_block_create(func, "exit");
            anvil_set_insert_point(ctx, entry);
            anvil_build_br(ctx, loop);
            anvil_set_insert_point(ctx, loop);
            anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *s = anvil_build_phi(ctx, i32, "s");
            anvil_value_t *value = shape == 1 ? anvil_build_load(ctx, i32, p, "v") : NULL;
            anvil_value_t *quotient = shape == 2 ? anvil_build_sdiv(ctx, n, i, "quotient") : NULL;
            if (shape != 2)
                anvil_build_call_checked(ctx, anvil_func_get_value(guard), NULL, 0, "call", &(anvil_value_t *){ NULL });
            if (!value)
                value = anvil_build_load(ctx, i32, p, "v");
            anvil_value_t *added = anvil_build_add(ctx, s, quotient ? anvil_build_add(ctx, value, quotient, "both") : value, "added");
            anvil_value_t *next = marked_no_wrap(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"));
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next, n, "more"), loop, exit);
            anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
            anvil_phi_add_incoming(i, next, loop);
            anvil_phi_add_incoming(s, anvil_const_i32(ctx, 0), entry);
            anvil_phi_add_incoming(s, added, loop);
            anvil_set_insert_point(ctx, exit);
            anvil_build_ret(ctx, added);
            check(anvil_pass_licm(func) != ANVIL_PASS_RUN_ERROR, "LICM runs");
            size_t ahead = 0;
            for (anvil_instr_t *instr = entry->first; instr; instr = instr->next)
                ahead += instr->op == ANVIL_OP_LOAD && instr->operands[0] == p;
            char error[256] = { 0 };
            bool valid = anvil_func_verify(func, error, sizeof(error)) && ahead == (shape == 1 ? 1u : 0u);
            char *assembly = NULL;
            size_t length = 0;
            valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
            free(assembly);
            if (!valid)
                fprintf(stderr, "leaving call: arch=%d shape=%d effect=%zu ahead=%zu error=%s\n", (int)arch, shape, effect, ahead, error);
            check(valid, "a cell read only after what may leave is not loaded ahead of the loop");
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* t[8] filled with zeros, then each element a constant, in a loop's body,
 * read at t[v & 7]: SROA makes it a read-only global, its stores go
 * (variant 0; also with the fill's zeros kept for t[4..8), variant 1).  The
 * table read before the loop stores it (2), an element given two
 * constants on two paths (3), its address passed to a call (4), an element
 * stored from a parameter (5) or a load past a variable index into a padded
 * struct array (6) keep it; a table of addresses becomes one (7), and so
 * does one whose address is compared (8).  A volatile load (9) or store
 * (10), a byte stored into an element (11), an element stored across two
 * (12), a fill of a variable size (13), a block copy out of the table (14)
 * and a select of its address (15) keep it, and so does a table no load
 * reads, its address only compared (16).
 * Allocation failure leaves valid IR. */
static bool run_local_table_case(anvil_arch_t arch, int variant, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "local_table");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i8 = anvil_type_i8(ctx), *bytes = anvil_type_ptr(ctx, i8), *words = anvil_type_ptr(ctx, i32);
    anvil_type_t *pair_fields[] = { i8, i32 };
    anvil_type_t *pair = anvil_type_struct(ctx, "pair", pair_fields, 2);
    anvil_type_t *element = variant == 6 ? pair : variant == 7 ? words : i32;
    anvil_type_t *table_type = anvil_type_array(ctx, element, 8);
    anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_EXTERNAL);
    anvil_type_t *see_params[] = { bytes };
    anvil_func_t *see = anvil_func_declare(module, "see", anvil_type_func(ctx, anvil_type_void(ctx), see_params, 1, false));
    anvil_type_t *params[] = { i32, i32 };
    anvil_func_t *func = anvil_func_create(module, "lookup", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *n = anvil_func_get_param(func, 0), *other = anvil_func_get_param(func, 1);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_block_t *odd = anvil_block_create(func, "odd"), *join = anvil_block_create(func, "join");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *table = anvil_build_alloca(ctx, table_type, "t");
    anvil_value_t *first = anvil_build_bitcast(ctx, table, anvil_type_ptr(ctx, element), "first");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *low = anvil_build_and(ctx, i, anvil_const_i32(ctx, 7), "low");
    anvil_value_t *early = NULL;
    if (variant == 2)
        early = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, first, &low, 1, "early.at"), "early");
    anvil_build_mem_fill(ctx, anvil_build_bitcast(ctx, table, bytes, "t.bytes"), anvil_const_u8(ctx, 0), anvil_const_i64(ctx, (int64_t)table_type->size), NULL);
    for (int index = 0; index < (variant == 1 ? 4 : 8); index++) {
        anvil_value_t *at = anvil_const_i32(ctx, index);
        anvil_value_t *slot = anvil_build_gep(ctx, element, first, &at, 1, "slot");
        if (variant == 6)
            slot = anvil_build_struct_gep(ctx, pair, slot, 1, "slot.word");
        anvil_value_t *stored = variant == 5 && index == 3 ? other : anvil_const_i32(ctx, index * 7 + 1);
        if (variant == 7)
            stored = index & 1 ? anvil_const_null(ctx, words) : anvil_const_symbol_addr(counter);
        anvil_memory_access_t access = { 0, variant == 10 && index == 3, NULL };
        anvil_build_store_ex(ctx, stored, slot, &access);
    }
    if (variant == 11 || variant == 12) {
        anvil_value_t *at = anvil_const_i64(ctx, 2);
        anvil_value_t *inside = anvil_build_gep(ctx, i8, anvil_build_bitcast(ctx, table, bytes, "t.inside"), &at, 1, "inside");
        if (variant == 11)
            anvil_build_store(ctx, anvil_const_i8(ctx, 5), inside);
        else
            anvil_build_store(ctx, anvil_const_i32(ctx, 5), anvil_build_bitcast(ctx, inside, words, "across"));
    }
    if (variant == 13) {
        anvil_value_t *length = anvil_build_zext(ctx, anvil_build_and(ctx, other, anvil_const_i32(ctx, 3), "few"), anvil_type_i64(ctx), "length");
        anvil_build_mem_fill(ctx, anvil_build_bitcast(ctx, table, bytes, "t.part"), anvil_const_u8(ctx, 0), length, NULL);
    }
    if (variant == 14) {
        anvil_value_t *copy = anvil_build_alloca(ctx, table_type, "copy");
        anvil_build_mem_copy(ctx, anvil_build_bitcast(ctx, copy, bytes, "copy.bytes"), anvil_build_bitcast(ctx, table, bytes, "t.source"),
                             anvil_const_i64(ctx, (int64_t)table_type->size), NULL);
        anvil_value_t *at = anvil_const_i32(ctx, 1);
        anvil_build_store(ctx, anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_build_bitcast(ctx, copy, words, "copy.first"), &at, 1, "copy.at"), "copied"),
                          counter);
    }
    if (variant == 4)
    {
        anvil_value_t *seen = anvil_build_bitcast(ctx, table, bytes, "t.seen");
        anvil_value_t *unused = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(see), &seen, 1, NULL, &unused);
    }
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_build_and(ctx, i, anvil_const_i32(ctx, 1), "bit"), anvil_const_i32(ctx, 0), "is_odd"), odd, join);
    anvil_set_insert_point(ctx, odd);
    if (variant == 3) {
        anvil_value_t *at = anvil_const_i32(ctx, 2);
        anvil_build_store(ctx, anvil_const_i32(ctx, 99), anvil_build_gep(ctx, i32, first, &at, 1, "changed"));
    }
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *read;
    if (variant == 16) {
        read = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, first, anvil_const_symbol_addr(counter), "same"), i32, "read");
    } else if (variant == 6) {
        anvil_value_t *entry = anvil_build_gep(ctx, pair, first, &low, 1, "entry");
        read = anvil_build_load(ctx, i32, anvil_build_bitcast(ctx, entry, words, "entry.word"), "read");
    } else if (variant == 7) {
        anvil_value_t *pointer = anvil_build_load(ctx, words, anvil_build_gep(ctx, words, first, &low, 1, "entry"), "pointer");
        read = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, pointer, anvil_const_null(ctx, words), "missing"), i32, "read");
    } else {
        anvil_value_t *base = first;
        if (variant == 15)
            base = anvil_build_select(ctx, anvil_build_cmp_eq(ctx, other, anvil_const_i32(ctx, 0), "zero"), first, first, "either");
        anvil_memory_access_t access = { 0, variant == 9, NULL };
        read = anvil_build_load_ex(ctx, i32, anvil_build_gep(ctx, i32, base, &low, 1, "entry"), &access, "read");
    }
    if (variant == 8) {
        anvil_value_t *same = anvil_build_cmp_eq(ctx, first, anvil_const_symbol_addr(counter), "same");
        read = anvil_build_add(ctx, read, anvil_build_zext(ctx, same, i32, "same.word"), "read.same");
    }
    anvil_value_t *added = anvil_build_add(ctx, sum, early ? anvil_build_add(ctx, read, early, "both") : read, "added");
    anvil_value_t *next = marked_no_wrap(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"));
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
    anvil_phi_add_incoming(i, next, join);
    anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
    anvil_phi_add_incoming(sum, added, join);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, sum);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_sroa(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        bool table_made = variant <= 1 || variant == 7 || variant == 8;
        size_t stores = count_opcode(func, ANVIL_OP_STORE), fills = count_opcode(func, ANVIL_OP_MEM_FILL);
        bool constant_global = false;
        for (const anvil_global_t *global = module->globals; global; global = global->next)
            constant_global |= anvil_global_is_constant(global->value);
        valid &= table_made ? stores == 0 && fills == 0 && constant_global && status == ANVIL_PASS_RUN_CHANGED : stores > 0 && !constant_global;
        if (variant == 16)
            valid &= status == ANVIL_PASS_RUN_UNCHANGED && stores == 8 && fills == 1;
        if (variant == 11 || variant == 12)
            valid &= stores == 9;
        if (variant == 13)
            valid &= fills == 2;
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
        free(assembly);
    }
    if (!valid)
        fprintf(stderr, "local table: arch=%d variant=%d allowance=%zu status=%d error=%s\n", (int)arch, variant, allowance, status, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_local_tables(anvil_arch_t arch, bool sweep)
{
    for (int variant = 0; variant < 17; variant++) {
        bool completed = false;
        for (size_t allowance = sweep && (variant == 0 || variant == 16) ? 0 : SIZE_MAX; !completed; allowance = allowance == SIZE_MAX ? SIZE_MAX : allowance + 1) {
            check(run_local_table_case(arch, variant, allowance, &completed), "a local array of constants becomes a read-only global only where it is one");
            if (allowance == SIZE_MAX || allowance > 400)
                break;
        }
        check(completed, "a local table completes once allocations succeed");
    }
}

static void test_promotion_of_cells(anvil_arch_t arch, bool sweep)
{
    for (int variant = 0; variant < 10; variant++) {
        bool completed = false;
        for (size_t allowance = sweep && variant == 0 ? 0 : SIZE_MAX; !completed; allowance = allowance == SIZE_MAX ? SIZE_MAX : allowance + 1) {
            check(run_promotion_case(arch, variant, allowance, &completed), "LICM keeps a cell in a register only where nothing else may touch it");
            if (allowance == SIZE_MAX || allowance > 400)
                break;
        }
        check(completed, "promotion completes once allocations succeed");
    }
}

/* for (i = 0; i < *limit; i++) sum += a[i] (or a[i] = i): the bound, read
 * in the header, leaves the loop although a[i] may overlap it when the loop
 * only reads memory; a store that may overlap keeps it in. */
static void test_read_only_promotion(anvil_arch_t arch)
{
    for (int stores = 0; stores < 2; stores++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "read_only_promotion");
        anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
        anvil_type_t *params[] = { pointer, pointer };
        anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *a = anvil_func_get_param(func, 0), *limit = anvil_func_get_param(func, 1);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_build_load(ctx, i32, limit, "bound"), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *index[] = { i };
        anvil_value_t *element = anvil_build_gep(ctx, i32, a, index, 1, "element");
        anvil_value_t *added = sum;
        if (stores)
            anvil_build_store(ctx, i, element);
        else
            added = anvil_build_add(ctx, sum, anvil_build_load(ctx, i32, element, "value"), "added");
        anvil_value_t *next = marked_no_wrap(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"));
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
        anvil_phi_add_incoming(sum, added, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        anvil_pass_result_t status = anvil_pass_licm(func);
        size_t inside = 0;
        for (anvil_instr_t *instr = header->first; instr; instr = instr->next)
            inside += instr->op == ANVIL_OP_LOAD && instr->operands[0] == limit;
        char error[256] = { 0 };
        bool valid = status != ANVIL_PASS_RUN_ERROR && inside == (size_t)stores && anvil_func_verify(func, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "read-only promotion arch %d stores %d: status=%d inside=%zu error=%s\n", (int)arch, stores, status, inside, error);
        check(valid, "LICM hoists a cell the loop only reads past other reads, not past a store that may overlap");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Promotion shapes: a store under a condition (the write-back tests the
 * flag), a loop with a second exit (each exit edge writes back), and a loop
 * headed by the entry block (no preheader: nothing changes, no error). */
static void test_promotion_shapes(anvil_arch_t arch)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "promotion_shapes");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_value_t *total = anvil_module_add_global(module, "total", i32, ANVIL_LINK_INTERNAL);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = anvil_func_create(module, "shape", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *n = anvil_func_get_param(func, 0);
        anvil_block_t *loop_blocks[4] = { NULL };
        if (shape == 2) {
            anvil_block_t *exit = anvil_block_create(func, "exit");
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_value_t *old = anvil_build_load(ctx, i32, total, "old");
            anvil_build_store(ctx, anvil_build_add(ctx, old, n, "new"), total);
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, old, anvil_const_i32(ctx, 100), "again"), anvil_func_get_entry(func), exit);
            anvil_set_insert_point(ctx, exit);
            anvil_build_ret(ctx, anvil_build_load(ctx, i32, total, "result"));
        } else {
            anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
            anvil_block_t *then = anvil_block_create(func, "then"), *latch = anvil_block_create(func, "latch"), *exit = anvil_block_create(func, "exit");
            loop_blocks[0] = header;
            loop_blocks[1] = body;
            loop_blocks[2] = then;
            loop_blocks[3] = latch;
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_build_br(ctx, header);
            anvil_set_insert_point(ctx, header);
            anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
            anvil_value_t *seen = anvil_build_load(ctx, i32, total, "seen");
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, anvil_build_add(ctx, i, seen, "mix"), n, "more"), body, exit);
            anvil_set_insert_point(ctx, body);
            anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_build_and(ctx, i, anvil_const_i32(ctx, 1), "odd"), anvil_const_i32(ctx, 0), "is_odd"),
                                then, latch);
            anvil_set_insert_point(ctx, then);
            anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, total, "old"), i, "new"), total);
            anvil_build_br(ctx, latch);
            anvil_set_insert_point(ctx, latch);
            anvil_value_t *next = marked_no_wrap(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"));
            if (shape == 1)
                anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, i, anvil_const_i32(ctx, 7), "stop"), exit, header);
            else
                anvil_build_br(ctx, header);
            anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), anvil_func_get_entry(func));
            anvil_phi_add_incoming(i, next, latch);
            anvil_set_insert_point(ctx, exit);
            anvil_build_ret(ctx, anvil_build_load(ctx, i32, total, "result"));
        }
        anvil_pass_result_t status = anvil_pass_licm(func);
        size_t inside = 0;
        for (size_t block = 0; block < 4; block++)
            for (anvil_instr_t *instr = loop_blocks[block] ? loop_blocks[block]->first : NULL; instr; instr = instr->next)
                inside += (instr->op == ANVIL_OP_LOAD && instr->operands[0] == total) || (instr->op == ANVIL_OP_STORE && instr->operands[1] == total);
        char error[256] = { 0 };
        char *assembly = NULL;
        size_t length = 0;
        bool valid = status != ANVIL_PASS_RUN_ERROR && inside == 0 && anvil_func_verify(func, error, sizeof(error)) &&
                     anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        if (!valid)
            fprintf(stderr, "promotion shape %d arch %d: status=%d inside=%zu error=%s\n", shape, (int)arch, status, inside, error);
        check(valid, "promotion handles conditional stores, several exits and entry-headed loops");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* while (c != 0) { c -= 1 (or c += 1); v += k; *p += 3; } in closed form:
 * the body runs once with v + k * T and *p + 3 * T (T = c, or -c), the
 * counter set to zero.  Also v - k, k + v, the test as c == 0 with the body
 * on its false side, a second update of the same cell (applied after the
 * first one's store), and v wider, narrower or of another signedness than
 * the counter (T extended, truncated or reinterpreted).  A step of 2, a
 * call, cells that may partly overlap, or the counter read in the body keep
 * the loop.  Counting up, T is a negation (no 0 - c).  Allocation failure
 * leaves valid IR. */
static bool run_closed_form_case(anvil_arch_t arch, int variant, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "closed_form");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i8 = anvil_type_i8(ctx);
    anvil_type_t *vt = variant == 10 ? anvil_type_i64(ctx) : variant == 11 ? anvil_type_i16(ctx) : variant == 12 ? anvil_type_u32(ctx) : i32;
    anvil_type_t *params[] = { i32, i32, anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i8) };
    anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, vt, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *p = anvil_func_get_param(func, 2), *k = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *same = anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, i32), "same");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *c = anvil_build_phi(ctx, i32, "c");
    anvil_value_t *v = anvil_build_phi(ctx, vt, "v");
    if (variant == 8)
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, c, anvil_const_i32(ctx, 0), "done"), exit, body);
    else
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, c, anvil_const_i32(ctx, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *addend = variant == 5 ? c : variant == 10 ? anvil_const_i64(ctx, 5) : variant == 11 ? anvil_const_i16(ctx, 5)
                          : variant == 12 ? anvil_const_u32(ctx, 5) : k;
    anvil_value_t *next_v = variant == 6 ? anvil_build_sub(ctx, v, addend, "next_v") : variant == 7 ? anvil_build_add(ctx, addend, v, "next_v")
                          : anvil_build_add(ctx, v, addend, "next_v");
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, p, "cell"), anvil_const_i32(ctx, 3), "cell3"), p);
    if (variant == 9)
        anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, same, "again"), anvil_const_i32(ctx, 4), "again4"), same);
    if (variant == 4) {
        anvil_value_t *bytes = anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, i8), "bytes");
        anvil_value_t *one = anvil_const_i32(ctx, 1);
        anvil_value_t *inner = anvil_build_gep(ctx, i8, bytes, &one, 1, "inner");
        anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i8, inner, "byte"), anvil_const_i8(ctx, 1), "byte1"), inner);
    }
    if (variant == 3)
        anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "call", &(anvil_value_t *){ NULL });
    anvil_value_t *step = anvil_const_i32(ctx, variant == 2 ? 2 : 1);
    anvil_value_t *next_c = variant == 1 ? anvil_build_add(ctx, c, step, "next_c") : anvil_build_sub(ctx, c, step, "next_c");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(c, anvil_func_get_param(func, 0), anvil_func_get_entry(func));
    anvil_phi_add_incoming(c, next_c, body);
    anvil_phi_add_incoming(v, variant == 10 ? anvil_const_i64(ctx, 0) : variant == 11 ? anvil_const_i16(ctx, 0) : variant == 12 ? anvil_const_u32(ctx, 0)
                                                                                                                 : anvil_const_i32(ctx, 0),
                           anvil_func_get_entry(func));
    anvil_phi_add_incoming(v, next_v, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, v);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_closed_form(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = { 0 };
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        bool eligible = variant <= 1 || variant >= 6;
        const anvil_instr_t *phi = c->data.instr;
        bool settled = false;
        for (size_t incoming = 0; incoming < phi->num_phi_incoming; incoming++)
            settled |= phi->phi_blocks[incoming] == body && phi->operands[incoming]->kind == ANVIL_VAL_CONST_INT && phi->operands[incoming]->data.i == 0;
        valid &= status == (eligible ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED) && settled == eligible;
        if (eligible) {
            valid &= count_opcode(func, ANVIL_OP_MUL) == (variant == 9 ? 3u : 2u) && count_opcode(func, ANVIL_OP_STORE) == (variant == 9 ? 2u : 1u);
            valid &= variant != 10 || count_opcode(func, ANVIL_OP_ZEXT) == 1;
            valid &= variant != 11 || count_opcode(func, ANVIL_OP_TRUNC) == 1;
            valid &= variant != 12 || count_opcode(func, ANVIL_OP_BITCAST) == 2;
            valid &= variant != 1 || count_opcode(func, ANVIL_OP_NEG) == 1;
            /* The second update of one cell reads the first one's store. */
            const anvil_instr_t *first_store = NULL;
            bool ordered = true;
            for (const anvil_instr_t *instr = body->first; instr; instr = instr->next) {
                if (instr->op == ANVIL_OP_STORE && !first_store)
                    first_store = instr;
                else if (instr->op == ANVIL_OP_LOAD && variant == 9 && instr->operands[0]->kind == ANVIL_VAL_INSTR &&
                         instr->operands[0]->data.instr->op == ANVIL_OP_BITCAST)
                    ordered = first_store != NULL;
            }
            valid &= ordered;
        }
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
        free(assembly);
    }
    if (!valid)
        fprintf(stderr, "closed form: arch=%d variant=%d allowance=%zu status=%d error=%s\n", (int)arch, variant, allowance, status, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_closed_form(anvil_arch_t arch, bool sweep)
{
    for (int variant = 0; variant < 13; variant++) {
        bool completed = false;
        for (size_t allowance = sweep && variant == 0 ? 0 : SIZE_MAX; !completed; allowance = allowance == SIZE_MAX ? SIZE_MAX : allowance + 1) {
            check(run_closed_form_case(arch, variant, allowance, &completed), "counting loops run in closed form only when every update is an invariant add");
            if (allowance == SIZE_MAX || allowance > 400)
                break;
        }
        check(completed, "the closed form completes once allocations succeed");
    }
}

/* A call inlines only when caller and callee share their floating-point
 * policies: inlined code keeps its own. */
static void test_inline_fp_policy(void)
{
    for (int policy = 0; policy < 4; policy++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "inline_policy");
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { f64, f64 };
        anvil_type_t *type = anvil_type_func(ctx, f64, params, 2, false);
        anvil_func_t *callee = anvil_func_create(module, "scale", type, ANVIL_LINK_INTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(callee));
        anvil_build_ret(ctx, anvil_build_fdiv(ctx, anvil_func_get_param(callee, 0), anvil_func_get_param(callee, 1), "q"));
        anvil_func_t *caller = anvil_func_create(module, "caller", type, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
        anvil_value_t *args[] = { anvil_func_get_param(caller, 0), anvil_func_get_param(caller, 1) };
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2, "r", &result);
        anvil_build_ret(ctx, result);
        if (policy == 1)
            anvil_func_set_fp_contraction(callee, true);
        if (policy == 2)
            anvil_func_set_fp_reassociation(caller, true);
        if (policy == 3)
            anvil_func_set_fp_vectorization(callee, false);
        check(anvil_pass_inline(caller) != ANVIL_PASS_RUN_ERROR, "inlining runs");
        check(count_opcode(caller, ANVIL_OP_CALL) == (policy ? 1u : 0u), "only a callee with the caller's FP policies inlines");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Every built-in pass is described under its ID and found by its name; an
 * invalid ID and an unknown name have no pass. */
static void test_pass_lookup(void)
{
    check(anvil_pass_get_info(ANVIL_PASS_CUSTOM) == NULL, "the custom sentinel has no built-in pass");
    check(anvil_pass_get_info(ANVIL_PASS_COUNT) == NULL, "an ID past the passes has no built-in pass");
    check(anvil_pass_find(NULL) == ANVIL_PASS_CUSTOM, "a missing name finds no pass");
    check(anvil_pass_find("") == ANVIL_PASS_CUSTOM, "an empty name finds no pass");
    check(anvil_pass_find("no-such-pass") == ANVIL_PASS_CUSTOM, "an unknown name finds no pass");
    for (int pass = 0; pass < ANVIL_PASS_COUNT; pass++) {
        const anvil_pass_info_t *info = anvil_pass_get_info((anvil_pass_id_t)pass);
        if (!info)
            continue;
        check(info->id == (anvil_pass_id_t)pass && info->name && info->run, "a pass is described under its own ID");
        check(info->name && anvil_pass_find(info->name) == (anvil_pass_id_t)pass, "a pass is found by its name");
    }
    check(anvil_pass_find("inline") == ANVIL_PASS_INLINE, "the inliner is found by its name");
}

/* A union written as u64 on one path and as f64 on the other, read as
 * u64: the slice keeps the floating type where the CPU has the
 * architecture's exact_float_features (x86-64; i386 with SSE2), and is the
 * u64 on an i386 without them, whose floating loads quiet a signalling
 * NaN: there no floating value carries the integer's bits. */
static void test_exact_float_slices(anvil_arch_t arch, anvil_cpu_model_t cpu, bool exact)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    check(ctx && (cpu == ANVIL_CPU_GENERIC || anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK), "context for exact floating slices");
    anvil_module_t *module = anvil_module_create(ctx, "exact_float");
    anvil_type_t *u64 = anvil_type_u64(ctx), *f64 = anvil_type_f64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = { f64 };
    anvil_type_t *both = anvil_type_struct(ctx, "both", fields, 1);
    anvil_type_t *params[] = { i32, u64, f64 };
    anvil_func_t *func = anvil_func_create(module, "merged", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *bits = anvil_block_create(func, "bits"), *real = anvil_block_create(func, "real"), *join = anvil_block_create(func, "join");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *object = anvil_build_alloca(ctx, both, "object");
    anvil_value_t *as_u64 = anvil_build_bitcast(ctx, object, anvil_type_ptr(ctx, u64), "as_u64");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "which"), bits, real);
    anvil_set_insert_point(ctx, bits);
    anvil_build_store(ctx, anvil_func_get_param(func, 1), as_u64);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, real);
    anvil_build_store(ctx, anvil_func_get_param(func, 2), anvil_build_struct_gep(ctx, both, object, 0, "d.at"));
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_build_ret(ctx, anvil_build_load(ctx, u64, as_u64, "value"));

    char error[256] = "";
    bool split = anvil_pass_sroa(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_CHANGED &&
                 count_opcode(func, ANVIL_OP_ALLOCA) == 0 && anvil_func_verify(func, error, sizeof(error));
    check(split, "a union written with two types on two paths is promoted");
    bool floating = false;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            floating |= instr->op == ANVIL_OP_PHI && anvil_type_is_floating(instr->result->type);
    check(floating == exact, exact ? "exact floating registers keep the floating slice" : "inexact floating registers hold the bits as an integer");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    test_pass_lookup();
    test_exact_float_slices(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, true);
    test_exact_float_slices(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, true);
    test_exact_float_slices(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, false);
    test_exact_float_slices(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, true);
    test_exact_float_slices(ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, true);
    test_exact_float_slices(ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, true);
    test_exact_float_slices(ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, true);
    /* m68k's FPU quiets a signalling NaN on its loads; without one a
     * double is a word pair. */
    test_exact_float_slices(ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68040, false);
    test_exact_float_slices(ANVIL_ARCH_M68K, ANVIL_CPU_M68K_5475, false);
    test_exact_float_slices(ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68000, true);
    test_exact_float_slices(ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, true);
    test_exact_float_slices(ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, true);
    test_exact_float_slices(ANVIL_ARCH_ZARCH, ANVIL_CPU_GENERIC, true);
    test_word_copy(ANVIL_ARCH_X86_64, true);
    test_mixed_word_copy(ANVIL_ARCH_X86_64, true);
    test_wide_access(ANVIL_ARCH_X86_64, true);
    test_wide_access(ANVIL_ARCH_PPC64, true);
    test_inline_fp_policy();
    test_promotion_of_cells(ANVIL_ARCH_X86_64, true);
    test_closed_form(ANVIL_ARCH_X86_64, true);
    test_promotion_allocation_failure();
    test_promotion_chain_allocation_failure();
    test_cfg_cache();
    test_parallel_copies();
    test_spill_slot_reuse();
    test_fp_constant_rematerialization();
    test_store_before_trap();
    test_machine_call_effects();
    test_register_clobbers();
    test_call_effects(0);
    test_call_effects(ANVIL_EFFECT_READ_MEMORY);
    test_call_effects(ANVIL_EFFECT_MAY_UNWIND);
    test_call_effects(ANVIL_EFFECT_OBSERVABLE);
    test_call_effects(ANVIL_EFFECT_ALL);
    const anvil_arch_t targets[] = {
        ANVIL_ARCH_X86, ANVIL_ARCH_X86_64, ANVIL_ARCH_ARM64,
        ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE,
        ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH, ANVIL_ARCH_M68K,
    };
    for (size_t index = 0; index < sizeof(targets) / sizeof(targets[0]); index++)
    {
        test_memory_contract(targets[index], false);
        test_memory_contract(targets[index], true);
        test_promotion(targets[index], false, true, false);
        test_promotion(targets[index], true, true, false);
        test_promotion(targets[index], true, false, false);
        test_promotion(targets[index], false, true, true);
        test_promotion_chain(targets[index]);
        test_global_values(targets[index]);
        test_scalar_replacement(targets[index], false);
        test_scalar_replacement(targets[index], true);
        test_word_copy(targets[index], false);
        test_mixed_word_copy(targets[index], false);
        test_wide_access(targets[index], false);
        test_loop_motion(targets[index]);
        test_conditional_constants(targets[index]);
        test_bit_facts(targets[index]);
        test_shift_speculation(targets[index]);
        test_fp_speculation(targets[index]);
        test_fp_licm(targets[index]);
        test_fp_compare_speculation(targets[index]);
        test_fp_dead_store(targets[index]);
        test_fp_environment_inline(targets[index]);
        test_fp_environment_machine(targets[index]);
        test_fp_reduction_dce(targets[index]);
        test_fp_environment_cse(targets[index]);
        test_licm_speculation(targets[index]);
        test_licm_narrow_split(targets[index]);
        test_promotion_of_cells(targets[index], false);
        test_promotion_after_leaving_call(targets[index]);
        test_local_tables(targets[index], index == 1);
        test_promotion_shapes(targets[index]);
        test_read_only_promotion(targets[index]);
        test_identified_objects(targets[index]);
        test_closed_form(targets[index], false);
        test_inline_external(targets[index]);
        test_read_only_loads(targets[index]);
        test_memory_aliasing(targets[index], false);
        test_memory_aliasing(targets[index], true);
        test_index_aliasing(targets[index]);
        test_mixed_index_aliasing(targets[index]);
    }

    return failures ? 1 : 0;
}
