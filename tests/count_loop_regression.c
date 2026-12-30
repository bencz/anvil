/* Counted loops whose index only addresses invariant bases count up to
 * zero (ANVIL_PASS_LOOP_STRENGTH), and every target branches on the
 * increment's own result: no compare is left in the loop. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_debug.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_mainframe_mir.h"
#include "asm_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef enum { COPY_PLUS_ONE, INDEX_STORED, UNBOUNDED_STEP } loop_shape_t;

/* for (i = start; i < n; i++) out[i] = in[i] + 1   (COPY_PLUS_ONE)
 * the same storing i itself                       (INDEX_STORED: stays)
 * for (i = 0; i != n; i += 2) out[i] = in[i] + 1  (UNBOUNDED_STEP) */
static anvil_func_t *build_loop(anvil_ctx_t *ctx, anvil_module_t **module, loop_shape_t shape, int64_t start)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *element = index;
    *module = anvil_module_create(ctx, "count");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), anvil_type_ptr(ctx, element), index};
    anvil_func_t *func = anvil_func_create(*module, "copy", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *out = anvil_func_get_param(func, 0), *in = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_value_t *first = arch->ptr_size == 8 ? anvil_const_i64(ctx, start) : anvil_const_i32(ctx, (int32_t)start);
    anvil_value_t *step = arch->ptr_size == 8 ? anvil_const_i64(ctx, shape == UNBOUNDED_STEP ? 2 : 1)
                                              : anvil_const_i32(ctx, shape == UNBOUNDED_STEP ? 2 : 1);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, index, "i");
    anvil_value_t *more = shape == UNBOUNDED_STEP ? anvil_build_cmp_ne(ctx, i, n, "more") : anvil_build_cmp_lt(ctx, i, n, "more");
    anvil_build_br_cond(ctx, more, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *source = anvil_build_gep(ctx, element, in, &i, 1, "source");
    anvil_value_t *target = anvil_build_gep(ctx, element, out, &i, 1, "target");
    anvil_value_t *value = shape == INDEX_STORED ? i : anvil_build_add(ctx, anvil_build_load(ctx, element, source, "x"), step, "y");
    anvil_build_store(ctx, value, target);
    anvil_value_t *next = anvil_build_add(ctx, i, step, "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, first, func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    return func;
}

static anvil_instr_t *header_test(anvil_func_t *func)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        if (block->name && strcmp(block->name, "header") == 0 && block->last && block->last->op == ANVIL_OP_BR_COND)
            return block->last->operands[0]->data.instr;
    return NULL;
}

static void test_transform(void)
{
    for (loop_shape_t shape = COPY_PLUS_ONE; shape <= UNBOUNDED_STEP; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = NULL;
        anvil_func_t *func = build_loop(ctx, &module, shape, 3);
        anvil_pass_result_t status = anvil_pass_loop_strength(func);
        anvil_instr_t *test = header_test(func);
        char error[256] = {0};
        bool valid = anvil_func_verify(func, error, sizeof(error));
        bool counted = test && test->op == ANVIL_OP_CMP_NE && test->operands[1]->kind == ANVIL_VAL_CONST_INT && test->operands[1]->data.i == 0;
        char message[128];
        snprintf(message, sizeof(message), "shape %d %s count to zero", (int)shape, shape == INDEX_STORED ? "must not" : "must");
        CHECK(valid && counted == (shape != INDEX_STORED) && (status == ANVIL_PASS_RUN_CHANGED) == (shape != INDEX_STORED), message);
        if (counted && shape == COPY_PLUS_ONE) {
            /* The entry keeps i < n: the counter starts at 3 < n ? 3 - n : 0. */
            bool guarded = false;
            for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
                guarded |= instr->op == ANVIL_OP_SELECT;
            CHECK(guarded, "the counter's start keeps the original entry test");
        }
        if (!valid)
            fprintf(stderr, "verifier: %s\n", error);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *increment;  /* the counter's increment ... */
    const char *branch;     /* ... and, on the next line, the branch */
} target_case_t;

static const target_case_t targets[] = {
    {ANVIL_ARCH_X86_64, 0, "\taddq $1, %", "\tjne "},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "\taddl $1, %", "\tjne "},
    {ANVIL_ARCH_ARM64, 0, "\tadd x", "\tcbnz x"},
    /* PowerPC: the counter only counts once the streams took the
     * addresses: CTR (bdnz), update-form accesses (lwzu, stwu). */
    {ANVIL_ARCH_PPC64LE, 0, "\tstdu ", "\tbdnz "},
    {ANVIL_ARCH_PPC32, 0, "\tstwu ", "\tbdnz "},
};

/* Some line starting with `first` reaches one starting with `second`
 * within three lines, with no compare between (moves may be). */
static bool adjacent(const char *text, const char *first, const char *second)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (strncmp(line, first, strlen(first)) != 0)
            continue;
        const char *next = strchr(line, '\n');
        for (int step = 0; next && step < 3; step++, next = strchr(next + 1, '\n')) {
            const char *candidate = next + 1;
            if (strncmp(candidate, second, strlen(second)) == 0)
                return true;
            if (strncmp(candidate, "\tcmp", 4) == 0 || strncmp(candidate, "\ttest", 5) == 0)
                break;
        }
    }
    return false;
}

static void test_targets(void)
{
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        if (targets[t].cpu)
            anvil_ctx_set_cpu(ctx, targets[t].cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = NULL;
        build_loop(ctx, &module, COPY_PLUS_ONE, 0);
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[128];
        snprintf(message, sizeof(message), "arch %d branches on the counter's increment", (int)targets[t].arch);
        CHECK(generated && adjacent(assembly, targets[t].increment, targets[t].branch), message);
        if (generated && !adjacent(assembly, targets[t].increment, targets[t].branch))
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* base = &p[16] (a constant offset, kept as base + 16 by the lowerers)
 * indexed in two sibling blocks: each block computes the address itself,
 * neither may use a register only the other block defined. */
static void test_constant_address_in_sibling_blocks(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC64LE, ANVIL_ARCH_PPC32, ANVIL_ARCH_ZARCH};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_NONE);
        anvil_module_t *module = anvil_module_create(ctx, "siblings");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32, anvil_type_i1(ctx)};
        anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *left = anvil_block_create(func, "left"), *right = anvil_block_create(func, "right");
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *sixteen = anvil_const_i32(ctx, 16);
        anvil_value_t *base = anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &sixteen, 1, "base");
        anvil_build_br_cond(ctx, anvil_func_get_param(func, 2), left, right);
        anvil_value_t *index = anvil_func_get_param(func, 1);
        anvil_set_insert_point(ctx, left);
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, base, &index, 1, "l"), "lv"));
        anvil_set_insert_point(ctx, right);
        anvil_value_t *other = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "other");
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, base, &other, 1, "r"), "rv"));
        char *assembly = NULL;
        size_t length = 0;
        char message[96];
        snprintf(message, sizeof(message), "arch %d lowers a constant address used in sibling blocks", (int)arches[a]);
        CHECK(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* for (u64 i = 0; i < n; i++) out[i] = 0 with a 4-byte element on
 * PowerPC: a pointer stream that starts one element early (update forms)
 * must not compute that start as an unsigned 0 - 1. */
static void test_unsigned_index_stream(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "unsigned_stream");
    anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u64};
    anvil_func_t *func = anvil_func_create(module, "clear", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    /* The loop stays a loop instead of a fill. */
    anvil_func_set_loop_idioms(func, false);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_build_store(ctx, anvil_const_u32(ctx, 0), anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &i, 1, "slot"));
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "stwu ") && strstr(assembly, "bdnz ");
    CHECK(ok, "an unsigned-index stream on PowerPC compiles to update-form stores and a CTR loop");
    if (!ok)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < n; i++) s += 3 on z/Architecture: the counter only
 * counts, so the loop ends in BRCTG. */
static void test_systemz_branch_on_count(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "brctg");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i64), i64};
    anvil_func_t *func = anvil_func_create(module, "steps", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *out = anvil_func_get_param(func, 0);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i64, "i"), *sum = anvil_build_phi(ctx, i64, "sum");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *grown = anvil_build_add(ctx, anvil_build_mul(ctx, sum, anvil_const_i64(ctx, 3), "tripled"), anvil_const_i64(ctx, 1), "grown");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(sum, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(sum, grown, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_store(ctx, sum, out);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "BRCTG ");
    CHECK(ok, "a pure counter loop on z/Architecture ends in BRCTG");
    if (!ok)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* steps(out, n): j = -n; do { s = s * 3 + 1; } while (++j != 0), counted
 * in the target's counter (PowerPC CTR, SystemZ BRCTG), which takes n
 * itself where j starts as -n: no negation printed. */
static void test_bottom_tested_counter_loop(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *branch, *negation;
    } targets[] = {{ANVIL_ARCH_PPC32, "bdnz ", "\tneg "}, {ANVIL_ARCH_PPC64, "bdnz ", "\tneg "}, {ANVIL_ARCH_PPC64LE, "bdnz ", "\tneg "},
                   {ANVIL_ARCH_ZARCH, "BRCTG ", " LC"}};
    for (size_t at = 0; at < sizeof(targets) / sizeof(targets[0]); at++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[at].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "bottom");
        bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
        anvil_type_t *count = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
        anvil_value_t *zero = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0), *one = wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1);
        anvil_value_t *three = wide ? anvil_const_i64(ctx, 3) : anvil_const_i32(ctx, 3);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, count), count};
        anvil_func_t *func = anvil_func_create(module, "steps", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *first = anvil_build_neg(ctx, anvil_func_get_param(func, 1), "first");
        anvil_build_br(ctx, body);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *j = anvil_build_phi(ctx, count, "j"), *sum = anvil_build_phi(ctx, count, "sum");
        anvil_value_t *grown = anvil_build_add(ctx, anvil_build_mul(ctx, sum, three, "tripled"), one,
                                               "grown");
        anvil_value_t *next = anvil_build_add(ctx, j, one, "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next, zero, "more"), body, exit);
        anvil_phi_add_incoming(j, first, func->entry);
        anvil_phi_add_incoming(j, next, body);
        anvil_phi_add_incoming(sum, zero, func->entry);
        anvil_phi_add_incoming(sum, grown, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_store(ctx, grown, anvil_func_get_param(func, 0));
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, targets[at].branch) &&
                  !strstr(assembly, targets[at].negation);
        char message[160];
        snprintf(message, sizeof(message), "arch %d: a counter starting at -n counts n in the target's counter", (int)targets[at].arch);
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* while (i < n && v[i] < 100) i++;  as unsimplified code builds it: the
 * header's i < n branches to the second test or to the merge block, both
 * inside the loop, so a false i < n does not leave it by itself: no
 * counting to zero (the index's value at the exit is not n). */
static void test_header_test_must_leave_the_loop(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "and_merge");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i16 = anvil_type_i16(ctx), *i1 = anvil_type_i1(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i16), i32};
    anvil_func_t *func = anvil_func_create(module, "run_below", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *cond = anvil_block_create(func, "cond"), *rhs = anvil_block_create(func, "rhs"), *merge = anvil_block_create(func, "merge"),
                  *body = anvil_block_create(func, "body"), *done = anvil_block_create(func, "done");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, cond);
    anvil_set_insert_point(ctx, cond);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 1), "lt"), rhs, merge);
    anvil_set_insert_point(ctx, rhs);
    anvil_value_t *element = anvil_build_load(ctx, i16, anvil_build_gep(ctx, i16, anvil_func_get_param(func, 0), &i, 1, "at"), "v");
    anvil_value_t *small = anvil_build_cmp_lt(ctx, anvil_build_sext(ctx, element, i32, "w"), anvil_const_i32(ctx, 100), "small");
    anvil_build_br(ctx, merge);
    anvil_set_insert_point(ctx, merge);
    anvil_value_t *go = anvil_build_phi(ctx, i1, "go");
    anvil_phi_add_incoming(go, anvil_const_i1(ctx, false), cond);
    anvil_phi_add_incoming(go, small, rhs);
    anvil_build_br_cond(ctx, go, body, done);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, cond);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, i);
    anvil_pass_result_t status = anvil_pass_loop_strength(func);
    char error[256] = {0};
    CHECK(status == ANVIL_PASS_RUN_UNCHANGED && anvil_func_verify(func, error, sizeof(error)),
          "a header test whose false edge stays in the loop is no counted-loop test");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < n; i++) out[i] = (u64)in[i] (f32) on ppc64: the
 * conversion is printed as a helper call, which clobbers CTR: the loop
 * keeps its counter in a general register. */
static void test_helper_call_keeps_ctr_free(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "helper");
    anvil_type_t *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx), *f32 = anvil_type_f32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u64), anvil_type_ptr(ctx, f32), i64};
    anvil_func_t *func = anvil_func_create(module, "convert", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_build_load(ctx, f32, anvil_build_gep(ctx, f32, anvil_func_get_param(func, 1), &i, 1, "src"), "x");
    anvil_build_store(ctx, anvil_build_fptoui(ctx, x, u64, "y"), anvil_build_gep(ctx, u64, anvil_func_get_param(func, 0), &i, 1, "dst"));
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool calls = generated && strstr(assembly, "\tbl ");
    CHECK(generated && (!calls || !strstr(assembly, "bdnz")), "a loop whose body calls a helper does not count in CTR");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Whether every call of `callee` in `assembly` sits between `mfctr %r0`
 * and a D-form store of r0 before it, and a D-form load of r0 and `mtctr
 * %r0` after it (past the `nop` a 64-bit call leaves for the TOC). */
static bool calls_keep_ctr(const char *assembly, const char *callee)
{
    char call[64];
    snprintf(call, sizeof(call), "\tbl %s\n", callee);
    size_t calls = 0;
    for (const char *at = strstr(assembly, call); at; at = strstr(at + 1, call)) {
        const char *lines[2];
        const char *line = at;
        for (int back = 1; back >= 0; back--) {
            if (line == assembly)
                return false;
            const char *start = line - 1;
            while (start > assembly && start[-1] != '\n')
                start--;
            lines[back] = line = start;
        }
        const char *after = strchr(at + 1, '\n') + 1;
        if (strncmp(after, "\tnop\n", 5) == 0)
            after += 5;
        const char *restore = strchr(after, '\n') + 1;
        bool stored = strncmp(lines[1], "\tstd %r0, ", 10) == 0 || strncmp(lines[1], "\tstw %r0, ", 10) == 0;
        bool loaded = strncmp(after, "\tld %r0, ", 9) == 0 || strncmp(after, "\tlwz %r0, ", 10) == 0;
        if (strncmp(lines[0], "\tmfctr %r0\n", 11) != 0 || !stored || !loaded || strncmp(restore, "\tmtctr %r0\n", 11) != 0)
            return false;
        calls++;
    }
    return calls > 0;
}

/* for (i = 0; i < n; i++) { if (!p[i]) rare(); p[i] += 1; } with the call
 * on a cold path: laid out after the loop, it jumps back into it.  The
 * loop counts in CTR on every PowerPC variant, and the cold path keeps CTR
 * in the frame across its call (calls_keep_ctr), also with two calls in the
 * cold block, with a 40000-byte local array (the slot stays in the D form's
 * reach of r1) and with a dynamic allocation (a frame pointer: the slot
 * sits next to r31's). */
enum { COLD_PLAIN, COLD_TWO_CALLS, COLD_LARGE_FRAME, COLD_FRAME_POINTER, COLD_SHAPES };

static void test_cold_call_saves_ctr(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        for (int shape = 0; shape < COLD_SHAPES; shape++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "cold");
            anvil_type_t *index = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
            anvil_type_t *i8 = anvil_type_i8(ctx);
            anvil_type_t *params[] = {anvil_type_ptr(ctx, index), index};
            anvil_func_t *rare = anvil_func_declare(module, "rare", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
            anvil_func_t *func = anvil_func_create(module, "bump", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
            anvil_block_t *cold = anvil_block_create(func, "cold"), *join = anvil_block_create(func, "join"), *exit = anvil_block_create(func, "exit");
            anvil_block_set_cold(cold, true);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *zero = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
            anvil_value_t *one = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1);
            anvil_value_t *local = NULL;
            if (shape == COLD_LARGE_FRAME)
                local = anvil_build_alloca(ctx, anvil_type_array(ctx, i8, 40000), "local");
            else if (shape == COLD_FRAME_POINTER)
                local = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(func, 1), "local");
            if (local)
                anvil_build_store(ctx, anvil_const_i8(ctx, 1), local);
            anvil_build_br(ctx, header);
            anvil_set_insert_point(ctx, header);
            anvil_value_t *i = anvil_build_phi(ctx, index, "i");
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
            anvil_set_insert_point(ctx, body);
            anvil_value_t *slot = anvil_build_gep(ctx, index, anvil_func_get_param(func, 0), &i, 1, "slot");
            anvil_value_t *x = anvil_build_load(ctx, index, slot, "x");
            anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, x, zero, "zero"), cold, join);
            anvil_set_insert_point(ctx, cold);
            anvil_value_t *ignored = NULL;
            anvil_build_call_checked(ctx, anvil_func_get_value(rare), NULL, 0, "", &ignored);
            if (shape == COLD_TWO_CALLS)
                anvil_build_call_checked(ctx, anvil_func_get_value(rare), NULL, 0, "", &ignored);
            anvil_build_br(ctx, join);
            anvil_set_insert_point(ctx, join);
            anvil_value_t *bumped = anvil_build_add(ctx, anvil_build_load(ctx, index, slot, "y"), one, "z");
            if (local)
                bumped = anvil_build_add(ctx, bumped, anvil_build_zext(ctx, anvil_build_load(ctx, i8, local, "l"), index, "lw"), "z2");
            anvil_build_store(ctx, bumped, slot);
            anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
            anvil_build_br(ctx, header);
            anvil_phi_add_incoming(i, zero, func->entry);
            anvil_phi_add_incoming(i, next, join);
            anvil_set_insert_point(ctx, exit);
            anvil_build_ret_void(ctx);
            char *assembly = NULL;
            size_t length = 0;
            bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            char message[160];
            snprintf(message, sizeof(message), "PowerPC variant %zu, shape %d: a loop with calls on a cold path counts in CTR, kept across each call", a, shape);
            CHECK(generated && strstr(assembly, "bdnz") && calls_keep_ctr(assembly, "rare"), message);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* A counter loop entered from two blocks: the one defining the counter,
 * and a cold one laid out after the loop that calls a function first (which
 * clobbers CTR on PowerPC). The loop does not count in CTR. */
