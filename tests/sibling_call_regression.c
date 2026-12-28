/* Sibling calls: a call whose result the function returns becomes a jump
 * after the epilogue where the target's ABI allows it, on every target that
 * makes them; the cases that must keep their frame keep the call. */
#include <anvil/anvil_arm64_mir.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_m68k_mir.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_mainframe_mir.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_ppc_mir.h>
#include <anvil/anvil_x86_64_mir.h>
#include <anvil/anvil_x86_mir.h>
#include <stdint.h>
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
    bool kept_argument;         /* the fifth integer argument travels in a register the epilogue restores (s390x R6): ten keep their call */
} target_t;

static const target_t targets[] = {
    {"x86-64", ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "\tjmp ", "\tcall ", "\tjmp *%r11", false, false, "\tjmp ext@PLT\n", false, ANVIL_CPU_GENERIC, false},
    {"x86-64 darwin", ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, "\tjmp _", "\tcall _", "\tjmp *%r11", false, false, "\tjmp _ext\n", false, ANVIL_CPU_GENERIC, false},
    {"x86-64 win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "\tjmp ", "\tcall ", "\trex64 jmp *%r11", false, false, "\tjmp ext\n", false, ANVIL_CPU_GENERIC, false},
    {"i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "\tjmp ", "\tcall ", "\tjmp *%eax", false, true, "\tjmp *ext@GOT(%eax)\n", true, ANVIL_CPU_GENERIC, false},
    {"i386 x87", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "\tjmp ", "\tcall ", "\tjmp *%eax", false, true, "\tjmp *ext@GOT(%eax)\n", true, ANVIL_CPU_X86_I486, false},
    {"arm64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", "\tbr x16", false, false, "\tb ext\n", false, ANVIL_CPU_GENERIC, false},
    {"arm64 darwin", ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "\tb _", "\tbl _", "\tbr x16", false, false, "\tb _ext\n", true, ANVIL_CPU_GENERIC, false},
    {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", "\tbctr\n", false, false, NULL, false, ANVIL_CPU_GENERIC, false},
    {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", NULL, true, false, NULL, true, ANVIL_CPU_GENERIC, false},
    {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "\tb ", "\tbl ", NULL, true, false, NULL, true, ANVIL_CPU_GENERIC, false},
    {"s390x", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, "\tjg\t", "\tbrasl\t%r14,", "\tbr\t%r1\n", false, false, NULL, false, ANVIL_CPU_GENERIC, true},
    {"m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, "\tjmp ", "\tjsr ", "\tjmp (%a1)", false, false, NULL, true, ANVIL_CPU_GENERIC, false},
};

/* The printed function `name`: from its label to the next blank line or
 * size directive, the last line's newline included. */
static char *function_text(const char *assembly, const char *name)
{
    char label[64];
    for (const char *prefix = ""; ; prefix = "_") {
        snprintf(label, sizeof(label), "\n%s%s:\n", prefix, name);
        const char *start = strstr(assembly, label);
        if (start) {
            const char *end = strstr(start + 1, "\n\n"), *size = strstr(start + 1, "\n\t.size ");
            if (size && (!end || size < end))
                end = size + 1;
            size_t length = end ? (size_t)(end - start) + 1 : strlen(start);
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
    return text && (strstr(text, target->call) || strstr(text, "\tcall *") || strstr(text, "\tblr x") || strstr(text, "\tbctrl\n") ||
                    strstr(text, "\tbasr\t%r14,"));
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
 * floating result dropped, a local whose address escapes, a function that
 * restores the stack pointer, a function with tail calls disabled, and calls
 * on both arms of a conditional whose merge block returns. */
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

    /* A stack restore moves the stack pointer the frame is released from:
     * the call stays. */
    func = define(module, "restores", unary, ANVIL_LINK_EXTERNAL);
    ok &= anvil_build_stack_restore(ctx, anvil_build_stack_save(ctx, "extent"));
    arg = anvil_func_get_param(func, 0);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(local), &arg, 1));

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
    ok = ok && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *names[] = {"pass_on", "to_local", "drop", "through", "swap10", "widen", "drop_fp", "escapes", "kept", "choose", "choose_void",
                           "swap_local10", "nine_to_variadic", "same_local10", "one_to_variadic", "partial", "restores"};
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
        ok &= external && !target->kept_argument ? jumps_to(text[4], target, "ext10") : calls(text[4], target);
        ok &= calls(text[5], target);
        ok &= !target->x87_results && external ? jumps_to(text[6], target, "extd") : calls(text[6], target);
        ok &= calls(text[7], target) && calls(text[8], target) && calls(text[16], target);
        for (size_t i = 9; i < 11; i++)
            ok &= jumps_to(text[i], target, "local") && jumps_to(text[i], target, "other");
        ok &= target->kept_argument ? calls(text[11], target) : jumps_to(text[11], target, "local10");
        ok &= jumps_to(text[12], target, "vsum");
        ok &= target->kept_argument ? calls(text[13], target) : jumps_to(text[13], target, "local10");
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

/* The loads and stores of stack slots in `text`, the frame's own setup
 * and teardown aside (Win64's frame pointer, ARM64's frame record,
 * PowerPC's back chain and link register through r0). */
static size_t stack_accesses(const char *text, anvil_arch_t arch)
{
    static const char *const frame[] = {"\tlea", "\tstp x29,", "\tldp x29,", "\tstwu ", "\tstdu ", "\tstw %r0,", "\tstd %r0,", "\tlwz %r0,", "\tld %r0,"};
    size_t count = 0;
    const char *slot = arch == ANVIL_ARCH_ARM64 ? "[" : arch == ANVIL_ARCH_X86 || arch == ANVIL_ARCH_X86_64 ? "(%" : arch == ANVIL_ARCH_M68K ? "(%sp)" : "(%r1)";
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        const char *at = strstr(line, slot);
        bool counted = at && (!end || at < end);
        for (size_t f = 0; counted && f < sizeof(frame) / sizeof(frame[0]); f++)
            counted = strncmp(line, frame[f], strlen(frame[f])) != 0;
        count += counted;
    }
    return count;
}

/* Ten int parameters, the last ones on the stack everywhere: `same` passes
 * all of them on to a sibling call in their own slots, which hold them
 * already (no load, no store: the jump alone; PowerPC64's ABI has the
 * caller extend an int through its doubleword, so not even that is
 * redone), `swap` exchanges the last two (two loads and two stores, still
 * a jump), and `unused` returns its first: nothing loads the others. */
static bool check_in_place(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    bool ok = ctx && anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK;
    anvil_module_t *module = ok ? anvil_module_create(ctx, "in_place") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    enum { PARAMS = 10 };
    anvil_type_t *i32 = anvil_type_i32(ctx), *types[PARAMS];
    for (size_t i = 0; i < PARAMS; i++)
        types[i] = i32;
    anvil_type_t *type = anvil_type_func(ctx, i32, types, PARAMS, false);
    anvil_func_t *callee = define(module, "callee", type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *sum = anvil_func_get_param(callee, 0);
    for (int round = 0; round < 40; round++)
        sum = anvil_build_xor(ctx, anvil_build_mul(ctx, sum, anvil_func_get_param(callee, (size_t)round % PARAMS), "m"), anvil_const_i32(ctx, round), "x");
    anvil_build_ret(ctx, sum);
    for (int shape = 0; shape < 3; shape++) {
        static const char *const names[] = {"same", "swap", "unused"};
        anvil_func_t *func = define(module, names[shape], type, ANVIL_LINK_EXTERNAL);
        anvil_value_t *args[PARAMS];
        for (size_t i = 0; i < PARAMS; i++)
            args[i] = anvil_func_get_param(func, shape == 1 && i >= PARAMS - 2 ? (PARAMS - 1) * 2 - 1 - i : i);
        anvil_build_ret(ctx, shape == 2 ? args[0] : call(ctx, anvil_func_get_value(callee), args, PARAMS));
    }
    char *assembly = NULL;
    size_t length = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    char *same = ok ? function_text(assembly, "same") : NULL, *swap = ok ? function_text(assembly, "swap") : NULL;
    char *unused = ok ? function_text(assembly, "unused") : NULL;
    ok = ok && jumps_to(same, target, "callee") && !stack_accesses(same, target->arch) && !strstr(same, "extsw") && jumps_to(swap, target, "callee") &&
         stack_accesses(swap, target->arch) == 4 && unused && stack_accesses(unused, target->arch) <= 1;
    if (!ok)
        fprintf(stderr, "in-place arguments on %s: %s\n%s\n", target->name, anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(same);
    free(swap);
    free(unused);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Stack arguments far into the incoming area: 4300 64-bit parameters, of
 * which a sibling call swaps a pair at about 4 KiB (past ARM64's 4095-byte
 * displacement) and the last pair, past 32 KiB (PowerPC's 16-bit
 * displacement).  Every target still jumps; ARM64 reaches both pairs
 * through x16 from x29, PowerPC the far pair indexed by r0. */
static bool check_far_stack_args(const target_t *target)
{
    enum { PARAMS = 4300, NEAR = 520 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    bool ok = ctx && anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK;
    anvil_module_t *module = ok ? anvil_module_create(ctx, "far") : NULL;
    anvil_type_t **types = malloc(PARAMS * sizeof(*types));
    anvil_value_t **args = malloc(PARAMS * sizeof(*args));
    if (!module || !types || !args) {
        free(types);
        free(args);
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *i64 = anvil_type_i64(ctx);
    for (size_t i = 0; i < PARAMS; i++)
        types[i] = i64;
    anvil_type_t *type = anvil_type_func(ctx, i64, types, PARAMS, false);
    anvil_func_t *callee = define(module, "callee", type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *value = anvil_func_get_param(callee, 0);
    for (int i = 0; i < 80; i++)
        value = anvil_build_xor(ctx, anvil_build_mul(ctx, value, anvil_func_get_param(callee, (size_t)(PARAMS - 1 - i)), "m"), anvil_const_i64(ctx, i), "x");
    anvil_build_ret(ctx, value);
    anvil_func_t *func = define(module, "far", type, ANVIL_LINK_EXTERNAL);
    for (size_t i = 0; i < PARAMS; i++)
        args[i] = anvil_func_get_param(func, i);
    size_t swapped[] = {NEAR, PARAMS - 2};
    for (size_t pair = 0; pair < 2; pair++) {
        anvil_value_t *first = args[swapped[pair]];
        args[swapped[pair]] = args[swapped[pair] + 1];
        args[swapped[pair] + 1] = first;
    }
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(callee), args, PARAMS));
    char *assembly = NULL;
    size_t length = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    char *text = ok ? function_text(assembly, "far") : NULL;
    const char *far_store = target->arch == ANVIL_ARCH_ARM64 ? "\tadd x16, x29, x16\n\tstr x" : target->arch == ANVIL_ARCH_PPC32 ? "\tstwx %r"
                            : target->arch == ANVIL_ARCH_PPC64 || target->arch == ANVIL_ARCH_PPC64LE ? "\tstdx %r"
                            : target->arch == ANVIL_ARCH_M68K ? ",(%a0)\n" : NULL;
    size_t far_stores = 0;
    for (const char *at = text; far_store && at && (at = strstr(at, far_store)) != NULL; at++)
        far_stores++;
    /* ARM64: all four stores through x16; PowerPC: the far pair, two
     * words each on PPC32 and m68k, whose stores go through a0, the address
     * built past d16(An)'s reach (`move.l %fp,%a0`, `add.l #d,%a0`). */
    size_t expected = target->arch == ANVIL_ARCH_ARM64 || target->arch == ANVIL_ARCH_PPC32 || target->arch == ANVIL_ARCH_M68K ? 4 : 2;
    ok = ok && jumps_to(text, target, "callee") && (!far_store || far_stores == expected);
    if (!ok)
        fprintf(stderr, "far stack arguments on %s: %zu far stores\n%s\n", target->name, far_stores, text ? text : anvil_ctx_get_error(ctx));
    free(text);
    free(assembly);
    free(types);
    free(args);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* PowerPC's ABIs have the caller extend a narrow integer argument through
 * its stack word by its type: a function whose narrow or unsigned stack
 * parameters (after eight int ones in registers) go on in place to a
 * sibling call only jumps, and one returning such a parameter loads its
 * word and extends nothing (the word read is the result's extension). */
static bool check_ppc_narrow_stack_params(const target_t *target)
{
    enum { IN_REGISTERS = 8, ON_STACK = 4, PARAMS = IN_REGISTERS + ON_STACK };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    bool ok = ctx && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK;
    anvil_module_t *module = ok ? anvil_module_create(ctx, "narrow_stack") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_type_t *types[PARAMS];
    for (size_t i = 0; i < IN_REGISTERS; i++)
        types[i] = anvil_type_i32(ctx);
    anvil_type_t *narrow[ON_STACK] = {anvil_type_i8(ctx), anvil_type_i16(ctx), anvil_type_u32(ctx), anvil_type_u8(ctx)};
    for (size_t i = 0; i < ON_STACK; i++)
        types[IN_REGISTERS + i] = narrow[i];
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, types, PARAMS, false);
    anvil_func_t *callee = define(module, "callee", type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *sum = anvil_func_get_param(callee, 0);
    for (int round = 0; round < 40; round++)
        sum = anvil_build_xor(ctx, anvil_build_mul(ctx, sum, anvil_func_get_param(callee, (size_t)round % IN_REGISTERS), "m"), anvil_const_i32(ctx, round), "x");
    anvil_build_ret(ctx, sum);
    anvil_func_t *pass = define(module, "pass", type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *args[PARAMS];
    for (size_t i = 0; i < PARAMS; i++)
        args[i] = anvil_func_get_param(pass, i);
    anvil_build_ret(ctx, call(ctx, anvil_func_get_value(callee), args, PARAMS));
    static const char *const names[ON_STACK] = {"ret_i8", "ret_i16", "ret_u32", "ret_u8"};
    for (size_t i = 0; i < ON_STACK; i++) {
        anvil_func_t *func = define(module, names[i], anvil_type_func(ctx, narrow[i], types, PARAMS, false), ANVIL_LINK_EXTERNAL);
        anvil_build_ret(ctx, anvil_func_get_param(func, IN_REGISTERS + i));
    }
    char *assembly = NULL;
    size_t length = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    static const char *const extensions[] = {"\texts", "\tclrl", "\trlwinm", "\tandi"};
    for (size_t f = 0; ok && f <= ON_STACK; f++) {
        char *text = function_text(assembly, f == ON_STACK ? "pass" : names[f]);
        ok = text && (f == ON_STACK ? jumps_to(text, target, "callee") && !stack_accesses(text, target->arch) : stack_accesses(text, target->arch) == 1);
        for (size_t e = 0; ok && e < sizeof(extensions) / sizeof(extensions[0]); e++)
            ok = !strstr(text, extensions[e]);
        if (!ok)
            fprintf(stderr, "narrow stack parameters on %s:\n%s\n", target->name, text ? text : assembly);
        free(text);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

enum { MIR_PRINTERS = 6 };

/* The printers past MIR_PRINTERS, for the frame sums: m68k, then the
 * SystemZ forms in anvil_mainframe_variant_t's order (S/370 to Linux
 * s390x). */
enum { M68K_PRINTER = MIR_PRINTERS, SYSTEMZ_PRINTER, FRAME_PRINTERS = SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX + 1 };

/* MachineIR printer `printer` (x86-64, i386, ARM64, PPC32, PPC64, PPC64LE,
 * then the frame sums' printers) allocates and prints `mir`. */
static bool print_mir(anvil_mir_func_t *mir, int printer)
{
    char *text = NULL;
    size_t length = 0;
    bool printed;
    if (printer >= SYSTEMZ_PRINTER) {
        anvil_mainframe_variant_t variant = (anvil_mainframe_variant_t)(printer - SYSTEMZ_PRINTER);
        printed = anvil_mainframe_regalloc_mir(mir, variant) && anvil_mainframe_emit_mir(mir, variant, &text, &length);
    } else if (printer == M68K_PRINTER)
        printed = anvil_m68k_regalloc_mir(mir) && anvil_m68k_emit_mir(mir, NULL, &text, &length);
    else if (printer == 0)
        printed = anvil_x86_64_regalloc_mir(mir) && anvil_x86_64_emit_mir(mir, &text, &length);
    else if (printer == 1)
        printed = anvil_x86_regalloc_mir(mir) && anvil_x86_emit_mir(mir, &text, &length);
    else if (printer == 2)
        printed = anvil_arm64_regalloc_mir(mir) && anvil_arm64_emit_mir(mir, &text, &length);
    else {
        anvil_ppc_variant_t variant = printer == 3 ? ANVIL_PPC_VARIANT_PPC32 : printer == 4 ? ANVIL_PPC_VARIANT_PPC64 : ANVIL_PPC_VARIANT_PPC64LE;
        printed = anvil_ppc_regalloc_mir(mir, variant) && anvil_ppc_emit_mir(mir, variant, &text, &length);
    }
    free(text);
    return printed;
}

/* A stack argument's offset that, added to the frame's base for its area,
 * would pass INT32_MAX (an incoming argument read, a sibling call's
 * argument and an ordinary call's): every printer refuses the function
 * (anvil_mir_isel_stack_offset), where the same function at a small offset
 * prints.  The far offset is 8-aligned, so the allocator's legality check
 * (an aligned offset) passes it on to the printer, and passes INT32_MAX
 * with the base alone even where the frame's bias would take bytes off
 * (i386 without a frame: ESP at the return address); every incoming area
 * starts past a return address or a frame record, and PowerPC's outgoing
 * one past the linkage area, while the outgoing areas of x86-64 SysV,
 * i386, ARM64 and m68k start at the stack pointer and cannot pass
 * INT32_MAX.  m68k's slots are 4 bytes past its 4-byte return address, so
 * its far offset is INT32_MAX - 3.  Linux s390x's areas start past the
 * 160-byte save area.  The MVS linkage reads an incoming argument from
 * its parameter-list entry, which at any offset within int prints
 * (indexed past the displacement, test_mainframe_far_parameter_entry),
 * and numbers its outgoing entries from 0, so a far one is malformed. */
static bool check_offset_overflow(void)
{
    bool ok = true;
    for (int printer = 0; printer < FRAME_PRINTERS; printer++) {
        bool mvs = printer >= SYSTEMZ_PRINTER && printer < SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
        for (int shape = 0; shape < 3; shape++) {
            for (int far = 0; far < 2; far++) {
                if (far && shape == 2 && (printer <= 2 || printer == M68K_PRINTER))
                    continue;
                int64_t offset = !far ? (mvs ? 0 : 8) : printer == M68K_PRINTER ? (int64_t)INT32_MAX - 3 : (int64_t)INT32_MAX - 7;
                anvil_mir_func_t *mir = anvil_mir_func_create("far_offset");
                anvil_mir_vreg_t value = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
                bool built = value != ANVIL_MIR_NO_VREG;
                if (shape == 0) {
                    built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, offset) &&
                            anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &value, 1) &&
                            anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
                } else {
                    bool tail = shape == 1;
                    size_t argument = mir ? anvil_mir_num_instrs(mir) + 1 : 0;
                    built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 1) &&
                            anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &value, 1, offset) &&
                            (!tail || anvil_mir_set_instr_tail(mir, argument)) &&
                            anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", mvs ? ANVIL_CC_MVS : printer == 1 ? ANVIL_CC_CDECL : ANVIL_CC_SYSV, false, 0) &&
                            (!tail || anvil_mir_set_instr_tail(mir, argument + 1)) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
                }
                bool printed = built && print_mir(mir, printer);
                bool prints = !far || (mvs && shape == 0);
                if (!built || printed != prints) {
                    fprintf(stderr, "printer %d, shape %d: a stack argument at %lld %s\n", printer, shape, (long long)offset,
                            built ? (printed ? "printed" : "was refused") : "was not built");
                    ok = false;
                }
                anvil_mir_func_destroy(mir);
            }
        }
    }
    return ok;
}

enum { INCOMING_OFFSET = 64 };

/* Whether printer `printer` prints a frame just under INT32_MAX bytes that
 * reads an incoming argument INCOMING_OFFSET bytes into its area, past the
 * frame: x86-64, ARM64 and m68k address it from the frame pointer, i386
 * from the stack pointer within int, PowerPC from r1 with an offset of the
 * address's width, and the MVS forms through the parameter list; Linux
 * s390x addresses it from the stack pointer past its 160-byte save area,
 * past int (elf_prepare_frame refuses). */
static bool incoming_past_frame_prints(int printer)
{
    return printer != SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
}

/* The frame sums' function: an object of `object` bytes whose address,
 * two values and an incoming argument's image in a floating register
 * (read `incoming` bytes, or the entry of that index under MVS, into the
 * incoming area) live across a call with one stack argument at `offset`. */
static anvil_mir_func_t *frame_sums_function(int printer, size_t object, int64_t offset, int64_t incoming_at)
{
    bool mvs = printer >= SYSTEMZ_PRINTER && printer < SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
    bool wide = printer == 0 || printer == 2 || printer == 4 || printer == 5 || printer == SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH ||
                printer == SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
    anvil_mir_func_t *mir = anvil_mir_func_create("far_frame");
    anvil_mir_vreg_t first = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t second = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t address = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, wide ? 64 : 32) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t incoming = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t image = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 32) : ANVIL_MIR_NO_VREG;
    int frame_slot = mir ? anvil_mir_add_frame_slot(mir, object, 4) : -1;
    anvil_mir_vreg_t kept[] = {first, second, address, image};
    bool built = first != ANVIL_MIR_NO_VREG && second != ANVIL_MIR_NO_VREG && address != ANVIL_MIR_NO_VREG && incoming != ANVIL_MIR_NO_VREG &&
                 image != ANVIL_MIR_NO_VREG && frame_slot >= 0 && anvil_mir_add_frame_addr(mir, address, frame_slot) &&
                 anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, incoming, incoming_at) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_BITCAST, image, &incoming, 1) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, first, 1) &&
                 anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, second, 2) &&
                 anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &first, 1, offset) &&
                 anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", mvs ? ANVIL_CC_MVS : printer == 1 ? ANVIL_CC_CDECL : ANVIL_CC_SYSV, false, 0) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 4) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    if (!built) {
        anvil_mir_func_destroy(mir);
        return NULL;
    }
    return mir;
}

/* Frames at the edge of int, on every printer: a call whose outgoing area,
 * once aligned, is the largest an int frame holds (a stack argument at
 * INT32_MAX - 23, 8 bytes), beside a 16-byte frame object, or a frame
 * object of INT32_MAX - 7 bytes beside a call with one stack argument.
 * The frame's other bytes (a linkage, save or parameter area, the space of
 * two values live across the call, the stack alignment, a scratch slot)
 * carry the frame past INT32_MAX.  Every printer refuses the function,
 * with no sum made past int on the way (UndefinedBehaviorSanitizer, make
 * test-sanitize), where the same function with a near argument and a
 * 16-byte object prints.  The MVS linkage passes a parameter list, its
 * CALL_STACK_ARG immediates the entries' indexes, so its outgoing area
 * cannot be placed far: there the frame object alone is.  With an object
 * of INT32_MAX - 255 bytes every frame fits an int, and a printer whose
 * distance to the incoming argument does not refuses
 * (incoming_past_frame_prints). */
static bool check_frame_sums(void)
{
    enum { NEAR, FAR_OUTGOING, FAR_OBJECT, FAR_INCOMING, SHAPES };
    bool ok = true;
    for (int printer = 0; printer < FRAME_PRINTERS; printer++) {
        bool mvs = printer >= SYSTEMZ_PRINTER && printer < SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
        for (int shape = 0; shape < SHAPES; shape++) {
            if (mvs && shape == FAR_OUTGOING)
                continue;
            int64_t offset = shape == FAR_OUTGOING ? (int64_t)INT32_MAX - 23 : mvs ? 0 : 8;
            size_t object = shape == FAR_OBJECT ? (size_t)INT32_MAX - 7 : shape == FAR_INCOMING ? (size_t)INT32_MAX - 255 : 16;
            anvil_mir_func_t *mir = frame_sums_function(printer, object, offset, mvs ? 0 : INCOMING_OFFSET);
            bool printed = mir && print_mir(mir, printer);
            bool prints = shape == NEAR || (shape == FAR_INCOMING && incoming_past_frame_prints(printer));
            if (!mir || printed != prints) {
                fprintf(stderr, "printer %d, shape %d: a frame %s\n", printer, shape, mir ? (printed ? "past INT32_MAX printed" : "was refused") : "was not built");
                ok = false;
            }
            anvil_mir_func_destroy(mir);
        }
        /* Every frame size up to the limit, in steps of 8: printed or
         * refused, each sum on the way within int (make test-sanitize). */
        for (size_t object = (size_t)INT32_MAX - 263; object <= (size_t)INT32_MAX - 7; object += 8) {
            anvil_mir_func_t *mir = frame_sums_function(printer, object, mvs ? 0 : 8, mvs ? 0 : INCOMING_OFFSET);
            if (!mir) {
                fprintf(stderr, "printer %d: a frame of %zu bytes was not built\n", printer, object);
                ok = false;
            } else {
                print_mir(mir, printer);
            }
            anvil_mir_func_destroy(mir);
        }
    }
    return ok;
}

/* The MachineIR optimizer drops a sibling call's stack argument only where
 * its value is, unchanged, the function's own incoming argument from that
 * slot: v = INCOMING_STACK_ARG [16] passed on at 16 goes (and so does the
 * load nothing reads then); passed on at 24, or redefined (v = v + 1)
 * before it, or defined on another path too (v = 5, laid out before the
 * load), or passed to an ordinary call, the store stays. */
static bool check_in_place_drop_rule(void)
{
    enum { PASSED_ON, OTHER_SLOT, REDEFINED, OTHER_PATH, ORDINARY_CALL, SHAPES };
    bool ok = true;
    for (int shape = 0; shape < SHAPES; shape++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("drop_rule");
        anvil_mir_vreg_t value = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
        anvil_mir_vreg_t one = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
        anvil_mir_vreg_t which = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
        anvil_mir_vreg_t step[] = {value, one};
        bool tail = shape != ORDINARY_CALL;
        bool built = value != ANVIL_MIR_NO_VREG && one != ANVIL_MIR_NO_VREG && which != ANVIL_MIR_NO_VREG;
        if (built && shape == OTHER_PATH) {
            anvil_mir_block_t entry = anvil_mir_current_block(mir), other = anvil_mir_add_block(mir, "other");
            anvil_mir_block_t own = anvil_mir_add_block(mir, "own"), join = anvil_mir_add_block(mir, "join");
            built = anvil_mir_set_current_block(mir, entry) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, which, 8) &&
                    anvil_mir_add_cond_branch(mir, which, other, own) && anvil_mir_set_current_block(mir, other) &&
                    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 5) && anvil_mir_add_branch(mir, join) && anvil_mir_set_current_block(mir, own) &&
                    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, 16) && anvil_mir_add_branch(mir, join) &&
                    anvil_mir_set_current_block(mir, join);
        } else {
            built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, 16);
        }
        built = built &&
                     anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, one, 1) &&
                     (shape != REDEFINED || anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, value, step, 2));
        size_t argument = built ? anvil_mir_num_instrs(mir) : 0;
        built = built && anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &value, 1, shape == OTHER_SLOT ? 24 : 16) &&
                (!tail || anvil_mir_set_instr_tail(mir, argument)) && anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
                (!tail || anvil_mir_set_instr_tail(mir, argument + 1)) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) &&
                anvil_mir_optimize_before_allocation(mir, NULL, NULL, NULL);
        size_t stores = 0, loads = 0;
        for (size_t i = 0; built && i < anvil_mir_num_instrs(mir); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, i, &info))
                continue;
            stores += info.op == ANVIL_MIR_OP_CALL_STACK_ARG;
            loads += info.op == ANVIL_MIR_OP_INCOMING_STACK_ARG;
        }
        bool dropped = shape == PASSED_ON;
        size_t kept_loads = dropped ? 0 : shape == OTHER_PATH ? 2 : 1;
        if (!built || stores != (dropped ? 0u : 1u) || loads != kept_loads) {
            fprintf(stderr, "in-place drop, shape %d: %zu stores and %zu loads left%s\n", shape, stores, loads, built ? "" : " (not built)");
            ok = false;
        }
        anvil_mir_func_destroy(mir);
    }
    return ok;
}

