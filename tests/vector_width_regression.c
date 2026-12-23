/* Vector widths from the target: every backend's preferred width
 * (anvil_vector_preferred_bytes) and the context's limit on it, the
 * register counts passes weigh pressure against, the cost tables answering
 * only the widths their rows cover, the generic MIR verifier taking any
 * vector width, spill slots of wide vectors, and the loop vectorizer and
 * SLP choosing a width by cost.  The choice runs against a copy of
 * x86-64's backend whose hooks prefer 32 bytes and price a 32-byte
 * operation as the 16-byte one times a factor; allocation fails at every
 * point of both passes once. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_x86_64_mir.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s\n", message);
        failures++;
    }
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;  /* 0: the architecture's default */
    size_t bytes;           /* for integer lanes */
    size_t fp_bytes;        /* for FP lanes */
    size_t int_rows;        /* the widest integer rows, whatever the tuning prefers */
} preferred_case_t;

static const preferred_case_t preferred_cases[] = {
    {ANVIL_ARCH_X86_64, 0, 16, 16, 16},
    /* AVX: 256-bit FP rows, integer ones at 128 bits. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SANDYBRIDGE, 16, 32, 16},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, 32, 32},
    /* Bulldozer and Piledriver (AVX) and Zen 1 (AVX2) split 256-bit operations. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_BULLDOZER, 16, 16, 16},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_PILEDRIVER, 16, 16, 16},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN, 16, 16, 32},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN2, 32, 32, 32},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE_AVX512, 32, 32, 32},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ICELAKE_SERVER, 32, 32, 32},
    {ANVIL_ARCH_X86, 0, 16, 16, 16},  /* pentium4, as clang -m32 */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, 0, 0, 0},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, 0, 0, 0},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM3, 0, 0, 0},  /* SSE without SSE2: the FP class is x87 */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 16, 16, 16},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 32, 32, 32},
    {ANVIL_ARCH_ARM64, 0, 16, 16, 16},
    {ANVIL_ARCH_PPC32, 0, 0, 0, 0},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, 0, 0, 0},      /* AltiVec without VSX accesses */
    {ANVIL_ARCH_PPC64, 0, 0, 0, 0},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, 16, 16, 16},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 16, 16, 16},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 16, 16, 16},
    {ANVIL_ARCH_ZARCH, 0, 0, 0, 0},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_ZEC12, 0, 0, 0},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, 16, 16, 16},  /* the vector facility */
    {ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z13, 16, 16, 16},   /* AMODE 31 on a z13 */
    {ANVIL_ARCH_S390, 0, 0, 0, 0},
    {ANVIL_ARCH_S370_XA, 0, 0, 0, 0},
    {ANVIL_ARCH_S370, 0, 0, 0, 0},
};

