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

/* The instructions whose mnemonic is `mnemonic` (any case) and whose
 * operands begin with `operands` (NULL: any), in either SystemZ syntax: a
 * line's label (HLASM's name field, a GNU label) is skipped. */
static size_t count_instructions(const char *assembly, const char *mnemonic, const char *operands)
{
    size_t count = 0;
    for (const char *line = assembly; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        const char *cursor = line;
        if (*cursor != ' ' && *cursor != '\t')
            while (cursor < line + length && *cursor != ' ' && *cursor != '\t')
                cursor++;
        while (cursor < line + length && (*cursor == ' ' || *cursor == '\t'))
            cursor++;
        size_t name = strlen(mnemonic), index = 0;
        while (index < name && cursor + index < line + length && (cursor[index] | 0x20) == (mnemonic[index] | 0x20))
            index++;
        const char *after = cursor + index;
        if (index == name && after < line + length && (*after == ' ' || *after == '\t')) {
            while (after < line + length && (*after == ' ' || *after == '\t'))
                after++;
            size_t wanted = operands ? strlen(operands) : 0;
            if (!operands || ((size_t)(line + length - after) >= wanted && strncmp(after, operands, wanted) == 0))
                count++;
        }
        line = end ? end + 1 : NULL;
    }
    return count;
}

typedef struct {
    const char *mnemonic;
    const char *operands;
    size_t count; /* SIZE_MAX: at least one */
} systemz_expectation_t;

enum { SYSTEMZ_ANY = -1 };

/* On a SystemZ form under linkage `abi` (ANVIL_ABI_SYSV: the Linux one;
 * the default: the HLASM arena; ANVIL_ABI_MVS_OS: the OS linkage) for
 * `cpu`: a sequentially consistent load, store and fence, every
 * read-modify-write of `bits` with the parameter or (`constant`) a
 * constant byte as its operand, its result read (`used`) or not, and a
 * compare-and-swap; each expectation holds. */