static void test_second_entry_keeps_ctr_free(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("entered_twice");
    anvil_mir_block_t entry = anvil_mir_current_block(fn), loop = anvil_mir_add_block(fn, "loop"), exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_block_t cold = anvil_mir_add_block(fn, "cold");
    anvil_mir_vreg_t flag = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), j = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), zero = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t enter = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t test_flag[] = {flag, zero}, step[] = {j, one}, test_j[] = {j, zero};
    bool built = anvil_mir_set_live_in(fn, flag, true) && anvil_mir_set_fixed_reg(fn, flag, 3) && anvil_mir_set_current_block(fn, entry) &&
                 anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, j, -100) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) &&
                 anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, zero, 0) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, enter, test_flag, 2) &&
                 anvil_mir_add_cond_branch(fn, enter, loop, cold) && anvil_mir_set_current_block(fn, loop) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, j, step, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, test_j, 2) &&
                 anvil_mir_add_cond_branch(fn, more, loop, exit) && anvil_mir_set_current_block(fn, exit) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(fn, cold) &&
                 anvil_mir_set_block_cold(fn, cold, true) && anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "rare", ANVIL_CC_SYSV, false, 0) &&
                 anvil_mir_add_branch(fn, loop);
    char *text = NULL;
    size_t length = 0;
    bool emitted = built && anvil_ppc_regalloc_mir(fn, ANVIL_PPC_VARIANT_PPC64) && anvil_ppc_emit_mir(fn, ANVIL_PPC_VARIANT_PPC64, &text, &length);
    CHECK(emitted && strstr(text, "\tbl ") && !strstr(text, "bdnz"), "a counter loop also entered by a cold path that calls does not count in CTR");
    free(text);
    anvil_mir_func_destroy(fn);
}

/* Counter loops whose counter's definition does not run right before
 * each entry: (0) two loops in a row with both counters defined in the
 * entry, so the second's CTR would be set before the first loop runs (only
 * the first counts in CTR); (1) a loop inside an outer loop whose counter is
 * defined before the outer loop, so the outer loop enters it again past the
 * definition (it does not count in CTR). */
static void test_counter_definition_before_every_entry(void)
{
    for (int run = 0; run < 3; run++) {
        /* Shapes 0 and 1 on PowerPC, shape 1 on z/Architecture (which
         * counts in the counter's own register, BRCTG). */
        int shape = run == 0 ? 0 : 1;
        bool mainframe = run == 2;
        anvil_mir_func_t *fn = anvil_mir_func_create("definitions");
        anvil_mir_block_t entry = anvil_mir_current_block(fn), first = anvil_mir_add_block(fn, "first");
        anvil_mir_block_t second = anvil_mir_add_block(fn, "second"), exit = anvil_mir_add_block(fn, "exit");
        anvil_mir_vreg_t flag = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), i = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t j = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t zero = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), enter = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t more_i = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), more_j = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t test_flag[] = {flag, zero}, step_i[] = {i, one}, test_i[] = {i, zero}, step_j[] = {j, one}, test_j[] = {j, zero};
        bool built = anvil_mir_set_live_in(fn, flag, true) && anvil_mir_set_fixed_reg(fn, flag, 3) && anvil_mir_set_current_block(fn, entry) &&
                     anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, zero, 0) &&
                     anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, j, -100);
        if (shape == 0) {
            /* entry -> first (i counts) -> second (j counts) -> exit. */
            built = built && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, i, -50) && anvil_mir_add_branch(fn, first) &&
                    anvil_mir_set_current_block(fn, first) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, i, step_i, 2) &&
                    anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more_i, test_i, 2) && anvil_mir_add_cond_branch(fn, more_i, first, second);
        } else {
            /* entry -> first (the outer loop's header) -> second (j counts)
             * -> again (back to first, or out). */
            built = built && anvil_mir_add_branch(fn, first) && anvil_mir_set_current_block(fn, first) && anvil_mir_add_branch(fn, second);
        }
        anvil_mir_block_t again = shape == 0 ? exit : anvil_mir_add_block(fn, "again");
        built = built && anvil_mir_set_current_block(fn, second) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, j, step_j, 2) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more_j, test_j, 2) && anvil_mir_add_cond_branch(fn, more_j, second, again) &&
                anvil_mir_set_current_block(fn, exit) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        if (shape == 1)
            built = built && anvil_mir_set_current_block(fn, again) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, enter, test_flag, 2) &&
                    anvil_mir_add_cond_branch(fn, enter, first, exit);
        char *text = NULL;
        size_t length = 0;
        bool emitted = built && (mainframe ? anvil_mainframe_regalloc_mir(fn, ANVIL_MAINFRAME_VARIANT_ZARCH) &&
                                                 anvil_mainframe_emit_mir(fn, ANVIL_MAINFRAME_VARIANT_ZARCH, &text, &length)
                                           : anvil_ppc_regalloc_mir(fn, ANVIL_PPC_VARIANT_PPC64) &&
                                                 anvil_ppc_emit_mir(fn, ANVIL_PPC_VARIANT_PPC64, &text, &length));
        const char *branch = mainframe ? "BRCT" : "bdnz";
        size_t counted = emitted ? count_occurrences(text, branch) : 0;
        CHECK(emitted && counted == (shape == 0 ? 1u : 0u), shape == 0 ? "of two counter loops in a row, only the first counts in CTR"
                                                                        : "a counter loop an outer loop enters again past its counter's definition does not count down");
        free(text);
        anvil_mir_func_destroy(fn);
    }
}

/* while (s[i]) i++; return i: on targets whose accesses advance their base
 * the index lives on as a pointer (PowerPC lbzu, ARM64 pre-index), the
 * length is the pointer's distance; no constant is left in the loop. */
static void test_pointer_walk(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *access;
        const char *absent;
    } walks[] = {
        {ANVIL_ARCH_PPC64LE, "\tlbzu ", "\tli "},
        {ANVIL_ARCH_PPC32, "\tlbzu ", "\tli "},
        {ANVIL_ARCH_ARM64, ", #1]!", "\tmov w"},
    };
    for (size_t w = 0; w < sizeof(walks) / sizeof(walks[0]); w++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(walks[w].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx), *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx);
        anvil_module_t *module = anvil_module_create(ctx, "walk");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i8)};
        anvil_func_t *func = anvil_func_create(module, "length", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i");
        anvil_value_t *c = anvil_build_load(ctx, i8, anvil_build_gep(ctx, i8, anvil_func_get_param(func, 0), &i, 1, "at"), "c");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, c, anvil_const_i8(ctx, 0), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *one = arch->ptr_size == 8 ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1);
        anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
        anvil_set_no_wrap(next, true);
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, arch->ptr_size == 8 ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, arch->ptr_size == 8 ? anvil_build_trunc(ctx, i, i32, "length") : i);
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, walks[w].access);
        /* The loop: from its label to the branch back. */
        const char *loop = ok ? strstr(assembly, walks[w].access) : NULL;
        const char *start = loop;
        while (ok && start > assembly && !(start[0] == '\n' && start[1] == '.'))
            start--;
        const char *end = loop ? strstr(loop, "\n.L") : NULL;
        for (const char *line = start; ok && line && end && line < end; line = strchr(line + 1, '\n'))
            ok = strncmp(line + 1, walks[w].absent, strlen(walks[w].absent)) != 0;
        char message[128];
        snprintf(message, sizeof(message), "arch %d: the walk advances its pointer in the access, no constant in the loop", (int)walks[w].arch);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The block of `assembly` holding `at`: from the label before it to the
 * next label.  *end receives the stop. */
static const char *block_around(const char *assembly, const char *at, const char **end)
{
    const char *start = at;
    while (start > assembly && !(start[0] == '\n' && start[1] == '.'))
        start--;
    *end = strstr(at, "\n.L");
    if (!*end)
        *end = at + strlen(at);
    return start;
}

/* The loop of `assembly` holding `marker` (NULL when absent). */
static const char *loop_around(const char *assembly, const char *marker, const char **end)
{
    const char *at = assembly ? strstr(assembly, marker) : NULL;
    return at ? block_around(assembly, at, end) : NULL;
}

static bool loop_lacks(const char *start, const char *end, const char *text)
{
    for (const char *line = start; line && line < end; line = strchr(line + 1, '\n'))
        if (strncmp(line + 1, text, strlen(text)) == 0)
            return false;
    return true;
}

/* for (i = 0; i < n; i++) x ^= p[i] on a target with counter branches: the
 * byte index becomes a pointer stream so the counter is a pure counter
 * (PowerPC lbzu + bdnz, no index add or compare); signed bytes compared only
 * for equality load without a sign extension. */
static void test_counted_stream_frees_counter(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_PPC64LE, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC32};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_u64(ctx) : anvil_type_u32(ctx), *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx);
        anvil_module_t *module = anvil_module_create(ctx, "stream");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i8), index, i8};
        anvil_func_t *func = anvil_func_create(module, "count_bytes", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i"), *total = anvil_build_phi(ctx, i32, "total");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *c = anvil_build_load(ctx, i8, anvil_build_gep(ctx, i8, anvil_func_get_param(func, 0), &i, 1, "at"), "c");
        anvil_value_t *same = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, c, anvil_func_get_param(func, 2), "same"), i32, "hit");
        anvil_value_t *sum = anvil_build_add(ctx, total, same, "sum");
        anvil_value_t *next = anvil_build_add(ctx, i, arch->ptr_size == 8 ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, arch->ptr_size == 8 ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0), func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(total, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(total, sum, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, total);
        char *assembly = NULL;
        size_t length = 0;
        const char *end = NULL;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        /* The function's only loop: its text up to the end. */
        const char *loop = built ? strstr(assembly, "\tlbzu ") : NULL;
        end = loop ? loop + strlen(loop) : NULL;
        char message[160];
        snprintf(message, sizeof(message), "arch %d: the byte stream advances in lbzu and the loop ends in bdnz", (int)arches[a]);
        CHECK(loop && strstr(loop, "\tbdnz ") && loop_lacks(loop, end, "\taddic"), message);
        snprintf(message, sizeof(message), "arch %d: a byte compared only for equality loads without extsb", (int)arches[a]);
        CHECK(built && loop_lacks(assembly, assembly + strlen(assembly), "\textsb"), message);
        if (!(loop && strstr(loop, "\tbdnz ")) && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Whether some instruction's result is named `name`. */
static bool has_named_value(const anvil_func_t *func, const char *name)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->result && instr->result->name && strcmp(instr->result->name, name) == 0)
                return true;
    return false;
}

/* out[2 * i] = s[i] >> 4 for an unsigned 32-bit i, the loop counted by
 * another value (c from -m up to zero) and i read after it (m == 0 skips
 * the loop): the shape of runtime unrolling's copies.  Where streams
 * replace i's indexes (on a 32-bit target whose accesses advance their
 * own base), i is rebuilt from a stream after the loop, converted from the
 * pointer-sized integer by a bitcast.  The module compiles on every
 * target. */
static void test_stream_counter_read_after(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "phi_reader");
        anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx), *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), i32, anvil_type_ptr(ctx, u8)};
        anvil_func_t *func = anvil_func_create(module, "spread", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *source = anvil_func_get_param(func, 0), *m = anvil_func_get_param(func, 1), *out = anvil_func_get_param(func, 2);
        anvil_block_t *preheader = anvil_block_create(func, "preheader"), *header = anvil_block_create(func, "header");
        anvil_block_t *body = anvil_block_create(func, "body"), *after = anvil_block_create(func, "after");
        anvil_block_t *skip = anvil_block_create(func, "skip"), *join = anvil_block_create(func, "join");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, m, anvil_const_i32(ctx, 0), "empty"), skip, preheader);
        anvil_set_insert_point(ctx, preheader);
        anvil_value_t *first = anvil_build_sub(ctx, anvil_const_i32(ctx, 0), m, "first");
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *c = anvil_build_phi(ctx, i32, "c"), *i = anvil_build_phi(ctx, u32, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, c, anvil_const_i32(ctx, 0), "more"), body, after);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, source, &i, 1, "from"), "byte");
        anvil_value_t *twice = anvil_build_shl(ctx, i, anvil_const_u32(ctx, 1), "twice");
        anvil_build_store(ctx, anvil_build_shr(ctx, byte, anvil_const_u8(ctx, 4), "high"), anvil_build_gep(ctx, u8, out, &twice, 1, "to"));
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
        anvil_value_t *counted = anvil_build_add(ctx, c, anvil_const_i32(ctx, 1), "counted");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(c, first, preheader);
        anvil_phi_add_incoming(c, counted, body);
        anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), preheader);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, after);
        anvil_value_t *tripled = anvil_build_mul(ctx, i, anvil_const_u32(ctx, 3), "tripled");
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, skip);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_value_t *result = anvil_build_phi(ctx, u32, "result");
        anvil_phi_add_incoming(result, tripled, after);
        anvil_phi_add_incoming(result, anvil_const_u32(ctx, 99), skip);
        anvil_build_ret(ctx, result);
        char *assembly = NULL;
        size_t length = 0;
        char message[160];
        snprintf(message, sizeof(message), "arch %d: a stream's counter read after the loop compiles", (int)arch);
        CHECK(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
        const anvil_arch_info_t *info = anvil_ctx_get_arch_info(ctx);
        snprintf(message, sizeof(message), "arch %d: the counter is rebuilt from a stream (stream.iv)", (int)arch);
        /* Where a stream replaced i's indexes; m68k's runtime-unrolled copies
         * keep them (no counter branch converges them, and the rest loop's i
         * starts at the copies' distance, not provably exact: R346). */
        bool streamed = has_named_value(func, "stream");
        CHECK(!(info->address_increments && info->ptr_size == 4 && streamed) || has_named_value(func, "stream.iv"), message);
        snprintf(message, sizeof(message), "arch %d: a 32-bit target with counter branches streams the loop", (int)arch);
        CHECK(!(info->address_increments && info->ptr_size == 4 && info->counter_branches) || streamed, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* for (j = s; j <= n; j += k) p[j] = 1 with a 32-bit j and an invariant
 * no-wrap step k: j widens (no extension per iteration) and the stored
 * constant leaves the loop. */
static void test_invariant_step_widens(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *store, *extension, *constant;
    } cases[] = {
        {ANVIL_ARCH_PPC64LE, "\tstbx ", "\textsw", "\tli "},
        {ANVIL_ARCH_ARM64, "\tstrb ", "\tsxtw", "\tmov w"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_type_t *i32 = anvil_type_i32(ctx), *u8 = anvil_type_u8(ctx), *i64 = anvil_type_i64(ctx);
        anvil_module_t *module = anvil_module_create(ctx, "multiples");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), i32, i32, i32};
        anvil_func_t *func = anvil_func_create(module, "mark", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *j = anvil_build_phi(ctx, i32, "j");
        anvil_build_br_cond(ctx, anvil_build_cmp_le(ctx, j, anvil_func_get_param(func, 2), "inside"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *wide = anvil_build_sext(ctx, j, i64, "wide");
        anvil_build_store(ctx, anvil_const_u8(ctx, 1), anvil_build_gep(ctx, u8, anvil_func_get_param(func, 0), &wide, 1, "at"));
        anvil_value_t *next = anvil_build_add(ctx, j, anvil_func_get_param(func, 3), "next");
        anvil_set_no_wrap(next, true);
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(j, anvil_func_get_param(func, 1), func->entry);
        anvil_phi_add_incoming(j, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        const char *end = NULL;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        const char *loop = built ? loop_around(assembly, cases[c].store, &end) : NULL;
        char message[160];
        snprintf(message, sizeof(message), "arch %d: the index widens and the stored constant is hoisted", (int)cases[c].arch);
        CHECK(loop && loop_lacks(loop, end, cases[c].extension) && loop_lacks(loop, end, cases[c].constant), message);
        if (!(loop && loop_lacks(loop, end, cases[c].extension) && loop_lacks(loop, end, cases[c].constant)) && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* for (i = 0, j = n - 1; i < j; i++, j--) swap s[i], s[j]: on a target with
 * counter branches the meeting indexes become a trip count (CTR) and two
 * pointer streams, one walking down (PowerPC lbzu 1(p) / lbzu -1(q),
 * bdnz). */
static void test_meeting_indexes(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "reverse");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i8), i32};
    anvil_func_t *func = anvil_func_create(module, "reverse", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *last = anvil_build_sub(ctx, anvil_build_sext(ctx, anvil_func_get_param(func, 1), i64, "n"), anvil_const_i64(ctx, 1), "last");
    anvil_set_no_wrap(last, true);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i64, "i"), *j = anvil_build_phi(ctx, i64, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, j, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *s = anvil_func_get_param(func, 0);
    anvil_value_t *at_i = anvil_build_gep(ctx, i8, s, &i, 1, "at_i"), *at_j = anvil_build_gep(ctx, i8, s, &j, 1, "at_j");
    anvil_value_t *x = anvil_build_load(ctx, i8, at_i, "x"), *y = anvil_build_load(ctx, i8, at_j, "y");
    anvil_build_store(ctx, y, at_i);
    anvil_build_store(ctx, x, at_j);
    anvil_value_t *up = anvil_build_add(ctx, i, anvil_const_i64(ctx, 1), "up"), *down = anvil_build_sub(ctx, j, anvil_const_i64(ctx, 1), "down");
    anvil_set_no_wrap(up, true);
    anvil_set_no_wrap(down, true);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, up, body);
    anvil_phi_add_incoming(j, last, func->entry);
    anvil_phi_add_incoming(j, down, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool ok = built && strstr(assembly, "\tbdnz ") && strstr(assembly, ", 1(%r") && strstr(assembly, ", -1(%r") && strstr(assembly, "\tlbzu ");
    CHECK(ok, "meeting indexes: a counted loop (bdnz) over two byte streams");
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* fold(p, n): x = (x << 1) ^ p[i] for i < n, then `extra` multiply-adds of x
 * per byte, optimized at O2; how many byte loads the function keeps (one:
 * not unrolled). */
static size_t unrolled_loads(anvil_arch_t arch, anvil_cpu_model_t cpu, int extra)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu != ANVIL_CPU_GENERIC)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
    anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx), *index = wide ? anvil_type_u64(ctx) : u32;
    anvil_module_t *module = anvil_module_create(ctx, "fold");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), index};
    anvil_func_t *func = anvil_func_create(module, "fold", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, index, "i"), *x = anvil_build_phi(ctx, u32, "x");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, anvil_func_get_param(func, 0), &i, 1, "at"), "byte");
    anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_shl(ctx, x, anvil_const_u32(ctx, 1), "shifted"), anvil_build_zext(ctx, byte, u32, "wide"), "mixed");
    for (int k = 0; k < extra; k++)
        mixed = anvil_build_add(ctx, anvil_build_mul(ctx, mixed, anvil_const_u32(ctx, 3 + 2 * (uint32_t)k), "scaled"), x, "mixed");
    anvil_value_t *one = wide ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1), *zero = wide ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0);
    anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, zero, func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(x, anvil_const_u32(ctx, 0), func->entry);
    anvil_phi_add_incoming(x, mixed, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, x);
    size_t loads = 0;
    char error[256] = {0};
    if (anvil_module_optimize(module) == ANVIL_OK && anvil_func_verify(func, error, sizeof(error)))
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                loads += instr->op == ANVIL_OP_LOAD;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return loads;
}