static anvil_ctx_t *context_for(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx && cpu && anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

static void test_preferred_bytes(void)
{
    for (size_t index = 0; index < sizeof(preferred_cases) / sizeof(preferred_cases[0]); index++) {
        const preferred_case_t *test = &preferred_cases[index];
        anvil_ctx_t *ctx = context_for(test->arch, test->cpu);
        char message[160];
        snprintf(message, sizeof(message), "preferred vector width of arch %d cpu %d", (int)test->arch, (int)test->cpu);
        check(ctx != NULL, message);
        if (!ctx)
            continue;
        anvil_type_t *lanes[] = {anvil_type_i8(ctx), anvil_type_i16(ctx), anvil_type_u32(ctx), anvil_type_i64(ctx), anvil_type_f32(ctx), anvil_type_f64(ctx)};
        for (size_t lane = 0; lane < sizeof(lanes) / sizeof(lanes[0]); lane++)
            check(anvil_vector_preferred_bytes(ctx, lanes[lane]) == (anvil_type_is_floating(lanes[lane]) ? test->fp_bytes : test->bytes), message);
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *quad = anvil_type_vector(ctx, i32, 4), *octet = anvil_type_vector(ctx, i32, 8);
        anvil_type_t *sixteen = anvil_type_vector(ctx, i32, 16);
        /* The table rows cover their own widths only. */
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_ADD, quad) != 0) == (test->int_rows >= 16), message);
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_ADD, octet) != 0) == (test->int_rows >= 32), message);
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_LOAD, octet) != 0) == (test->int_rows >= 32), message);
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_ADD, sixteen) != 0) == (test->int_rows >= 64), message);
        /* Only types a vector's lanes may have. */
        check(anvil_vector_preferred_bytes(ctx, quad) == 0 && anvil_vector_preferred_bytes(ctx, NULL) == 0, message);
        check(anvil_vector_preferred_bytes(ctx, anvil_type_i1(ctx)) == 0 && anvil_vector_preferred_bytes(ctx, anvil_type_ptr(ctx, i32)) == 0, message);
        if (test->bytes) {
            check(anvil_ctx_set_vector_width_limit(ctx, 8) == ANVIL_OK && anvil_ctx_get_vector_width_limit(ctx) == 8, message);
            check(anvil_vector_preferred_bytes(ctx, i32) == 8, message);
            check(anvil_ctx_set_vector_width_limit(ctx, 12) == ANVIL_ERR_INVALID_ARG && anvil_ctx_get_vector_width_limit(ctx) == 8, message);
            /* A width set past the tuning reaches the widest the CPU runs. */
            check(anvil_ctx_set_vector_width_limit(ctx, 64) == ANVIL_OK && anvil_vector_preferred_bytes(ctx, i32) == test->int_rows, message);
            check(anvil_ctx_set_vector_width_limit(ctx, 0) == ANVIL_OK && anvil_vector_preferred_bytes(ctx, i32) == test->bytes, message);
        }
        anvil_ctx_destroy(ctx);
    }
    check(anvil_ctx_set_vector_width_limit(NULL, 16) == ANVIL_ERR_INVALID_ARG && anvil_ctx_get_vector_width_limit(NULL) == 0,
          "the vector width limit needs a context");
}

static unsigned few_registers(anvil_backend_t *be, anvil_register_file_t file)
{
    (void)be;
    return file == ANVIL_REGISTERS_GENERAL ? 9 : 4;
}

static void test_register_counts(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86,   ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
                                          ANVIL_ARCH_PPC64LE, ANVIL_ARCH_ZARCH, ANVIL_ARCH_S390,  ANVIL_ARCH_S370};
    for (size_t index = 0; index < sizeof(arches) / sizeof(arches[0]); index++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[index], NULL);
        const anvil_arch_info_t *arch = ctx ? anvil_ctx_get_arch_info(ctx) : NULL;
        check(arch && anvil_ctx_register_count(ctx, ANVIL_REGISTERS_GENERAL) == (unsigned)arch->num_gpr &&
                  anvil_ctx_register_count(ctx, ANVIL_REGISTERS_VECTOR) == (unsigned)arch->num_fpr,
              "without a register_count hook the counts are the architecture's");
        anvil_ctx_destroy(ctx);
    }
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_backend_ops_t ops = *ctx->backend->ops;
    ops.register_count = few_registers;
    ctx->backend->ops = &ops;
    check(anvil_ctx_register_count(ctx, ANVIL_REGISTERS_GENERAL) == 9 && anvil_ctx_register_count(ctx, ANVIL_REGISTERS_VECTOR) == 4,
          "a register_count hook gives the CPU's counts");
    check(anvil_ctx_register_count(NULL, ANVIL_REGISTERS_GENERAL) == 0, "no counts without a context");
    anvil_ctx_destroy(ctx);
}

/* The wide test backend: a target with 16-byte vectors preferring 32 bytes,
 * a 32-byte operation costing its 16-byte half's cost times wide_factor. */
static const anvil_backend_ops_t *base_ops;
static unsigned wide_factor;
static anvil_backend_ops_t wide_ops;

