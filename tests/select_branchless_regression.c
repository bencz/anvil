/* Whether a select prints without a branch on each CPU model
 * (anvil_backend_ops_t.select_branchless, anvil_ctx_select_branchless),
 * and the if-conversion that reads it: on every target and on the models
 * that differ, a select of arms computed on the two sides,
 *     x = c ? n + 1 : n - 3,
 * replaces the branch only where the CPU selects an integer without one
 * (CMOVcc, csel, isel, LOCR); elsewhere the select would run both sides
 * and still branch, and the branch stays.  A select of values computed
 * before the branch (x = c ? a : b), or of one side's single instruction
 * (x = c ? n + 1 : n, which a select by a branch runs about as fast and
 * later folds may simplify), replaces it everywhere.  An FP select of
 * arms computed on the sides (-x and |y|) folds where the printer selects
 * them without a branch: by an integer condition on ARM64 alone (fcsel);
 * by an FP compare also with AVX (vblendvpd) and on POWER9 and later
 * (xxsel), not with SSE alone, whose mask needs both arms ready before it.
 * m68k selects nothing without a branch.  Vectors chosen by a scalar
 * condition and aggregates branch everywhere. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include "asm_text.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool condition, const char *message, const char *target)
{
    if (!condition) {
        fprintf(stderr, "FAIL (%s): %s\n", target, message);
        failures++;
    }
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu; /* 0: the target's default */
    const char *name;
    bool integers;         /* integers select without a branch */
    bool fp_ready;         /* a double by the FP compare right before, its arms ready */
    bool fp_computed;      /* the same with an arm computed for the select */
    bool fp_any;           /* a double by an integer condition */
    const char *fp_form;   /* the branchless FP select the printer prints (NULL: none checked) */
} model_t;