/* The drop allocates before it changes anything: with its allocation
 * failing (anvil_mir_test_fail_alloc_after), the optimizer reports the
 * failure and the passed-on argument keeps its load and its store. */
static bool check_in_place_drop_failure(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("drop_failure");
    anvil_mir_vreg_t value = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
    size_t argument = mir ? anvil_mir_num_instrs(mir) + 1 : 0;
    bool built = value != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, 16) &&
                 anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &value, 1, 16) && anvil_mir_set_instr_tail(mir, argument) &&
                 anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) && anvil_mir_set_instr_tail(mir, argument + 1) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    size_t count = built ? anvil_mir_num_instrs(mir) : 0;
    anvil_mir_test_fail_alloc_after(mir, 0);
    bool refused = built && !anvil_mir_optimize_before_allocation(mir, NULL, NULL, NULL);
    bool same = refused && anvil_mir_num_instrs(mir) == count;
    for (size_t i = 0; same && i < count; i++) {
        anvil_mir_instr_info_t info;
        same = anvil_mir_get_instr_info(mir, i, &info) && (i + 1 != argument || info.op == ANVIL_MIR_OP_INCOMING_STACK_ARG) &&
               (i != argument || info.op == ANVIL_MIR_OP_CALL_STACK_ARG);
    }
    if (!same)
        fprintf(stderr, "in-place drop with a failing allocation: %s\n", !built ? "not built" : !refused ? "reported success" : "changed the function");
    anvil_mir_func_destroy(mir);
    return same;
}