static size_t wide_preferred(anvil_backend_t *be, anvil_type_t *element)
{
    return base_ops->preferred_vector_bytes(be, element) ? 32 : 0;
}

static unsigned wide_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    if (type && type->kind == ANVIL_TYPE_VECTOR && type->size == 32) {
        anvil_type_t *half = anvil_type_vector(be->ctx, type->data.vector.element, type->data.vector.lanes / 2);
        return half ? base_ops->vector_operation_cost(be, operation, half, shape) * wide_factor : 0;
    }
    return base_ops->vector_operation_cost(be, operation, type, shape);
}

static anvil_ctx_t *wide_context(anvil_arch_t arch, anvil_cpu_model_t cpu, unsigned factor, size_t limit)
{
    anvil_ctx_t *ctx = context_for(arch, cpu);
    if (!ctx)
        return NULL;
    base_ops = ctx->backend->ops;
    wide_ops = *base_ops;
    wide_ops.preferred_vector_bytes = wide_preferred;
    wide_ops.vector_operation_cost = wide_cost;
    ctx->backend->ops = &wide_ops;
    wide_factor = factor;
    anvil_ctx_set_vector_width_limit(ctx, limit);
    return ctx;
}

/* The lanes of the widest vector stored in `func` (0: none), and how many
 * vector stores of it there are. */
static size_t stored_lanes(anvil_func_t *func, size_t *stores)
{
    size_t lanes = 0;
    *stores = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_STORE || instr->num_operands != 2 || instr->operands[0]->type->kind != ANVIL_TYPE_VECTOR)
                continue;
            size_t count = anvil_type_vector_lanes(instr->operands[0]->type);
            *stores = count == lanes ? *stores + 1 : count > lanes ? 1 : *stores;
            lanes = count > lanes ? count : lanes;
        }
    }
    return lanes;
}

/* Whether `func` masks an address with `mask` (the vector alignment test). */
static bool masks_address(anvil_func_t *func, int64_t mask)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_AND && instr->num_operands == 2 && instr->operands[1]->kind == ANVIL_VAL_CONST_INT &&
                instr->operands[1]->data.i == mask)
                return true;
        }
    }
    return false;
}

typedef enum { SHAPE_LOOP, SHAPE_SEARCH, SHAPE_STORES, SHAPE_SUM } shape_t;

/* SHAPE_LOOP: for (i = 0; i < n; i++) c[i] = a[i] + b[i] (i32).
 * SHAPE_SEARCH: for (i = 0; i < n; i++) if (a[i] == k) return i; return -1.
 * SHAPE_STORES: c[j] = a[j] + b[j] for j = 0..7, straight-line, the loads
 * first.
 * SHAPE_SUM: for (i = 0; i < n; i++) s += a[i]; c[0] = s. */
