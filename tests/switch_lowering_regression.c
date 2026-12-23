/* A switch of many cases lowers to sorted runs (consecutive values with
 * one destination tested as one unsigned range) decided by a balanced
 * tree of compares, on every MachineIR back end: here nine cases in five
 * runs take at most six compares, not nine. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_debug.h"
#include "asm_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

/* switch x [0..5 -> e0..e5], default d; e*: br merge; merge: phi of constants.
 * The switch becomes a table lookup (a default that is code keeps its own
 * path); allocation failure at any point leaves valid IR. */
static bool run_table_case(bool code_default, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "table");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *merge = anvil_block_create(func, "merge"), *fallback = anvil_block_create(func, "fallback"), *cases[6];
    for (int c = 0; c < 6; c++) {
        char name[16];
        snprintf(name, sizeof(name), "case%d", c);
        cases[c] = anvil_block_create(func, name);
    }
    anvil_set_insert_point(ctx, func->entry);
    anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), fallback);
    for (int c = 0; c < 6; c++)
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, c), cases[c]);
    for (int c = 0; c < 6; c++) {
        anvil_set_insert_point(ctx, cases[c]);
        anvil_build_br(ctx, merge);
    }
    anvil_set_insert_point(ctx, fallback);
    anvil_value_t *otherwise = code_default ? anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 3), "code")
                                           : anvil_const_i32(ctx, -1);
    anvil_build_br(ctx, merge);
    anvil_set_insert_point(ctx, merge);
    anvil_value_t *value = anvil_build_phi(ctx, i32, "value");
    for (int c = 0; c < 6; c++)
        anvil_phi_add_incoming(value, anvil_const_i32(ctx, 10 * c + 7), cases[c]);
    anvil_phi_add_incoming(value, otherwise, fallback);
    anvil_build_ret(ctx, value);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_switch_table(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        bool switches = false;
        for (anvil_block_t *b = func->blocks; b; b = b->next)
            switches |= b->last && b->last->op == ANVIL_OP_SWITCH;
        valid &= status == ANVIL_PASS_RUN_CHANGED && !switches;
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "pick.switch.");
        free(assembly);
    }
    if (!valid) {
        fprintf(stderr, "switch table failure: code_default=%d allowance=%zu status=%d error=%s\n", (int)code_default, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* switch x [0..5 -> r0..r5], default d; rk: ret constant (a classifying
 * function): the block returns the looked-up value (a default that is code
 * keeps its own path). */
static bool run_return_case(bool code_default, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "table");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *fallback = anvil_block_create(func, "fallback"), *cases[6];
    for (int c = 0; c < 6; c++) {
        char name[16];
        snprintf(name, sizeof(name), "case%d", c);
        cases[c] = anvil_block_create(func, name);
    }
    anvil_set_insert_point(ctx, func->entry);
    anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), fallback);
    for (int c = 0; c < 6; c++)
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, c + 2), cases[c]);
    for (int c = 0; c < 6; c++) {
        anvil_set_insert_point(ctx, cases[c]);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 3 * c + 1));
    }
    anvil_set_insert_point(ctx, fallback);
    anvil_build_ret(ctx, code_default ? anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 9), "code")
                                      : anvil_const_i32(ctx, -1));
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_switch_table(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        bool switches = false;
        for (anvil_block_t *b = func->blocks; b; b = b->next)
            switches |= b->last && b->last->op == ANVIL_OP_SWITCH;
        valid &= status == ANVIL_PASS_RUN_CHANGED && !switches;
    }
    if (!valid) {
        fprintf(stderr, "switch return table failure: code_default=%d allowance=%zu status=%d error=%s\n", (int)code_default, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* switch on a 64-bit selector, 5 -> one, 2^40 -> two, default zero: where
 * the GPRs hold 32 bits the selector is a word pair, and each case compares
 * both words (the high word decides 2^40); every target lowers it. */
static void test_wide_selector(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86, ANVIL_ARCH_PPC32, ANVIL_ARCH_S390, ANVIL_ARCH_X86_64, ANVIL_ARCH_ARM64,
                                          ANVIL_ARCH_PPC64, ANVIL_ARCH_ZARCH, ANVIL_ARCH_M68K};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "wide");
        anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i64};
        anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *one = anvil_block_create(func, "one"), *two = anvil_block_create(func, "two"), *other = anvil_block_create(func, "other");
        anvil_set_insert_point(ctx, func->entry);
        anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), other);
        anvil_switch_add_case(dispatch, anvil_const_i64(ctx, 5), one);
        anvil_switch_add_case(dispatch, anvil_const_i64(ctx, INT64_C(1) << 40), two);
        anvil_set_insert_point(ctx, one);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, two);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        anvil_set_insert_point(ctx, other);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        char *assembly = NULL;
        size_t length = 0;
        char message[96];
        snprintf(message, sizeof(message), "arch %d: a switch on a 64-bit selector lowers", (int)arches[a]);
        CHECK(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
        if (!assembly)
            fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* switch on a u64 selector with cases 0, 1, 2 and 2^64 - 1, default 9:
 * the cases' span (2^64) is too wide for a table, whatever it wraps to in
 * 64 bits, so the switch stays one. */
static void test_full_range_cases(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "full");
    anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
    anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, u32, &u64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *other = anvil_block_create(func, "other");
    anvil_set_insert_point(ctx, func->entry);
    anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), other);
    static const uint64_t values[] = {0, 1, 2, UINT64_MAX};
    for (int c = 0; c < 4; c++) {
        anvil_block_t *target = anvil_block_create(func, "case");
        anvil_switch_add_case(dispatch, anvil_const_u64(ctx, values[c]), target);
        anvil_set_insert_point(ctx, target);
        anvil_build_ret(ctx, anvil_const_u32(ctx, (uint32_t)c + 1));
    }
    anvil_set_insert_point(ctx, other);
    anvil_build_ret(ctx, anvil_const_u32(ctx, 9));
    CHECK(anvil_pass_switch_table(func) == ANVIL_PASS_RUN_UNCHANGED && func->entry->last->op == ANVIL_OP_SWITCH,
          "cases spanning the whole 64-bit range make no table");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    test_wide_selector();
    test_full_range_cases();
    for (int code_default = 0; code_default < 2; code_default++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 400 && !completed; allowance++)
            if (!run_return_case(code_default != 0, allowance, &completed))
                failures++;
        CHECK(completed, "switch return table: the rewrite completes once allocation succeeds");
    }
    for (int code_default = 0; code_default < 2; code_default++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 400 && !completed; allowance++)
            if (!run_table_case(code_default != 0, allowance, &completed))
                failures++;
        CHECK(completed, "switch table: the rewrite completes once allocation succeeds");
    }
    static const struct {
        anvil_arch_t arch;
        const char *compare; /* NULL: lowering only */
    } targets[] = {
        {ANVIL_ARCH_X86_64, "\tcmp"}, {ANVIL_ARCH_X86, "\tcmp"}, {ANVIL_ARCH_ARM64, "\tcmp"},
        {ANVIL_ARCH_PPC64LE, "\tcmp"}, {ANVIL_ARCH_ZARCH, NULL},
    };
    static const struct {
        int value;
        int target;
    } cases[] = {{2, 0}, {0, 0}, {1, 0}, {3, 0}, {10, 1}, {21, 2}, {20, 2}, {100, 3}, {-5, 4}};
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "SWITCH");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32};
        anvil_func_t *func = anvil_func_create(module, "SWITCH", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *blocks[5], *otherwise = anvil_block_create(func, "otherwise");
        for (int b = 0; b < 5; b++) {
            char name[16];
            snprintf(name, sizeof(name), "dest%d", b);
            blocks[b] = anvil_block_create(func, name);
        }
        anvil_set_insert_point(ctx, func->entry);
        anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), otherwise);
        for (size_t c = 0; dispatch && c < sizeof(cases) / sizeof(cases[0]); c++)
            anvil_switch_add_case(dispatch, anvil_const_i32(ctx, cases[c].value), blocks[cases[c].target]);
        for (int b = 0; b < 5; b++) {
            anvil_set_insert_point(ctx, blocks[b]);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 100 + b));
        }
        anvil_set_insert_point(ctx, otherwise);
        anvil_build_ret(ctx, anvil_const_i32(ctx, -1));
        char *assembly = NULL;
        size_t length = 0;
        bool built = dispatch && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        size_t compares = built && targets[t].compare ? count_lines(assembly, targets[t].compare, NULL) : 0;
        char message[128];
        snprintf(message, sizeof(message), "arch %d: nine cases in five runs take at most six compares (%zu)", (int)targets[t].arch, compares);
        bool ok = built && (!targets[t].compare || (compares >= 1 && compares <= 6));
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    if (failures) {
        fprintf(stderr, "switch_lowering_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("switch_lowering_regression: all checks passed\n");
    return 0;
}