/* i386 without a frame pointer addresses its incoming area from ESP and
 * Win64 from RBP at the bottom of its frame, past the frame either way: an
 * offset whose sum with the area's base (i386 8 bytes, Win64 48: the
 * return address, the saved RBP and the 32-byte home area) fits INT32_MAX
 * may not with the frame's bytes added too.  With a frame slot (a frame of
 * 12 or 16 bytes at least) the far read and the far sibling-call store are
 * refused; without one they print. */
static bool check_biased_offset(void)
{
    static const struct {
        bool win64;
        int64_t offset;
    } targets[] = {
        {false, (int64_t)INT32_MAX - 15},
        {true, (int64_t)INT32_MAX - 63},
    };
    bool ok = true;
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        bool win64 = targets[t].win64;
        for (int shape = 0; shape < 2; shape++) {
            for (int slot = 0; slot < 2; slot++) {
                int64_t offset = targets[t].offset;
                unsigned pointer_bits = win64 ? 64 : 32;
                anvil_mir_func_t *mir = anvil_mir_func_create("biased_offset");
                anvil_mir_vreg_t value = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
                anvil_mir_vreg_t address = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, pointer_bits) : ANVIL_MIR_NO_VREG;
                int frame_slot = slot && mir ? anvil_mir_add_frame_slot(mir, 8, 4) : -1;
                bool built = value != ANVIL_MIR_NO_VREG && address != ANVIL_MIR_NO_VREG && (!slot || frame_slot >= 0);
                if (built && slot)
                    built = anvil_mir_add_frame_addr(mir, address, frame_slot) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &address, 1);
                if (shape == 0) {
                    built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, offset) &&
                            anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &value, 1) &&
                            anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
                } else {
                    size_t argument = mir ? anvil_mir_num_instrs(mir) + 1 : 0;
                    built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 1) &&
                            anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &value, 1, offset) &&
                            anvil_mir_set_instr_tail(mir, argument) &&
                            anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", win64 ? ANVIL_CC_WIN64 : ANVIL_CC_CDECL, false, 0) &&
                            anvil_mir_set_instr_tail(mir, argument + 1) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
                }
                char *text = NULL;
                size_t length = 0;
                bool printed = built;
                if (printed && win64)
                    printed = anvil_x86_64_regalloc_mir_abi(mir, ANVIL_ABI_WIN64) &&
                              anvil_x86_64_emit_mir_abi(mir, ANVIL_ABI_WIN64, ANVIL_SYNTAX_GAS, &text, &length);
                else if (printed)
                    printed = print_mir(mir, 1);
                free(text);
                if (!built || printed == (slot != 0)) {
                    fprintf(stderr, "%s, shape %d: a stack argument at %lld %s a frame slot %s\n", win64 ? "win64" : "i386", shape, (long long)offset,
                            slot ? "with" : "without", built ? (slot ? "printed" : "was refused") : "was not built");
                    ok = false;
                }
                anvil_mir_func_destroy(mir);
            }
        }
    }
    return ok;
}