static anvil_func_t *build(anvil_ctx_t *ctx, anvil_module_t *module, shape_t shape)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = {pointer, pointer, pointer, i32};
    anvil_type_t *type = anvil_type_func(ctx, shape == SHAPE_SEARCH ? i32 : anvil_type_void(ctx), params, 4, false);
    anvil_func_t *func = anvil_func_create(module, "wide", type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *c = anvil_func_get_param(func, 2);
    anvil_value_t *n = anvil_func_get_param(func, 3);
    anvil_set_insert_point(ctx, func->entry);
    if (shape == SHAPE_STORES) {
        anvil_value_t *sums[8];
        for (int32_t lane = 0; lane < 8; lane++) {
            anvil_value_t *at = anvil_const_i32(ctx, lane);
            anvil_value_t *x = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, a, &at, 1, "a.at"), "x");
            anvil_value_t *y = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, b, &at, 1, "b.at"), "y");
            sums[lane] = anvil_build_add(ctx, x, y, "sum");
        }
        for (int32_t lane = 0; lane < 8; lane++) {
            anvil_value_t *at = anvil_const_i32(ctx, lane);
            anvil_build_store(ctx, sums[lane], anvil_build_gep(ctx, i32, c, &at, 1, "c.at"));
        }
        anvil_build_ret_void(ctx);
        return func;
    }
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_block_t *latch = shape == SHAPE_SEARCH ? anvil_block_create(func, "latch") : body;
    anvil_block_t *found = shape == SHAPE_SEARCH ? anvil_block_create(func, "found") : NULL;
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i");
    anvil_value_t *total = shape == SHAPE_SUM ? anvil_build_phi(ctx, i32, "total") : NULL;
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, a, &index, 1, "a.at"), "x");
    if (shape == SHAPE_SEARCH) {
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 7), "hit"), found, latch);
        anvil_set_insert_point(ctx, latch);
    } else if (total) {
        anvil_value_t *sum = anvil_build_add(ctx, total, x, "sum");
        anvil_phi_add_incoming(total, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(total, sum, body);
    } else {
        anvil_value_t *y = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, b, &index, 1, "b.at"), "y");
        anvil_build_store(ctx, anvil_build_add(ctx, x, y, "sum"), anvil_build_gep(ctx, i32, c, &index, 1, "c.at"));
    }
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, latch);
    if (found) {
        anvil_set_insert_point(ctx, found);
        anvil_build_ret(ctx, index);
    }
    anvil_set_insert_point(ctx, exit);
    if (total)
        anvil_build_store(ctx, total, c);
    if (shape == SHAPE_SEARCH)
        anvil_build_ret(ctx, anvil_const_i32(ctx, -1));
    else
        anvil_build_ret_void(ctx);
    return func;
}

/* Vector PHIs of `func`: one per accumulator copy of an interleaved loop. */
static size_t vector_phis(anvil_func_t *func)
{
    size_t count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == ANVIL_OP_PHI && instr->result->type->kind == ANVIL_TYPE_VECTOR;
    return count;
}

/* A sum interleaves two accumulators where the vector registers hold both
 * copies' values (2 x (1 + 3) of x86-64's 16), not where the CPU has 4. */
static void test_interleave_registers(void)
{
    for (int few = 0; few < 2; few++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_backend_ops_t ops = *ctx->backend->ops;
        ops.register_count = few_registers;
        if (few)
            ctx->backend->ops = &ops;
        anvil_module_t *module = anvil_module_create(ctx, "interleave");
        anvil_func_t *func = build(ctx, module, SHAPE_SUM);
        char error[256] = {0};
        check(anvil_pass_loop_vectorize(func) == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, error, sizeof(error)) &&
                  vector_phis(func) == (few ? 1u : 2u),
              few ? "four vector registers keep one accumulator" : "sixteen vector registers interleave two accumulators");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

typedef struct {
    shape_t shape;
    unsigned factor;     /* a 32-byte operation's cost over its half's */
    size_t limit;        /* anvil_ctx_set_vector_width_limit */
    size_t lanes;        /* of the vectors chosen (stores: of those stored) */
    size_t stores;       /* SHAPE_STORES: vector stores (a loop's interleave) */
    const char *what;
} choice_case_t;

static const choice_case_t choice_cases[] = {
    {SHAPE_LOOP, 1, 0, 8, 1, "a loop takes 32-byte vectors costing what two 16-byte ones do"},
    {SHAPE_LOOP, 3, 0, 4, 1, "a loop keeps 16-byte vectors where 32-byte ones cost more per lane"},
    {SHAPE_LOOP, 1, 16, 4, 1, "the context's limit keeps a loop at 16 bytes"},
    {SHAPE_SEARCH, 1, 0, 8, 0, "a search reads aligned 32-byte vectors"},
    {SHAPE_SEARCH, 1, 16, 4, 0, "the limit keeps a search at 16 bytes"},
    {SHAPE_STORES, 1, 0, 8, 1, "eight stores become one 32-byte store"},
    /* The second half's loads would pass the first vector store, which
     * may overlap them: it stays scalar. */
    {SHAPE_STORES, 3, 0, 4, 1, "four of eight stores become one 16-byte store where 32 bytes cost more"},
    {SHAPE_STORES, 1, 16, 4, 1, "the limit keeps stores at 16 bytes"},
};

/* The search's vector loop compares and leaves on a mask: no store; its
 * width shows in the alignment test of the first address. */
static bool run_choice(const preferred_case_t *target, const choice_case_t *test, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = wide_context(target->arch, target->cpu, test->factor, test->limit);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "vector_width") : NULL;
    anvil_func_t *func = module ? build(ctx, module, test->shape) : NULL;
    if (!func) {
        check(false, test->what);
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_func_set_fp_vectorization(func, true);
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = test->shape == SHAPE_STORES ? anvil_pass_vectorize(func) : anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);

    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        size_t stores = 0;
        size_t lanes = stored_lanes(func, &stores);
        valid &= status == ANVIL_PASS_RUN_CHANGED;
        if (test->shape == SHAPE_SEARCH)
            valid &= masks_address(func, (int64_t)(test->lanes * 4 - 1)) && !masks_address(func, (int64_t)(test->lanes * 8 - 1));
        else
            valid &= lanes == test->lanes && (test->shape != SHAPE_STORES || stores == test->stores);
    }
    if (!valid) {
        fprintf(stderr, "vector width choice on arch %d: %s (allowance %zu, status %d, %s)\n", (int)target->arch, test->what, allowance, (int)status,
                error);
        anvil_dump_module(stderr, module);
    }
    check(valid, test->what);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Every target family with vectors. */