/* Runtime unrolling follows each CPU's loop costs, on every target: a
 * small body gets copies everywhere; a body whose loop control is already
 * under an eighth of it and whose copies would span 24 instructions, or one
 * a small loop buffer would not hold copied, stays. */
static void test_runtime_unroll_policy(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        char message[160];
        snprintf(message, sizeof(message), "arch %d: a small counted loop runs unrolled", (int)arch);
        CHECK(unrolled_loads(arch, ANVIL_CPU_GENERIC, 0) >= 3, message);
    }
    /* Where the copies' span, not the control's share, decides (the
     * 80386's taken branch against a Skylake's free one): four copies of a
     * body of nine, which half the fetch budget holds, two of thirteen. */
    CHECK(unrolled_loads(ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, 3) == 5 && unrolled_loads(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE, 3) == 5,
          "the 80386 and Skylake: four copies of a body of nine");
    CHECK(unrolled_loads(ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, 5) == 3 && unrolled_loads(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE, 5) == 3,
          "the 80386 and Skylake: two copies of a body of thirteen");
    CHECK(unrolled_loads(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE, 6) == 1, "Skylake: a body of fifteen operations stays");
    CHECK(unrolled_loads(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A57, 3) == 1, "Cortex-A57: copies beyond its 16-entry loop buffer stay");
    CHECK(unrolled_loads(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53, 3) >= 3, "Cortex-A53 (no loop buffer, in order) unrolls the same body");
    /* A control already an eighth of a body of seven, but the copies span
     * 24 instructions: four. */
    CHECK(unrolled_loads(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, 2) == 5, "G3: a body of seven, its counter branch one slot, runs four copies");
}

/* Whether `assembly` moves x itself into CTR and then sets a register to
 * -x (`mtctr %rX` then `neg %rJ, %rX`, J possibly X). */
static bool negated_count_moves_source(const char *assembly)
{
    for (const char *at = assembly; at && (at = strstr(at, "\tmtctr %r")); at++) {
        const char *source = at + strlen("\tmtctr ");
        const char *end = strchr(source, '\n');
        size_t length = end ? (size_t)(end - source) : 0;
        if (length == 0 || length >= 16 || strncmp(end + 1, "\tneg %r", strlen("\tneg %r")) != 0)
            continue;
        const char *comma = strchr(end + 1, ',');
        const char *line_end = comma ? strchr(comma, '\n') : NULL;
        if (line_end && comma[1] == ' ' && (size_t)(line_end - (comma + 2)) == length && strncmp(comma + 2, source, length) == 0)
            return true;
    }
    return false;
}

/* x ^= p[i] for i < n on PowerPC (POWER8's loop costs): eight body copies
 * per test, the unrolled loop counting in CTR over one byte stream with
 * offsets (lbzu 8(p), lbz 1..7(p)), then the original loop for the rest.
 * CTR takes the rounds themselves, the copies' counter -rounds being set
 * only for its test before their loop. */
static void test_runtime_unroll(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "fold");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), u64};
    anvil_func_t *func = anvil_func_create(module, "fold", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u64, "i"), *x = anvil_build_phi(ctx, u32, "x");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, anvil_func_get_param(func, 0), &i, 1, "at"), "byte");
    anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_shl(ctx, x, anvil_const_u32(ctx, 1), "shifted"), anvil_build_zext(ctx, byte, u32, "wide"), "mixed");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(x, anvil_const_u32(ctx, 0), func->entry);
    anvil_phi_add_incoming(x, mixed, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, x);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool ok = built && strstr(assembly, "\tlbzu ") && strstr(assembly, ", 4(%r") && strstr(assembly, ", 3(%r") && strstr(assembly, "\tbdnz ");
    /* The copies' counter j = -rounds is read before their loop (its zero
     * test): j is set, and CTR takes rounds itself, not -j through r0. */
    ok = ok && negated_count_moves_source(assembly);
    CHECK(ok, "runtime unrolling: copies over one stream with offsets, counted in CTR from the rounds");
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The number of loops a many-loop case builds: more than the pipeline's
 * iterations, which a pass rewriting one loop per run would outlast. */
static size_t loops_past_iteration_limit(anvil_ctx_t *ctx)
{
    return (size_t)anvil_pass_manager_get_iteration_limit(anvil_ctx_get_pass_manager(ctx)) + 2;
}

/* `count` such loops one after another, each folding the previous one's
 * result. */
static anvil_module_t *build_folds(anvil_ctx_t *ctx, size_t count)
{
    const anvil_arch_info_t *info = anvil_ctx_get_arch_info(ctx);
    anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *index = info->ptr_size == 8 ? anvil_type_u64(ctx) : u32;
    anvil_module_t *module = anvil_module_create(ctx, "folds");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), index};
    anvil_func_t *func = anvil_func_create(module, "folds", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *zero = info->ptr_size == 8 ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0);
    anvil_value_t *one = info->ptr_size == 8 ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
    anvil_block_t *before = func->entry;
    anvil_value_t *x0 = anvil_const_u32(ctx, 0);
    for (size_t k = 0; k < count; k++) {
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, before);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i"), *x = anvil_build_phi(ctx, u32, "x");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, anvil_func_get_param(func, 0), &i, 1, "at"), "byte");
        anvil_value_t *shifted = anvil_build_shl(ctx, x, anvil_const_u32(ctx, (uint32_t)(k % 3 + 1)), "shifted");
        anvil_value_t *mixed = anvil_build_xor(ctx, shifted, anvil_build_zext(ctx, byte, u32, "wide"), "mixed");
        anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, zero, before);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(x, x0, before);
        anvil_phi_add_incoming(x, mixed, body);
        before = exit;
        x0 = x;
    }
    anvil_set_insert_point(ctx, before);
    anvil_build_ret(ctx, x0);
    return module;
}

/* More such loops than pipeline iterations, on every target that unrolls
 * small loops: runtime unrolling takes them all in one run, so the
 * pipeline converges. */
static void test_runtime_unroll_many(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    size_t count = loops_past_iteration_limit(ctx);
    anvil_module_t *module = build_folds(ctx, count);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    size_t counted = 0;
    for (const char *at = assembly; built && (at = strstr(at, "\tbdnz ")); at++)
        counted++;
    CHECK(built && counted >= 2 * count, "runtime unrolling: more loops than pipeline iterations, each unrolled and its remainder, counted in CTR");
    if (!built)
        fprintf(stderr, "arch %d: %s\n", (int)arch, anvil_ctx_get_error(ctx));
    else if (counted < 2 * count)
        fprintf(stderr, "arch %d: %zu counted loops in\n%s\n", (int)arch, counted, assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Runtime unrolling's subtractions from a constant zero (its values named
 * "unroll."): it negates its counts instead (anvil_opt_make_difference). */
static size_t count_zero_minus(const anvil_func_t *func)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == ANVIL_OP_SUB && instr->operands[0]->kind == ANVIL_VAL_CONST_INT && instr->operands[0]->data.i == 0 &&
                     instr->result->name && strncmp(instr->result->name, "unroll.", 7) == 0;
    }
    return count;
}

/* Runtime unrolling of two loops with allocation failing after each count
 * of successes: the function stays valid; once nothing fails both loops are
 * unrolled in one run (the rest of the pipeline ran first), their trips
 * negated without a 0 - x. */
static void test_runtime_unroll_allocation(void)
{
    bool ok = true, completed = false;
    for (size_t allowance = 0; ok && !completed && allowance < 20000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_pass_manager_disable(anvil_ctx_get_pass_manager(ctx), ANVIL_PASS_RUNTIME_UNROLL);
        anvil_module_t *module = build_folds(ctx, 2);
        anvil_func_t *func = module->funcs;
        ok = anvil_module_optimize(module) == ANVIL_OK;
        size_t blocks = 0;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            blocks++;
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t result = anvil_pass_runtime_unroll(func);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        ok = ok && anvil_module_verify(module, error, sizeof(error));
        completed = result != ANVIL_PASS_RUN_ERROR;
        size_t after = 0;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            after++;
        /* Each unrolled loop adds the copies' header and body and the
         * original loop's entry. */
        if (ok && completed)
            ok = result == ANVIL_PASS_RUN_CHANGED && after == blocks + 6 && count_zero_minus(func) == 0;
        if (!ok)
            fprintf(stderr, "allowance %zu: result %d, %zu blocks to %zu, %s\n", allowance, (int)result, blocks, after, error);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(ok && completed, "runtime unrolling under allocation failure leaves valid IR, and unrolls every loop in one run");
}

/* More table loops than pipeline iterations, loop k filling t[32k + i]
 * with (i * (k + 3)) ^ (i >> 1): loop tables takes them all in one run, so
 * the pipeline converges, and each becomes its own table. */
static void test_loop_table_many(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
    size_t count = loops_past_iteration_limit(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "tables");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32)};
    anvil_func_t *func = anvil_func_create(module, "fill", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *before = func->entry;
    for (size_t k = 0; k < count; k++) {
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, before);
        anvil_value_t *offset = anvil_const_u64(ctx, 32 * k);
        anvil_value_t *base = anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &offset, 1, "base");
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, u64, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_const_u64(ctx, 32), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *narrow = anvil_build_trunc(ctx, i, u32, "narrow");
        anvil_value_t *value = anvil_build_xor(ctx, anvil_build_mul(ctx, narrow, anvil_const_u32(ctx, (uint32_t)k + 3), "times"),
                                               anvil_build_shr(ctx, narrow, anvil_const_u32(ctx, 1), "half"), "value");
        anvil_build_store(ctx, value, anvil_build_gep(ctx, u32, base, &i, 1, "at"));
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), before);
        anvil_phi_add_incoming(i, next, body);
        before = exit;
    }
    anvil_set_insert_point(ctx, before);
    anvil_build_ret_void(ctx);
    bool optimized = anvil_module_optimize(module) == ANVIL_OK;
    size_t tables = 0;
    for (anvil_global_t *g = module->globals; g; g = g->next)
        tables += g->value->name && strstr(g->value->name, ".table.") && g->value->data.global.is_constant;
    CHECK(optimized && tables == count, "loop tables: more table loops than pipeline iterations, each its own read-only table");
    if (!optimized || tables != count)
        fprintf(stderr, "%s; %zu tables of %zu\n", optimized ? "optimized" : anvil_ctx_get_error(ctx), tables, count);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < 32; i++) t[i] = (i * 7) ^ (i >> 1): at O2 the loop is run
 * at compile time; t is filled from a read-only table holding exactly
 * those values. */
static void test_loop_table(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "tables");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32)};
    anvil_func_t *func = anvil_func_create(module, "fill", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_const_u64(ctx, 32), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *narrow = anvil_build_trunc(ctx, i, u32, "narrow");
    anvil_value_t *value = anvil_build_xor(ctx, anvil_build_mul(ctx, narrow, anvil_const_u32(ctx, 7), "times"),
                                           anvil_build_shr(ctx, narrow, anvil_const_u32(ctx, 1), "half"), "value");
    anvil_build_store(ctx, value, anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &i, 1, "at"));
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    bool optimized = anvil_module_optimize(module) == ANVIL_OK;
    const anvil_value_t *table = NULL;
    for (anvil_global_t *g = module->globals; g && !table; g = g->next)
        if (g->value->name && strstr(g->value->name, ".table."))
            table = g->value;
    const anvil_value_t *init = table ? table->data.global.init : NULL;
    bool ok = optimized && table && table->data.global.is_constant && init && init->data.aggregate.num_elements == 32;
    for (uint64_t k = 0; ok && k < 32; k++) {
        const anvil_value_t *element = init->data.aggregate.elements[k];
        ok = element->kind == ANVIL_VAL_CONST_INT && (uint32_t)element->data.u == (uint32_t)((k * 7) ^ (k >> 1));
    }
    CHECK(ok, "a loop storing constants per index becomes a read-only table of exactly those values");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < 32; i++) t[i] = (i * i) & 2: every value is 0, so the
 * table's load folds (its elements share every bit) and the loop then
 * stores a constant, which it does not tabulate again (the pipeline
 * converges).  A symbol already named like the table leaves the table
 * another name. */
static void test_loop_table_of_one_value(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "tables");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32)};
    anvil_func_t *func = anvil_func_create(module, "zeros", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    /* The loop storing the folded constant stays a loop instead of a fill. */
    anvil_func_set_loop_idioms(func, false);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    char name[64];
    snprintf(name, sizeof(name), "zeros.table.%u", (unsigned)header->id);
    anvil_value_t *decoy = anvil_module_add_global(module, name, u32, ANVIL_LINK_INTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_const_u64(ctx, 32), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *narrow = anvil_build_trunc(ctx, i, u32, "narrow");
    anvil_value_t *value = anvil_build_and(ctx, anvil_build_mul(ctx, narrow, narrow, "square"), anvil_const_u32(ctx, 2), "value");
    anvil_build_store(ctx, value, anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &i, 1, "at"));
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    bool optimized = decoy && anvil_module_optimize(module) == ANVIL_OK;
    /* Every store stores zero (lanes of zero once vectorized). */
    size_t stores = 0, zeros = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_STORE)
                continue;
            const anvil_value_t *stored = instr->operands[0];
            if (stored->kind == ANVIL_VAL_INSTR && stored->data.instr->op == ANVIL_OP_SPLAT)
                stored = stored->data.instr->operands[0];
            stores++;
            zeros += stored->kind == ANVIL_VAL_CONST_INT && stored->data.u == 0;
        }
    char error[256] = {0};
    CHECK(optimized && stores && zeros == stores && anvil_func_verify(func, error, sizeof(error)),
          "a table of one value folds to that constant, and the loop storing it is not tabulated again");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Whether a line from `start` to `end` copies one register to another: a
 * move with no memory, immediate or literal operand. */
static bool copies_registers(const char *start, const char *end)
{
    static const char *const moves[] = {"\tmovq %", "\tmovl %", "\tmr ", "\tmov x", "\tmov w", " LR    R", " LGR   R"};
    for (const char *line = start; line && line < end; line = strchr(line + 1, '\n')) {
        const char *stop = strchr(line + 1, '\n');
        size_t length = stop ? (size_t)(stop - line - 1) : strlen(line + 1);
        if (memchr(line + 1, '(', length) || memchr(line + 1, '[', length) || memchr(line + 1, '#', length) || memchr(line + 1, '=', length))
            continue;
        for (size_t m = 0; m < sizeof(moves) / sizeof(moves[0]); m++) {
            const char *found = strstr(line + 1, moves[m]);
            if (found && found < line + 1 + length)
                return true;
        }
    }
    return false;
}

