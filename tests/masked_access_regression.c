/* Masked vector accesses (anvil_build_masked_load/store): the verifier's
 * types, each target's form where the CPU has one and an error where it has
 * none, and the passes treating them as accesses of their whole vector
 * that nothing forwards, removes or promotes. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include "../src/opt/opt_utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *features;   /* NULL: the model's own */
    bool by_count;          /* the control: a count, or a lane mask */
    unsigned vector_bits, lane_bits;
    bool floating;
    /* Expected in the assembly, or NULL when the CPU has no such form and
     * code generation fails. */
    const char *expected[3];
    const char *absent;     /* not in the assembly (NULL: no check) */
} target_case_t;

static const target_case_t targets[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, NULL, false, 256, 32, false, {"vmaskmovps (%rdi), %ymm", "vmaskmovps %ymm", ", (%rsi)"}, NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SANDYBRIDGE, NULL, false, 128, 64, true, {"vmaskmovpd (%rdi), %xmm", "vmaskmovpd %xmm", NULL}, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, NULL, false, 128, 32, true, {"vmaskmovps (%e", "vmaskmovps %xmm", NULL}, NULL},
    /* No AVX: no masked access; no form takes a count; none of 16-bit lanes. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, NULL, false, 128, 32, false, {NULL}, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, NULL, false, 128, 32, false, {NULL}, NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, NULL, true, 256, 32, false, {NULL}, NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, NULL, false, 256, 16, false, {NULL}, NULL},
    /* POWER9: lxvl/stxvl with the byte count in r0's top byte; little-endian
     * swaps the doublewords to the lxvd2x lane order. */
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, NULL, true, 128, 32, false, {"sldi %r0, %r5, 58", "lxvl %vs", "xxswapd"}, NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, NULL, true, 128, 16, false, {"sldi %r0, %r5, 57", "stxvl %vs", NULL}, "xxswapd"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, NULL, true, 128, 32, false, {NULL}, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, NULL, false, 128, 32, false, {NULL}, NULL},
    /* SVE: whilelo into p0, then a predicated contiguous access. */
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V1, NULL, true, 128, 32, true, {"whilelo p0.s, wzr, w2", "ld1w {z", "st1w {z"}, NULL},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V1, NULL, true, 128, 8, false, {"whilelo p0.b", "ld1b {z", ".arch_extension sve"}, NULL},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, NULL, true, 128, 32, false, {NULL}, NULL},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V1, "+nosve", true, 128, 32, false, {NULL}, NULL},
    /* No form: 32-bit PowerPC (lxvl needs 64-bit registers), SystemZ (its
     * vector unit is not modelled). */
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER9, NULL, true, 128, 32, false, {NULL}, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, NULL, true, 128, 32, false, {NULL}, NULL},
};

static anvil_type_t *lane_type(anvil_ctx_t *ctx, unsigned bits, bool floating)
{
    if (floating)
        return bits == 64 ? anvil_type_f64(ctx) : anvil_type_f32(ctx);
    return bits == 8 ? anvil_type_i8(ctx) : bits == 16 ? anvil_type_i16(ctx) : bits == 32 ? anvil_type_i32(ctx) : anvil_type_i64(ctx);
}

/* void copy(T *src, T *dst, i32 count): dst[0..count) = 2 * src[0..count)
 * (FP lanes: src[0..count)) through one vector, lanes past the count
 * untouched. */