enum { REACH_VA_START, REACH_SIBLING, REACH_INCOMING, REACH_ORDINARY, REACH_SHAPES };

/* A function whose incoming area reaches `at` bytes in shape `shape`: the
 * named stack bytes of a VA_START, a sibling call's stack argument or an
 * incoming argument of 8 bytes at `at - 8`, or (REACH_ORDINARY) an
 * ordinary call's stack argument there, which reaches the outgoing area
 * instead; beside a frame object of `object` bytes when not 0. */
static anvil_mir_func_t *reach_function(int shape, int64_t at, size_t object)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("reach");
    anvil_mir_vreg_t value = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t address = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64) : ANVIL_MIR_NO_VREG;
    int va_state = mir ? anvil_mir_add_frame_slot(mir, 32, 8) : -1;
    int frame_slot = mir && object ? anvil_mir_add_frame_slot(mir, object, 8) : -1;
    bool built = value != ANVIL_MIR_NO_VREG && address != ANVIL_MIR_NO_VREG && va_state >= 0 && (!object || frame_slot >= 0) &&
                 (!object || anvil_mir_add_frame_addr(mir, address, frame_slot)) && (object || anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, address, 0));
    /* A sibling call is the block's last instruction before its return. */
    anvil_mir_vreg_t kept[] = {address, value};
    if (built && shape == REACH_VA_START) {
        built = anvil_mir_add_va_start(mir, value, va_state, 0, 0, (size_t)at) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 2);
    } else if (built && shape == REACH_INCOMING) {
        built = anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, at - 8) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 2);
    } else if (built) {
        bool tail = shape == REACH_SIBLING;
        built = anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 1) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 1);
        size_t argument = anvil_mir_num_instrs(mir);
        built = built && anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &value, 1, at - 8) &&
                (!tail || anvil_mir_set_instr_tail(mir, argument)) && anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
                (!tail || anvil_mir_set_instr_tail(mir, argument + 1));
    }
    built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    if (!built) {
        anvil_mir_func_destroy(mir);
        return NULL;
    }
    return mir;
}