enum lockstep_shape {
    LOCKSTEP_I8,
    LOCKSTEP_U8,
    LOCKSTEP_I16,
    LOCKSTEP_I32,
    LOCKSTEP_PAIRS,     /* i64 elements, two per step */
    LOCKSTEP_DOWN,      /* i32 elements, one step back */
    LOCKSTEP_DISPLACED, /* i32 elements, the source read one element on */
    LOCKSTEP_DOWN_U8,   /* LOCKSTEP_DOWN over u8 elements */
    LOCKSTEP_DISPLACED_U8,
    LOCKSTEP_MIXED,     /* an i32 source by one element, an i8 destination by four */
};

/* do { c = s[o]; *d = c; s += k; d += k; } while (c) over the shape's
 * elements; LOCKSTEP_MIXED stores the low byte of c and steps the same
 * bytes in different counts of elements. */
static anvil_module_t *build_lockstep_copy(anvil_ctx_t *ctx, enum lockstep_shape shape)
{
    anvil_type_t *source_element = shape == LOCKSTEP_I8     ? anvil_type_i8(ctx)
                                   : shape == LOCKSTEP_U8 || shape == LOCKSTEP_DOWN_U8 || shape == LOCKSTEP_DISPLACED_U8 ? anvil_type_u8(ctx)
                                   : shape == LOCKSTEP_I16  ? anvil_type_i16(ctx)
                                   : shape == LOCKSTEP_PAIRS ? anvil_type_i64(ctx)
                                                            : anvil_type_i32(ctx);
    anvil_type_t *target_element = shape == LOCKSTEP_MIXED ? anvil_type_i8(ctx) : source_element;
    anvil_type_t *source_type = anvil_type_ptr(ctx, source_element), *target_type = anvil_type_ptr(ctx, target_element);
    int32_t source_count = shape == LOCKSTEP_PAIRS ? 2 : shape == LOCKSTEP_DOWN || shape == LOCKSTEP_DOWN_U8 ? -1 : 1;
    int32_t target_count = shape == LOCKSTEP_MIXED ? 4 : source_count;
    anvil_module_t *module = anvil_module_create(ctx, "lockstep");
    anvil_type_t *params[] = {target_type, source_type};
    anvil_func_t *func = anvil_func_create(module, "copy", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, body);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *d = anvil_build_phi(ctx, target_type, "d"), *s = anvil_build_phi(ctx, source_type, "s");
    anvil_value_t *read = s;
    if (shape == LOCKSTEP_DISPLACED || shape == LOCKSTEP_DISPLACED_U8) {
        anvil_value_t *next = anvil_const_i64(ctx, 1);
        read = anvil_build_gep(ctx, source_element, s, &next, 1, "s.read");
    }
    anvil_value_t *c = anvil_build_load(ctx, source_element, read, "c");
    anvil_build_store(ctx, shape == LOCKSTEP_MIXED ? anvil_build_trunc(ctx, c, target_element, "low") : c, d);
    anvil_value_t *source_step = anvil_const_i32(ctx, source_count), *target_step = anvil_const_i32(ctx, target_count);
    anvil_value_t *s_next = anvil_build_gep(ctx, source_element, s, &source_step, 1, "s.next");
    anvil_value_t *d_next = anvil_build_gep(ctx, target_element, d, &target_step, 1, "d.next");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, c, anvil_const_zero(ctx, source_element), "more"), body, exit);
    anvil_phi_add_incoming(d, anvil_func_get_param(func, 0), func->entry);
    anvil_phi_add_incoming(d, d_next, body);
    anvil_phi_add_incoming(s, anvil_func_get_param(func, 1), func->entry);
    anvil_phi_add_incoming(s, s_next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    return module;
}

/* Pointers stepped by the same count of elements of one size share one
 * element index where that size's scaled index folds into the access and
 * nothing advances its own base (x86 for 1 to 8 bytes, the mainframes for
 * bytes): base + index accesses, one add of the element count, no copy back.
 * Each address indexes its start by the start's own element type. Wider
 * elements on the mainframes keep one add per pointer, as do pointers
 * stepping the same bytes in different counts of elements; where accesses
 * update their base (PowerPC, ARM64) the pointers stay, with no add. A
 * GNU-syntax row scans the last block holding `access`; an HLASM row scans
 * the loop body, from its first block label to the next. A row counts the
 * lines holding `add` (and ending in `amount` when given).  The MVS
 * linkage may leave the fixed-point-overflow interrupt on, so its adds are
 * LA (z/Architecture), BCTR or BCTGR for a decrement, else ALR. */

/* The second block's label line (block 1): HLASM's <function>#B1, or under
 * Assembler XF (S/370), whose local labels are numbered names starting
 * with '#', the second such label the function defines. */
static const char *hlasm_second_block(const char *assembly)
{
    const char *label = strstr(assembly, "#B1 ");
    if (label)
        return label;
    unsigned seen = 0;
    for (const char *line = assembly; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        const char *defined = strstr(line, " DS    0H");
        if (line[0] == '#' && defined && (!end || defined < end) && ++seen == 2)
            return line;
    }
    return NULL;
}

static void test_lockstep_pointers(void)
{
    static const struct {
        anvil_arch_t arch;
        enum lockstep_shape shape;
        bool hlasm;
        const char *access;
        const char *add;
        const char *amount;
        size_t adds;
    } rows[] = {
        {ANVIL_ARCH_X86_64, LOCKSTEP_I8, false, ",1)\n", "\taddq $1, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_U8, false, ",1)\n", "\taddq $1, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_I16, false, ",2)\n", "\taddq $1, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_I32, false, ",4)\n", "\taddq $1, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_PAIRS, false, ",8)\n", "\taddq $2, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_DOWN, false, ",4)\n", "\taddq $-1, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_DISPLACED, false, ",4)\n", "\taddq $1, ", NULL, 1},
        {ANVIL_ARCH_X86_64, LOCKSTEP_MIXED, false, "\tmovb ", "\taddq $4, ", NULL, 2},
        {ANVIL_ARCH_X86, LOCKSTEP_I8, false, ",1)\n", "\taddl $1, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_U8, false, ",1)\n", "\taddl $1, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_I16, false, ",2)\n", "\taddl $1, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_I32, false, ",4)\n", "\taddl $1, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_PAIRS, false, ",8)\n", "\taddl $2, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_DOWN, false, ",4)\n", "\taddl $-1, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_DISPLACED, false, ",4)\n", "\taddl $1, ", NULL, 1},
        {ANVIL_ARCH_X86, LOCKSTEP_MIXED, false, "\tmovb ", "\taddl $4, ", NULL, 2},
        {ANVIL_ARCH_PPC64LE, LOCKSTEP_I8, false, "\tstbu ", "\taddi ", NULL, 0},
        {ANVIL_ARCH_PPC64LE, LOCKSTEP_I32, false, "\tstwu ", "\taddi ", NULL, 0},
        {ANVIL_ARCH_PPC64, LOCKSTEP_U8, false, "\tstbu ", "\taddi ", NULL, 0},
        {ANVIL_ARCH_PPC32, LOCKSTEP_I16, false, "\tsthu ", "\taddi ", NULL, 0},
        {ANVIL_ARCH_ARM64, LOCKSTEP_I8, false, "\tstrb ", "\tadd ", NULL, 0},
        {ANVIL_ARCH_ARM64, LOCKSTEP_U8, false, "\tstrb ", "\tadd ", NULL, 0},
        {ANVIL_ARCH_ARM64, LOCKSTEP_I32, false, "\tstr ", "\tadd ", NULL, 0},
        {ANVIL_ARCH_ZARCH, LOCKSTEP_U8, true, " STC   R", " LA    R", ",1(,R4)", 1},
        {ANVIL_ARCH_ZARCH, LOCKSTEP_I32, true, " ST    R", " LA    R", NULL, 2},
        {ANVIL_ARCH_ZARCH, LOCKSTEP_MIXED, true, " STC   R", " LA    R", NULL, 2},
        {ANVIL_ARCH_ZARCH, LOCKSTEP_DOWN_U8, true, " STC   R", " BCTGR R", ",0", 1},
        {ANVIL_ARCH_ZARCH, LOCKSTEP_DISPLACED_U8, true, " STC   R", " LA    R", ",1(,R4)", 1},
        {ANVIL_ARCH_S390, LOCKSTEP_DOWN_U8, true, " STC   R", " BCTR  R", ",0", 1},
        {ANVIL_ARCH_S390, LOCKSTEP_DISPLACED_U8, true, " STC   R", " ALR   R", NULL, 1},
        {ANVIL_ARCH_S390, LOCKSTEP_U8, true, " STC   R", " ALR   R", NULL, 1},
        {ANVIL_ARCH_S390, LOCKSTEP_I16, true, " STH   R", " ALR   R", NULL, 2},
        {ANVIL_ARCH_S370_XA, LOCKSTEP_U8, true, " STC   R", " ALR   R", NULL, 1},
        {ANVIL_ARCH_S370_XA, LOCKSTEP_I32, true, " ST    R", " ALR   R", NULL, 2},
        {ANVIL_ARCH_S370, LOCKSTEP_U8, true, " STC   R", " ALR   R", NULL, 1},
        {ANVIL_ARCH_S370, LOCKSTEP_I32, true, " ST    R", " ALR   R", NULL, 2},
    };
    for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(rows[r].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = build_lockstep_copy(ctx, rows[r].shape);
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *loop = NULL, *end = NULL;
        if (built && rows[r].hlasm) {
            const char *label = hlasm_second_block(assembly);
            loop = label ? strchr(label, '\n') : NULL;
            end = loop ? strstr(loop, " DS    0H") : NULL;
        } else if (built) {
            /* The last block with the access: the loop (a rotated copy of
             * its test may come first). */
            const char *last = NULL;
            for (const char *at = strstr(assembly, rows[r].access); at; at = strstr(at + 1, rows[r].access))
                last = at;
            loop = last ? block_around(assembly, last, &end) : NULL;
        }
        const char *access = loop ? strstr(loop, rows[r].access) : NULL;
        size_t adds = 0;
        for (const char *at = loop ? strstr(loop, rows[r].add) : NULL; at && at < end; at = strstr(at + 1, rows[r].add)) {
            const char *stop = strchr(at, '\n');
            size_t tail = rows[r].amount ? strlen(rows[r].amount) : 0;
            adds += !rows[r].amount || (stop && (size_t)(stop - at) >= tail && strncmp(stop - tail, rows[r].amount, tail) == 0);
        }
        bool ok = loop && end && access && access < end && adds == rows[r].adds && !copies_registers(loop, end);
        char message[128];
        snprintf(message, sizeof(message), "arch %d shape %d: lockstep pointers share one element index where it folds", (int)rows[r].arch,
                 (int)rows[r].shape);
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The lockstep rewrite with each context allocation failing in turn: an
 * error or the code, never unverifiable IR, on the targets that take it. */
static void test_lockstep_allocation_failures(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_ZARCH};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 20000 && !completed; allowance++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = build_lockstep_copy(ctx, LOCKSTEP_U8);
            anvil_test_fail_alloc_after(ctx, allowance);
            char *assembly = NULL;
            size_t length = 0;
            anvil_error_t status = anvil_module_codegen(module, &assembly, &length);
            anvil_test_disable_alloc_fail(ctx);
            anvil_ctx_clear_error(ctx);
            char error[256] = {0};
            bool valid = anvil_module_verify(module, error, sizeof(error)) && (status != ANVIL_OK || assembly);
            completed = status == ANVIL_OK;
            if (!valid)
                fprintf(stderr, "lockstep allocation failure: arch=%d allowance=%zu status=%d error=%s\n", (int)arches[a], allowance, (int)status,
                        error);
            CHECK(valid, "lockstep pointers after an allocation failure");
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
        CHECK(completed, "lockstep allocation failure run completed");
    }
}

/* for (int k = 1; k < n; k++) if (t[k]) { t[k - 1] += 3 * t[k]; t[k] = 0; }
 * with no-wrap int arithmetic: t[k - 1] shares t[k]'s index (the constant
 * leaves the GEP index for a base of its own), so the loop computes no
 * k - 1 and extends nothing; a stream reads t[k - 1] at t[k] - 4 where the
 * accesses advance their base, and the loop, branching inside, still counts
 * in the counter register where the target has one, the stream's advance
 * between the counter's step and its test. */
static void test_branching_counter_loop(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *present;
        const char *absent;
        const char *counter;
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, NULL, "leal -1(", NULL},
        {ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, NULL, "leal -1(", NULL},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, NULL, "sxtw #2]", NULL},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, "-4(%r", NULL, "\tbdnz "},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, "-4(%r", NULL, "\tbdnz "},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, "-4(%r", NULL, "\tbdnz "},
        /* No update forms to make the index a pure counter; t[k - 1]'s
         * base is computed once, before the loop. */
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, NULL, NULL, NULL},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        if (cases[c].cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, cases[c].cpu);
        anvil_module_t *module = anvil_module_create(ctx, "drain");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
        anvil_func_t *func = anvil_func_create(module, "drain", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *test = anvil_block_create(func, "test");
        anvil_block_t *move = anvil_block_create(func, "move"), *latch = anvil_block_create(func, "latch");
        anvil_block_t *exit = anvil_block_create(func, "exit");
        anvil_value_t *tape = anvil_func_get_param(func, 0), *one = anvil_const_i32(ctx, 1);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *k = anvil_build_phi(ctx, i32, "k");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, k, anvil_func_get_param(func, 1), "more"), test, exit);
        anvil_set_insert_point(ctx, test);
        anvil_value_t *here = anvil_build_gep(ctx, i32, tape, &k, 1, "here");
        anvil_value_t *value = anvil_build_load(ctx, i32, here, "value");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, value, anvil_const_i32(ctx, 0), "full"), move, latch);
        anvil_set_insert_point(ctx, move);
        anvil_value_t *before = anvil_build_sub(ctx, k, one, "before");
        anvil_set_no_wrap(before, true);
        anvil_value_t *left = anvil_build_gep(ctx, i32, tape, &before, 1, "left");
        anvil_value_t *moved = anvil_build_add(ctx, anvil_build_load(ctx, i32, left, "neighbour"),
                                               anvil_build_mul(ctx, value, anvil_const_i32(ctx, 3), "tripled"), "moved");
        anvil_build_store(ctx, moved, left);
        anvil_build_store(ctx, anvil_const_i32(ctx, 0), here);
        anvil_build_br(ctx, latch);
        anvil_set_insert_point(ctx, latch);
        anvil_value_t *next = anvil_build_add(ctx, k, one, "next");
        anvil_set_no_wrap(next, true);
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(k, one, func->entry);
        anvil_phi_add_incoming(k, next, latch);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!cases[c].present || strstr(assembly, cases[c].present)) &&
                  (!cases[c].absent || !strstr(assembly, cases[c].absent)) && (!cases[c].counter || strstr(assembly, cases[c].counter));
        char message[160];
        snprintf(message, sizeof(message), "arch %d: t[k - 1] shares t[k]'s index and the branching loop counts in its counter", (int)cases[c].arch);
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* for (uintptr_t i = 1; i < n; i++) s += a[i - 1] + a[i]: a[i - 1] is
 * a[i]'s address less one element, so on a pre-increment target the
 * stream's advance moves down to the first access with that derived
 * address (the IR stays valid; it once read the stream before its advance). */