static const model_t models[] = {
    {ANVIL_ARCH_X86_64, 0, "x86-64", true, true, false, false, NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, "x86-64 haswell", true, true, true, false, "\tvblendvpd"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 pentium4", true, true, false, false, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM3, "i386 pentium3", true, false, false, false, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM_PRO, "i386 pentium pro", true, false, false, false, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "i386 i486", false, false, false, false, NULL},
    {ANVIL_ARCH_ARM64, 0, "arm64", true, true, true, true, "\tfcsel"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, "ppc32 g3", false, false, false, false, NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, "ppc32 g4", false, false, false, false, NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, "ppc32 e500mc", true, false, false, false, NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, "ppc64 970", false, false, false, false, NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, "ppc64 power7", true, false, false, false, NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_E5500, "ppc64 e5500", true, false, false, false, NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_E6500, "ppc64 e6500", true, false, false, false, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, "ppc64le power8", true, false, false, false, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", true, true, true, false, "\txxsel"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "ppc64le power10", true, true, true, false, "\txxsel"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, "zarch z10", false, false, false, false, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, "zarch z196", true, false, false, false, NULL},
    {ANVIL_ARCH_S390, 0, "s390", false, false, false, false, NULL},
    {ANVIL_ARCH_S370_XA, 0, "s370-xa", false, false, false, false, NULL},
    {ANVIL_ARCH_S370, 0, "s370", false, false, false, false, NULL},
    /* No conditional move or select on any m68k or ColdFire model. */
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68000, "m68k 68000", false, false, false, false, NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68060, "m68k 68060", false, false, false, false, NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_5475, "m68k 5475", false, false, false, false, NULL},
};

static anvil_ctx_t *context(const model_t *model)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(model->arch, NULL);
    if (ctx && model->cpu && anvil_ctx_set_cpu(ctx, model->cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

/* The printed conditional branches: x86 jcc, ARM64 b.cond, cbz and tbz
 * forms, PowerPC bc and its extended mnemonics, SystemZ's extended
 * mnemonics of BC and BRC (BNH, JNE), not B, BR, BAL or BAS. */
static size_t conditional_branches(anvil_arch_t arch, const char *text)
{
    switch (arch) {
    case ANVIL_ARCH_X86:
    case ANVIL_ARCH_X86_64:
        return count_lines(text, "\tj", NULL) - count_lines(text, "\tjmp", NULL);
    case ANVIL_ARCH_ARM64:
        return count_lines(text, "\tb.", NULL) + count_lines(text, "\tcb", NULL) + count_lines(text, "\ttb", NULL);
    case ANVIL_ARCH_PPC32:
    case ANVIL_ARCH_PPC64:
    case ANVIL_ARCH_PPC64LE:
        return count_lines(text, "\tb", NULL) - count_lines(text, "\tb ", NULL) - count_lines(text, "\tblr", NULL) - count_lines(text, "\tbl ", NULL);
    case ANVIL_ARCH_M68K:
        return count_lines(text, "\tj", NULL) - count_lines(text, "\tjra", NULL) - count_lines(text, "\tjmp", NULL) - count_lines(text, "\tjsr", NULL) +
               count_lines(text, "\tfj", NULL);
    default:
        return count_lines(text, "         B", NULL) - count_lines(text, "         B ", NULL) - count_lines(text, "         BR ", NULL) -
               count_lines(text, "         BAL", NULL) - count_lines(text, "         BAS", NULL) + count_lines(text, "         J", NULL) -
               count_lines(text, "         J ", NULL);
    }
}

static bool branchless(anvil_ctx_t *ctx, anvil_type_t *type, bool fp_compare, bool computed_arms)
{
    anvil_select_query_t query = {.fp_compare = fp_compare, .predicate = ANVIL_FCMP_OGT, .computed_arms = computed_arms};
    anvil_ctx_set_fp_environment_access(ctx, false);
    return anvil_ctx_select_branchless(ctx, type, NULL, &query);
}

static void test_answers(const model_t *model)
{
    anvil_ctx_t *ctx = context(model);
    check(ctx != NULL, "the model exists", model->name);
    if (!ctx)
        return;
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *fields[] = {i32, i32};
    check(branchless(ctx, i32, false, true) == model->integers, "an i32 select", model->name);
    check(branchless(ctx, anvil_type_ptr(ctx, anvil_type_i8(ctx)), false, true) == model->integers, "a pointer select", model->name);
    check(branchless(ctx, anvil_type_i64(ctx), false, true) == model->integers, "an i64 select (a word pair on 32-bit targets)", model->name);
    check(branchless(ctx, f64, true, false) == model->fp_ready, "a double by its FP compare, arms ready", model->name);
    check(branchless(ctx, f64, true, true) == model->fp_computed, "a double by its FP compare, an arm computed for it", model->name);
    check(branchless(ctx, f64, false, true) == model->fp_any, "a double by an integer condition", model->name);
    check(!branchless(ctx, anvil_type_vector(ctx, i32, 4), false, false), "a vector by a scalar condition branches", model->name);
    check(!branchless(ctx, anvil_type_struct(ctx, "pair", fields, 2), false, false), "an aggregate branches", model->name);
    anvil_ctx_destroy(ctx);
}

/* f64 f(i32 n, f64 x, f64 y): n > 5 ? -x : |y| (`fp_condition`: x > y ?
 * -x : |y|) through a diamond; simplify_cfg folds it where the model
 * selects it without a branch, and the printed code shows that form, or a
 * conditional branch where it stays. */
static void test_fp_diamond(const model_t *model, bool fp_condition)
{
    anvil_ctx_t *ctx = context(model);
    if (!ctx)
        return;
    anvil_module_t *module = anvil_module_create(ctx, "fp_diamond");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {i32, f64, f64};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, f64, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_environment_access(func, false);
    anvil_block_t *left = anvil_block_create(func, "left"), *right = anvil_block_create(func, "right"), *join = anvil_block_create(func, "join");
    anvil_value_t *n = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1), *y = anvil_func_get_param(func, 2);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *test = fp_condition ? anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, y, "over") : anvil_build_cmp_gt(ctx, n, anvil_const_i32(ctx, 5), "over");
    anvil_build_br_cond(ctx, test, left, right);
    anvil_set_insert_point(ctx, left);
    anvil_value_t *negated = anvil_build_fneg(ctx, x, "negated");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, right);
    anvil_value_t *magnitude = anvil_build_fabs(ctx, y, "magnitude");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *value = anvil_build_phi(ctx, f64, "value");
    anvil_phi_add_incoming(value, negated, left);
    anvil_phi_add_incoming(value, magnitude, right);
    anvil_build_ret(ctx, value);

    check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR, "the pass runs on the FP diamond", model->name);
    size_t selects = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            selects += instr->op == ANVIL_OP_SELECT;
    bool folds = fp_condition ? model->fp_computed : model->fp_any;
    check(selects == (folds ? 1u : 0u), fp_condition ? "an FP select by its compare of computed arms folds only where it is branchless"
                                                       : "an FP select by an integer condition folds only where it is branchless",
          model->name);
    char *text = NULL;
    size_t length = 0;
    bool printed = anvil_module_codegen(module, &text, &length) == ANVIL_OK && text;
    check(printed, "the FP diamond prints", model->name);
    /* A kept branch prints a conditional branch; a fold, where the model names it, its branchless form. */
    bool shown = !printed || (folds ? !model->fp_form || has_line(text, model->fp_form, NULL) : conditional_branches(model->arch, text) > 0);
    check(shown, folds ? "the folded FP select prints branchless" : "the kept FP branch prints a conditional branch", model->name);
    if (!shown)
        fprintf(stderr, "%s\n", text);
    free(text);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

