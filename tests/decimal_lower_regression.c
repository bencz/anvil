/* The integer expansion of decimal operations (src/opt/decimal_lower.c,
 * anvil_backend_ops_t.decimal_lowering): every built-in backend answers, a
 * backend without the hook is refused; from -O1 a sum, a difference, a move
 * and a comparison of packed fields of 8 bytes at most become loads,
 * integer arithmetic and stores on every target without decimal
 * instructions, while the SystemZ family keeps its calls (its storage
 * instructions) and a shape past the bounds stays a call everywhere; an
 * allocation failure leaves each operation expanded or as it was.  The two
 * folds the expansion relies on: a byte swap of a byte swap, and a test of a
 * three-way compare against zero.  tests/run_decimal_runtime.sh runs the
 * expansion against the routines on every target. */
#include "anvil/anvil.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...)                      \
    do {                                      \
        if (!(cond)) {                        \
            fprintf(stderr, "[FAIL] ");       \
            fprintf(stderr, __VA_ARGS__);     \
            fprintf(stderr, "\n");            \
            failures++;                       \
        }                                     \
    } while (0)

static const struct {
    anvil_arch_t arch;
    const char *name;
    bool calls;
} targets[] = {
    { ANVIL_ARCH_X86_64, "x86-64", false }, { ANVIL_ARCH_X86, "i386", false },    { ANVIL_ARCH_ARM64, "ARM64", false },
    { ANVIL_ARCH_PPC32, "ppc32", false },   { ANVIL_ARCH_PPC64, "ppc64", false }, { ANVIL_ARCH_PPC64LE, "ppc64le", false },
    { ANVIL_ARCH_M68K, "m68k", false },     { ANVIL_ARCH_S370, "S/370", true },   { ANVIL_ARCH_S370_XA, "S/370-XA", true },
    { ANVIL_ARCH_S390, "S/390", true },     { ANVIL_ARCH_ZARCH, "z/Architecture", true },
};

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *mod;
    anvil_func_t *func;
    anvil_type_t *bytes;
} fixture_t;

/* int32_t f(void *d, void *a, void *b): the sum, difference, move and comparison of `precision`-digit packed
 * fields, added up. */