static void test_stream_with_neighbour(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC64LE,
                                          ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC32, ANVIL_ARCH_ZARCH};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_u64(ctx) : anvil_type_u32(ctx);
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_module_t *module = anvil_module_create(ctx, "neighbour");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), index};
        anvil_func_t *func = anvil_func_create(module, "neighbour", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
        anvil_block_t *exit = anvil_block_create(func, "exit");
        anvil_value_t *base = anvil_func_get_param(func, 0), *one = arch->ptr_size == 8 ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *before = anvil_build_sub(ctx, i, one, "before");
        anvil_value_t *left = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, base, &before, 1, "left.at"), "left");
        anvil_value_t *here = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, base, &i, 1, "here.at"), "here");
        anvil_value_t *grown = anvil_build_add(ctx, sum, anvil_build_add(ctx, left, here, "pair"), "grown");
        anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, one, func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(sum, grown, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[128];
        snprintf(message, sizeof(message), "arch %d: a stream read at a[i - 1] and a[i] generates", (int)arches[a]);
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A counted loop with a break, states' shape:
 *   for (j = n; ; ) { m = h * 3 + *q; if ((m & 255) == 7) return found;
 *                     h = m; q++; if (--j == 0) return m ^ (uintptr_t)q; }
 * found returns m + j when `reads_counter`, m otherwise; the latch tests
 * j == 0 to leave (`exit_on_zero`) or j != 0 to go back.  j counts down
 * from n, or (`up`) up from -n to zero.  Down, the counter is set from j
 * itself (no negation); up, from -j.  The counter's step stands for j's,
 * which prints nothing.  Where the break reads j, PowerPC counts no loop
 * (CTR beside j's own step would cost its setup on every entry for at most
 * the test per iteration), while SystemZ counts in j's own register: j
 * itself counting down, and not at all for an up-counting j (the register
 * would hold -j). */
static void test_counted_loop_with_breaks(void)
{
    static const struct {
        anvil_arch_t arch;
        bool in_place;       /* counts in j's own register */
        const char *init;    /* the counter set from a down-counting j */
        const char *branch;  /* the branch on the counter */
        const char *negated; /* the negation an up-counting j takes */
        const char *step;    /* a down-counting j's own step, absent where the loop is counted */
        const char *up_step; /* an up-counting j's own step before the counter branch, absent where the loop is counted */
        anvil_abi_t abi;
    } cases[] = {
        {ANVIL_ARCH_PPC64LE, false, "\tmtctr %r4\n", "\tbd", "\tneg %r0", "\taddi %r4, %r4, -1\n", "\taddi %r11, %r11, 1\n\tbd", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_PPC64, false, "\tmtctr %r4\n", "\tbd", "\tneg %r0", "\taddi %r4, %r4, -1\n", "\taddi %r11, %r11, 1\n\tbd", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_PPC32, false, "\tmtctr %r4\n", "\tbd", "\tneg %r0", "\taddi %r4, %r4, -1\n", "\taddi %r11, %r11, 1\n\tbd", ANVIL_ABI_DEFAULT},
        /* The MVS linkage negates by the complement plus one (R271). */
        {ANVIL_ARCH_ZARCH, true, NULL, "BRCTG ", "=X'FFFFFFFFFFFFFFFF'", NULL, NULL, ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_S390, true, NULL, "BRCT ", "=X'FFFFFFFF'", NULL, NULL, ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_S370_XA, true, NULL, "BCT ", "=X'FFFFFFFF'", NULL, NULL, ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_S370, true, NULL, "BCT ", "=X'FFFFFFFF'", NULL, NULL, ANVIL_ABI_DEFAULT},
        /* Linux s390x: every statement in the GNU syntax, the counter's
         * copy from j's register included (no HLASM line). */
        {ANVIL_ARCH_ZARCH, true, NULL, "\tbrctg\t", "\tlcgr\t", NULL, NULL, ANVIL_ABI_SYSV},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (unsigned shape = 0; shape < 8; shape++) {
            bool reads_counter = shape & 1, exit_on_zero = shape & 2, up = shape & 4;
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].abi != ANVIL_ABI_DEFAULT)
                anvil_ctx_set_abi(ctx, cases[c].abi);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "breaks");
            bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
            anvil_type_t *word = wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx), *u8 = anvil_type_u8(ctx);
            anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), word};
            anvil_func_t *func = anvil_func_create(module, "scan", anvil_type_func(ctx, word, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_block_t *loop = anvil_block_create(func, "loop"), *latch = anvil_block_create(func, "latch");
            anvil_block_t *found = anvil_block_create(func, "found"), *done = anvil_block_create(func, "done"), *empty = anvil_block_create(func, "empty");
            anvil_value_t *zero = wide ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0), *one = wide ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *start = up ? anvil_build_sub(ctx, zero, anvil_func_get_param(func, 1), "start") : anvil_func_get_param(func, 1);
            anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 1), zero, "none"), empty, loop);
            anvil_set_insert_point(ctx, loop);
            anvil_value_t *j = anvil_build_phi(ctx, word, "j"), *q = anvil_build_phi(ctx, params[0], "q"), *h = anvil_build_phi(ctx, word, "h");
            anvil_value_t *byte = anvil_build_zext(ctx, anvil_build_load(ctx, u8, q, "byte"), word, "widened");
            anvil_value_t *tripled = anvil_build_mul(ctx, h, wide ? anvil_const_u64(ctx, 3) : anvil_const_u32(ctx, 3), "tripled");
            anvil_value_t *mixed = anvil_build_add(ctx, tripled, byte, "mixed");
            anvil_value_t *low = anvil_build_and(ctx, mixed, wide ? anvil_const_u64(ctx, 255) : anvil_const_u32(ctx, 255), "low");
            anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, low, wide ? anvil_const_u64(ctx, 7) : anvil_const_u32(ctx, 7), "stop"), found, latch);
            anvil_set_insert_point(ctx, latch);
            anvil_value_t *left = up ? anvil_build_add(ctx, j, one, "left") : anvil_build_sub(ctx, j, one, "left");
            anvil_value_t *after = anvil_build_gep(ctx, u8, q, &one, 1, "after");
            if (exit_on_zero)
                anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, left, zero, "last"), done, loop);
            else
                anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, left, zero, "more"), loop, done);
            anvil_phi_add_incoming(j, start, func->entry);
            anvil_phi_add_incoming(j, left, latch);
            anvil_phi_add_incoming(q, anvil_func_get_param(func, 0), func->entry);
            anvil_phi_add_incoming(q, after, latch);
            anvil_phi_add_incoming(h, zero, func->entry);
            anvil_phi_add_incoming(h, mixed, latch);
            anvil_set_insert_point(ctx, found);
            anvil_build_ret(ctx, reads_counter ? anvil_build_add(ctx, mixed, j, "where") : mixed);
            anvil_set_insert_point(ctx, done);
            anvil_build_ret(ctx, anvil_build_xor(ctx, mixed, anvil_build_ptrtoint(ctx, after, word, "end"), "tail"));
            anvil_set_insert_point(ctx, empty);
            anvil_build_ret(ctx, zero);
            char *assembly = NULL;
            size_t length = 0;
            bool counted = !reads_counter || (cases[c].in_place && !up);
            const char *step = up ? cases[c].up_step : cases[c].step;
            bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                      (strstr(assembly, cases[c].branch) != NULL) == counted && (strstr(assembly, cases[c].negated) != NULL) == (up && counted) &&
                      (up || !counted || !cases[c].init || strstr(assembly, cases[c].init)) && (!step || !counted || !strstr(assembly, step)) &&
                      (cases[c].abi != ANVIL_ABI_SYSV || !strstr(assembly, "\n         "));
            char message[160];
            snprintf(message, sizeof(message), "arch %d, shape %u: a counted loop with a break counts j in the counter", (int)cases[c].arch, shape);
            CHECK(ok, message);
            if (!ok)
                fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* while (j != 0) { j++; s += 7; } with a 32- or 8-bit unsigned j: a
 * counter narrower than the counter register counts (-j) modulo 2^bits
 * (2^bits from 0), so PowerPC's CTR takes ((-j - 1) mod 2^bits) + 1, not a
 * sign-extended or wider count; SystemZ branches on 32 bits (BRCT), so an
 * 8-bit counter stays an ordinary loop there. */
static void test_narrow_counter_width(void)
{
    static const struct {
        anvil_arch_t arch;
        bool byte;
        bool down;  /* j = j - 1: the counter set from j, not -j */
        const char *expect;
        const char *absent;
    } cases[] = {
        {ANVIL_ARCH_PPC64LE, false, false, "\trldicl %r0, %r0, 0, 32\n\taddic %r0, %r0, 1\n\tmtctr %r0", NULL},
        {ANVIL_ARCH_PPC64, false, false, "\trldicl %r0, %r0, 0, 32\n\taddic %r0, %r0, 1\n\tmtctr %r0", NULL},
        {ANVIL_ARCH_PPC32, false, false, "\tneg %r0, %r3\n\tmtctr %r0", NULL},
        {ANVIL_ARCH_PPC64LE, true, false, "\trldicl %r0, %r0, 0, 56\n\taddic %r0, %r0, 1\n\tmtctr %r0", NULL},
        {ANVIL_ARCH_PPC32, true, false, "\trlwinm %r0, %r0, 0, 24, 31\n\taddic %r0, %r0, 1\n\tmtctr %r0", NULL},
        {ANVIL_ARCH_ZARCH, false, false, "BRCT ", NULL},
        {ANVIL_ARCH_ZARCH, true, false, NULL, "BRCT"},
        {ANVIL_ARCH_PPC64LE, false, true, "\taddi %r0, %r3, -1\n\trldicl %r0, %r0, 0, 32\n\taddic %r0, %r0, 1\n\tmtctr %r0", "\tnor "},
        {ANVIL_ARCH_PPC64, false, true, "\taddi %r0, %r3, -1\n\trldicl %r0, %r0, 0, 32\n\taddic %r0, %r0, 1\n\tmtctr %r0", "\tnor "},
        {ANVIL_ARCH_PPC32, false, true, "\tmtctr %r3\n", "\tneg "},
        {ANVIL_ARCH_ZARCH, false, true, "BRCT ", "LCR "},
        {ANVIL_ARCH_S390, false, true, "BRCT ", "LCR "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "wraps");
        anvil_type_t *u32 = cases[c].byte ? anvil_type_u8(ctx) : anvil_type_u32(ctx);
        anvil_type_t *params[] = {u32};
        anvil_func_t *func = anvil_func_create(module, "wraps", anvil_type_func(ctx, u32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
        anvil_block_t *exit = anvil_block_create(func, "exit");
        anvil_value_t *start = anvil_func_get_param(func, 0);
        anvil_value_t *zero = cases[c].byte ? anvil_const_u8(ctx, 0) : anvil_const_u32(ctx, 0);
        anvil_value_t *one = cases[c].byte ? anvil_const_u8(ctx, 1) : anvil_const_u32(ctx, 1);
        anvil_value_t *seven = cases[c].byte ? anvil_const_u8(ctx, 7) : anvil_const_u32(ctx, 7);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *j = anvil_build_phi(ctx, u32, "j"), *sum = anvil_build_phi(ctx, u32, "s");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, j, zero, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *next = cases[c].down ? anvil_build_sub(ctx, j, one, "next") : anvil_build_add(ctx, j, one, "next");
        anvil_value_t *grown = anvil_build_add(ctx, sum, seven, "grown");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(j, start, func->entry);
        anvil_phi_add_incoming(j, next, body);
        anvil_phi_add_incoming(sum, zero, func->entry);
        anvil_phi_add_incoming(sum, grown, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        char *assembly = NULL;
        size_t length = 0;
        /* An 8-bit counter tested through its extension stays an ordinary
         * loop; one counted in CTR must take the masked count. */
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool counted = ok && (!cases[c].byte || strstr(assembly, "mtctr"));
        ok = ok && (!cases[c].expect || !counted || strstr(assembly, cases[c].expect)) && (!cases[c].absent || !strstr(assembly, cases[c].absent));
        char message[128];
        snprintf(message, sizeof(message), "arch %d: a %d-bit counter counting %s counts modulo its width", (int)cases[c].arch, cases[c].byte ? 8 : 32,
                 cases[c].down ? "down" : "up");
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* MachineIR of while (i != n) { j--; if (j == 0) k++; i++; }: j's test
 * branches to two blocks of the loop, which runs on past j's zero.  A
 * counter register wider than j would wrap apart from it there (to its own
 * all-ones, j to 2^bits - 1) and take the wrong side of the test at j's
 * next zero, so PowerPC, counting in CTR, keeps the loop ordinary for an
 * 8-bit j and for a 32-bit one on PPC64, and counts a j as wide as CTR
 * (32 bits on PPC32, 64 on PPC64), whose wraps agree with it; SystemZ,
 * counting in j's own register at j's width, counts it (BRCT).  Either
 * target counts it once j's test leaves the loop on one side, the side at
 * zero (`ZERO_LEAVES`) or the other (`NONZERO_LEAVES`): an 8-bit j counting
 * down sets CTR to ((j - 1) mod 256) + 1 (`init`), its step and mask
 * before the carry add. */
static void test_counter_test_within_loop(void)
{
    enum { STAYS, ZERO_LEAVES, NONZERO_LEAVES };
    static const struct {
        bool ppc;
        int variant;
        unsigned bits;
        int exits;
        bool counted;
        const char *branch;
        const char *init;
    } cases[] = {
        {true, ANVIL_PPC_VARIANT_PPC64LE, 8, STAYS, false, "\tbd", NULL},
        {true, ANVIL_PPC_VARIANT_PPC64LE, 32, STAYS, false, "\tbd", NULL},
        {true, ANVIL_PPC_VARIANT_PPC64, 32, STAYS, false, "\tbd", NULL},
        {true, ANVIL_PPC_VARIANT_PPC32, 8, STAYS, false, "\tbd", NULL},
        {true, ANVIL_PPC_VARIANT_PPC32, 32, STAYS, true, "\tbd", "\tmtctr "},
        {true, ANVIL_PPC_VARIANT_PPC64LE, 64, STAYS, true, "\tbd", "\tmtctr "},
        {true, ANVIL_PPC_VARIANT_PPC64LE, 8, ZERO_LEAVES, true, "\tbd", ", -1\n\trldicl %r0, %r0, 0, 56\n\taddic %r0, %r0, 1\n\tmtctr %r0\n"},
        {true, ANVIL_PPC_VARIANT_PPC64, 8, ZERO_LEAVES, true, "\tbd", ", -1\n\trldicl %r0, %r0, 0, 56\n\taddic %r0, %r0, 1\n\tmtctr %r0\n"},
        {true, ANVIL_PPC_VARIANT_PPC32, 8, ZERO_LEAVES, true, "\tbd", ", -1\n\trlwinm %r0, %r0, 0, 24, 31\n\taddic %r0, %r0, 1\n\tmtctr %r0\n"},
        {true, ANVIL_PPC_VARIANT_PPC64LE, 8, NONZERO_LEAVES, true, "\tbd", ", -1\n\trldicl %r0, %r0, 0, 56\n\taddic %r0, %r0, 1\n\tmtctr %r0\n"},
        {true, ANVIL_PPC_VARIANT_PPC32, 8, NONZERO_LEAVES, true, "\tbd", ", -1\n\trlwinm %r0, %r0, 0, 24, 31\n\taddic %r0, %r0, 1\n\tmtctr %r0\n"},
        {false, ANVIL_MAINFRAME_VARIANT_ZARCH, 32, STAYS, true, "BRCT ", NULL},
        {false, ANVIL_MAINFRAME_VARIANT_S390, 32, STAYS, true, "BRCT ", NULL},
        {false, ANVIL_MAINFRAME_VARIANT_ZARCH, 32, ZERO_LEAVES, true, "BRCT ", NULL},
        {false, ANVIL_MAINFRAME_VARIANT_S390, 32, NONZERO_LEAVES, true, "BRCT ", NULL},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("within");
        if (!mir) {
            CHECK(false, "MachineIR function for a counter tested within its loop");
            continue;
        }
        anvil_mir_block_t entry = anvil_mir_current_block(mir), header = anvil_mir_add_block(mir, "header");
        anvil_mir_block_t body = anvil_mir_add_block(mir, "body"), hit = anvil_mir_add_block(mir, "hit");
        anvil_mir_block_t latch = anvil_mir_add_block(mir, "latch"), exit = anvil_mir_add_block(mir, "exit");
        anvil_mir_vreg_t j = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, cases[c].bits);
        anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, cases[c].bits);
        anvil_mir_vreg_t zero = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, cases[c].bits);
        anvil_mir_vreg_t i = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32), n = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t k = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32), step = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t more = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8), wrapped = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t j_step[] = {j, one}, j_test[] = {j, zero}, i_test[] = {i, n}, i_step[] = {i, step}, k_step[] = {k, step};
        bool built = anvil_mir_set_current_block(mir, entry) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, j, 3) &&
                     anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, one, 1) &&
                     anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, zero, 0) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, i, 0) &&
                     anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, n, 1000) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, k, 0) &&
                     anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, step, 1) && anvil_mir_add_branch(mir, header) && anvil_mir_set_current_block(mir, header) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_NE, more, i_test, 2) && anvil_mir_add_cond_branch(mir, more, body, exit) &&
                     anvil_mir_set_current_block(mir, body) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_SUB, j, j_step, 2) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_EQ, wrapped, j_test, 2) &&
                     anvil_mir_add_cond_branch(mir, wrapped, cases[c].exits == ZERO_LEAVES ? exit : hit,
                                               cases[c].exits == ZERO_LEAVES ? hit : cases[c].exits == NONZERO_LEAVES ? exit : latch) &&
                     anvil_mir_set_current_block(mir, hit) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, k, k_step, 2) && anvil_mir_add_branch(mir, latch) &&
                     anvil_mir_set_current_block(mir, latch) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, i, i_step, 2) &&
                     anvil_mir_add_branch(mir, header) && anvil_mir_set_current_block(mir, exit) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &k, 1);
        char *text = NULL;
        size_t length = 0;
        bool printed = built && (cases[c].ppc ? anvil_ppc_regalloc_mir(mir, (anvil_ppc_variant_t)cases[c].variant) &&
                                                    anvil_ppc_emit_mir(mir, (anvil_ppc_variant_t)cases[c].variant, &text, &length)
                                              : anvil_mainframe_regalloc_mir(mir, (anvil_mainframe_variant_t)cases[c].variant) &&
                                                    anvil_mainframe_emit_mir(mir, (anvil_mainframe_variant_t)cases[c].variant, &text, &length));
        bool ok = printed && text && (strstr(text, cases[c].branch) != NULL) == cases[c].counted && (!cases[c].init || strstr(text, cases[c].init));
        char message[160];
        static const char *const exits[] = {"stays in", "leaves at zero", "leaves on a nonzero count"};
        snprintf(message, sizeof(message), "variant %d: a %u-bit counter whose test %s the loop %s", cases[c].variant, cases[c].bits,
                 exits[cases[c].exits], cases[c].counted ? "counts in the counter" : "stays an ordinary loop");
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", text ? text : "(not printed)");
        free(text);
        anvil_mir_func_destroy(mir);
    }
}

/* Whether a line of block `block` of `function` (from its label to the
 * next line that is no instruction) starts with `start`. */