typedef enum { WORK_NONE, WORK_ONE, WORK_BOTH } work_t;

/* i32 f(i1 c, i32 n, i32 a, i32 b): x = c ? a : b, c ? n + 1 : n or
 * c ? n + 1 : n - 3 (`work`) through a diamond; simplify_cfg, then
 * printed. */
static void test_diamond(const model_t *model, work_t work)
{
    anvil_ctx_t *ctx = context(model);
    if (!ctx)
        return;
    anvil_module_t *module = anvil_module_create(ctx, "diamond");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_i1(ctx), i32, i32, i32};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *left = anvil_block_create(func, "left"), *right = anvil_block_create(func, "right"), *join = anvil_block_create(func, "join");
    anvil_value_t *c = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, c, left, right);
    anvil_set_insert_point(ctx, left);
    anvil_value_t *yes = work != WORK_NONE ? anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "yes") : anvil_func_get_param(func, 2);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, right);
    anvil_value_t *no = work == WORK_BOTH ? anvil_build_sub(ctx, n, anvil_const_i32(ctx, 3), "no") : work == WORK_ONE ? n : anvil_func_get_param(func, 3);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *x = anvil_build_phi(ctx, i32, "x");
    anvil_phi_add_incoming(x, yes, left);
    anvil_phi_add_incoming(x, no, right);
    anvil_build_ret(ctx, x);

    check(anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR, "the pass runs", model->name);
    char error[256] = {0};
    check(anvil_func_verify(func, error, sizeof(error)), "the result is valid", model->name);
    size_t selects = 0, branches = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            selects += instr->op == ANVIL_OP_SELECT;
            branches += instr->op == ANVIL_OP_BR_COND;
        }
    }
    bool folded = work != WORK_BOTH || model->integers;
    static const char *const messages[] = {"a select of values computed before folds everywhere", "a side of one instruction folds everywhere",
                                           "sides with work fold only where the select is branchless"};
    /* x = c ? n + 1 : n may fold further, to n + zext(c): no branch, at most the select. */
    bool expected = !folded ? selects == 0 && branches == 1 : work == WORK_ONE ? branches == 0 && selects <= 1 : selects == 1 && branches == 0;
    check(expected, messages[work], model->name);
    char *text = NULL;
    size_t length = 0;
    check(anvil_module_codegen(module, &text, &length) == ANVIL_OK && text && length, "the result prints", model->name);
    free(text);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    for (size_t index = 0; index < sizeof(models) / sizeof(models[0]); index++) {
        test_answers(&models[index]);
        test_fp_diamond(&models[index], false);
        test_fp_diamond(&models[index], true);
        test_diamond(&models[index], WORK_NONE);
        test_diamond(&models[index], WORK_ONE);
        test_diamond(&models[index], WORK_BOTH);
    }
    if (failures) {
        fprintf(stderr, "select branchless regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("select branchless regression tests passed\n");
    return 0;
}