/* anvil_mir_incoming_area_reach counts what a function addresses in its
 * incoming area (a VA_START's named stack bytes, a sibling call's stack
 * argument, an incoming argument; an ordinary call's argument is the
 * outgoing area's) and refuses an end past INT_MAX.  Linux s390x reads
 * that area past its frame and its 160-byte save area: at the largest
 * frame object a reach of 8 bytes prints with, the same function reaching
 * 16 bytes further is refused (elf_prepare_frame), for each such shape. */
static bool check_incoming_reach(void)
{
    bool ok = true;
    for (int shape = 0; shape < REACH_SHAPES; shape++) {
        const int64_t ats[] = {40, (int64_t)INT32_MAX, (int64_t)INT32_MAX + 8, (int64_t)INT32_MAX + 16};
        for (size_t i = 0; i < sizeof(ats) / sizeof(ats[0]); i++) {
            anvil_mir_func_t *mir = reach_function(shape, ats[i], 0);
            int reach = -1;
            bool counted = mir && anvil_mir_incoming_area_reach(mir, 8, &reach);
            bool expect = shape == REACH_ORDINARY || ats[i] <= INT32_MAX;
            int expected = shape == REACH_ORDINARY ? 0 : (int)(ats[i] <= INT32_MAX ? ats[i] : 0);
            if (!mir || counted != expect || (counted && reach != expected)) {
                fprintf(stderr, "reach shape %d at %lld: %s %d\n", shape, (long long)ats[i], mir ? (counted ? "counted" : "refused") : "not built", reach);
                ok = false;
            }
            anvil_mir_func_destroy(mir);
        }
    }
    const int linux_s390x = SYSTEMZ_PRINTER + ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
    for (int shape = REACH_VA_START; shape <= REACH_INCOMING; shape++) {
        size_t largest = 0;
        for (size_t object = (size_t)INT32_MAX - 1023; object <= (size_t)INT32_MAX - 7; object += 8) {
            anvil_mir_func_t *mir = reach_function(shape, 8, object);
            if (mir && print_mir(mir, linux_s390x))
                largest = object;
            anvil_mir_func_destroy(mir);
        }
        anvil_mir_func_t *mir = largest ? reach_function(shape, 24, largest) : NULL;
        if (!largest || !mir || print_mir(mir, linux_s390x)) {
            fprintf(stderr, "Linux s390x reach shape %d: %s\n", shape, largest ? "a reach past int printed" : "no frame near the limit printed");
            ok = false;
        }
        anvil_mir_func_destroy(mir);
    }
    return ok;
}

