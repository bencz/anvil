/* Dot products of narrow lanes (anvil_build_dot_accumulate, DOT_ZEXT,
 * DOT_SEXT, DOT_ZEXT_SEXT): the verifier's type rules, the instructions
 * each SIMD target prints for the forms it prices (and the extension it
 * announces), the loop vectorizer's s += ext(a[i]) * ext(b[i]) directly or
 * as products of halves widened first, CPUs without vectors leaving the
 * loop scalar, and allocation failure while vectorizing. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

/* The forms built directly: bytes into words (sign, zero, zero by sign),
 * halfwords into words (sign, zero), halfwords into doublewords and words
 * into doublewords (sign, zero). */
enum { BYTES_SEXT, BYTES_ZEXT, BYTES_ZEXT_SEXT, HALVES_SEXT, HALVES_ZEXT, QUADS_SEXT, QUADS_ZEXT, WORDS_SEXT, WORDS_ZEXT, FORMS };
/* The loops: s += a[i] * b[i] of bytes extended as named (SEXT_ZEXT: the
 * multiply's first factor sign-extended, its second zero-extended), of
 * halfwords, and a[i] * a[i] of signed bytes; TYPED_ZEXT_SEXT loads a as
 * unsigned bytes and b as signed ones; UNSIGNED_SUM adds the products of
 * signed halfwords, cast to unsigned, into an unsigned sum; EXTRA_USE is
 * TYPED_ZEXT_SEXT also summing ext(b[i]) in a second sum, so the
 * extension of b, loaded with the other signedness than the first lanes,
 * feeds what is no dot product: the loop stays scalar; SAME_ZEXT_SEXT is
 * zext(a[i]) * sext(a[i]), one load extended both ways; SHARED_ZEXT is
 * ZEXT also summing zext(b[i]) in a second sum (two reductions); WIDE_SUM
 * adds the products of signed halfwords into a 64-bit sum. */
enum {
    LOOP_SEXT,
    LOOP_ZEXT,
    LOOP_ZEXT_SEXT,
    LOOP_SEXT_ZEXT,
    LOOP_HALVES_SEXT,
    LOOP_HALVES_ZEXT,
    LOOP_SQUARES,
    LOOP_TYPED_ZEXT_SEXT,
    LOOP_UNSIGNED_SUM,
    LOOP_EXTRA_USE,
    LOOP_SAME_ZEXT_SEXT,
    LOOP_SHARED_ZEXT,
    LOOP_WIDE_SUM,
    LOOPS
};

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu; /* 0: the architecture's default */
    const char *forms[FORMS]; /* NULL: the target prices no such form (code generation fails) */
    const char *loops[LOOPS]; /* NULL: the loop stays scalar */
    const char *announced;    /* a line of the module header, or NULL */
} target_case_t;