static fixture_t fixture(anvil_arch_t arch, anvil_opt_level_t level, unsigned precision)
{
    fixture_t f = { anvil_ctx_create_for_target(arch, NULL), NULL, NULL, NULL };
    anvil_ctx_set_opt_level(f.ctx, level);
    f.mod = anvil_module_create(f.ctx, "decimal");
    f.bytes = anvil_type_ptr(f.ctx, anvil_type_i8(f.ctx));
    anvil_type_t *i32 = anvil_type_i32(f.ctx);
    anvil_type_t *params[] = { f.bytes, f.bytes, f.bytes };
    f.func = anvil_func_create(f.mod, "f", anvil_type_func(f.ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(f.ctx, anvil_func_get_entry(f.func));
    anvil_value_t *d = anvil_func_get_param(f.func, 0), *a = anvil_func_get_param(f.func, 1), *b = anvil_func_get_param(f.func, 2);
    anvil_type_t *wide = anvil_type_decimal_packed(f.ctx, precision, 2);
    anvil_type_t *narrow = anvil_type_decimal_packed(f.ctx, 7, 1);
    anvil_value_t *sum = anvil_build_decimal_add(f.ctx, d, wide, d, wide, a, narrow, "sum");
    anvil_value_t *difference = anvil_build_decimal_sub(f.ctx, d, wide, a, narrow, b, wide, "difference");
    anvil_value_t *moved = anvil_build_decimal_move(f.ctx, a, narrow, b, wide, "moved");
    anvil_value_t *order = anvil_build_decimal_compare(f.ctx, a, narrow, b, wide, "order");
    anvil_value_t *total = anvil_build_add(f.ctx, anvil_build_add(f.ctx, sum, difference, "t1"), anvil_build_add(f.ctx, moved, order, "t2"), "total");
    anvil_build_ret(f.ctx, total);
    return f;
}

static void release(fixture_t *f)
{
    anvil_module_destroy(f->mod);
    anvil_ctx_destroy(f->ctx);
}

static size_t decimal_calls(const anvil_func_t *func)
{
    size_t calls = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            calls += instr->op == ANVIL_OP_CALL && instr->operands[0]->kind == ANVIL_VAL_FUNC &&
                     anvil_decimal_routine_of(instr->operands[0]->name) != ANVIL_DECIMAL_ROUTINES;
    return calls;
}

static bool verified(const anvil_module_t *mod)
{
    char error[256] = "";
    bool valid = anvil_module_verify(mod, error, sizeof error);
    if (!valid)
        fprintf(stderr, "decimal_lower_regression: verifier: %s\n", error);
    return valid;
}

static anvil_decimal_lowering_t no_choice(anvil_backend_t *be, const anvil_decimal_request_t *request)
{
    (void)be;
    (void)request;
    return ANVIL_DECIMAL_LOWER_CALL;
}

/* The hook is required; each built-in backend registered has one. */
static void test_hook_required(void)
{
    /* A context first: the built-in backends are registered then. */
    anvil_ctx_t *first = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_destroy(first);
    anvil_backend_ops_t ops = anvil_backend_x86_64;
    ops.decimal_lowering = NULL;
    CHECK(anvil_register_backend(&ops) == ANVIL_ERR_INVALID_ARG, "a backend without decimal_lowering is refused");
    ops.decimal_lowering = no_choice;
    CHECK(anvil_register_backend(&ops) == ANVIL_ERR_INVALID_ARG, "the architecture is still taken by the built-in backend");
    for (size_t t = 0; t < sizeof targets / sizeof targets[0]; t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        CHECK(ctx && ctx->backend && ctx->backend->ops->decimal_lowering, "%s answers decimal_lowering", targets[t].name);
        anvil_ctx_destroy(ctx);
    }
}

/* Which operations become integers, by target, level and digits. */
static void test_expansion(void)
{
    for (size_t t = 0; t < sizeof targets / sizeof targets[0]; t++) {
        fixture_t none = fixture(targets[t].arch, ANVIL_OPT_NONE, 15);
        char *assembly = NULL;
        size_t length = 0;
        CHECK(anvil_module_codegen(none.mod, &assembly, &length) == ANVIL_OK && decimal_calls(none.func) == 4,
              "%s: at -O0 the operations stay calls", targets[t].name);
        free(assembly);
        release(&none);

        fixture_t basic = fixture(targets[t].arch, ANVIL_OPT_BASIC, 15);
        CHECK(anvil_lower_decimal_ops(basic.mod) == ANVIL_OK && verified(basic.mod), "%s: the expansion leaves verifiable IR", targets[t].name);
        CHECK(decimal_calls(basic.func) == (targets[t].calls ? 4u : 0u), "%s: packed fields of 15 digits %s", targets[t].name,
              targets[t].calls ? "stay calls" : "become integers");
        assembly = NULL;
        CHECK(anvil_module_codegen(basic.mod, &assembly, &length) == ANVIL_OK && assembly, "%s: the expansion generates code", targets[t].name);
        CHECK(decimal_calls(basic.func) == (targets[t].calls ? 4u : 0u), "%s: code generation adds no call", targets[t].name);
        free(assembly);
        release(&basic);

        fixture_t direct = fixture(targets[t].arch, ANVIL_OPT_BASIC, 15);
        assembly = NULL;
        CHECK(anvil_module_codegen(direct.mod, &assembly, &length) == ANVIL_OK && decimal_calls(direct.func) == (targets[t].calls ? 4u : 0u),
              "%s: code generation at -O1 expands the operations itself", targets[t].name);
        free(assembly);
        release(&direct);

        fixture_t wide = fixture(targets[t].arch, ANVIL_OPT_STANDARD, 16);
        CHECK(anvil_lower_decimal_ops(wide.mod) == ANVIL_OK && decimal_calls(wide.func) == 4,
              "%s: fields of 16 digits (9 bytes) stay calls", targets[t].name);
        release(&wide);
    }
}

/* Every allocation failure in the expansion leaves verifiable IR, each operation expanded or its call. */
static void test_allocation_failure(void)
{
    bool completed = false;
    for (size_t allowance = 0; !completed; allowance++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, ANVIL_OPT_STANDARD, 15);
        anvil_test_fail_alloc_after(f.ctx, allowance);
        anvil_error_t status = anvil_lower_decimal_ops(f.mod);
        anvil_test_disable_alloc_fail(f.ctx);
        bool valid = verified(f.mod);
        completed = status == ANVIL_OK;
        CHECK(valid, "allowance %zu leaves verifiable IR", allowance);
        CHECK(completed ? decimal_calls(f.func) == 0 : status == ANVIL_ERR_NOMEM, "allowance %zu fails for memory alone", allowance);
        release(&f);
        if (!valid)
            return;
    }
}

static size_t count_ops(const anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

/* bswap(bswap(x)) is x; ((p > q) - (p < q)) > 0 is p > q, signed or unsigned. */
typedef anvil_value_t *(*compare_builder_t)(anvil_ctx_t *, anvil_value_t *, anvil_value_t *, const char *);

/* f(p, q, s): `outer` of zext(p > q) - zext(p < r) and 0, r = s if `other`, else q (the three-way compare). */
static anvil_func_t *three_way(anvil_ctx_t *ctx, anvil_module_t *mod, bool is_unsigned, compare_builder_t outer, bool other)
{
    anvil_type_t *word = is_unsigned ? anvil_type_u64(ctx) : anvil_type_i64(ctx);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { word, word, word };
    anvil_func_t *func = anvil_func_create(mod, "f", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1);
    anvil_value_t *r = other ? anvil_func_get_param(func, 2) : q;
    anvil_value_t *swapped = anvil_build_bswap(ctx, anvil_build_bswap(ctx, p, "once"), "twice");
    anvil_value_t *greater = is_unsigned ? anvil_build_cmp_ugt(ctx, swapped, q, "gt") : anvil_build_cmp_gt(ctx, swapped, q, "gt");
    anvil_value_t *less = is_unsigned ? anvil_build_cmp_ult(ctx, swapped, r, "lt") : anvil_build_cmp_lt(ctx, swapped, r, "lt");
    anvil_value_t *order = anvil_build_sub(ctx, anvil_build_zext(ctx, greater, i32, "g"), anvil_build_zext(ctx, less, i32, "l"), "order");
    anvil_value_t *tested = outer(ctx, order, anvil_const_i32(ctx, 0), "tested");
    anvil_build_ret(ctx, anvil_build_zext(ctx, tested, i32, "result"));
    return func;
}

static void test_folds(void)
{
    static const struct {
        compare_builder_t build;
        anvil_op_t folded;
        anvil_op_t folded_unsigned;
        const char *name;
    } outer[] = {
        { anvil_build_cmp_gt, ANVIL_OP_CMP_GT, ANVIL_OP_CMP_UGT, "> 0" }, { anvil_build_cmp_ge, ANVIL_OP_CMP_GE, ANVIL_OP_CMP_UGE, ">= 0" },
        { anvil_build_cmp_lt, ANVIL_OP_CMP_LT, ANVIL_OP_CMP_ULT, "< 0" }, { anvil_build_cmp_le, ANVIL_OP_CMP_LE, ANVIL_OP_CMP_ULE, "<= 0" },
        { anvil_build_cmp_eq, ANVIL_OP_CMP_EQ, ANVIL_OP_CMP_EQ, "== 0" }, { anvil_build_cmp_ne, ANVIL_OP_CMP_NE, ANVIL_OP_CMP_NE, "!= 0" },
    };
    for (int is_unsigned = 0; is_unsigned < 2; is_unsigned++)
        for (size_t o = 0; o < sizeof outer / sizeof outer[0]; o++)
            for (int refused = 0; refused < 2; refused++) {
                /* Refused: p ordered against two values is no three-way compare. */
                anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
                anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
                anvil_module_t *mod = anvil_module_create(ctx, "folds");
                anvil_func_t *func = three_way(ctx, mod, is_unsigned, outer[o].build, refused);
                anvil_op_t folded = is_unsigned ? outer[o].folded_unsigned : outer[o].folded;
                CHECK(anvil_module_optimize(mod) == ANVIL_OK && verified(mod), "the folds leave verifiable IR");
                CHECK(count_ops(func, ANVIL_OP_BSWAP) == 0, "a byte swap of a byte swap folds away");
                if (!refused)
                    CHECK(count_ops(func, ANVIL_OP_SUB) == 0 && count_ops(func, folded) == 1,
                          "%s three-way compare %s is one compare", is_unsigned ? "an unsigned" : "a signed", outer[o].name);
                else
                    CHECK(count_ops(func, ANVIL_OP_SUB) == 1, "%s compare of p with two values %s keeps the difference",
                          is_unsigned ? "an unsigned" : "a signed", outer[o].name);
                anvil_module_destroy(mod);
                anvil_ctx_destroy(ctx);
            }
}

/* Global operands, read and written in the widest accesses that take a field's bytes whole: words where the CPU takes
 * them at any address and swaps their bytes natively on a little-endian target, bytes otherwise (the 386 has no
 * BSWAP; ppc64le before POWER8, the 68000 and a CPU set to aligned accesses must align wider accesses). */
static void test_operands(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *cpu;
        uint8_t aligned;
        bool words;
        const char *name;
    } cases[] = {
        { ANVIL_ARCH_X86_64, NULL, 0, true, "x86-64" },          { ANVIL_ARCH_X86_64, NULL, 8, false, "x86-64 with aligned accesses" },
        { ANVIL_ARCH_X86, "i386", 0, false, "the 386" },          { ANVIL_ARCH_X86, "i486", 0, true, "the 486" },
        { ANVIL_ARCH_PPC64LE, "power7", 0, false, "ppc64le POWER7" }, { ANVIL_ARCH_PPC64LE, "power8", 0, true, "ppc64le POWER8" },
        { ANVIL_ARCH_PPC64, "power7", 0, true, "ppc64 POWER7" },  { ANVIL_ARCH_M68K, "68000", 0, false, "the 68000" },
        { ANVIL_ARCH_M68K, "68020", 0, true, "the 68020" },
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        CHECK(!cases[c].cpu || anvil_ctx_set_cpu_by_name(ctx, cases[c].cpu) == ANVIL_OK, "%s: the CPU model", cases[c].name);
        if (cases[c].aligned)
            anvil_test_set_aligned_access_bytes(ctx, cases[c].aligned);
        anvil_module_t *mod = anvil_module_create(ctx, "operands");
        anvil_type_t *field = anvil_type_array(ctx, anvil_type_i8(ctx), 8);
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_func_t *func = anvil_func_create(mod, "f", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *total = anvil_const_symbol_addr(anvil_module_add_global(mod, "total", field, ANVIL_LINK_INTERNAL));
        anvil_value_t *amount = anvil_const_symbol_addr(anvil_module_add_global(mod, "amount", field, ANVIL_LINK_INTERNAL));
        anvil_type_t *packed = anvil_type_decimal_packed(ctx, 15, 2);
        anvil_value_t *sum = anvil_build_decimal_add(ctx, total, packed, total, packed, amount, packed, "sum");
        anvil_value_t *order = anvil_build_decimal_compare(ctx, total, packed, amount, packed, "order");
        anvil_build_ret(ctx, anvil_build_add(ctx, sum, order, "result"));
        CHECK(anvil_lower_decimal_ops(mod) == ANVIL_OK && verified(mod) && decimal_calls(func) == 0, "%s: global operands become integers",
              cases[c].name);
        size_t wide = 0;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                wide += (instr->op == ANVIL_OP_LOAD && anvil_type_size(instr->result->type) > 1) ||
                        (instr->op == ANVIL_OP_STORE && anvil_type_size(instr->operands[0]->type) > 1);
        CHECK(cases[c].words ? wide > 0 : wide == 0, "%s: the fields read and written %s", cases[c].name,
              cases[c].words ? "in words" : "a byte at a time");
        char *assembly = NULL;
        size_t length = 0;
        CHECK(anvil_module_codegen(mod, &assembly, &length) == ANVIL_OK && assembly, "%s: the expansion generates code", cases[c].name);
        free(assembly);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    test_hook_required();
    test_expansion();
    test_allocation_failure();
    test_folds();
    test_operands();
    if (failures) {
        fprintf(stderr, "%d decimal lowering check(s) failed\n", failures);
        return 1;
    }
    printf("decimal lowering regression tests passed\n");
    return 0;
}
