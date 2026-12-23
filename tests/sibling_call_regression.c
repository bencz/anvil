/* Sibling calls: a call whose result the function returns becomes a jump
 * after the epilogue where the target's ABI allows it, on every target that
 * makes them; the cases that must keep their frame keep the call. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *jump;           /* a direct sibling call, before the symbol */
    const char *call;           /* a direct call */
    const char *indirect;       /* an indirect sibling call (NULL: none) */
    bool shares_toc;            /* only callees of the module (the TOC) */
    bool x87_results;           /* a floating result left unreturned is popped by the caller */
    const char *pic_jump;       /* position-independent: the jump to an external function (NULL: a call) */
    bool variadic_needs_stack;  /* two int arguments to a variadic callee need stack a one-argument caller lacks */
    anvil_cpu_model_t cpu;      /* ANVIL_CPU_GENERIC: the platform's default */
} target_t;

static const target_t targets[] = {
    {"x86-64", ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "\tjmp ", "\tcall ", "\tjmp *%r11", false, false, "\tjmp ext@PLT\n", false, ANVIL_CPU_GENERIC},
    {"x86-64 darwin", ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, "\tjmp _", "\tcall _", "\tjmp *%r11", false, false, "\tjmp _ext\n", false, ANVIL_CPU_GENERIC},
    {"x86-64 win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "\tjmp ", "\tcall ", "\trex64 jmp *%r11", false, false, "\tjmp ext\n", false, ANVIL_CPU_GENERIC},
    {"i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "\tjmp ", "\tcall ", "\tjmp *%eax", false, true, "\tjmp *ext@GOT(%eax)\n", true, ANVIL_CPU_GENERIC},
    {"i386 x87", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "\tjmp ", "\tcall ", "\tjmp *%eax", false, true, "\tjmp *ext@GOT(%eax)\n", true, ANVIL_CPU_X86_I486},
    {"arm64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", "\tbr x16", false, false, "\tb ext\n", false, ANVIL_CPU_GENERIC},
    {"arm64 darwin", ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "\tb _", "\tbl _", "\tbr x16", false, false, "\tb _ext\n", true, ANVIL_CPU_GENERIC},
    {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", "\tbctr\n", false, false, NULL, false, ANVIL_CPU_GENERIC},
    {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", NULL, true, false, NULL, true, ANVIL_CPU_GENERIC},
    {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", NULL, true, false, NULL, true, ANVIL_CPU_GENERIC},
};

/* The printed function `name`: from its label to the next blank line. */
static char *function_text(const char *assembly, const char *name)
{
    char label[64];
    for (const char *prefix = ""; ; prefix = "_") {
        snprintf(label, sizeof(label), "\n%s%s:\n", prefix, name);
        const char *start = strstr(assembly, label);
        if (start) {
            const char *end = strstr(start + 1, "\n\n");
            size_t length = end ? (size_t)(end - start) : strlen(start);
            char *text = malloc(length + 1);
            if (text) {
                memcpy(text, start, length);
                text[length] = '\0';
            }
            return text;
        }
        if (*prefix)
            return NULL;
    }
}

/* PowerPC 64: the stores through r1 (other than the link register's) go to
 * addresses the function also loads from (its stack arguments' slots, the
 * callee-saved registers' save slots): none into the outgoing area. */
static bool stores_to_incoming(const char *text)
{
    int loaded[32], stores = 0;
    size_t num_loaded = 0;
    int reg, disp;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
        if (sscanf(line, "\tld %%r%d, %d(%%r1)", &reg, &disp) == 2 && num_loaded < 32)
            loaded[num_loaded++] = disp;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (sscanf(line, "\tstd %%r%d, %d(%%r1)", &reg, &disp) != 2 || reg == 0)
            continue;
        bool known = false;
        for (size_t i = 0; i < num_loaded && !known; i++)
            known = loaded[i] == disp;
        if (!known)
            return false;
        stores++;
    }
    return stores >= 2;
}

static bool jumps_to(const char *text, const target_t *target, const char *callee)
{
    char line[64];
    snprintf(line, sizeof(line), "%s%s\n", target->jump, callee);
    return text && strstr(text, line) && !strstr(text, target->call);
}

/* A call stays, direct or indirect (through CTR on PowerPC). */
static bool calls(const char *text, const target_t *target)
{
    return text && (strstr(text, target->call) || strstr(text, "\tcall *") || strstr(text, "\tblr x") || strstr(text, "\tbctrl\n"));
}

static anvil_func_t *define(anvil_module_t *module, const char *name, anvil_type_t *type, anvil_linkage_t linkage)
{
    anvil_func_t *func = anvil_func_create(module, name, type, linkage);
    anvil_set_insert_point(module->ctx, anvil_func_get_entry(func));
    return func;
}

static anvil_value_t *call(anvil_ctx_t *ctx, anvil_value_t *callee, anvil_value_t **args, size_t count)
{
    anvil_value_t *result = NULL;
    return anvil_build_call_checked(ctx, callee, args, count, "call", &result) ? result : NULL;
}

/* A function too large to inline, which also stores its result (a call of
 * it stays when its result is unused). */
static anvil_func_t *define_large(anvil_module_t *module, const char *name, anvil_type_t *type)
{
    anvil_ctx_t *ctx = module->ctx;
    char sink_name[64];
    snprintf(sink_name, sizeof(sink_name), "%s_sink", name);
    anvil_value_t *sink = anvil_module_add_global(module, sink_name, anvil_type_i32(ctx), ANVIL_LINK_EXTERNAL);
    anvil_func_t *func = define(module, name, type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *value = anvil_func_get_param(func, 0);
    for (int i = 0; i < 80; i++)
        value = anvil_build_xor(ctx, anvil_build_mul(ctx, value, anvil_func_get_param(func, 0), "m"), anvil_const_i32(ctx, i), "x");
    anvil_build_store(ctx, value, sink);
    anvil_build_ret(ctx, value);
    return func;
}

/* `name`(c, x): c ? first(x) : second(x), through a merge block that returns
 * the PHI of both results (or returns nothing when `void_result`); without
 * `second`, c ? first(x) : 7, the merge block keeping the other arm. */
static anvil_func_t *define_choice(anvil_module_t *module, const char *name, anvil_value_t *first, anvil_value_t *second, bool void_result)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_func_t *func = define(module, name, anvil_type_func(ctx, void_result ? anvil_type_void(ctx) : i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *then_block = anvil_block_create(func, "then"), *else_block = anvil_block_create(func, "else");
    anvil_block_t *merge = anvil_block_create(func, "merge");
    anvil_value_t *x = anvil_func_get_param(func, 1);
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "c"), then_block, else_block);
    anvil_set_insert_point(ctx, then_block);
    anvil_value_t *from_then = call(ctx, first, &x, 1);
    anvil_build_br(ctx, merge);
    anvil_set_insert_point(ctx, else_block);
    anvil_value_t *from_else = second ? call(ctx, second, &x, 1) : anvil_const_i32(ctx, 7);
    anvil_build_br(ctx, merge);
    anvil_set_insert_point(ctx, merge);
    if (void_result) {
        anvil_build_ret_void(ctx);
        return func;
    }
    anvil_value_t *phi = anvil_build_phi(ctx, i32, "result");
    anvil_phi_add_incoming(phi, from_then, then_block);
    anvil_phi_add_incoming(phi, from_else, else_block);
    anvil_build_ret(ctx, phi);
    return func;
}

/* Functions calling in return position: an external function with the
 * argument changed, one the module defines (too large to inline), nothing
 * returned of a result, a result through a pointer, ten arguments passed
 * on swapped (some on the stack), more stack arguments than arrived, a
 * floating result dropped, a local whose address escapes, a function with
 * tail calls disabled, and calls on both arms of a conditional whose merge
 * block returns. */
static bool check_target(const target_t *target, anvil_opt_level_t level, anvil_reloc_model_t reloc)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    bool ok = ctx && anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK && anvil_ctx_set_opt_level(ctx, level) == ANVIL_OK &&
              anvil_ctx_set_cpu(ctx, target->cpu) == ANVIL_OK;
    if (ok && anvil_ctx_set_reloc_model(ctx, reloc) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return reloc != ANVIL_RELOC_STATIC;
    }
    anvil_module_t *module = ok ? anvil_module_create(ctx, "sibling") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *ten[10];
    for (size_t i = 0; i < 10; i++)
        ten[i] = i32;
    anvil_type_t *unary = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_type_t *pointer_to_unary = anvil_type_ptr(ctx, unary);
    anvil_type_t *ten_ary = anvil_type_func(ctx, i32, ten, 10, false);
    anvil_type_t *one_to_void = anvil_type_func(ctx, anvil_type_void(ctx), &i32, 1, false);
    anvil_type_t *fp_unary = anvil_type_func(ctx, f64, &f64, 1, false);
    anvil_type_t *fp_to_void = anvil_type_func(ctx, anvil_type_void(ctx), &f64, 1, false);
    anvil_type_t *i32_pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *reader = anvil_type_func(ctx, i32, &i32_pointer, 1, false);
    anvil_type_t *indirect_params[] = {pointer_to_unary, i32};
    anvil_type_t *indirect = anvil_type_func(ctx, i32, indirect_params, 2, false);

    anvil_value_t *ext = anvil_func_get_value(anvil_func_declare(module, "ext", unary));
    anvil_value_t *ext10 = anvil_func_get_value(anvil_func_declare(module, "ext10", ten_ary));
    anvil_value_t *extd = anvil_func_get_value(anvil_func_declare(module, "extd", fp_unary));
    anvil_value_t *read = anvil_func_get_value(anvil_func_declare(module, "read", reader));

    anvil_func_t *local = define_large(module, "local", unary);
    anvil_func_t *other = define_large(module, "other", unary);
    define_choice(module, "choose", anvil_func_get_value(local), anvil_func_get_value(other), false);
    define_choice(module, "choose_void", anvil_func_get_value(local), anvil_func_get_value(other), true);
    define_choice(module, "partial", anvil_func_get_value(local), NULL, false);

    anvil_func_t *func = define(module, "pass_on", unary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *arg = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 1), "arg");
    anvil_build_ret(ctx, call(ctx, ext, &arg, 1));

    func = define(module, "to_local", unary, ANVIL_LINK_EXTERNAL);
    arg = anvil_func_get_param(func, 0);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(local), &arg, 1));

    func = define(module, "drop", one_to_void, ANVIL_LINK_EXTERNAL);
    arg = anvil_func_get_param(func, 0);
    call(ctx, ext, &arg, 1);
    anvil_build_ret_void(ctx);

    func = define(module, "through", indirect, ANVIL_LINK_EXTERNAL);
    arg = anvil_func_get_param(func, 1);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_param(func, 0), &arg, 1));

    func = define(module, "swap10", ten_ary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *args[10];
    for (size_t i = 0; i < 10; i++)
        args[i] = anvil_func_get_param(func, 9 - i);
    anvil_build_ret(ctx, call(ctx, ext10, args, 10));

    func = define(module, "widen", unary, ANVIL_LINK_EXTERNAL);
    for (size_t i = 0; i < 10; i++)
        args[i] = anvil_func_get_param(func, 0);
    anvil_build_ret(ctx, call(ctx, ext10, args, 10));

    func = define(module, "drop_fp", fp_to_void, ANVIL_LINK_EXTERNAL);
    arg = anvil_func_get_param(func, 0);
    call(ctx, extd, &arg, 1);
    anvil_build_ret_void(ctx);

    func = define(module, "escapes", unary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *slot = anvil_build_alloca(ctx, i32, "slot");
    anvil_build_store(ctx, anvil_func_get_param(func, 0), slot);
    anvil_build_ret(ctx, call(ctx, read, &slot, 1));

    /* Callees of the module (every target, the TOC ones included): ten
     * arguments swapped in pairs (the last ones among their stack slots),
     * passed on in place but the first, and a variadic callee from a
     * caller with nine arguments and from one with one. */
    anvil_func_t *local10 = define(module, "local10", ten_ary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *weighted = anvil_func_get_param(local10, 0);
    for (size_t i = 1; i < 10; i++)
        weighted = anvil_build_add(ctx, anvil_build_mul(ctx, weighted, anvil_const_i32(ctx, 31), "w"), anvil_func_get_param(local10, i), "s");
    for (int i = 0; i < 40; i++)
        weighted = anvil_build_xor(ctx, anvil_build_mul(ctx, weighted, weighted, "m"), anvil_const_i32(ctx, i), "x");
    anvil_build_ret(ctx, weighted);
    func = define(module, "swap_local10", ten_ary, ANVIL_LINK_EXTERNAL);
    for (size_t i = 0; i < 10; i++)
        args[i] = anvil_func_get_param(func, i < 6 ? i : i ^ 1);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(local10), args, 10));
    func = define(module, "same_local10", ten_ary, ANVIL_LINK_EXTERNAL);
    for (size_t i = 0; i < 10; i++)
        args[i] = anvil_func_get_param(func, i);
    args[0] = anvil_build_add(ctx, args[0], anvil_const_i32(ctx, 1), "first");
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(local10), args, 10));
    anvil_type_t *variadic = anvil_type_func(ctx, i32, &i32, 1, true);
    anvil_func_t *vsum = define_large(module, "vsum", variadic);
    func = define(module, "nine_to_variadic", anvil_type_func(ctx, i32, ten, 9, false), ANVIL_LINK_EXTERNAL);
    args[0] = anvil_func_get_param(func, 0);
    args[1] = anvil_func_get_param(func, 8);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(vsum), args, 2));
    func = define(module, "one_to_variadic", unary, ANVIL_LINK_EXTERNAL);
    args[0] = args[1] = anvil_func_get_param(func, 0);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(vsum), args, 2));

    func = define(module, "kept", unary, ANVIL_LINK_EXTERNAL);
    anvil_func_set_tail_calls(func, false);
    arg = anvil_func_get_param(func, 0);
    anvil_build_ret(ctx, call(ctx, ext, &arg, 1));

    char *assembly = NULL;
    size_t length = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *names[] = {"pass_on", "to_local", "drop", "through", "swap10", "widen", "drop_fp", "escapes", "kept", "choose", "choose_void",
                           "swap_local10", "nine_to_variadic", "same_local10", "one_to_variadic", "partial"};
    char *text[sizeof(names) / sizeof(names[0])];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        text[i] = ok ? function_text(assembly, names[i]) : NULL;
        ok &= text[i] != NULL;
    }
    if (ok && level == ANVIL_OPT_NONE) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
            ok &= calls(text[i], target);
    } else if (ok && reloc != ANVIL_RELOC_STATIC) {
        /* Preemptible functions: through the PLT or GOT, never on a TOC ABI. */
        ok &= target->pic_jump ? strstr(text[0], target->pic_jump) != NULL : calls(text[0], target);
        ok &= !target->shares_toc || calls(text[1], target);
    } else if (ok) {
        bool external = !target->shares_toc;
        ok &= external ? jumps_to(text[0], target, "ext") : calls(text[0], target);
        ok &= jumps_to(text[1], target, "local");
        ok &= external ? jumps_to(text[2], target, "ext") : calls(text[2], target);
        ok &= target->indirect ? strstr(text[3], target->indirect) && !calls(text[3], target) : calls(text[3], target);
        ok &= external ? jumps_to(text[4], target, "ext10") : calls(text[4], target);
        ok &= calls(text[5], target);
        ok &= !target->x87_results && external ? jumps_to(text[6], target, "extd") : calls(text[6], target);
        ok &= calls(text[7], target) && calls(text[8], target);
        for (size_t i = 9; i < 11; i++)
            ok &= jumps_to(text[i], target, "local") && jumps_to(text[i], target, "other");
        ok &= jumps_to(text[11], target, "local10");
        ok &= jumps_to(text[12], target, "vsum");
        ok &= jumps_to(text[13], target, "local10");
        ok &= target->variadic_needs_stack ? calls(text[14], target) : jumps_to(text[14], target, "vsum");
        ok &= !target->shares_toc || stores_to_incoming(text[11]);
        ok &= jumps_to(text[15], target, "local");
    }
    if (!ok)
        fprintf(stderr, "sibling calls on %s at level %d, model %d: %s\n%s\n", target->name, (int)level, (int)reloc, anvil_ctx_get_error(ctx),
                assembly ? assembly : "");
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        free(text[i]);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Codegen preparation on c ? local(x) : 7: the calling arm returns local's
 * result itself, the merge block keeps the other arm and one PHI entry.
 * Every allocation failure leaves verifiable IR. */