static bool run_target_case(const target_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    anvil_ctx_set_cpu(ctx, test->cpu);
    if (test->features)
        anvil_ctx_set_cpu_by_name(ctx, test->features);
    anvil_module_t *module = anvil_module_create(ctx, "masked");
    anvil_type_t *lane = lane_type(ctx, test->lane_bits, test->floating);
    anvil_type_t *vector = anvil_type_vector(ctx, lane, test->vector_bits / test->lane_bits);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector);
    anvil_type_t *params[] = {pointer, pointer, anvil_type_i32(ctx)};
    anvil_func_t *func = anvil_func_create(module, "copy", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *control = anvil_func_get_param(func, 2);
    if (!test->by_count) {
        /* Lane k is on where k < count: the lane numbers from memory (the
         * source's first vector, read as integers, stands in for them). */
        anvil_type_t *mask = anvil_type_vector_mask(ctx, vector);
        anvil_type_t *mask_lane = anvil_type_vector_element(mask);
        anvil_value_t *numbers = anvil_build_load(ctx, mask, anvil_build_bitcast(ctx, anvil_func_get_param(func, 0), anvil_type_ptr(ctx, mask), "lanes"), "numbers");
        anvil_value_t *count = mask_lane->size == 4 ? control
                               : mask_lane->size > 4 ? anvil_build_sext(ctx, control, mask_lane, "count")
                                                     : anvil_build_trunc(ctx, control, mask_lane, "count");
        control = anvil_build_cmp_gt(ctx, anvil_build_splat(ctx, count, mask, "counts"), numbers, "on");
    }
    anvil_value_t *loaded = anvil_build_masked_load(ctx, vector, anvil_func_get_param(func, 0), control, "loaded");
    anvil_value_t *value = loaded;
    if (!test->floating)
        value = anvil_build_add(ctx, loaded, loaded, "value");
    bool stored = anvil_build_masked_store(ctx, value, anvil_func_get_param(func, 1), control);
    anvil_build_ret_void(ctx);

    char error[256] = {0};
    bool valid = loaded && stored && anvil_func_verify(func, error, sizeof(error));
    char *assembly = NULL;
    size_t length = 0;
    anvil_error_t generated = valid ? anvil_module_codegen(module, &assembly, &length) : ANVIL_ERR_CODEGEN;
    if (test->expected[0]) {
        valid &= generated == ANVIL_OK && assembly;
        for (size_t text = 0; valid && text < 3; text++)
            valid &= !test->expected[text] || strstr(assembly, test->expected[text]) != NULL;
        valid &= !test->absent || !assembly || !strstr(assembly, test->absent);
    } else {
        valid &= generated != ANVIL_OK;
    }
    if (!valid)
        fprintf(stderr, "masked access failure: arch=%d cpu=%d count=%d bits=%u error=%s context=%s\n%s\n", (int)test->arch, (int)test->cpu,
                test->by_count, test->lane_bits, error, anvil_ctx_get_error(ctx), assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* The builder and the verifier: the pointer reaches the vector type, a
 * count is a 32- or 64-bit integer (a narrower one would leave the bits a
 * count form reads above it unspecified), a mask is the vector's lane mask. */
static bool run_type_case(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "types");
    anvil_type_t *i32 = anvil_type_i32(ctx), *vector = anvil_type_vector(ctx, i32, 4);
    anvil_type_t *other = anvil_type_vector(ctx, anvil_type_i16(ctx), 8);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, vector), anvil_type_ptr(ctx, i32), i32, other};
    anvil_func_t *func = anvil_func_create(module, "types", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *address = anvil_func_get_param(func, 0), *count = anvil_func_get_param(func, 2);
    bool valid = anvil_build_masked_load(ctx, vector, address, count, "good") != NULL;
    valid &= anvil_build_masked_load(ctx, vector, anvil_func_get_param(func, 1), count, "scalar pointer") == NULL;
    valid &= anvil_build_masked_load(ctx, vector, address, anvil_build_cmp_eq(ctx, count, count, "bit"), "bit count") == NULL;
    valid &= anvil_build_masked_load(ctx, vector, address, anvil_const_i16(ctx, 3), "short count") == NULL;
    valid &= anvil_build_masked_load(ctx, vector, address, anvil_const_i64(ctx, 3), "long count") != NULL;
    valid &= anvil_build_masked_load(ctx, vector, address, anvil_func_get_param(func, 3), "wrong mask") == NULL;
    valid &= !anvil_build_masked_store(ctx, count, address, count);
    anvil_ctx_clear_error(ctx);
    anvil_build_ret_void(ctx);
    char error[256] = {0};
    valid &= anvil_func_verify(func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "masked access type failure: %s\n", error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

enum { DEAD_STORE, FORWARD_LOAD, FORWARD_FILL, PROMOTE };

/* A scalar access around a masked one of the same memory: the store before
 * a masked load stays (DEAD_STORE), a load after a masked store is not the
 * earlier load's value (FORWARD_LOAD) nor a block fill's before it
 * (FORWARD_FILL), and a cell a loop also writes with a masked store is not
 * promoted to a register (PROMOTE). The control is a count, so the target
 * is one with that form (POWER9). */
static bool run_pass_case(unsigned mode)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER9);
    anvil_module_t *module = anvil_module_create(ctx, "passes");
    anvil_type_t *i32 = anvil_type_i32(ctx), *vector = anvil_type_vector(ctx, i32, 4);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_func_t *func = anvil_func_create(module, "passes", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *cell = anvil_func_get_param(func, 0), *count = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *lanes = anvil_build_bitcast(ctx, cell, anvil_type_ptr(ctx, vector), "lanes");
    anvil_value_t *result = NULL;
    anvil_pass_result_t status = ANVIL_PASS_RUN_UNCHANGED;
    size_t expected_loads = 0, expected_stores = 0;
    anvil_block_t *loop_body = NULL;
    if (mode == DEAD_STORE) {
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), cell);
        anvil_value_t *read = anvil_build_masked_load(ctx, vector, lanes, count, "read");
        anvil_build_store(ctx, anvil_const_i32(ctx, 2), cell);
        result = anvil_build_reduce(ctx, ANVIL_OP_REDUCE_ADD, read, "sum");
        anvil_build_ret(ctx, result);
        status = anvil_pass_dead_store(func);
        expected_stores = 2;
    } else if (mode == FORWARD_LOAD) {
        anvil_value_t *before = anvil_build_load(ctx, i32, cell, "before");
        anvil_build_masked_store(ctx, anvil_build_splat(ctx, count, vector, "counts"), lanes, count);
        anvil_value_t *after = anvil_build_load(ctx, i32, cell, "after");
        anvil_build_ret(ctx, anvil_build_add(ctx, before, after, "both"));
        status = anvil_pass_load_elim(func);
        expected_loads = 2;
    } else if (mode == FORWARD_FILL) {
        anvil_build_mem_fill(ctx, cell, anvil_const_i8(ctx, 1), anvil_const_i64(ctx, 16), NULL);
        anvil_build_masked_store(ctx, anvil_build_splat(ctx, count, vector, "counts"), lanes, count);
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, cell, "after"));
        status = anvil_pass_load_elim(func);
        expected_loads = 1;
    } else {
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        /* A local cell: promotion needs an object the loop may read whether
         * or not it runs. */
        lanes = anvil_build_alloca(ctx, vector, "local");
        cell = anvil_build_bitcast(ctx, lanes, anvil_type_ptr(ctx, i32), "cell");
        anvil_build_store(ctx, anvil_const_i32(ctx, 0), cell);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *index = anvil_build_phi(ctx, i32, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, count, "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        loop_body = body;
        anvil_value_t *old = anvil_build_load(ctx, i32, cell, "old");
        anvil_build_store(ctx, anvil_build_add(ctx, old, index, "new"), cell);
        anvil_build_masked_store(ctx, anvil_build_splat(ctx, index, vector, "indexes"), lanes, count);
        anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(index, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, cell, "final"));
        status = anvil_pass_licm(func);
        expected_stores = 1;
    }
    size_t loads = 0, stores = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            loads += instr->op == ANVIL_OP_LOAD;
            stores += instr->op == ANVIL_OP_STORE && (!loop_body || block == loop_body);
        }
    }
    char error[256] = {0};
    bool valid = status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, error, sizeof(error)) && (!expected_loads || loads == expected_loads) &&
                 (!expected_stores || stores == expected_stores);
    char *assembly = NULL;
    size_t length = 0;
    valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "xvl %vs");
    if (!valid) {
        fprintf(stderr, "masked access pass failure: mode=%u loads=%zu stores=%zu error=%s\n", mode, loads, stores, error);
        anvil_dump_module(stderr, module);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A function whose only memory access is a masked store writes memory, one
 * whose only access is a masked load reads it (anvil_opt_infer_call_effects,
 * so calls to them are not merged, hoisted or dropped across other
 * accesses); the passes' range of each access (anvil_memory_access_range). */
static bool run_effects_case(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER9);
    anvil_module_t *module = anvil_module_create(ctx, "effects");
    anvil_type_t *i32 = anvil_type_i32(ctx), *vector = anvil_type_vector(ctx, i32, 4);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, vector), i32};
    anvil_func_t *writer = anvil_func_create(module, "writer", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_INTERNAL);
    anvil_func_t *reader = anvil_func_create(module, "reader", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_INTERNAL);
    anvil_set_insert_point(ctx, writer->entry);
    anvil_value_t *count = anvil_func_get_param(writer, 1);
    anvil_value_t *splat = anvil_build_splat(ctx, count, vector, "counts");
    anvil_build_masked_store(ctx, splat, anvil_func_get_param(writer, 0), count);
    anvil_build_ret_void(ctx);
    anvil_set_insert_point(ctx, reader->entry);
    anvil_value_t *read = anvil_build_masked_load(ctx, vector, anvil_func_get_param(reader, 0), anvil_func_get_param(reader, 1), "read");
    anvil_build_ret(ctx, anvil_build_reduce(ctx, ANVIL_OP_REDUCE_ADD, read, "sum"));

    bool valid = anvil_opt_infer_call_effects(writer) && anvil_opt_infer_call_effects(reader);
    unsigned wrote = anvil_instr_call_effects(&(anvil_instr_t){.op = ANVIL_OP_CALL, .operands = &writer->value, .num_operands = 1});
    unsigned have_read = anvil_instr_call_effects(&(anvil_instr_t){.op = ANVIL_OP_CALL, .operands = &reader->value, .num_operands = 1});
    valid &= (wrote & ANVIL_EFFECT_WRITE_MEMORY) && !(have_read & ANVIL_EFFECT_WRITE_MEMORY) && (have_read & ANVIL_EFFECT_READ_MEMORY);

    const anvil_instr_t *store = writer->entry->last->prev, *load = read->data.instr;
    anvil_value_t *pointer = NULL;
    size_t size = 0;
    bool write = false;
    valid &= store->op == ANVIL_OP_MASKED_STORE && anvil_memory_access_range(store, &pointer, &size, &write) && pointer == anvil_func_get_param(writer, 0) &&
             size == vector->size && write;
    valid &= anvil_memory_access_range(load, &pointer, &size, &write) && pointer == anvil_func_get_param(reader, 0) && size == vector->size && !write;
    valid &= !anvil_memory_access_range(splat->data.instr, &pointer, &size, &write);
    valid &= anvil_opt_may_change_memory(store) && !anvil_opt_may_change_memory(load);
    if (!valid)
        fprintf(stderr, "masked access effects failure: writer=%#x reader=%#x\n", wrote, have_read);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

int main(void)
{
    if (!run_type_case())
        return 1;
    if (!run_effects_case())
        return 1;
    for (size_t test = 0; test < sizeof(targets) / sizeof(targets[0]); test++) {
        if (!run_target_case(&targets[test]))
            return 1;
    }
    for (unsigned mode = DEAD_STORE; mode <= PROMOTE; mode++) {
        if (!run_pass_case(mode))
            return 1;
    }
    puts("masked access regression: PASS");
    return 0;
}