static const target_case_t targets[] = {
    {ANVIL_ARCH_X86_64, 0, {NULL, NULL, NULL, "pmaddwd", NULL, NULL, NULL, NULL, NULL},
     {"pmaddwd", "pmaddwd", "pmaddwd", "pmaddwd", "pmaddwd", NULL, "pmaddwd", "pmaddwd", "pmaddwd", NULL, "pmaddwd", "pmaddwd", NULL}, NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, {NULL, NULL, NULL, "vpmaddwd", NULL, NULL, NULL, NULL, NULL},
     {"vpmaddwd %xmm", "vpmaddwd %xmm", "vpmaddwd %xmm", "vpmaddwd %xmm", "vpmaddwd %ymm", NULL, "vpmaddwd %xmm", "vpmaddwd %xmm", "vpmaddwd %ymm", NULL,
      "vpmaddwd %xmm", "vpmaddwd %xmm", NULL}, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, {NULL, NULL, NULL, "pmaddwd", NULL, NULL, NULL, NULL, NULL},
     {"pmaddwd", "pmaddwd", "pmaddwd", "pmaddwd", "pmaddwd", NULL, "pmaddwd", "pmaddwd", "pmaddwd", NULL, "pmaddwd", "pmaddwd", NULL}, NULL},
    {ANVIL_ARCH_ARM64, 0, {"sadalp v", "uadalp v", NULL, "smlal2 v", "umlal2 v", "sadalp v", "uadalp v", "smlal2 v", "umlal2 v"},
     {"smull2 v", "umull2 v", "smlal2 v", "smlal2 v", "smlal2 v", "umlal2 v", "smull2 v", "smlal2 v", "smlal2 v", NULL, "smlal2 v", "umull2 v", "sadalp v"}, NULL},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, {"sdot v", "udot v", NULL, "smlal2 v", "umlal2 v", "sadalp v", "uadalp v", "smlal2 v", "umlal2 v"},
     {"sdot v", "udot v", "smlal2 v", "smlal2 v", "smlal2 v", "umlal2 v", "sdot v", "smlal2 v", "smlal2 v", NULL, "smlal2 v", "udot v", "sadalp v"},
     "\t.arch_extension dotprod"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_V8_6A, {"sdot v", "udot v", "usdot v", "smlal2 v", "umlal2 v", "sadalp v", "uadalp v", "smlal2 v", "umlal2 v"},
     {"sdot v", "udot v", "usdot v", "usdot v", "smlal2 v", "umlal2 v", "sdot v", "usdot v", "smlal2 v", NULL, "usdot v", "udot v", "sadalp v"},
     "\t.arch_extension i8mm"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, {NULL, "vmsumubm", "vmsummbm", "vmsumshm", "vmsumuhm", NULL, NULL, NULL, NULL},
     {"vmsumshm", "vmsumubm", "vmsummbm", "vmsummbm", "vmsumshm", "vmsumuhm", "vmsumshm", "vmsummbm", "vmsumshm", NULL, "vmsummbm", "vmsumubm", NULL}, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, {NULL, "vmsumubm", "vmsummbm", "vmsumshm", "vmsumuhm", NULL, NULL, NULL, NULL},
     {"vmsumshm", "vmsumubm", "vmsummbm", "vmsummbm", "vmsumshm", "vmsumuhm", "vmsumshm", "vmsummbm", "vmsumshm", NULL, "vmsummbm", "vmsumubm", NULL}, NULL},
    /* 32-bit PowerPC moves no vector lane into a general register (no
     * reduction), so its loops stay scalar. */
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8, {NULL, "vmsumubm", "vmsummbm", "vmsumshm", "vmsumuhm", NULL, NULL, NULL, NULL},
     {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}, NULL},
};

/* CPUs without vector instructions for them. */
static const struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
} plain_targets[] = {
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486},
    {ANVIL_ARCH_PPC32, 0},
    {ANVIL_ARCH_PPC64, 0},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13},
};

static anvil_ctx_t *target_context(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx && cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    return ctx;
}

static anvil_op_t form_op(size_t form)
{
    bool zero = form == BYTES_ZEXT || form == HALVES_ZEXT || form == QUADS_ZEXT || form == WORDS_ZEXT;
    return zero ? ANVIL_OP_DOT_ZEXT : form == BYTES_ZEXT_SEXT ? ANVIL_OP_DOT_ZEXT_SEXT : ANVIL_OP_DOT_SEXT;
}

/* void f(A *acc, F *x): *acc = dot(*acc, x[0], x[1]) for form `form`, in
 * a module of its own: with the instruction the target prints for it, or,
 * where the target prices none, code generation failing with an error. */