static bool check_partial_merge(const target_t *target)
{
    bool ok = true, completed = false;
    for (size_t allowance = 0; ok && !completed; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
        bool built = ctx && anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK &&
                     anvil_ctx_set_cpu(ctx, target->cpu) == ANVIL_OK;
        anvil_module_t *module = built ? anvil_module_create(ctx, "partial") : NULL;
        if (!module) {
            anvil_ctx_destroy(ctx);
            return false;
        }
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_func_t *local = define_large(module, "local", anvil_type_func(ctx, i32, &i32, 1, false));
        anvil_func_t *func = define_choice(module, "partial", anvil_func_get_value(local), NULL, false);
        anvil_block_t *then_block = func->entry->next, *merge = then_block->next->next;
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_opt_prepare_codegen(module);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        ok = anvil_module_verify(module, error, sizeof(error));
        if (ok && completed) {
            anvil_instr_t *phi = merge->first;
            ok = then_block->last->op == ANVIL_OP_RET && then_block->last->num_operands == 1 && then_block->last->operands[0] &&
                 then_block->last->operands[0]->kind == ANVIL_VAL_INSTR && then_block->last->operands[0]->data.instr->op == ANVIL_OP_CALL &&
                 func->entry->next == then_block && then_block->next->next == merge && phi && phi->op == ANVIL_OP_PHI && phi->num_phi_incoming == 1;
        }
        if (!ok)
            fprintf(stderr, "partial merge on %s after %zu allocations: %s\n", target->name, allowance, error);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return ok;
}

/* A sibling call is followed by the function's return, and has no result. */
static bool check_verifier(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("verify");
    bool ok = mir && anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) && anvil_mir_set_instr_tail(mir, 0) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    char error[256] = "";
    ok &= anvil_mir_verify(mir, error, sizeof(error));
    if (!ok)
        fprintf(stderr, "%s\n", error);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false);
    ok &= value != ANVIL_MIR_NO_VREG && anvil_mir_add_call(mir, value, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) && !anvil_mir_set_instr_tail(mir, 2);
    ok &= anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) && anvil_mir_set_instr_tail(mir, 3) &&
          anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 0) && !anvil_mir_verify(mir, error, sizeof(error));
    anvil_mir_func_destroy(mir);
    /* A stack argument stored for a sibling call belongs to one. */
    for (int tail_call = 0; tail_call < 2; tail_call++) {
        mir = anvil_mir_func_create("verify_stack_arg");
        anvil_mir_vreg_t arg = mir ? anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false) : ANVIL_MIR_NO_VREG;
        ok &= arg != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, arg, 1) &&
              anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &arg, 1, 0) && anvil_mir_set_instr_tail(mir, 1) &&
              anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
              (!tail_call || anvil_mir_set_instr_tail(mir, 2)) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) &&
              anvil_mir_verify(mir, error, sizeof(error)) == (tail_call != 0);
        anvil_mir_func_destroy(mir);
    }
    if (!ok)
        fprintf(stderr, "sibling call verifier rule failed\n");
    return ok;
}