static bool check_systemz(anvil_arch_t architecture, anvil_abi_t abi, anvil_cpu_model_t cpu, unsigned bits, bool constant, bool used,
                          const systemz_expectation_t *expected, size_t count)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(architecture, NULL);
    bool valid = ctx && (abi == ANVIL_ABI_DEFAULT || anvil_ctx_set_abi(ctx, abi) == ANVIL_OK) && anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK;
    anvil_module_t *module = valid ? anvil_module_create(ctx, "systemz_atomics") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *integer = bits == 8 ? anvil_type_u8(ctx) : bits == 16 ? anvil_type_i16(ctx) : bits == 32 ? anvil_type_u32(ctx) : anvil_type_u64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, integer), integer, integer};
    anvil_func_t *func = anvil_func_create(module, "operations", anvil_type_func(ctx, integer, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *address = anvil_func_get_param(func, 0), *value = anvil_func_get_param(func, 1), *desired = anvil_func_get_param(func, 2);
    anvil_value_t *operand = constant ? anvil_const_u8(ctx, 0x5a) : value;
    anvil_value_t *total = anvil_build_atomic_load(ctx, address, ANVIL_ORDER_SEQ_CST, "loaded");
    valid &= anvil_build_atomic_store(ctx, value, address, ANVIL_ORDER_SEQ_CST) && anvil_build_atomic_fence(ctx, ANVIL_ORDER_SEQ_CST);
    const anvil_atomic_rmw_t operations[] = {ANVIL_ATOMIC_EXCHANGE, ANVIL_ATOMIC_ADD, ANVIL_ATOMIC_SUB, ANVIL_ATOMIC_AND, ANVIL_ATOMIC_OR, ANVIL_ATOMIC_XOR};
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++) {
        anvil_value_t *old = anvil_build_atomic_rmw(ctx, operations[i], address, operand, ANVIL_ORDER_SEQ_CST, "old");
        valid &= old != NULL;
        if (used && old)
            total = anvil_build_xor(ctx, total, old, "total");
    }
    total = anvil_build_xor(ctx, total, anvil_build_atomic_cmpxchg(ctx, address, value, desired, ANVIL_ORDER_SEQ_CST, ANVIL_ORDER_SEQ_CST, "swapped"), "total");
    valid &= anvil_build_ret(ctx, total);
    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (size_t i = 0; valid && i < count; i++) {
        size_t found = count_instructions(assembly, expected[i].mnemonic, expected[i].operands);
        valid = expected[i].count == (size_t)SYSTEMZ_ANY ? found > 0 : found == expected[i].count;
        if (!valid)
            fprintf(stderr, "%s %s: %zu found\n", expected[i].mnemonic, expected[i].operands ? expected[i].operands : "", found);
    }
    if (!valid)
        fprintf(stderr, "SystemZ atomics (arch %d, abi %d, cpu %d, %u bits, %s, %s) failed: %s\n%s\n", (int)architecture, (int)abi, (int)cpu, bits,
                constant ? "constant" : "variable", used ? "used" : "unused", anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A doubleword on the 31-bit forms would need a register pair (CDS): its
 * atomics are refused, and reported as not lock-free; a word is. */
static bool check_systemz_pairs(anvil_arch_t architecture, bool wide_registers)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(architecture, NULL);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "systemz_pairs") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *integer = anvil_type_u64(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    bool valid = anvil_atomic_is_lock_free(ctx, anvil_type_u32(ctx)) && anvil_atomic_is_lock_free(ctx, anvil_type_u8(ctx)) &&
                 anvil_atomic_is_lock_free(ctx, integer) == wide_registers;
    anvil_func_t *func = anvil_func_create(module, "pair", anvil_type_func(ctx, integer, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    valid &= anvil_build_ret(ctx, anvil_build_atomic_load(ctx, anvil_func_get_param(func, 0), ANVIL_ORDER_ACQUIRE, "loaded"));
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    const char *error = anvil_ctx_get_error(ctx);
    valid &= wide_registers ? generated : !generated && error && strstr(error, "wider than a register");
    if (!valid)
        fprintf(stderr, "SystemZ doubleword atomics (arch %d) failed: %s\n", (int)architecture, error ? error : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* How a narrow atomic result is read in check_systemz_extension. */
typedef enum { SYSTEMZ_WIDENED, SYSTEMZ_LOADED } systemz_result_use_t;

/* The old value of a halfword's (`is_signed`) or byte's atomic add, or
 * (SYSTEMZ_LOADED) a halfword's or byte's atomic load, extended to 64 bits
 * by its signedness, on the Linux form (`sysv`) or the HLASM one for
 * `cpu`: the result's extension through the whole register is the only
 * one, `extend` printed `count` times and `again` never (LGHR or LLGCR
 * after LGFR or LLGFR with the extended-immediate facility; without it a
 * second shift pair and LGFR; an extending load's LGH or LLGC). */
static bool check_systemz_extension(bool sysv, anvil_cpu_model_t cpu, bool is_signed, systemz_result_use_t use, const char *extend, size_t count,
                                    const char *again)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    bool valid = ctx && (!sysv || anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV) == ANVIL_OK) && anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK;
    anvil_module_t *module = valid ? anvil_module_create(ctx, "systemz_extension") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *field = is_signed ? anvil_type_i16(ctx) : anvil_type_u8(ctx), *wide = is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, field), field};
    anvil_func_t *func = anvil_func_create(module, "extended", anvil_type_func(ctx, wide, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *address = anvil_func_get_param(func, 0);
    anvil_value_t *old = use == SYSTEMZ_LOADED ? anvil_build_atomic_load(ctx, address, ANVIL_ORDER_ACQUIRE, "old")
                                               : anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_ADD, address, anvil_func_get_param(func, 1), ANVIL_ORDER_SEQ_CST, "old");
    anvil_value_t *result = !old ? NULL : is_signed ? anvil_build_sext(ctx, old, wide, "widened") : anvil_build_zext(ctx, old, wide, "widened");
    bool built = result && anvil_build_ret(ctx, result);
    char *assembly = NULL;
    size_t length = 0;
    valid = built && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && count_instructions(assembly, extend, NULL) == count &&
            count_instructions(assembly, again, NULL) == 0;
    if (!valid)
        fprintf(stderr, "SystemZ atomic result extension (cpu %d, %s, use %d) failed: %s\n%s\n", (int)cpu, is_signed ? "signed" : "unsigned", (int)use,
                anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Orders below sequential consistency print no serialization on SystemZ:
 * a relaxed and an acquire load, a release store, the acquire, release and
 * acq_rel fences; a sequentially consistent fence after a call still
 * serializes. */
static bool check_systemz_orders(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    bool valid = ctx && anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV) == ANVIL_OK;
    anvil_module_t *module = valid ? anvil_module_create(ctx, "systemz_orders") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *integer = anvil_type_u32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, integer);
    anvil_func_t *callee = anvil_func_declare(module, "elsewhere", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, "orders", anvil_type_func(ctx, integer, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *address = anvil_func_get_param(func, 0);
    anvil_value_t *relaxed = anvil_build_atomic_load(ctx, address, ANVIL_ORDER_RELAXED, "relaxed");
    anvil_value_t *acquired = anvil_build_atomic_load(ctx, address, ANVIL_ORDER_ACQUIRE, "acquired");
    valid &= anvil_build_atomic_store(ctx, relaxed, address, ANVIL_ORDER_RELEASE) && anvil_build_atomic_fence(ctx, ANVIL_ORDER_ACQUIRE) &&
             anvil_build_atomic_fence(ctx, ANVIL_ORDER_RELEASE) && anvil_build_atomic_fence(ctx, ANVIL_ORDER_ACQ_REL);
    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_build_atomic_store(ctx, acquired, address, ANVIL_ORDER_SEQ_CST) &&
             anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", NULL) &&
             anvil_build_atomic_fence(ctx, ANVIL_ORDER_SEQ_CST) && anvil_build_ret(ctx, anvil_build_add(ctx, relaxed, acquired, "sum")) &&
             anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    valid = valid && count_instructions(assembly, "bcr", "15,0") == 2 && count_instructions(assembly, "l", NULL) == 2;
    if (!valid)
        fprintf(stderr, "SystemZ atomic orders failed: %s\n%s\n", anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool check_systemz_forms(void)
{
    /* z900: CS loops and BCR 15,0, one serialization for the store and the
     * fence after it; no instruction of a later facility. */
    static const systemz_expectation_t z900_words[] = {
        {"cs", NULL, SYSTEMZ_ANY}, {"bcr", "15,0", 1}, {"bcr", "14,0", 0}, {"laa", NULL, 0}, {"laal", NULL, 0}, {"lan", NULL, 0}, {"l", NULL, SYSTEMZ_ANY},
    };
    /* z196: the interlocked forms (LAA where the Linux linkage masks the
     * fixed-point overflow, after LCR for a subtraction) and BCR 14,0; the
     * exchange and the compare still CS. */
    static const systemz_expectation_t z196_words[] = {
        {"laa", NULL, 2}, {"lcr", NULL, 1}, {"lan", NULL, 1}, {"lao", NULL, 1}, {"lax", NULL, 1}, {"cs", NULL, 2}, {"bcr", "14,0", 1}, {"bcr", "15,0", 0},
    };
    static const systemz_expectation_t z196_doublewords[] = {
        {"laag", NULL, 2}, {"lcgr", NULL, 1}, {"lang", NULL, 1}, {"laog", NULL, 1}, {"laxg", NULL, 1}, {"csg", NULL, 2}, {"lg", NULL, SYSTEMZ_ANY},
        {"stg", NULL, 1},
    };
    static const systemz_expectation_t z10_doublewords[] = {
        {"csg", NULL, 7}, {"laag", NULL, 0}, {"lang", NULL, 0}, {"bcr", "15,0", 1},
    };
    /* A field's updates through its word: CS on the word for each, the
     * shifts placing the operand and taking the old value out. */
    static const systemz_expectation_t z10_halfwords[] = {
        {"cs", NULL, 7}, {"lgh", NULL, 1}, {"sth", NULL, 1}, {"sll", NULL, SYSTEMZ_ANY}, {"srl", NULL, SYSTEMZ_ANY}, {"sra", NULL, SYSTEMZ_ANY}, {"lan", NULL, 0},
    };
    /* With the interlocked-access facility 1 a byte's AND, OR and XOR are
     * LAN, LAO and LAX on its word; with facility 2, of a constant nothing
     * reads the result of, NI, OI and XI on the byte itself. */
    static const systemz_expectation_t z196_bytes[] = {
        {"lan", NULL, 1}, {"lao", NULL, 1}, {"lax", NULL, 1}, {"cs", NULL, 4}, {"ni", NULL, 0}, {"oi", NULL, 0}, {"xi", NULL, 0},
    };
    static const systemz_expectation_t zec12_bytes[] = {
        {"ni", "0(%r2),90", 1}, {"oi", "0(%r2),90", 1}, {"xi", "0(%r2),90", 1}, {"lan", NULL, 0}, {"cs", NULL, 4},
    };
    /* The HLASM forms: S/370 has CS and BCR 15,0; S/390 relative branches;
     * z/Architecture under MVS, whose linkage leaves the fixed-point
     * overflow unmasked, LAAL and its subtraction without LCR. */
    static const systemz_expectation_t s370_bytes[] = {
        {"cs", NULL, 7}, {"bcr", "15,0", 1}, {"ic", NULL, SYSTEMZ_ANY}, {"stc", NULL, 1}, {"bl", NULL, SYSTEMZ_ANY}, {"brc", NULL, 0}, {"laa", NULL, 0},
    };
    static const systemz_expectation_t s390_halfwords[] = {
        {"cs", NULL, 7}, {"bcr", "15,0", 1}, {"lh", NULL, SYSTEMZ_ANY}, {"sth", NULL, 1},
    };
    static const systemz_expectation_t mvs_z196_words[] = {
        {"laal", NULL, 2}, {"lcr", NULL, 0}, {"lan", NULL, 1}, {"cs", NULL, 2}, {"bcr", "14,0", 1}, {"laa", NULL, 0},
    };
    static const systemz_expectation_t mvs_z900_doublewords[] = {
        {"csg", NULL, 7}, {"bcr", "15,0", 1}, {"lg", NULL, SYSTEMZ_ANY}, {"stg", NULL, SYSTEMZ_ANY},
    };
#define SYSTEMZ_CHECK(arch, abi, cpu, bits, constant, used, rows) check_systemz(arch, abi, cpu, bits, constant, used, rows, sizeof(rows) / sizeof(rows[0]))
    bool valid = SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900, 32, false, true, z900_words);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, 32, false, true, z196_words);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, 64, false, true, z196_doublewords);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 64, false, true, z10_doublewords);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 16, false, true, z10_halfwords);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, 8, true, false, z196_bytes);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_ZEC12, 8, true, false, zec12_bytes);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, ANVIL_CPU_S370_BASE, 8, false, true, s370_bytes);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, ANVIL_CPU_S370_XA, 32, false, true, z900_words);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, 16, false, true, s390_halfwords);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z196, 32, false, true, mvs_z196_words);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, 64, false, true, mvs_z900_doublewords);
    /* The OS linkage prints the same forms: it allocates the arena's registers and R11. */
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_S370, ANVIL_ABI_MVS_OS, ANVIL_CPU_S370_BASE, 8, false, true, s370_bytes);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_S390, ANVIL_ABI_MVS_OS, ANVIL_CPU_S390_G5, 16, false, true, s390_halfwords);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_MVS_OS, ANVIL_CPU_ZARCH_Z196, 32, false, true, mvs_z196_words);
    valid &= SYSTEMZ_CHECK(ANVIL_ARCH_ZARCH, ANVIL_ABI_MVS_OS, ANVIL_CPU_ZARCH_Z900, 64, false, true, mvs_z900_doublewords);