static bool check_form(const target_case_t *target, size_t form)
{
    anvil_ctx_t *ctx = target_context(target->arch, target->cpu);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "dot_form") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    bool wide = form >= QUADS_SEXT;
    anvil_type_t *acc_type = wide ? anvil_type_vector(ctx, anvil_type_i64(ctx), 2) : anvil_type_vector(ctx, anvil_type_i32(ctx), 4);
    anvil_type_t *factor = form < HALVES_SEXT ? anvil_type_i8(ctx) : form < WORDS_SEXT ? anvil_type_i16(ctx) : anvil_type_i32(ctx);
    anvil_type_t *lanes = anvil_type_vector(ctx, factor, 16 / factor->size);
    anvil_vector_shape_t shape = acc_type->data.vector.element->size / factor->size == 4 ? ANVIL_VECTOR_SHAPE_WIDEN4 : ANVIL_VECTOR_SHAPE_WIDEN2;
    unsigned cost = anvil_vector_shape_cost(ctx, form_op(form), acc_type, shape);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, acc_type), anvil_type_ptr(ctx, lanes)};
    anvil_func_t *func = anvil_func_create(module, "form", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    bool ok = func != NULL;
    if (ok) {
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *one = anvil_const_i64(ctx, 1), *pointer = anvil_func_get_param(func, 1);
        anvil_value_t *x = anvil_build_load(ctx, lanes, pointer, "x");
        anvil_value_t *y = anvil_build_load(ctx, lanes, anvil_build_gep(ctx, lanes, pointer, &one, 1, "next"), "y");
        anvil_value_t *acc = anvil_build_load(ctx, acc_type, anvil_func_get_param(func, 0), "acc");
        anvil_value_t *sum = anvil_build_dot_accumulate(ctx, form_op(form), acc, x, y, "sum");
        ok = sum && anvil_build_store(ctx, sum, anvil_func_get_param(func, 0)) && anvil_build_ret_void(ctx);
    }
    char error[256] = {0};
    char *text = NULL;
    size_t length = 0;
    ok = ok && anvil_module_verify(module, error, sizeof(error)) && (cost != 0) == (target->forms[form] != NULL);
    anvil_error_t status = ok ? anvil_module_codegen(module, &text, &length) : ANVIL_OK;
    if (ok && target->forms[form])
        ok = status == ANVIL_OK && has_line(text, "\t", target->forms[form]) && (!target->announced || has_line(text, target->announced, NULL));
    else if (ok)
        ok = status != ANVIL_OK;
    if (!ok)
        fprintf(stderr, "arch %d cpu %d form %zu: cost %u, status %d, expected %s %s in\n%s\n", (int)target->arch, (int)target->cpu, form, cost,
                (int)status, target->forms[form] ? target->forms[form] : "(a code generation error)", error, text ? text : "");
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Shapes the builder and the verifier refuse. */
static bool check_types(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "dot_types");
    anvil_type_t *bytes = anvil_type_vector(ctx, anvil_type_i8(ctx), 16), *halves = anvil_type_vector(ctx, anvil_type_i16(ctx), 8);
    anvil_type_t *dwords = anvil_type_vector(ctx, anvil_type_i32(ctx), 4), *quads = anvil_type_vector(ctx, anvil_type_i64(ctx), 2);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, dwords), anvil_type_ptr(ctx, bytes), anvil_type_ptr(ctx, halves), anvil_type_ptr(ctx, quads)};
    anvil_func_t *func = anvil_func_create(module, "refused", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *acc = anvil_build_load(ctx, dwords, anvil_func_get_param(func, 0), "acc");
    anvil_value_t *x = anvil_build_load(ctx, bytes, anvil_func_get_param(func, 1), "x");
    anvil_value_t *h = anvil_build_load(ctx, halves, anvil_func_get_param(func, 2), "h");
    anvil_value_t *q = anvil_build_load(ctx, quads, anvil_func_get_param(func, 3), "q");
    /* Factors of two types, eight times the lanes, an accumulation that is
     * no product, a scalar accumulator. */
    bool ok = !anvil_build_dot_accumulate(ctx, ANVIL_OP_DOT_SEXT, acc, x, h, "mixed");
    ok = ok && !anvil_build_dot_accumulate(ctx, ANVIL_OP_DOT_SEXT, q, x, x, "ratio");
    ok = ok && !anvil_build_dot_accumulate(ctx, ANVIL_OP_ACCUM_SEXT, acc, x, x, "operation");
    ok = ok && !anvil_build_dot_accumulate(ctx, ANVIL_OP_DOT_ZEXT, anvil_const_i32(ctx, 0), x, x, "scalar");
    anvil_value_t *sum = anvil_build_dot_accumulate(ctx, ANVIL_OP_DOT_ZEXT_SEXT, acc, x, x, "sum");
    ok = ok && sum && anvil_build_store(ctx, sum, anvil_func_get_param(func, 0)) && anvil_build_ret_void(ctx);
    char error[256];
    ok = ok && anvil_module_verify(module, error, sizeof(error));
    /* Factors the instruction no longer accepts. */
    sum->data.instr->operands[2] = h;
    ok = ok && !anvil_module_verify(module, error, sizeof(error));
    sum->data.instr->operands[2] = x;
    anvil_ctx_destroy(ctx);
    if (!ok)
        fprintf(stderr, "dot product types accepted\n");
    return ok;
}