/* i386's VA_START addresses the first unnamed stack argument through the
 * incoming area's check: an offset of the first unnamed argument past
 * INT32_MAX with the area's base is refused, a small one prints. */
static bool check_i386_va_start_offset(void)
{
    bool ok = true;
    for (int far = 0; far < 2; far++) {
        int64_t offset = far ? (int64_t)INT32_MAX - 3 : 8;
        anvil_mir_func_t *mir = anvil_mir_func_create("va_offset");
        anvil_mir_vreg_t cursor = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
        bool built = cursor != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_VA_START, cursor, offset) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &cursor, 1) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        bool printed = built && print_mir(mir, 1);
        if (!built || printed == (far != 0)) {
            fprintf(stderr, "i386 VA_START at %lld %s\n", (long long)offset, built ? (far ? "printed" : "was refused") : "was not built");
            ok = false;
        }
        anvil_mir_func_destroy(mir);
    }
    return ok;
}

/* The SystemZ family keeps every call under the MVS linkage (its ABI
 * descriptor's sibling_calls): a BALR at least per call in return
 * position.  A parameter nothing reads is not fetched from the parameter
 * list (`first` reads only its first entry: no 8(,R1), its second entry
 * on z/Architecture and its third on the 31-bit and 24-bit models). */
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
    anvil_type_t *three[] = {i32, i32, i32};
    anvil_func_t *first = define(module, "first", anvil_type_func(ctx, i32, three, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(first, 0));
    char *assembly = NULL;
    size_t length = 0, calls_kept = 0;
    ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (const char *at = assembly; ok && (at = strstr(at, "BALR  R14,R15")) != NULL; at++)
        calls_kept++;
    ok &= calls_kept >= 2 && anvil_func_frame_reusable(func) && !anvil_func_makes_sibling_calls(func) && !strstr(assembly, "8(,R1)");
    if (!ok)
        fprintf(stderr, "SystemZ calls kept: %zu\n%s\n", calls_kept, assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

int main(void)
{
    bool ok = check_verifier() && check_opt_out() && check_callee_pop() && check_i386_pic_cfi() && check_offset_overflow() && check_frame_sums() &&
              check_incoming_reach() && check_biased_offset() &&
              check_i386_va_start_offset() && check_in_place_drop_rule() && check_in_place_drop_failure();
    const anvil_arch_t mainframes[] = {ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH};
    for (size_t i = 0; i < sizeof(mainframes) / sizeof(mainframes[0]); i++)
        ok &= check_systemz(mainframes[i]);
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
        /* Ten or more int parameters leave s390x's R6 an argument, which
         * keeps every such call a call (kept_argument). */
        ok &= check_partial_merge(&targets[i]) && (targets[i].kept_argument || (check_in_place(&targets[i]) && check_far_stack_args(&targets[i]))) &&
              ((targets[i].arch != ANVIL_ARCH_PPC32 && targets[i].arch != ANVIL_ARCH_PPC64 && targets[i].arch != ANVIL_ARCH_PPC64LE) ||
               check_ppc_narrow_stack_params(&targets[i]));
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
        ok &= check_target(&targets[i], ANVIL_OPT_STANDARD, ANVIL_RELOC_STATIC) && check_target(&targets[i], ANVIL_OPT_BASIC, ANVIL_RELOC_STATIC) &&
              check_target(&targets[i], ANVIL_OPT_NONE, ANVIL_RELOC_STATIC) && check_target(&targets[i], ANVIL_OPT_STANDARD, ANVIL_RELOC_PIC);
    if (!ok)
        return 1;
    printf("sibling call regression: passed\n");
    return 0;
}
