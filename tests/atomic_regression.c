#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* An unused relaxed add (a locked add on x86; LDADD with the ARMv8.1
 * atomics, an exclusive loop without them), a sequentially consistent
 * fence, and on CPUs with them a compare-and-swap and an acquire load. */
static bool check_contracts(anvil_arch_t architecture, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(architecture, NULL);
    bool valid = (cpu == ANVIL_CPU_GENERIC || anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK) && anvil_ctx_set_abi(ctx, ANVIL_ABI_DEFAULT) == ANVIL_OK &&
                 anvil_ctx_get_abi(ctx) == ANVIL_ABI_SYSV;
    anvil_module_t *module = anvil_module_create(ctx, "atomic_contracts");
    anvil_type_t *integer = anvil_type_u64(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_type_t *type = anvil_type_func(ctx, integer, &pointer, 1, false);
    anvil_func_t *func = anvil_func_create(module, "observe", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *address = anvil_func_get_param(func, 0);
    anvil_value_t *one = anvil_const_u64(ctx, 1);
    valid &= anvil_ctx_set_abi(ctx, ANVIL_ABI_DEFAULT) == ANVIL_OK;
    valid &= anvil_atomic_is_lock_free(ctx, integer) && !anvil_atomic_is_lock_free(ctx, anvil_type_f64(ctx));
    valid &= anvil_build_atomic_load(ctx, address, ANVIL_ORDER_RELEASE, "invalid") == NULL;
    anvil_ctx_clear_error(ctx);
    valid &= !anvil_build_atomic_store(ctx, one, address, ANVIL_ORDER_ACQUIRE);
    anvil_ctx_clear_error(ctx);
    valid &= anvil_build_atomic_cmpxchg(ctx, address, one, one, ANVIL_ORDER_RELEASE, ANVIL_ORDER_ACQUIRE, "invalid") == NULL;
    anvil_ctx_clear_error(ctx);

    anvil_build_store(ctx, one, address);
    anvil_value_t *before = anvil_build_load(ctx, integer, address, "before");
    anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_ADD, address, one, ANVIL_ORDER_RELAXED, "unused");
    anvil_value_t *after = anvil_build_load(ctx, integer, address, "after");
    anvil_build_atomic_fence(ctx, ANVIL_ORDER_SEQ_CST);
    anvil_build_store(ctx, anvil_const_u64(ctx, 42), address);
    anvil_value_t *swapped = anvil_build_atomic_cmpxchg(ctx, address, one, after, ANVIL_ORDER_ACQ_REL, ANVIL_ORDER_ACQUIRE, "swapped");
    anvil_value_t *acquired = anvil_build_atomic_load(ctx, address, ANVIL_ORDER_ACQUIRE, "acquired");
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_add(ctx, before, after, "sum"), anvil_build_add(ctx, swapped, acquired, "observed"), "total");
    anvil_build_ret(ctx, sum);

    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_AGGRESSIVE);
    valid &= anvil_pass_manager_run_func(manager, func) != ANVIL_PASS_RUN_ERROR;
    size_t atomics = 0;
    bool kept_after = false;
    for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
    {
        atomics += anvil_op_is_atomic(instr->op);
        kept_after |= instr->result == after;
    }
    valid &= atomics == 4 && kept_after;

    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    if (architecture == ANVIL_ARCH_ARM64 && cpu == ANVIL_CPU_GENERIC)
        valid &= assembly && strstr(assembly, "ldxr") && strstr(assembly, "stxr") && strstr(assembly, "dmb ish") && strstr(assembly, "ldar x");
    else if (architecture == ANVIL_ARCH_ARM64)
        valid &= assembly && strstr(assembly, "\tldadd x") && strstr(assembly, "\tcasal x") && strstr(assembly, "\tldapr x") && !strstr(assembly, "ldxr") &&
                 !strstr(assembly, "ldaxr") && strstr(assembly, ".arch_extension lse") && strstr(assembly, "dmb ish");
    else
        valid &= assembly && strstr(assembly, "lock addq") && !strstr(assembly, "xadd") && strstr(assembly, "lock cmpxchgq") && strstr(assembly, "mfence");
    if (!valid)
        fprintf(stderr, "atomic contracts failed: %s\n", anvil_ctx_get_error(ctx));

    free(assembly);
    anvil_pass_manager_destroy(manager);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* i386 shares the x86 printer: an OR nothing reads is one locked OR, not a
 * cmpxchg loop through EBX, which then stays unsaved. */