static bool block_has_line(const char *assembly, const char *function, const char *block, const char *start)
{
    const char *line = find_block_label(assembly, function, block);
    for (line = line ? strchr(line, '\n') : NULL; line && line[1] == '\t'; line = strchr(line + 1, '\n')) {
        if (strncmp(line + 1, start, strlen(start)) == 0)
            return true;
    }
    return false;
}

/* for (i = 0; i < n; i++) { out[2 * i] = i; out[2 * i + 1] = i >> 4; }
 * over bytes, the index the pointer-wide i + i: where the accesses advance
 * their base and do not fold a doubled byte index, the stores walk one
 * pointer two bytes per iteration, the advancing store reading it at
 * offset 0 (ARM64 sturb at -1, then strb ..., #2; PowerPC stbu 2, then
 * stb 1), and no loop body doubles the index (the remainder of runtime
 * unrolling doubles its start once, before it); x86 folds the doubled
 * index into both stores; SystemZ, which advances no base, keeps its
 * index. */
static void test_scaled_index_stream(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *first, *first_operands, *second, *second_operands, *absent;
    } targets[] = {
        {ANVIL_ARCH_ARM64, "\tsturb w", ", #-1]", "\tstrb w", "], #2", "\tlsl "},
        {ANVIL_ARCH_PPC64LE, "\tstbu ", ", 2(", "\tstb ", ", 1(", "\tsldi "},
        {ANVIL_ARCH_PPC64, "\tstbu ", ", 2(", "\tstb ", ", 1(", "\tsldi "},
        {ANVIL_ARCH_PPC32, "\tstbu ", ", 2(", "\tstb ", ", 1(", "\tslwi "},
        {ANVIL_ARCH_X86_64, "\tmovb ", ",2)", "\tmovb ", "1(%", NULL},
        {ANVIL_ARCH_X86, "\tmovb ", ",2)", "\tmovb ", "1(%", NULL},
        {ANVIL_ARCH_ZARCH, "         STC ", ")", "         STC ", "1(", NULL},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_u64(ctx) : anvil_type_u32(ctx), *u8 = anvil_type_u8(ctx);
        anvil_value_t *zero = arch->ptr_size == 8 ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0);
        anvil_value_t *one = arch->ptr_size == 8 ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
        anvil_value_t *four = arch->ptr_size == 8 ? anvil_const_u64(ctx, 4) : anvil_const_u32(ctx, 4);
        anvil_module_t *module = anvil_module_create(ctx, "scaled");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), index};
        anvil_func_t *func = anvil_func_create(module, "spread", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_value_t *out = anvil_func_get_param(func, 0);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *twice = anvil_build_add(ctx, i, i, "twice");
        anvil_value_t *odd = anvil_build_add(ctx, twice, one, "odd");
        anvil_build_store(ctx, anvil_build_trunc(ctx, i, u8, "low"), anvil_build_gep(ctx, u8, out, &twice, 1, "even.at"));
        anvil_build_store(ctx, anvil_build_trunc(ctx, anvil_build_shr(ctx, i, four, "high"), u8, "high.byte"), anvil_build_gep(ctx, u8, out, &odd, 1, "odd.at"));
        anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, zero, func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool ok = built && has_line(assembly, targets[t].first, targets[t].first_operands) && has_line(assembly, targets[t].second, targets[t].second_operands) &&
                  (!targets[t].absent || (find_block_label(assembly, "spread", "body") && !block_has_line(assembly, "spread", "body", targets[t].absent) &&
                                          !block_has_line(assembly, "spread", "unroll.body", targets[t].absent)));
        char message[160];
        snprintf(message, sizeof(message), "arch %d: out[2 * i] and out[2 * i + 1] store as `%s...%s` and `%s...%s`", (int)targets[t].arch,
                 targets[t].first + 1, targets[t].first_operands, targets[t].second + 1, targets[t].second_operands);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Whether `gep` only starts a pointer of a loop nested in `loop`: every
 * reader a PHI of that loop's header. */
static bool starts_inner_stream(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_instr_t *gep)
{
    size_t readers = 0;
    for (size_t block = 0; block < cfg->count; block++)
        for (const anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                if (instr->operands[operand] != gep->result)
                    continue;
                size_t inner = loops->loop_of_header[block];
                if (instr->op != ANVIL_OP_PHI || inner == SIZE_MAX || inner == loop || !anvil_loop_contains(loops, loop, block))
                    return false;
                readers++;
            }
    return readers > 0;
}

/* for (i = n; i != 0; i--) out[2 * i] = i, with an unsigned pointer-wide
 * i, on every target: the stream walks down by two bytes, a negative
 * constant step of its GEPs (signed, whatever the IV's signedness), and the
 * function verifies and generates. */
static void test_scaled_index_stream_down(void)
{
    for (int target = ANVIL_ARCH_X86; target < ANVIL_ARCH_COUNT; target++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target((anvil_arch_t)target, NULL);
        if (!ctx)
            continue;
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_u64(ctx) : anvil_type_u32(ctx), *u8 = anvil_type_u8(ctx);
        anvil_value_t *zero = arch->ptr_size == 8 ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0);
        anvil_value_t *one = arch->ptr_size == 8 ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
        anvil_module_t *module = anvil_module_create(ctx, "scaled_down");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), index};
        anvil_func_t *func = anvil_func_create(module, "spread", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_value_t *out = anvil_func_get_param(func, 0);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, i, zero, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *twice = anvil_build_add(ctx, i, i, "twice");
        anvil_build_store(ctx, anvil_build_trunc(ctx, i, u8, "low"), anvil_build_gep(ctx, u8, out, &twice, 1, "even.at"));
        anvil_value_t *next = anvil_build_sub(ctx, i, one, "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_func_get_param(func, 1), func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        anvil_error_t error = anvil_module_codegen(module, &assembly, &length);
        char message[200];
        snprintf(message, sizeof(message), "arch %d: out[2 * i] with an unsigned i stepping down generates (%s)", target,
                 error == ANVIL_OK ? "ok" : anvil_ctx_get_error(ctx));
        CHECK(error == ANVIL_OK && assembly, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* for (k = 0; k < n; k += 2 * s) for (j = 0, c = 1; j < s; j++) t[k + j] = t[k + j] * c + t[k + j + s], c ^= t[k + j]
 * on every target: after the optimizer and codegen preparation (streams
 * where accesses advance their base), no address in the outer loop, outside
 * the inner one, steps by a value the outer loop does not change: that step
 * is taken once before the outer loop (LICM's split and swap of GEPs, run
 * again after late loop strength reduction), and the code generates.  The
 * one exception is where an inner loop runs unrolled over pointers (a
 * counter branch frees its index): each pointer starts at the outer
 * loop's address plus the invariant start of the count, one step as the
 * index form would take, while the remainder loop keeps the address. */
static void test_nested_streams_hoist_invariant_steps(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC64LE,
                                          ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC32, ANVIL_ARCH_ZARCH};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *index = arch->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx), *i32 = anvil_type_i32(ctx);
        anvil_module_t *module = anvil_module_create(ctx, "nested");
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), index, index};
        anvil_func_t *func = anvil_func_create(module, "nested", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *outer = anvil_block_create(func, "outer"), *inner_entry = anvil_block_create(func, "inner.entry");
        anvil_block_t *inner = anvil_block_create(func, "inner"), *body = anvil_block_create(func, "body");
        anvil_block_t *latch = anvil_block_create(func, "latch"), *exit = anvil_block_create(func, "exit");
        anvil_value_t *t = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1), *s = anvil_func_get_param(func, 2);
        anvil_value_t *zero = arch->ptr_size == 8 ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
        anvil_value_t *one = arch->ptr_size == 8 ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *step = anvil_build_add(ctx, s, s, "step");
        anvil_build_br(ctx, outer);
        anvil_set_insert_point(ctx, outer);
        anvil_value_t *k = anvil_build_phi(ctx, index, "k");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, k, n, "more.k"), inner_entry, exit);
        anvil_set_insert_point(ctx, inner_entry);
        anvil_build_br(ctx, inner);
        anvil_set_insert_point(ctx, inner);
        anvil_value_t *j = anvil_build_phi(ctx, index, "j"), *c = anvil_build_phi(ctx, i32, "c");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, s, "more.j"), body, latch);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *at = anvil_build_add(ctx, k, j, "at");
        anvil_value_t *far = anvil_build_add(ctx, at, s, "far");
        anvil_value_t *low = anvil_build_gep(ctx, i32, t, &at, 1, "low"), *high = anvil_build_gep(ctx, i32, t, &far, 1, "high");
        anvil_value_t *x = anvil_build_load(ctx, i32, low, "x"), *y = anvil_build_load(ctx, i32, high, "y");
        anvil_value_t *sum = anvil_build_add(ctx, anvil_build_mul(ctx, x, c, "scaled"), y, "sum");
        anvil_build_store(ctx, sum, low);
        anvil_value_t *c_next = anvil_build_xor(ctx, c, sum, "c.next");
        anvil_value_t *j_next = anvil_build_add(ctx, j, one, "j.next");
        anvil_build_br(ctx, inner);
        anvil_set_insert_point(ctx, latch);
        anvil_value_t *k_next = anvil_build_add(ctx, k, step, "k.next");
        anvil_build_br(ctx, outer);
        anvil_phi_add_incoming(k, zero, func->entry);
        anvil_phi_add_incoming(k, k_next, latch);
        anvil_phi_add_incoming(j, zero, inner_entry);
        anvil_phi_add_incoming(j, j_next, body);
        anvil_phi_add_incoming(c, anvil_const_i32(ctx, 1), inner_entry);
        anvil_phi_add_incoming(c, c_next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);

        bool ok = anvil_module_optimize(module) == ANVIL_OK && anvil_opt_prepare_codegen(module);
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t loops;
        bool analysed = ok && anvil_opt_cfg_build(func, &cfg);
        if (analysed && !anvil_loop_analysis_build(&cfg, &loops)) {
            anvil_opt_cfg_destroy(&cfg);
            analysed = false;
        }
        size_t outer_loops = 0, stray = 0;
        for (size_t loop = 0; analysed && loop < loops.count; loop++) {
            if (loops.loops[loop].parent != SIZE_MAX)
                continue;
            outer_loops++;
            for (size_t block = 0; block < cfg.count; block++) {
                if (!anvil_loop_contains(&loops, loop, block) || loops.innermost[block] != loop)
                    continue;
                for (const anvil_instr_t *instr = cfg.blocks[block]->first; instr; instr = instr->next) {
                    const anvil_value_t *last = instr->op == ANVIL_OP_GEP ? instr->operands[instr->num_operands - 1] : NULL;
                    bool outside = last && (last->kind == ANVIL_VAL_PARAM ||
                                            (last->kind == ANVIL_VAL_INSTR && !anvil_loop_contains(&loops, loop, anvil_opt_cfg_index(&cfg, last->data.instr->parent))));
                    stray += outside && !starts_inner_stream(&cfg, &loops, loop, instr);
                }
            }
        }
        if (analysed) {
            anvil_loop_analysis_destroy(&loops);
            anvil_opt_cfg_destroy(&cfg);
        }
        char *assembly = NULL;
        size_t length = 0;
        ok = ok && analysed && outer_loops == 1 && stray == 0 && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[160];
        snprintf(message, sizeof(message), "arch %d: the outer loop steps no address by an invariant (%zu left)", (int)arches[a], stray);
        CHECK(ok, message);
        if (!ok)
            anvil_dump_module(stderr, module);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A counted loop whose header is reached again by a path that skips the
 * step and the test (C's `continue` before them):
 *   for (j = n; ; ) { b = *q++; if (b == 7) { s ^= 1; continue; } s += b; if (--j == 0) return s ^ q; }
 * j counting down, or (`up`) up from -n.  The counter changes only at its
 * branch, right after the step, so the skipping edge leaves both alone and
 * the loop is counted.  At O1, which keeps the two edges back to the
 * header (O2 copies the header into both paths, the skipping one then a
 * loop of its own inside). */
static void test_counted_loop_with_skipping_edge(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *branch; /* the branch on the counter */
        const char *step;   /* a down-counting j's own step, absent where counted */
    } cases[] = {
        {ANVIL_ARCH_PPC64LE, "\tbd", "\taddi %r4, %r4, -1\n"},
        {ANVIL_ARCH_PPC64, "\tbd", "\taddi %r4, %r4, -1\n"},
        {ANVIL_ARCH_PPC32, "\tbd", "\taddi %r4, %r4, -1\n"},
        {ANVIL_ARCH_ZARCH, "BRCTG ", NULL},
        {ANVIL_ARCH_S390, "BRCT ", NULL},
        {ANVIL_ARCH_S370, "BCT ", NULL},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (unsigned up = 0; up < 2; up++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
            anvil_module_t *module = anvil_module_create(ctx, "skips");
            bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
            anvil_type_t *word = wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx), *u8 = anvil_type_u8(ctx);
            anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), word};
            anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, word, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_block_t *loop = anvil_block_create(func, "loop"), *latch = anvil_block_create(func, "latch"), *skip = anvil_block_create(func, "skip");
            anvil_block_t *done = anvil_block_create(func, "done"), *empty = anvil_block_create(func, "empty");
            anvil_value_t *zero = wide ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0), *one = wide ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *count = anvil_func_get_param(func, 1);
            anvil_value_t *start = up ? anvil_build_sub(ctx, zero, count, "start") : count;
            anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, count, zero, "none"), empty, loop);
            anvil_set_insert_point(ctx, loop);
            anvil_value_t *j = anvil_build_phi(ctx, word, "j"), *q = anvil_build_phi(ctx, params[0], "q"), *total = anvil_build_phi(ctx, word, "s");
            anvil_value_t *byte = anvil_build_zext(ctx, anvil_build_load(ctx, u8, q, "byte"), word, "widened");
            anvil_value_t *after = anvil_build_gep(ctx, u8, q, &one, 1, "after");
            anvil_value_t *mixed = byte;
            for (unsigned round = 0; round < 6; round++) {
                anvil_value_t *shifted = anvil_build_shl(ctx, mixed, wide ? anvil_const_u64(ctx, round + 1) : anvil_const_u32(ctx, round + 1), "shifted");
                mixed = anvil_build_xor(ctx, anvil_build_mul(ctx, shifted, total, "scaled"), mixed, "mixed");
            }
            anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, byte, wide ? anvil_const_u64(ctx, 7) : anvil_const_u32(ctx, 7), "skips"), skip, latch);
            anvil_set_insert_point(ctx, skip);
            anvil_value_t *flipped = anvil_build_xor(ctx, total, one, "flipped");
            anvil_build_br(ctx, loop);
            anvil_set_insert_point(ctx, latch);
            anvil_value_t *added = anvil_build_add(ctx, total, mixed, "added");
            anvil_value_t *left = up ? anvil_build_add(ctx, j, one, "left") : anvil_build_sub(ctx, j, one, "left");
            anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, left, zero, "more"), loop, done);
            anvil_phi_add_incoming(j, start, func->entry);
            anvil_phi_add_incoming(j, j, skip);
            anvil_phi_add_incoming(j, left, latch);
            anvil_phi_add_incoming(q, anvil_func_get_param(func, 0), func->entry);
            anvil_phi_add_incoming(q, after, skip);
            anvil_phi_add_incoming(q, after, latch);
            anvil_phi_add_incoming(total, zero, func->entry);
            anvil_phi_add_incoming(total, flipped, skip);
            anvil_phi_add_incoming(total, added, latch);
            anvil_set_insert_point(ctx, done);
            anvil_build_ret(ctx, anvil_build_xor(ctx, added, anvil_build_ptrtoint(ctx, after, word, "end"), "tail"));
            anvil_set_insert_point(ctx, empty);
            anvil_build_ret(ctx, zero);
            char *assembly = NULL;
            size_t length = 0;
            bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].branch) &&
                      (up || !cases[c].step || !strstr(assembly, cases[c].step));
            char message[160];
            snprintf(message, sizeof(message), "arch %d, %s: a loop with an edge skipping its step is counted", (int)cases[c].arch, up ? "up" : "down");
            CHECK(ok, message);
            if (!ok)
                fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* Whether `start` is `x - n` or `-n`, or that reinterpreted, and `base` is
 * &p[n]: a stream origin &p[n] + (x - n) left unfolded. */
static bool origin_detour(const anvil_value_t *base, const anvil_value_t *start)
{
    const anvil_instr_t *distance = start->kind == ANVIL_VAL_INSTR ? start->data.instr : NULL;
    if (distance && distance->op == ANVIL_OP_BITCAST && distance->operands[0]->kind == ANVIL_VAL_INSTR)
        distance = distance->operands[0]->data.instr;
    if (base->kind != ANVIL_VAL_INSTR || base->data.instr->op != ANVIL_OP_GEP || base->data.instr->num_operands != 2 || !distance)
        return false;
    const anvil_value_t *end = base->data.instr->operands[1];
    return (distance->op == ANVIL_OP_SUB && distance->operands[1] == end) || (distance->op == ANVIL_OP_NEG && distance->operands[0] == end);
}