/* S f(A *a, B *b, int n): s = 0; for (i < n) s += ext(a[i]) * ext(b[i]). */
static anvil_func_t *build_loop(anvil_module_t *module, size_t loop)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    bool halves = loop == LOOP_HALVES_SEXT || loop == LOOP_HALVES_ZEXT || loop == LOOP_UNSIGNED_SUM || loop == LOOP_WIDE_SUM;
    bool typed = loop == LOOP_TYPED_ZEXT_SEXT || loop == LOOP_EXTRA_USE;
    bool zero_first = loop == LOOP_ZEXT || loop == LOOP_SHARED_ZEXT || loop == LOOP_ZEXT_SEXT || loop == LOOP_HALVES_ZEXT || typed || loop == LOOP_SAME_ZEXT_SEXT;
    bool zero_second = loop == LOOP_ZEXT || loop == LOOP_SHARED_ZEXT || loop == LOOP_SEXT_ZEXT || loop == LOOP_HALVES_ZEXT;
    anvil_type_t *element = halves ? anvil_type_i16(ctx) : anvil_type_i8(ctx);
    anvil_type_t *first = typed ? anvil_type_u8(ctx) : element;
    anvil_type_t *wide = loop == LOOP_WIDE_SUM ? anvil_type_i64(ctx) : i32;
    anvil_type_t *sum_type = loop == LOOP_UNSIGNED_SUM ? anvil_type_u32(ctx) : wide;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, first), anvil_type_ptr(ctx, element), i32};
    anvil_func_t *func = anvil_func_create(module, "dot", anvil_type_func(ctx, sum_type, params, 3, false), ANVIL_LINK_EXTERNAL);
    if (!func)
        return NULL;
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, sum_type, "s");
    anvil_value_t *other = loop == LOOP_EXTRA_USE || loop == LOOP_SHARED_ZEXT ? anvil_build_phi(ctx, i32, "t") : NULL;
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *a = anvil_build_load(ctx, first, anvil_build_gep(ctx, first, anvil_func_get_param(func, 0), &index, 1, "at"), "a");
    anvil_value_t *x = zero_first ? anvil_build_zext(ctx, a, wide, "x") : anvil_build_sext(ctx, a, wide, "x");
    anvil_value_t *y = loop == LOOP_SAME_ZEXT_SEXT ? anvil_build_sext(ctx, a, wide, "y") : x;
    if (loop != LOOP_SQUARES && loop != LOOP_SAME_ZEXT_SEXT) {
        anvil_value_t *b = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 1), &index, 1, "at2"), "b");
        y = zero_second ? anvil_build_zext(ctx, b, wide, "y") : anvil_build_sext(ctx, b, wide, "y");
    }
    anvil_value_t *product = anvil_build_mul(ctx, x, y, "product");
    if (loop == LOOP_UNSIGNED_SUM)
        product = anvil_build_bitcast(ctx, product, sum_type, "unsigned_product");
    anvil_value_t *next_sum = anvil_build_add(ctx, sum, product, "next_sum");
    anvil_value_t *next_other = other ? anvil_build_add(ctx, other, y, "next_other") : NULL;
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_value_t *zero = loop == LOOP_UNSIGNED_SUM ? anvil_const_u32(ctx, 0) : loop == LOOP_WIDE_SUM ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
    anvil_phi_add_incoming(sum, zero, func->entry);
    anvil_phi_add_incoming(sum, next_sum, body);
    if (other) {
        anvil_phi_add_incoming(other, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(other, next_other, body);
    }
    anvil_set_insert_point(ctx, exit);
    return anvil_build_ret(ctx, other ? anvil_build_xor(ctx, sum, other, "both") : sum) ? func : NULL;
}