static const preferred_case_t choice_targets[] = {
    {ANVIL_ARCH_X86_64, 0, 16, 16, 16},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 16, 16, 16},
    {ANVIL_ARCH_ARM64, 0, 16, 16, 16},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, 16, 16, 16},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 16, 16, 16},
};

static void test_width_choice(void)
{
    for (size_t target = 0; target < sizeof(choice_targets) / sizeof(choice_targets[0]); target++) {
        for (size_t index = 0; index < sizeof(choice_cases) / sizeof(choice_cases[0]); index++) {
            bool completed = false;
            if (!run_choice(&choice_targets[target], &choice_cases[index], SIZE_MAX, &completed) || !completed)
                continue;
            completed = false;
            for (size_t allowance = 0; allowance < 2000 && !completed; allowance++) {
                if (!run_choice(&choice_targets[target], &choice_cases[index], allowance, &completed))
                    break;
            }
            check(completed, "allocation failure sweep reaches a completed run");
        }
    }
}

/* The generic MIR verifier takes a vector def of any power-of-two width of
 * two lanes or more; x86-64 holds 128-bit vectors in its FP class only. */
static void test_mir_widths(void)
{
    static const struct {
        uint16_t bits;
        bool generic, x86_64;
    } cases[] = {{128, true, true}, {256, true, false}, {512, true, false}, {64, true, false}, {32, false, false}, {96, false, false}};
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("widths");
        anvil_mir_vreg_t base = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, cases[index].bits);
        anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, cases[index].bits);
        anvil_mir_vreg_t operands[] = {value, value}, stored[] = {sum, base};
        bool built = anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, base, 4096) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, value, &base, 1) &&
                     anvil_mir_add_vector(mir, ANVIL_OP_ADD, sum, operands, 2, 32) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        char error[256] = {0};
        char message[96];
        snprintf(message, sizeof(message), "a %u-bit vector add", (unsigned)cases[index].bits);
        anvil_mir_func_set_cpu_features(mir, ANVIL_FEATURE_X86_SSE2);
        check(built && anvil_mir_verify(mir, error, sizeof(error)) == cases[index].generic, message);
        if (cases[index].generic)
            check(anvil_x86_64_verify_mir_legal(mir, error, sizeof(error)) == cases[index].x86_64, message);
        anvil_mir_func_destroy(mir);
    }
}

/* A VECTOR instruction has one width, its widest operand's: every other
 * operand is a scalar of at most 64 bits. */