/* Disabling tail calls keeps a self-recursive call (no loop), and keeps the
 * function out of callers that make them. */
static bool check_opt_out(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "opt_out");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *unary = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_value_t *ext = anvil_func_get_value(anvil_func_declare(module, "ext", unary));
    anvil_func_t *down = define(module, "down", unary, ANVIL_LINK_EXTERNAL);
    anvil_func_set_tail_calls(down, false);
    anvil_block_t *recurse = anvil_block_create(down, "recurse"), *done = anvil_block_create(down, "done");
    anvil_value_t *n = anvil_func_get_param(down, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 0), "zero"), done, recurse);
    anvil_set_insert_point(ctx, recurse);
    anvil_value_t *less = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "less");
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(down), &less, 1));
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, call(ctx, ext, &n, 1));
    anvil_func_t *outer = define(module, "outer", unary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *arg = anvil_func_get_param(outer, 0);
    anvil_value_t *inner = call(ctx, anvil_func_get_value(down), &arg, 1);
    anvil_build_ret(ctx, anvil_build_add(ctx, inner, arg, "sum"));

    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_AGGRESSIVE);
    bool ok = anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR;
    size_t self_calls = 0, outer_calls = 0;
    for (anvil_block_t *block = down->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            self_calls += instr->op == ANVIL_OP_CALL && instr->operands[0] == anvil_func_get_value(down);
    for (anvil_block_t *block = outer->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            outer_calls += instr->op == ANVIL_OP_CALL && instr->operands[0] == anvil_func_get_value(down);
    ok &= self_calls == 1 && outer_calls == 1;
    if (!ok)
        fprintf(stderr, "tail-call opt-out failed: %zu self calls, %zu outer calls\n", self_calls, outer_calls);
    anvil_pass_manager_destroy(manager);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* i386 conventions where the callee drops its stack arguments: a jump only
 * when it drops what the caller's own return would (stdcall to stdcall
 * with as many argument bytes, cdecl to fastcall with register arguments),
 * never cdecl to stdcall. */
static bool check_callee_pop(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    bool ok = ctx && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK;
    anvil_module_t *module = ok ? anvil_module_create(ctx, "callee_pop") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *cdecl = anvil_type_func_cc(ctx, i32, &i32, 1, false, ANVIL_CC_CDECL);
    anvil_type_t *stdcall = anvil_type_func_cc(ctx, i32, &i32, 1, false, ANVIL_CC_STDCALL);
    anvil_type_t *fastcall = anvil_type_func_cc(ctx, i32, &i32, 1, false, ANVIL_CC_FASTCALL);
    anvil_value_t *popping = anvil_func_get_value(anvil_func_declare(module, "popping", stdcall));
    anvil_value_t *registers = anvil_func_get_value(anvil_func_declare(module, "registers", fastcall));
    const struct {
        const char *name;
        anvil_type_t *type;
        anvil_value_t *callee;
        const char *jump;
    } cases[] = {
        {"cdecl_to_stdcall", cdecl, popping, NULL},
        {"stdcall_to_stdcall", stdcall, popping, "\tjmp popping\n"},
        {"cdecl_to_fastcall", cdecl, registers, "\tjmp registers\n"},
    };
    size_t count = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < count; i++) {
        anvil_func_t *func = define(module, cases[i].name, cases[i].type, ANVIL_LINK_EXTERNAL);
        anvil_value_t *arg = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 1), "arg");
        anvil_build_ret(ctx, call(ctx, cases[i].callee, &arg, 1));
    }
    char *assembly = NULL;
    size_t length = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (size_t i = 0; ok && i < count; i++) {
        char *text = function_text(assembly, cases[i].name);
        ok = text && (cases[i].jump ? strstr(text, cases[i].jump) && !strstr(text, "\tcall ") : strstr(text, "\tcall ") != NULL);
        free(text);
    }
    if (!ok)
        fprintf(stderr, "i386 callee-popped sibling calls: %s\n%s\n", anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* i386 position-independent code finds the GOT with a call and a pop,
 * which move ESP: where the CFA is ESP-based (no frame pointer, or after
 * the epilogue of a sibling call through the GOT) the unwind information
 * follows both. */
static bool check_i386_pic_cfi(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    bool ok = ctx && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK && anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) == ANVIL_OK;
    anvil_module_t *module = ok ? anvil_module_create(ctx, "pic_cfi") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *unary = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_value_t *global = anvil_module_add_global(module, "shared", i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *ext = anvil_func_get_value(anvil_func_declare(module, "ext", unary));
    anvil_func_t *func = define(module, "address", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, global, "value"));
    func = define(module, "pass_on", unary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *arg = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 1), "arg");
    anvil_build_ret(ctx, call(ctx, ext, &arg, 1));
    char *assembly = NULL;
    size_t length = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (size_t i = 0; ok && i < 2; i++) {
        char *text = function_text(assembly, i ? "pass_on" : "address");
        const char *pop = text ? strstr(text, "\tpopl %") : NULL;
        ok = pop && strstr(text, "\t.cfi_adjust_cfa_offset 4\n\tpopl %") && strstr(pop, "\t.cfi_adjust_cfa_offset -4\n");
        free(text);
    }
    if (!ok)
        fprintf(stderr, "i386 PIC unwind information: %s\n%s\n", anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* The SystemZ family keeps every call under the MVS linkage (its ABI
 * descriptor's sibling_calls): a BALR at least per call in return
 * position. */
static bool check_systemz(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    bool ok = ctx && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK;
    anvil_module_t *module = ok ? anvil_module_create(ctx, "keepcall") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *unary = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_value_t *ext = anvil_func_get_value(anvil_func_declare(module, "ext", unary));
    anvil_func_t *local = define_large(module, "local", unary);
    anvil_func_t *func = define(module, "pass_on", unary, ANVIL_LINK_EXTERNAL);
    anvil_value_t *arg = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 1), "arg");
    anvil_build_ret(ctx, call(ctx, ext, &arg, 1));
    func = define(module, "to_local", unary, ANVIL_LINK_EXTERNAL);
    arg = anvil_func_get_param(func, 0);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(local), &arg, 1));
    char *assembly = NULL;
    size_t length = 0, calls_kept = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (const char *at = assembly; ok && (at = strstr(at, "BALR  R14,R15")) != NULL; at++)
        calls_kept++;
    ok &= calls_kept >= 2 && anvil_func_frame_reusable(func) && !anvil_func_makes_sibling_calls(func);
    if (!ok)
        fprintf(stderr, "SystemZ calls kept: %zu\n%s\n", calls_kept, assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

int main(void)
{
    bool ok = check_verifier() && check_opt_out() && check_callee_pop() && check_i386_pic_cfi();
    const anvil_arch_t mainframes[] = {ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH};
    for (size_t i = 0; i < sizeof(mainframes) / sizeof(mainframes[0]); i++)
        ok &= check_systemz(mainframes[i]);
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
        ok &= check_partial_merge(&targets[i]);
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
        ok &= check_target(&targets[i], ANVIL_OPT_STANDARD, ANVIL_RELOC_STATIC) && check_target(&targets[i], ANVIL_OPT_BASIC, ANVIL_RELOC_STATIC) &&
              check_target(&targets[i], ANVIL_OPT_NONE, ANVIL_RELOC_STATIC) && check_target(&targets[i], ANVIL_OPT_STANDARD, ANVIL_RELOC_PIC);
    if (!ok)
        return 1;
    printf("sibling call regression: passed\n");
    return 0;
}