/* Whether `func` widens a vector's low half by `cast`. */
static bool widens(const anvil_func_t *func, anvil_op_t cast)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_WIDEN_LOW && instr->lane_cast == cast)
                return true;
        }
    }
    return false;
}

/* Vectorizes loop `loop` with allocation failing after `allowance`
 * successes (SIZE_MAX: never): the module stays valid, and when the pass
 * completed it vectorized as `expected` says (NULL: it left the loop) and
 * prints. */
static bool run_loop(anvil_arch_t arch, anvil_cpu_model_t cpu, size_t loop, const char *expected, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = target_context(arch, cpu);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "dot_loop") : NULL;
    anvil_func_t *func = module ? build_loop(module, loop) : NULL;
    if (!func) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool ok = anvil_module_verify(module, error, sizeof(error));
    /* One load extended both ways: where the product runs on widened
     * halves, they are widened both ways too. */
    if (ok && status == ANVIL_PASS_RUN_CHANGED && loop == LOOP_SAME_ZEXT_SEXT && (widens(func, ANVIL_OP_ZEXT) || widens(func, ANVIL_OP_SEXT)))
        ok = widens(func, ANVIL_OP_ZEXT) && widens(func, ANVIL_OP_SEXT);
    *completed = status != ANVIL_PASS_RUN_ERROR;
    char *text = NULL;
    size_t length = 0;
    if (ok && *completed) {
        ok = status == (expected ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED) && anvil_module_codegen(module, &text, &length) == ANVIL_OK &&
             (!expected || has_line(text, "\t", expected));
    }
    if (!ok) {
        fprintf(stderr, "arch %d cpu %d loop %zu allowance %zu: status %d, %s; expected %s in\n%s\n", (int)arch, (int)cpu, loop, allowance,
                (int)status, error, expected ? expected : "(scalar)", text ? text : "");
        anvil_dump_module(stderr, module);
    }
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

enum { ORDER_FREE, ORDER_STORED_LANES, ORDER_STORED_SUM, ORDER_MIXED, ORDER_PARAMETER, ORDER_CASES };

/* r(a, b, c, out): the sum of the products of a's and b's bytes, widened
 * (low and high halves) and summed in pairs into an i32x4 that starts at
 * zero.  ORDER_FREE returns its lanes' sum; ORDER_STORED_LANES also stores
 * a's low widened half, ORDER_STORED_SUM stores the sum vector instead of
 * reducing it, ORDER_MIXED adds c (halfwords loaded as they are) to a's low
 * half first, ORDER_PARAMETER adds the vector parameter v instead (it
 * arrives in the register order, defined by no instruction).  On little-endian PowerPC the widenings of the first need no
 * doubleword swap (their lanes only meet each other and a sum of every
 * lane); every other case keeps all four. */