#undef SYSTEMZ_CHECK
    for (anvil_arch_t architecture = ANVIL_ARCH_S370; architecture <= ANVIL_ARCH_ZARCH; architecture++)
        valid &= check_systemz_pairs(architecture, architecture == ANVIL_ARCH_ZARCH);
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
    bool systemz = check_systemz_forms() && check_systemz_orders() &&
                   check_systemz_extension(true, ANVIL_CPU_ZARCH_Z10, true, SYSTEMZ_WIDENED, "lgfr", 1, "lghr") &&
                   check_systemz_extension(true, ANVIL_CPU_ZARCH_Z10, false, SYSTEMZ_WIDENED, "llgfr", 1, "llgcr") &&
                   check_systemz_extension(true, ANVIL_CPU_ZARCH_Z900, true, SYSTEMZ_WIDENED, "lgfr", 1, "lghr") &&
                   /* HLASM's linkage passes the halfword in storage: its load's LGFR, then the result's. */
                   check_systemz_extension(false, ANVIL_CPU_ZARCH_Z10, true, SYSTEMZ_WIDENED, "LGFR", 2, "LGHR") &&
                   check_systemz_extension(true, ANVIL_CPU_ZARCH_Z10, true, SYSTEMZ_LOADED, "lgh", 1, "lghr") &&
                   check_systemz_extension(true, ANVIL_CPU_ZARCH_Z10, false, SYSTEMZ_LOADED, "llgc", 1, "llgcr");
    return x64 && arm64 && lse && i386 && forms && systemz ? 0 : 1;
}