/* for (i = 0; i < n; i++) out[i] = in[i] + 3, i of i32 or u32, optimized. */
static anvil_func_t *build_shift(anvil_ctx_t *ctx, anvil_module_t *module, bool is_unsigned)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *index = is_unsigned ? anvil_type_u32(ctx) : i32;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i32), index};
    anvil_func_t *func = anvil_func_create(module, "shift", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *out = anvil_func_get_param(func, 0), *in = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, index, "i"), *n = anvil_func_get_param(func, 2);
    anvil_build_br_cond(ctx, is_unsigned ? anvil_build_cmp_ult(ctx, i, n, "more") : anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, in, &i, 1, "source"), "x");
    anvil_build_store(ctx, anvil_build_add(ctx, x, anvil_const_i32(ctx, 3), "y"), anvil_build_gep(ctx, i32, out, &i, 1, "target"));
    anvil_value_t *next = anvil_build_add(ctx, i, is_unsigned ? anvil_const_u32(ctx, 1) : anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, is_unsigned ? anvil_const_u32(ctx, 0) : anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    return anvil_module_optimize(module) == ANVIL_OK ? func : NULL;
}

/* The stream origins that start at the function's arrays, and those left at
 * &p[end] + (start - end). */
static void count_origins(const anvil_func_t *func, size_t *rebased, size_t *detours)
{
    anvil_value_t *out = anvil_func_get_param((anvil_func_t *)func, 0), *in = anvil_func_get_param((anvil_func_t *)func, 1);
    *rebased = *detours = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_GEP || !instr->result->name || strcmp(instr->result->name, "stream.origin") != 0)
                continue;
            *rebased += instr->operands[0] == out || instr->operands[0] == in;
            *detours += origin_detour(instr->operands[0], instr->operands[1]);
        }
    }
}

/* build_shift's loop: the vector loop's index (on a target with counter
 * branches, the loop's own) counts to zero over bases rebased to &p[end]
 * (the unsigned one's count a reinterpreted difference), from -end (a
 * negation, not 0 - end); no stream starts at &p[end] + (start - end),
 * which is &p[start], and where the vector loop's accesses become streams
 * (ARM64) they start at the arrays themselves.  Allocation failing in code
 * generation's preparation leaves valid IR. */
static void test_stream_origin_rebased(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        bool streams;
    } cases[] = {{ANVIL_ARCH_X86_64, 0, false},
                 {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false},
                 {ANVIL_ARCH_ARM64, 0, true},
                 {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, false},
                 {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, false},
                 {ANVIL_ARCH_PPC32, 0, false},
                 {ANVIL_ARCH_ZARCH, 0, false}};
    for (size_t at = 0; at < sizeof(cases) / sizeof(cases[0]); at++) {
        for (int is_unsigned = 0; is_unsigned < 2; is_unsigned++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[at].arch, NULL);
            if (cases[at].cpu)
                anvil_ctx_set_cpu(ctx, cases[at].cpu);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "origin");
            anvil_func_t *func = build_shift(ctx, module, is_unsigned);
            bool ok = func && anvil_opt_prepare_codegen(module);
            size_t rebased = 0, detours = 0, zero_minus = ok ? count_zero_minus(func) : 0;
            if (ok)
                count_origins(func, &rebased, &detours);
            char message[160];
            snprintf(message, sizeof(message), "arch %d, %s index: streams start at the arrays (%zu), none at &p[end] + (start - end) (%zu), no 0 - x (%zu)",
                     (int)cases[at].arch, is_unsigned ? "unsigned" : "signed", rebased, detours, zero_minus);
            CHECK(ok && detours == 0 && zero_minus == 0 && (!cases[at].streams || rebased >= 2), message);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
    bool ok = true, completed = false;
    for (size_t allowance = 0; ok && !completed && allowance < 20000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "origin");
        anvil_func_t *func = build_shift(ctx, module, false);
        ok = func != NULL;
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = ok && anvil_opt_prepare_codegen(module);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        ok = ok && anvil_module_verify(module, error, sizeof(error));
        size_t rebased = 0, detours = 0;
        if (ok && completed) {
            count_origins(func, &rebased, &detours);
            ok = rebased >= 2 && detours == 0 && count_zero_minus(func) == 0;
        }
        if (!ok) {
            fprintf(stderr, "allowance %zu: %zu rebased, %zu detours, %s\n", allowance, rebased, detours, error);
            anvil_dump_module(stderr, module);
        }
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(ok && completed, "rebased stream origins under allocation failure leave valid IR, and rebase once nothing fails");
}

typedef enum { FORM_UP_LT, FORM_UP_ULE, FORM_UP_LE, FORM_DOWN_GT, FORM_DOWN_UGE, FORM_UP_NE, FORM_LIMIT_FIRST, FORM_EXIT_ON_TRUE, FORM_COUNT } count_form_t;

/* h(p, a, b): for i from a (counting up) or b (counting down) to the
 * other, by the header test of `form`, h = h * 33 + p[i & 63] + i, i a
 * value the body reads (so the loop keeps its own counter); `invariants`
 * more parameters each added to h.  Returns the function. */
static anvil_func_t *build_counted_form(anvil_ctx_t *ctx, anvil_module_t *module, count_form_t form, unsigned invariants)
{
    bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
    bool is_signed = form == FORM_UP_LT || form == FORM_UP_LE || form == FORM_DOWN_GT || form == FORM_LIMIT_FIRST || form == FORM_EXIT_ON_TRUE;
    anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *counter = wide ? (is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx)) : (is_signed ? anvil_type_i32(ctx) : u32);
    anvil_type_t *params[3 + 8] = {anvil_type_ptr(ctx, u8), counter, counter};
    for (unsigned k = 0; k < invariants; k++)
        params[3 + k] = u32;
    anvil_func_t *func = anvil_func_create(module, "h", anvil_type_func(ctx, u32, params, 3 + invariants, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *a = anvil_func_get_param(func, 1), *b = anvil_func_get_param(func, 2);
    bool down = form == FORM_DOWN_GT || form == FORM_DOWN_UGE;
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, counter, "i"), *h = anvil_build_phi(ctx, u32, "h");
    anvil_value_t *limit = down ? a : b, *test = NULL;
    switch (form) {
    case FORM_UP_LT: test = anvil_build_cmp_lt(ctx, i, limit, "more"); break;
    case FORM_UP_ULE: test = anvil_build_cmp_ule(ctx, i, limit, "more"); break;
    case FORM_UP_LE: test = anvil_build_cmp_le(ctx, i, limit, "more"); break;
    case FORM_DOWN_GT: test = anvil_build_cmp_gt(ctx, i, limit, "more"); break;
    case FORM_DOWN_UGE: test = anvil_build_cmp_uge(ctx, i, limit, "more"); break;
    case FORM_UP_NE: test = anvil_build_cmp_ne(ctx, i, limit, "more"); break;
    case FORM_LIMIT_FIRST: test = anvil_build_cmp_gt(ctx, limit, i, "more"); break;
    default: test = anvil_build_cmp_ge(ctx, i, limit, "done"); break;
    }
    if (form == FORM_EXIT_ON_TRUE)
        anvil_build_br_cond(ctx, test, exit, body);
    else
        anvil_build_br_cond(ctx, test, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *mask = wide ? anvil_const_u64(ctx, 63) : anvil_const_u32(ctx, 63);
    anvil_value_t *slot = anvil_build_and(ctx, anvil_build_bitcast(ctx, i, wide ? anvil_type_u64(ctx) : u32, "bits"), mask, "slot");
    anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, p, &slot, 1, "at"), "byte");
    anvil_value_t *mixed = anvil_build_add(ctx, anvil_build_mul(ctx, h, anvil_const_u32(ctx, 33), "scaled"), anvil_build_zext(ctx, byte, u32, "wide"), "mixed");
    mixed = anvil_build_add(ctx, mixed, wide ? anvil_build_trunc(ctx, i, u32, "low") : anvil_build_bitcast(ctx, i, u32, "low"), "mixed");
    for (unsigned k = 0; k < invariants; k++)
        mixed = anvil_build_xor(ctx, mixed, anvil_func_get_param(func, 3 + k), "mixed");
    anvil_value_t *one = wide ? (is_signed ? anvil_const_i64(ctx, 1) : anvil_const_u64(ctx, 1)) : (is_signed ? anvil_const_i32(ctx, 1) : anvil_const_u32(ctx, 1));
    anvil_value_t *next = down ? anvil_build_sub(ctx, i, one, "next") : anvil_build_add(ctx, i, one, "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, down ? b : a, func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(h, anvil_const_u32(ctx, 7), func->entry);
    anvil_phi_add_incoming(h, mixed, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, h);
    return func;
}

/* sum(p, n, m): for j u< m, for i u< n, total += p[i]; returns total.  The
 * inner loop's start and limit do not change in the outer one. */
static anvil_func_t *build_nested_sum(anvil_ctx_t *ctx, anvil_module_t *module)
{
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u32, u32};
    anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1), *m = anvil_func_get_param(func, 2);
    anvil_block_t *outer = anvil_block_create(func, "outer"), *before = anvil_block_create(func, "before"), *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body"), *latch = anvil_block_create(func, "latch"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, outer);
    anvil_set_insert_point(ctx, outer);
    anvil_value_t *j = anvil_build_phi(ctx, u32, "j"), *total = anvil_build_phi(ctx, u32, "total");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, j, m, "rows"), before, exit);
    anvil_set_insert_point(ctx, before);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u32, "i"), *sum = anvil_build_phi(ctx, u32, "sum");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, n, "more"), body, latch);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *grown = anvil_build_add(ctx, sum, anvil_build_load(ctx, u32, anvil_build_gep(ctx, u32, p, &i, 1, "at"), "element"), "grown");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *row = anvil_build_add(ctx, j, anvil_const_u32(ctx, 1), "row");
    anvil_build_br(ctx, outer);
    anvil_phi_add_incoming(j, anvil_const_u32(ctx, 0), func->entry);
    anvil_phi_add_incoming(j, row, latch);
    anvil_phi_add_incoming(total, anvil_const_u32(ctx, 0), func->entry);
    anvil_phi_add_incoming(total, sum, latch);
    anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), before);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(sum, total, before);
    anvil_phi_add_incoming(sum, grown, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, total);
    return func;
}

/* sums(p, n): for i < n, s += p[i], t ^= s over 64-bit elements; returns
 * t.  The counter is pointer-wide. */