static bool check_i386_unused_or(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_I486);
    anvil_module_t *module = anvil_module_create(ctx, "atomic_i386");
    anvil_type_t *integer = anvil_type_u32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_func_t *func = anvil_func_create(module, "flag", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    bool valid = anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_OR, anvil_func_get_param(func, 0), anvil_const_u32(ctx, 4), ANVIL_ORDER_SEQ_CST, "unused") &&
                 anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "lock orl") && !strstr(assembly, "cmpxchg") &&
             !strstr(assembly, "%ebx");
    if (!valid)
        fprintf(stderr, "i386 unused atomic OR failed: %s\n%s\n", anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A fetched OR on i386 loops on cmpxchg, forming each new value in EBX,
 * the loop's printer scratch: the prologue saves EBX with its unwind rule
 * (a push, or a store below EBP when a dynamic allocation keeps the frame
 * pointer), so an unwinder stopped inside the loop finds the caller's EBX
 * there, and nothing is pushed around the loop.  With four values live
 * across the loop (`pressure`) none of them is in EBX: the code after the
 * loop reads it nowhere before the epilogue. */
static bool check_i386_ebx_unwind(bool frame_pointer, bool pressure)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    bool valid = ctx && anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_I486) == ANVIL_OK;
    anvil_module_t *module = valid ? anvil_module_create(ctx, "atomic_cfi") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *integer = anvil_type_u32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_type_t *params[] = {pointer, integer, integer, integer};
    anvil_func_t *func = anvil_func_create(module, "fetch_or", anvil_type_func(ctx, integer, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *address = anvil_func_get_param(func, 0), *a = anvil_func_get_param(func, 1);
    anvil_value_t *b = anvil_func_get_param(func, 2), *c = anvil_func_get_param(func, 3);
    anvil_value_t *live[] = {anvil_build_mul(ctx, a, b, "ab"), anvil_build_xor(ctx, b, c, "bc"), anvil_build_add(ctx, a, c, "ac"), anvil_build_sub(ctx, c, b, "cb")};
    if (frame_pointer)
        valid = anvil_build_store(ctx, a, anvil_build_alloca_dyn(ctx, integer, a, "area"));
    anvil_value_t *old = anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_OR, address, pressure ? a : anvil_const_u32(ctx, 4), ANVIL_ORDER_SEQ_CST, "old");
    anvil_value_t *result = old;
    for (size_t i = 0; pressure && i < sizeof(live) / sizeof(live[0]); i++)
        result = anvil_build_mul(ctx, anvil_build_add(ctx, result, live[i], "sum"), anvil_const_u32(ctx, 3), "mixed");
    valid = valid && old && anvil_build_ret(ctx, result);
    char *assembly = NULL;
    size_t length = 0;
    valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *save = frame_pointer ? "\tmovl %ebx, -4(%ebp)\n\t.cfi_offset %ebx, -12\n" : "\tpushl %ebx\n\t.cfi_def_cfa_offset 8\n\t.cfi_offset %ebx, -8\n";
    const char *saved = valid ? strstr(assembly, save) : NULL;
    const char *loop = valid ? strstr(assembly, "_atomic_") : NULL;
    const char *after = loop ? strstr(loop, "\tjne ") : NULL, *epilogue = after ? strstr(after, ".cfi_remember_state") : NULL;
    valid = saved && loop && saved < loop && strstr(loop, "\torl %ecx, %ebx\n\tlock cmpxchgl %ebx, (%edx)\n") && epilogue &&
            (strstr(assembly, "\tmovl %esp, %ebp\n") != NULL) == frame_pointer && !strstr(saved + strlen(save), "pushl %ebx") &&
            !strstr(assembly, ".cfi_adjust_cfa_offset");
    for (const char *ebx = after ? strstr(after, "%ebx") : NULL; valid && ebx; ebx = strstr(ebx + 1, "%ebx"))
        valid = ebx > epilogue;
    if (!valid)
        fprintf(stderr, "i386 atomic loop unwind information (%s) failed: %s\n%s\n", frame_pointer ? "frame pointer" : "frameless", anvil_ctx_get_error(ctx),
                assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Every read-modify-write operation, its result read (`used`) or not, on
 * memory of `bits` (8, 16 or 32): each printed form in `expected` appears. */
static bool check_operations(anvil_arch_t architecture, anvil_cpu_model_t cpu, unsigned bits, bool used, const char *const *expected, size_t count)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(architecture, NULL);
    bool valid = ctx && anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK;
    anvil_module_t *module = valid ? anvil_module_create(ctx, "atomic_operations") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *integer = bits == 8 ? anvil_type_u8(ctx) : bits == 16 ? anvil_type_u16(ctx) : anvil_type_u32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_type_t *params[] = {pointer, integer};
    anvil_func_t *func = anvil_func_create(module, "operations", anvil_type_func(ctx, integer, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *address = anvil_func_get_param(func, 0), *operand = anvil_func_get_param(func, 1);
    anvil_value_t *total = bits == 8 ? anvil_const_u8(ctx, 0) : bits == 16 ? anvil_const_u16(ctx, 0) : anvil_const_u32(ctx, 0);
    const anvil_atomic_rmw_t operations[] = {ANVIL_ATOMIC_EXCHANGE, ANVIL_ATOMIC_ADD, ANVIL_ATOMIC_SUB, ANVIL_ATOMIC_AND, ANVIL_ATOMIC_OR, ANVIL_ATOMIC_XOR};
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++) {
        anvil_value_t *old = anvil_build_atomic_rmw(ctx, operations[i], address, operand, ANVIL_ORDER_SEQ_CST, "old");
        valid &= old != NULL;
        if (used && old)
            total = anvil_build_xor(ctx, total, old, "total");
    }
    valid &= anvil_build_ret(ctx, total);
    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (size_t i = 0; valid && i < count; i++)
        valid = strstr(assembly, expected[i]) != NULL;
    if (!valid)
        fprintf(stderr, "atomic operations (%u bits, %s results) failed: %s\n%s\n", bits, used ? "used" : "unused", anvil_ctx_get_error(ctx),
                assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

int main(void)
{
    bool x64 = check_contracts(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC);
    bool arm64 = check_contracts(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC);
    bool lse = check_contracts(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1);
    bool i386 = check_i386_unused_or();
    for (unsigned shape = 0; shape < 4; shape++)
        i386 &= check_i386_ebx_unwind(shape & 1, shape & 2);
    /* SUB adds the negated operand, AND clears the complemented one. */
    static const char *const lse_forms[] = {"\tswpal w", "\tldaddal w", "\tneg w", "\tmvn w", "\tldclral w", "\tldsetal w", "\tldeoral w"};
    static const char *const locked_forms[] = {"\txchgl ", "\tlock addl ", "\tlock subl ", "\tlock andl ", "\tlock orl ", "\tlock xorl "};
    static const char *const fetched_forms[] = {"\txchgl ", "\tlock xaddl ", "\tnegl ", "\tlock cmpxchgl "};
    static const char *const locked_bytes[] = {"\txchgb ", "\tlock addb ", "\tlock subb ", "\tlock andb ", "\tlock orb ", "\tlock xorb "};
    static const char *const locked_words[] = {"\txchgw ", "\tlock addw ", "\tlock subw ", "\tlock andw ", "\tlock orw ", "\tlock xorw "};
    bool forms = check_operations(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, 32, true, lse_forms, sizeof(lse_forms) / sizeof(lse_forms[0])) &&
                 check_operations(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, 32, false, locked_forms, sizeof(locked_forms) / sizeof(locked_forms[0])) &&
                 check_operations(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, 32, false, locked_forms, sizeof(locked_forms) / sizeof(locked_forms[0])) &&
                 check_operations(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, 32, true, fetched_forms, sizeof(fetched_forms) / sizeof(fetched_forms[0]));
    for (size_t arch = 0; arch < 2; arch++) {
        anvil_arch_t architecture = arch ? ANVIL_ARCH_X86 : ANVIL_ARCH_X86_64;
        anvil_cpu_model_t cpu = arch ? ANVIL_CPU_X86_I486 : ANVIL_CPU_GENERIC;
        forms &= check_operations(architecture, cpu, 8, false, locked_bytes, sizeof(locked_bytes) / sizeof(locked_bytes[0])) &&
                 check_operations(architecture, cpu, 16, false, locked_words, sizeof(locked_words) / sizeof(locked_words[0]));
    }
    return x64 && arm64 && lse && i386 && forms ? 0 : 1;
}