static void test_mir_mixed_widths(void)
{
    static const struct {
        uint16_t def, first, second;
        anvil_op_t op;
        bool valid;
        const char *what;
    } cases[] = {
        {256, 256, 256, ANVIL_OP_ADD, true, "a 256-bit add of 256-bit vectors"},
        {256, 256, 128, ANVIL_OP_ADD, false, "a 256-bit add of a 128-bit vector"},
        {128, 128, 256, ANVIL_OP_ADD, false, "a 128-bit add of a 256-bit vector"},
        {256, 256, 32, ANVIL_OP_SHL, true, "a 256-bit shift by a scalar count"},
        {32, 256, 0, ANVIL_OP_REDUCE_ADD, true, "a sum of a 256-bit vector"},
        {32, 32, 0, ANVIL_OP_REDUCE_ADD, false, "a sum of a scalar"},
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("mixed");
        anvil_mir_vreg_t first = anvil_mir_add_vreg_ex(mir, cases[index].first > 64 ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR, cases[index].first);
        anvil_mir_vreg_t operands[] = {first, first};
        size_t count = 1;
        if (cases[index].second) {
            operands[1] = anvil_mir_add_vreg_ex(mir, cases[index].second > 64 ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR, cases[index].second);
            count = 2;
        }
        anvil_mir_vreg_t def = anvil_mir_add_vreg_ex(mir, cases[index].def > 64 ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR, cases[index].def);
        bool built = true;
        for (size_t operand = 0; operand < count; operand++)
            built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, operands[operand], 0);
        built = built && anvil_mir_add_vector(mir, cases[index].op, def, operands, count, 32) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        char error[256] = {0};
        check(built && anvil_mir_verify(mir, error, sizeof(error)) == cases[index].valid, cases[index].what);
        anvil_mir_func_destroy(mir);
    }
}

/* Spill slots of wide vectors take the vector's bytes; their alignment is
 * the printer's rule (its unit, or the size up to its largest). */
static void test_wide_spill_slots(void)
{
    static const uint16_t widths[] = {128, 256, 512};
    enum { VALUES = 3 };
    for (size_t index = 0; index < sizeof(widths) / sizeof(widths[0]); index++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("spills");
        anvil_mir_vreg_t base = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t values[VALUES];
        bool built = anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, base, 4096);
        for (size_t value = 0; value < VALUES; value++) {
            values[value] = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, widths[index]);
            built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, values[value], &base, 1);
        }
        for (size_t value = 0; value < VALUES; value++) {
            anvil_mir_vreg_t stored[] = {values[value], base};
            built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2);
        }
        built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_regalloc_linear_scan(mir, 1);
        size_t spills = built ? anvil_mir_num_spills(mir) : 0;
        int offsets[VALUES + 1], end = 0;
        size_t bytes = widths[index] / 8;
        bool laid = spills >= 2 && spills <= VALUES && anvil_mir_layout_spill_slots(mir, 4, 8, 8, false, offsets, &end);
        bool sized = laid && end == (int)(8 + spills * bytes);
        for (size_t slot = 0; sized && slot < spills; slot++) {
            anvil_mir_spill_slot_info_t info;
            sized = anvil_mir_get_spill_slot_info(mir, (int)slot, &info) && info.size_bits == widths[index] && offsets[slot] == (int)(8 + slot * bytes);
        }
        laid = sized && anvil_mir_layout_spill_slots(mir, 4, 0, 16, false, offsets, &end) && offsets[0] == 16 &&
               end == (int)(16 + spills * bytes);
        check(laid, "spill slots of wide vectors take their bytes, aligned by the printer's rule");
        anvil_mir_func_destroy(mir);
    }
}

int main(void)
{
    test_preferred_bytes();
    test_register_counts();
    test_mir_widths();
    test_mir_mixed_widths();
    test_wide_spill_slots();
    test_interleave_registers();
    test_width_choice();
    if (failures) {
        fprintf(stderr, "%d vector width check(s) failed\n", failures);
        return 1;
    }
    puts("vector width regression: PASS");
    return 0;
}