static bool lane_order_case(anvil_arch_t arch, int shape, size_t *swaps)
{
    anvil_ctx_t *ctx = target_context(arch, ANVIL_CPU_PPC64_POWER8);
    anvil_module_t *module = anvil_module_create(ctx, "order");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *bytes = anvil_type_vector(ctx, i8, 16), *halves = anvil_type_vector(ctx, i16, 8), *words = anvil_type_vector(ctx, i32, 4);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, bytes), anvil_type_ptr(ctx, bytes), anvil_type_ptr(ctx, halves), anvil_type_ptr(ctx, words), halves};
    anvil_func_t *func = anvil_func_create(module, "r", anvil_type_func(ctx, i32, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *a = anvil_build_load(ctx, bytes, anvil_func_get_param(func, 0), "a"), *b = anvil_build_load(ctx, bytes, anvil_func_get_param(func, 1), "b");
    anvil_value_t *low_a = anvil_build_widen(ctx, ANVIL_OP_SEXT, a, false, halves, "la"), *high_a = anvil_build_widen(ctx, ANVIL_OP_SEXT, a, true, halves, "ha");
    anvil_value_t *low_b = anvil_build_widen(ctx, ANVIL_OP_SEXT, b, false, halves, "lb"), *high_b = anvil_build_widen(ctx, ANVIL_OP_SEXT, b, true, halves, "hb");
    if (shape == ORDER_MIXED)
        low_a = anvil_build_add(ctx, low_a, anvil_build_load(ctx, halves, anvil_func_get_param(func, 2), "c"), "mixed");
    if (shape == ORDER_PARAMETER)
        low_a = anvil_build_add(ctx, low_a, anvil_func_get_param(func, 4), "parameter");
    if (shape == ORDER_STORED_LANES)
        anvil_build_store(ctx, low_a, anvil_func_get_param(func, 2));
    anvil_value_t *sum = anvil_build_splat(ctx, anvil_const_i32(ctx, 0), words, "zero");
    sum = anvil_build_dot_accumulate(ctx, ANVIL_OP_DOT_SEXT, sum, low_a, low_b, "low");
    sum = anvil_build_dot_accumulate(ctx, ANVIL_OP_DOT_SEXT, sum, high_a, high_b, "high");
    if (shape == ORDER_STORED_SUM) {
        anvil_build_store(ctx, sum, anvil_func_get_param(func, 3));
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    } else {
        anvil_build_ret(ctx, anvil_build_reduce(ctx, ANVIL_OP_REDUCE_ADD, sum, "total"));
    }
    char *text = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &text, &length) == ANVIL_OK && text;
    *swaps = ok ? count_occurrences(text, "xxpermdi") + count_occurrences(text, "xxswapd") : 0;
    /* The zero accumulator is one instruction, no GPR moved in. */
    ok = ok && count_occurrences(text, "mtvsrwz") == 0;
    if (!ok)
        fprintf(stderr, "lane order: arch %d shape %d: %s\n", (int)arch, shape, text ? text : anvil_ctx_get_error(ctx));
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Little-endian PowerPC drops the four widenings' swaps where the lanes
 * need no order and keeps them otherwise; big-endian PowerPC (64- and
 * 32-bit) prints the same code as before, no swap after a widening. */
static bool check_lane_order(void)
{
    bool ok = true;
    for (int shape = 0; shape < ORDER_CASES; shape++) {
        size_t little = 0, big = 0, big32 = 0;
        /* 32-bit PowerPC has no reduction into a general register. */
        bool reduced = shape != ORDER_STORED_SUM;
        ok = lane_order_case(ANVIL_ARCH_PPC64LE, shape, &little) && lane_order_case(ANVIL_ARCH_PPC64, shape, &big) &&
             (reduced || lane_order_case(ANVIL_ARCH_PPC32, shape, &big32)) && ok;
        size_t expected = big + (shape == ORDER_FREE ? 0 : 4);
        if (little != expected || (!reduced && big != big32)) {
            fprintf(stderr, "lane order shape %d: %zu swaps on PPC64LE (expected %zu), %zu on PPC64, %zu on PPC32\n", shape, little, expected, big, big32);
            ok = false;
        }
    }
    return ok;
}

int main(void)
{
    bool ok = check_types() && check_lane_order();
    for (size_t at = 0; at < sizeof(targets) / sizeof(targets[0]); at++) {
        for (size_t form = 0; form < FORMS; form++)
            ok = check_form(&targets[at], form) && ok;
    }
    for (size_t at = 0; at < sizeof(targets) / sizeof(targets[0]); at++) {
        for (size_t loop = 0; loop < LOOPS; loop++) {
            bool completed = false;
            ok = run_loop(targets[at].arch, targets[at].cpu, loop, targets[at].loops[loop], SIZE_MAX, &completed) && ok;
            bool swept = loop == LOOP_SEXT || loop == LOOP_ZEXT_SEXT;
            for (size_t allowance = 0; ok && swept && allowance < 20000; allowance++) {
                ok = run_loop(targets[at].arch, targets[at].cpu, loop, targets[at].loops[loop], allowance, &completed);
                if (completed)
                    break;
            }
        }
    }
    for (size_t at = 0; at < sizeof(plain_targets) / sizeof(plain_targets[0]); at++) {
        for (size_t loop = 0; loop < LOOPS; loop++) {
            bool completed = false;
            ok = run_loop(plain_targets[at].arch, plain_targets[at].cpu, loop, NULL, SIZE_MAX, &completed) && ok;
        }
    }
    printf("dot_product_regression: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