static anvil_func_t *build_wide_sums(anvil_ctx_t *ctx, anvil_module_t *module)
{
    anvil_type_t *u64 = anvil_type_u64(ctx);
    bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
    anvil_type_t *counter = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u64), counter};
    anvil_func_t *func = anvil_func_create(module, "sums", anvil_type_func(ctx, u64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, counter, "i"), *sum = anvil_build_phi(ctx, u64, "s"), *mixed = anvil_build_phi(ctx, u64, "t");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *grown = anvil_build_add(ctx, sum, anvil_build_load(ctx, u64, anvil_build_gep(ctx, u64, p, &i, 1, "at"), "element"), "grown");
    anvil_value_t *folded = anvil_build_xor(ctx, mixed, grown, "folded");
    anvil_value_t *next = anvil_build_add(ctx, i, wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_zero(ctx, counter), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(sum, anvil_const_zero(ctx, u64), func->entry);
    anvil_phi_add_incoming(sum, grown, body);
    anvil_phi_add_incoming(mixed, anvil_const_zero(ctx, u64), func->entry);
    anvil_phi_add_incoming(mixed, folded, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, mixed);
    return func;
}

/* clear(p): for (i = 0; i < 1000; i++) p[i] = 0, i of i64.  Where the
 * registers hold 32 bits the counter, the copies' own counter and each of
 * a copy's values take two registers. */
static anvil_func_t *build_wide_clear(anvil_ctx_t *ctx, anvil_module_t *module)
{
    anvil_type_t *u8 = anvil_type_u8(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u8)};
    anvil_func_t *func = anvil_func_create(module, "clear", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_const_i64(ctx, 1000), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_build_store(ctx, anvil_const_u8(ctx, 0), anvil_build_gep(ctx, u8, anvil_func_get_param(func, 0), &i, 1, "at"));
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    return func;
}

/* copy(out): for (i = 0; i < 256; i++) out[i] = table[i], table a global
 * [256 x u32] read as `gep [256 x u32] @table, 0, i`: unrolled, every copy
 * but the first addresses an element from the first copy's address (one
 * offset, not the index recomputed), as it does out's. */
static void test_runtime_unroll_array_rows(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_PPC32, ANVIL_ARCH_X86_64, ANVIL_ARCH_ARM64};
    for (size_t at = 0; at < sizeof(arches) / sizeof(arches[0]); at++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[at], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "rows");
        bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
        anvil_type_t *u32 = anvil_type_u32(ctx), *index = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx), *row = anvil_type_array(ctx, u32, 256);
        anvil_value_t *table = anvil_module_add_global(module, "table", row, ANVIL_LINK_INTERNAL);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u32)};
        anvil_func_t *func = anvil_func_create(module, "copy", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_value_t *zero = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0), *one = wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1);
        anvil_value_t *limit = wide ? anvil_const_i64(ctx, 256) : anvil_const_i32(ctx, 256);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, index, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, limit, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *indices[] = {zero, i};
        anvil_value_t *entry = anvil_build_load(ctx, u32, anvil_build_gep(ctx, row, table, indices, 2, "entry.at"), "entry");
        anvil_build_store(ctx, entry, anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &i, 1, "out.at"));
        anvil_value_t *next = anvil_build_add(ctx, i, one, "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, zero, func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        bool unrolled = anvil_pass_runtime_unroll(func) == ANVIL_PASS_RUN_CHANGED;
        size_t rows = 0, offsets = 0;
        for (const anvil_block_t *block = func->blocks; block; block = block->next) {
            if (!block->name || strcmp(block->name, "unroll.body") != 0)
                continue;
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
                rows += instr->op == ANVIL_OP_GEP && instr->num_operands == 3;
                offsets += instr->op == ANVIL_OP_GEP && instr->num_operands == 2 && instr->operands[1]->kind == ANVIL_VAL_CONST_INT;
            }
        }
        char error[256] = {0}, message[200];
        bool ok = unrolled && rows == 1 && offsets >= 2 && anvil_func_verify(func, error, sizeof(error));
        snprintf(message, sizeof(message), "arch %d: an array row's copies address from the first copy (%zu rows, %zu offsets) %s", (int)arches[at], rows,
                 offsets, error);
        CHECK(ok, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* fold(p, n): for (i = n; i != 0; i--) s = s * 3 + p[i], i of u64 (C's
 * size_t), read only as an address.  Optimized and generated: where the
 * accesses advance their own base, loop strength reduction makes the
 * unrolled copies' addresses one stream stepping down, whose step and
 * offsets must be negative constants, not 2^64 - 4. */
static void test_unsigned_countdown_stream(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE, ANVIL_ARCH_X86_64};
    for (size_t at = 0; at < sizeof(arches) / sizeof(arches[0]); at++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[at], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "countdown");
        anvil_type_t *u8 = anvil_type_u8(ctx), *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), u64};
        anvil_func_t *func = anvil_func_create(module, "fold", anvil_type_func(ctx, u64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, u64, "i"), *sum = anvil_build_phi(ctx, u64, "s");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, i, anvil_const_u64(ctx, 0), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, anvil_func_get_param(func, 0), &i, 1, "at"), "byte");
        anvil_value_t *grown = anvil_build_add(ctx, anvil_build_mul(ctx, sum, anvil_const_u64(ctx, 3), "scaled"), anvil_build_zext(ctx, byte, u64, "wide"),
                                               "grown");
        anvil_value_t *next = anvil_build_sub(ctx, i, anvil_const_u64(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_func_get_param(func, 1), func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(sum, anvil_const_u64(ctx, 0), func->entry);
        anvil_phi_add_incoming(sum, grown, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[200];
        snprintf(message, sizeof(message), "arch %d: a size_t index counting down, unrolled and streamed, generates (%s)", (int)arches[at],
                 generated ? "ok" : anvil_ctx_get_error(ctx));
        CHECK(generated, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

static size_t count_named_blocks(const anvil_func_t *func, const char *name)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        count += block->name && strncmp(block->name, name, strlen(name)) == 0;
    return count;
}

/* Runtime unrolling takes every header test form of a counted loop, on
 * every target: <, unsigned and signed <= stepping up, >, unsigned >= stepping down,
 * != and the limit first, and a branch leaving on true; the rounds of
 * copies ("unroll.rounds"), which the copies' loop tests, are none for a
 * short loop, which the original one runs.  A body reading
 * more invariants than the target's registers hold (i386: eight) stays
 * rolled where x86-64 unrolls it.  Every allocation failure leaves
 * verifiable IR. */
static void test_runtime_unroll_forms(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        for (count_form_t form = FORM_UP_LT; form < FORM_COUNT; form++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
            anvil_module_t *module = anvil_module_create(ctx, "forms");
            anvil_func_t *func = build_counted_form(ctx, module, form, 0);
            anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
            char error[256] = {0};
            bool ok = status == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, error, sizeof(error)) && count_named_blocks(func, "unroll.body") == 1 &&
                      has_named_value(func, "unroll.rounds") && anvil_pass_runtime_unroll(func) == ANVIL_PASS_RUN_UNCHANGED;
            char message[160];
            snprintf(message, sizeof(message), "arch %d form %d: the counted loop runs unrolled, counting its rounds (%s)", (int)arch, (int)form, error);
            CHECK(ok, message);
            if (!ok)
                anvil_dump_module(stderr, module);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }

    for (int wide = 0; wide < 2; wide++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(wide ? ANVIL_ARCH_X86_64 : ANVIL_ARCH_X86, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "pressure");
        anvil_func_t *func = build_counted_form(ctx, module, FORM_UP_LT, 6);
        anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
        CHECK(status == (wide ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED), wide ? "x86-64: six invariants fit, the loop unrolls"
                                                                                          : "i386: six invariants and the loop's values do not fit eight registers");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }

    /* Two 64-bit sums take two registers each where the registers hold 32
     * bits: on i386 they, the counters, the copies' own values, the base and
     * the limit exceed eight registers; x86-64 and PPC32 (32 registers)
     * unroll the loop. */
    static const struct {
        anvil_arch_t arch;
        bool unrolls;
    } wide_sums[] = {{ANVIL_ARCH_X86, false}, {ANVIL_ARCH_X86_64, true}, {ANVIL_ARCH_PPC32, true}};
    for (size_t at = 0; at < sizeof(wide_sums) / sizeof(wide_sums[0]); at++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(wide_sums[at].arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "pairs");
        anvil_func_t *func = build_wide_sums(ctx, module);
        anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
        char message[160];
        snprintf(message, sizeof(message), "arch %d: two 64-bit sums %s", (int)wide_sums[at].arch,
                 wide_sums[at].unrolls ? "fit the registers, the loop unrolls" : "take register pairs, the loop stays rolled");
        CHECK(status == (wide_sums[at].unrolls ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED), message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }

    /* A 64-bit counter where the registers hold 32 bits: the counter (2),
     * the copies' counter of its width (2), two values of a copy as wide
     * (4) and the base (1) exceed i386's eight registers; x86-64 unrolls. */
    static const struct {
        anvil_arch_t arch;
        bool unrolls;
    } wide_counter[] = {{ANVIL_ARCH_X86, false}, {ANVIL_ARCH_X86_64, true}};
    for (size_t at = 0; at < sizeof(wide_counter) / sizeof(wide_counter[0]); at++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(wide_counter[at].arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "counter");
        anvil_func_t *func = build_wide_clear(ctx, module);
        anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
        char message[160];
        snprintf(message, sizeof(message), "arch %d: a 64-bit counter and the copies' own %s", (int)wide_counter[at].arch,
                 wide_counter[at].unrolls ? "fit the registers, the loop unrolls" : "take register pairs, the loop stays rolled");
        CHECK(status == (wide_counter[at].unrolls ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED), message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }

    /* Every allocation failing in turn: on x86-64 the remainder is entered
     * through PHIs, on PPC64 (accesses that advance their own base) with the
     * closed forms after the trip test, and in a nest with them before it. */
    static const anvil_arch_t swept[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_PPC64};
    for (size_t a = 0; a < sizeof(swept) / sizeof(swept[0]); a++) {
        for (int nested = 0; nested < 2; nested++) {
            bool completed = false;
            for (size_t allowance = 0; allowance < 1000 && !completed; allowance++) {
                anvil_ctx_t *ctx = anvil_ctx_create_for_target(swept[a], NULL);
                anvil_module_t *module = anvil_module_create(ctx, "failures");
                anvil_func_t *func = nested ? build_nested_sum(ctx, module) : build_counted_form(ctx, module, FORM_DOWN_UGE, 0);
                anvil_test_fail_alloc_after(ctx, allowance);
                anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
                anvil_test_disable_alloc_fail(ctx);
                char error[256] = {0};
                bool valid = anvil_func_verify(func, error, sizeof(error));
                completed = status == ANVIL_PASS_RUN_CHANGED;
                char message[160];
                snprintf(message, sizeof(message), "arch %d%s: runtime unrolling, allocation %zu fails: verifiable IR (%s)", (int)swept[a],
                         nested ? " nest" : "", allowance, error);
                CHECK(valid && (completed || status == ANVIL_PASS_RUN_ERROR || status == ANVIL_PASS_RUN_UNCHANGED), message);
                anvil_module_destroy(module);
                anvil_ctx_destroy(ctx);
            }
            char message[160];
            snprintf(message, sizeof(message), "arch %d%s: runtime unrolling completes once allocations succeed", (int)swept[a], nested ? " nest" : "");
            CHECK(completed, message);
        }
    }
}

/* Whether a copy's step of a value of `type` ("unroll.step") is marked
 * no_wrap. */
static bool copies_step_no_wrap(const anvil_func_t *func, const anvil_type_t *type)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        if (!block->name || strcmp(block->name, "unroll.body") != 0)
            continue;
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->op == ANVIL_OP_ADD && instr->no_wrap && anvil_types_equal(instr->result->type, type) && instr->result->name &&
                strcmp(instr->result->name, "unroll.step") == 0)
                return true;
    }
    return false;
}

/* Byte copies indexed by an unsigned counter of the pointer's width (C's
 * size_t): d[i] = s[i] for i from n down while i u> 0, and d[i] = s[x - i]
 * for i from 0 up while i u< n.  The copies' addresses lie below copy 0's,
 * an offset the GEP reads as signed, on every target.  The copies of a
 * counter tested by an inclusive compare (unsigned or signed) claim no
 * no_wrap: the limit may be the type's last value, which the original loop
 * wraps past; those of a strict signed compare do. */
static void test_runtime_unroll_offsets_below(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        for (int reverse = 0; reverse < 2; reverse++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
            anvil_module_t *module = anvil_module_create(ctx, "below");
            bool wide = anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
            anvil_type_t *u8 = anvil_type_u8(ctx), *size = wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx);
            anvil_type_t *params[] = {anvil_type_ptr(ctx, u8), anvil_type_ptr(ctx, u8), size, size};
            anvil_func_t *func = anvil_func_create(module, "copy", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
            anvil_value_t *d = anvil_func_get_param(func, 0), *src = anvil_func_get_param(func, 1);
            anvil_value_t *n = anvil_func_get_param(func, 2), *x = anvil_func_get_param(func, 3);
            anvil_value_t *zero = wide ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0), *one = wide ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
            anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
            anvil_set_insert_point(ctx, func->entry);
            anvil_build_br(ctx, header);
            anvil_set_insert_point(ctx, header);
            anvil_value_t *i = anvil_build_phi(ctx, size, "i");
            anvil_value_t *test = reverse ? anvil_build_cmp_ult(ctx, i, n, "more") : anvil_build_cmp_ugt(ctx, i, zero, "more");
            anvil_build_br_cond(ctx, test, body, exit);
            anvil_set_insert_point(ctx, body);
            anvil_value_t *from = reverse ? anvil_build_sub(ctx, x, i, "from") : i;
            anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, src, &from, 1, "source"), "byte");
            anvil_build_store(ctx, byte, anvil_build_gep(ctx, u8, d, &i, 1, "target"));
            anvil_value_t *next = reverse ? anvil_build_add(ctx, i, one, "next") : anvil_build_sub(ctx, i, one, "next");
            anvil_build_br(ctx, header);
            anvil_phi_add_incoming(i, reverse ? zero : n, func->entry);
            anvil_phi_add_incoming(i, next, body);
            anvil_set_insert_point(ctx, exit);
            anvil_build_ret_void(ctx);

            anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
            char error[256] = {0};
            size_t below = 0;
            for (const anvil_block_t *block = func->blocks; block; block = block->next)
                for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                    below += instr->op == ANVIL_OP_GEP && instr->num_operands == 2 && instr->operands[1]->kind == ANVIL_VAL_CONST_INT &&
                             instr->operands[1]->type->is_signed && instr->operands[1]->data.i < 0;
            bool ok = status == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, error, sizeof(error)) && below > 0;
            char message[200];
            snprintf(message, sizeof(message), "arch %d %s: the copies' addresses below copy 0 verify (%zu, %s)", (int)arch, reverse ? "s[x - i]" : "down", below,
                     error);
            CHECK(ok, message);
            if (!ok)
                anvil_dump_module(stderr, module);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }

        for (count_form_t form = FORM_UP_LT; form <= FORM_UP_LE; form++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
            anvil_module_t *module = anvil_module_create(ctx, "inclusive");
            anvil_func_t *func = build_counted_form(ctx, module, form, 0);
            const anvil_type_t *counter = anvil_func_get_param(func, 1)->type;
            bool unrolled = anvil_pass_runtime_unroll(func) == ANVIL_PASS_RUN_CHANGED;
            static const char *const tests[] = {"<", "u<=", "<="};
            char message[160];
            snprintf(message, sizeof(message), "arch %d: the copies of a counter tested by %s claim no_wrap %s", (int)arch, tests[form],
                     form == FORM_UP_LT ? "(a strict signed limit)" : "not at all");
            CHECK(unrolled && copies_step_no_wrap(func, counter) == (form == FORM_UP_LT), message);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* What the original loop's counter takes from the copies' loop, named: the counter in closed form ("unroll.after") where the
 * target's accesses advance their own base (the copies' counter is then
 * unread after its loop and late strength reduction makes its indexes
 * pointer increments), the copies' PHI ("unrolled") elsewhere, on every
 * target. */
static void test_runtime_unroll_remainder_entry(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "entry");
        anvil_func_t *func = build_counted_form(ctx, module, FORM_UP_LT, 0);
        bool unrolled = anvil_pass_runtime_unroll(func) == ANVIL_PASS_RUN_CHANGED;
        const char *taken = NULL;
        for (const anvil_block_t *block = func->blocks; block; block = block->next) {
            for (const anvil_instr_t *phi = block->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
                for (size_t item = 0; item < phi->num_phi_incoming; item++)
                    if (phi->phi_blocks[item]->name && strcmp(phi->phi_blocks[item]->name, "unroll.rest") == 0 &&
                        anvil_types_equal(phi->result->type, anvil_func_get_param(func, 1)->type) && phi->operands[item]->name)
                        taken = phi->operands[item]->name;
        }
        const char *expected = anvil_ctx_get_arch_info(ctx)->address_increments ? "unroll.after" : "unrolled";
        char message[160];
        snprintf(message, sizeof(message), "arch %d: the remainder's counter enters from %s (%s)", (int)arch, expected, taken ? taken : "none");
        CHECK(unrolled && taken && strcmp(taken, expected) == 0, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* h += p[i] for i u< 16, a known trip count past complete unrolling's
 * limit: runtime unrolling takes it, and complete unrolling leaves both
 * loops it made (the copies' loop runs a known number of rounds), on every
 * target. */
static void test_runtime_unrolled_stays(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "stays");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u32)};
        anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, u32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, u32, "i"), *sum = anvil_build_phi(ctx, u32, "sum");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_const_u32(ctx, 16), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *element = anvil_build_load(ctx, u32, anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &i, 1, "at"), "element");
        anvil_value_t *next_sum = anvil_build_add(ctx, sum, element, "next.sum");
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(sum, anvil_const_u32(ctx, 0), func->entry);
        anvil_phi_add_incoming(sum, next_sum, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        bool unrolled = anvil_pass_runtime_unroll(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_sccp(func) != ANVIL_PASS_RUN_ERROR;
        char message[160];
        snprintf(message, sizeof(message), "arch %d: complete unrolling leaves the loops runtime unrolling made", (int)arch);
        CHECK(unrolled && anvil_pass_unroll(func) == ANVIL_PASS_RUN_UNCHANGED, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A small callee whose loop header carries the marks the loop passes leave
 * (unrolled, vectorized) and whose error path is cold, inlined: the
 * caller's copies keep each mark, so runtime unrolling does not unroll an
 * inlined remainder again, on every target. */
static void test_inlined_blocks_keep_marks(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "marks");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u32};
        anvil_func_t *callee = anvil_func_create(module, "sum", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_INTERNAL);
        anvil_value_t *p = anvil_func_get_param(callee, 0), *n = anvil_func_get_param(callee, 1);
        anvil_block_t *header = anvil_block_create(callee, "header"), *body = anvil_block_create(callee, "body");
        anvil_block_t *fail = anvil_block_create(callee, "fail"), *exit = anvil_block_create(callee, "exit");
        anvil_set_insert_point(ctx, callee->entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_u32(ctx, 0), "empty"), fail, header);
        anvil_set_insert_point(ctx, fail);
        anvil_build_ret(ctx, anvil_const_u32(ctx, 7));
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, u32, "i"), *total = anvil_build_phi(ctx, u32, "total");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, n, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *grown = anvil_build_add(ctx, total, anvil_build_load(ctx, u32, anvil_build_gep(ctx, u32, p, &i, 1, "at"), "element"), "grown");
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), callee->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(total, anvil_const_u32(ctx, 0), callee->entry);
        anvil_phi_add_incoming(total, grown, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, total);
        header->unrolled = true;
        header->vectorized = true;
        anvil_block_set_cold(fail, true);

        anvil_func_t *caller = anvil_func_create(module, "caller", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, caller->entry);
        anvil_value_t *args[] = {anvil_func_get_param(caller, 0), anvil_func_get_param(caller, 1)};
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2, "result", &result);
        anvil_build_ret(ctx, result);

        bool inlined = anvil_pass_inline(caller) == ANVIL_PASS_RUN_CHANGED;
        size_t unrolled = 0, vectorized = 0, cold = 0;
        for (const anvil_block_t *block = caller->blocks; block; block = block->next) {
            unrolled += block->unrolled;
            vectorized += block->vectorized;
            cold += block->cold;
        }
        char message[160];
        snprintf(message, sizeof(message), "arch %d: inlined blocks keep their marks (unrolled %zu, vectorized %zu, cold %zu)", (int)arch, unrolled, vectorized,
                 cold);
        CHECK(inlined && unrolled == 1 && vectorized == 1 && cold == 1 && anvil_pass_runtime_unroll(caller) == ANVIL_PASS_RUN_UNCHANGED, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Twelve counted loops one after another, h += p[i] over i < n each: one
 * run of the pass unrolls them all (a run per loop would take more
 * pipeline iterations than the pass manager allows), on every target. */
static void test_runtime_unroll_every_loop(void)
{
    enum { LOOPS = 12 };
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "loops");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u32};
        anvil_func_t *func = anvil_func_create(module, "loops", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1), *h = anvil_const_u32(ctx, 1);
        anvil_block_t *before = func->entry;
        for (int loop = 0; loop < LOOPS; loop++) {
            anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
            anvil_block_t *after = anvil_block_create(func, "after");
            anvil_set_insert_point(ctx, before);
            anvil_build_br(ctx, header);
            anvil_set_insert_point(ctx, header);
            anvil_value_t *i = anvil_build_phi(ctx, u32, "i"), *sum = anvil_build_phi(ctx, u32, "sum");
            anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, n, "more"), body, after);
            anvil_set_insert_point(ctx, body);
            anvil_value_t *element = anvil_build_load(ctx, u32, anvil_build_gep(ctx, u32, p, &i, 1, "at"), "element");
            anvil_value_t *next_sum = anvil_build_add(ctx, sum, element, "next.sum");
            anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
            anvil_build_br(ctx, header);
            anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), before);
            anvil_phi_add_incoming(i, next, body);
            anvil_phi_add_incoming(sum, h, before);
            anvil_phi_add_incoming(sum, next_sum, body);
            h = sum;
            before = after;
        }
        anvil_set_insert_point(ctx, before);
        anvil_build_ret(ctx, h);
        anvil_pass_result_t status = anvil_pass_runtime_unroll(func);
        char error[256] = {0};
        size_t unrolled = count_named_blocks(func, "unroll.body");
        bool ok = status == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, error, sizeof(error)) && unrolled == LOOPS;
        char message[160];
        snprintf(message, sizeof(message), "arch %d: one run unrolls all %d loops (%zu, %s)", (int)arch, LOOPS, unrolled, error);
        CHECK(ok, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    test_stream_origin_rebased();
    test_nested_streams_hoist_invariant_steps();
    test_scaled_index_stream();
    test_scaled_index_stream_down();
    test_stream_with_neighbour();
    test_branching_counter_loop();
    test_lockstep_pointers();
    test_lockstep_allocation_failures();
    test_loop_table();
    test_loop_table_of_one_value();
    test_loop_table_many();
    test_runtime_unroll();
    test_runtime_unroll_many(ANVIL_ARCH_PPC64LE);
    test_runtime_unroll_many(ANVIL_ARCH_PPC64);
    test_runtime_unroll_many(ANVIL_ARCH_PPC32);
    test_runtime_unroll_allocation();
    test_runtime_unroll_policy();
    test_runtime_unroll_forms();
    test_unsigned_countdown_stream();
    test_runtime_unroll_array_rows();
    test_runtime_unroll_offsets_below();
    test_runtime_unroll_every_loop();
    test_runtime_unrolled_stays();
    test_inlined_blocks_keep_marks();
    test_runtime_unroll_remainder_entry();
    test_meeting_indexes();
    test_counted_stream_frees_counter();
    test_stream_counter_read_after();
    test_invariant_step_widens();
    test_pointer_walk();
    test_helper_call_keeps_ctr_free();
    test_cold_call_saves_ctr();
    test_second_entry_keeps_ctr_free();
    test_counter_definition_before_every_entry();
    test_header_test_must_leave_the_loop();
    test_unsigned_index_stream();
    test_systemz_branch_on_count();
    test_bottom_tested_counter_loop();
    test_constant_address_in_sibling_blocks();
    test_transform();
    test_targets();
    test_narrow_counter_width();
    test_counter_test_within_loop();
    test_counted_loop_with_breaks();
    test_counted_loop_with_skipping_edge();
    if (failures) {
        fprintf(stderr, "count_loop_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("count_loop_regression: all checks passed\n");
    return 0;
}
